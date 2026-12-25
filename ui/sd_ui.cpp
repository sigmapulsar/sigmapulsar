#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

static volatile sig_atomic_t g_quit = 0;
static void on_sig(int) { g_quit = 1; }

struct Preset { std::string name; int steps = 4; float cfg = 1.0f; };
struct Recipe {
  std::string id, model, path, prompt, ref, sampler, neg, lora;
  int w = 512, h = 512, steps = 4;
  float cfg = 1.0f;
  long long seed = 0, ms = 0;
  std::string ts;
};
struct TexEntry { SDL_Texture* tex = nullptr; int w = 0, h = 0; uint64_t tick = 0; };

struct TexCache {
  SDL_Renderer* ren = nullptr;
  std::unordered_map<std::string, TexEntry> map;
  uint64_t clock = 0;
  static constexpr size_t MAX_TEX = 40;

  TexEntry* get(const std::string& path) {
    if (path.empty()) return nullptr;
    if (auto it = map.find(path); it != map.end()) {
      it->second.tick = ++clock;
      return it->second.tex ? &it->second : nullptr;
    }
    int w = 0, h = 0, ch = 0;
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &ch, 4);
    if (!px) { map[path] = {nullptr, 0, 0, ++clock}; return nullptr; }
    SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (t) { SDL_UpdateTexture(t, nullptr, px, w * 4); SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR); }
    stbi_image_free(px);
    if (map.size() >= MAX_TEX) {
      auto oldest = map.end();
      for (auto j = map.begin(); j != map.end(); ++j)
        if (oldest == map.end() || j->second.tick < oldest->second.tick) oldest = j;
      if (oldest != map.end()) { if (oldest->second.tex) SDL_DestroyTexture(oldest->second.tex); map.erase(oldest); }
    }
    auto& e = map[path];
    e = {t, w, h, ++clock};
    return t ? &e : nullptr;
  }
  void erase(const std::string& path) {
    if (auto it = map.find(path); it != map.end()) {
      if (it->second.tex) SDL_DestroyTexture(it->second.tex);
      map.erase(it);
    }
  }
  void clear() {
    for (auto& kv : map) if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    map.clear();
  }
};

static std::string clean_err(std::string s) {
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
  for (const char* p : {"ERR ", "ERR\t", "sigmapulsar: ", "sd-worker: "})
    if (s.rfind(p, 0) == 0) { s.erase(0, std::char_traits<char>::length(p)); break; }
  return s;
}

struct PipeWorker {
  pid_t pid = -1;
  int in_fd = -1, out_fd = -1, err_fd = -1;
  std::thread reader;
  std::mutex mu;
  std::deque<std::string> lines;

  bool start(const std::string& initial_model) {
    int p_in[2], p_out[2], p_err[2];
    if (pipe(p_in) != 0 || pipe(p_out) != 0 || pipe(p_err) != 0) return false;
    pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
      setpgid(0, 0);
      dup2(p_in[0], STDIN_FILENO);
      dup2(p_out[1], STDOUT_FILENO);
      dup2(p_err[1], STDERR_FILENO);
      close(p_in[0]); close(p_in[1]); close(p_out[0]); close(p_out[1]); close(p_err[0]); close(p_err[1]);
      std::vector<char*> argv = {const_cast<char*>("./sigmapulsar"), const_cast<char*>("--pipe")};
      if (!initial_model.empty()) {
        argv.push_back(const_cast<char*>("--model"));
        argv.push_back(const_cast<char*>(initial_model.c_str()));
      }
      argv.push_back(nullptr);
      execv("./sigmapulsar", argv.data());
      _exit(127);
    }
    setpgid(pid, pid);
    close(p_in[0]); close(p_out[1]); close(p_err[1]);
    in_fd = p_in[1]; out_fd = p_out[0]; err_fd = p_err[0];
    reader = std::thread([this]() {
      std::string obuf, ebuf, last_err_line;
      char tmp[1024];
      bool out_open = true, err_open = true;
      auto push_err_line = [&](std::string s) {
        s = clean_err(std::move(s));
        if (!s.empty()) last_err_line = std::move(s);
      };
      while (out_open || err_open) {
        struct pollfd fds[2] = {{out_open ? out_fd : -1, POLLIN, 0}, {err_open ? err_fd : -1, POLLIN, 0}};
        if (::poll(fds, 2, 100) < 0) { if (errno == EINTR) continue; break; }
        if (out_open && (fds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
          ssize_t n = read(out_fd, tmp, sizeof(tmp));
          if (n > 0) {
            obuf.append(tmp, static_cast<size_t>(n));
            for (size_t pos; (pos = obuf.find('\n')) != std::string::npos;) {
              std::lock_guard<std::mutex> lk(mu);
              lines.push_back(obuf.substr(0, pos));
              obuf.erase(0, pos + 1);
            }
          } else out_open = false;
        }
        if (err_open && (fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
          ssize_t n = read(err_fd, tmp, sizeof(tmp));
          if (n > 0) {
            ebuf.append(tmp, static_cast<size_t>(n));
            for (size_t pos; (pos = ebuf.find('\n')) != std::string::npos;) {
              push_err_line(ebuf.substr(0, pos));
              ebuf.erase(0, pos + 1);
            }
          } else err_open = false;
        }
      }
      if (!ebuf.empty()) push_err_line(ebuf);
      std::lock_guard<std::mutex> lk(mu);
      lines.push_back(last_err_line.empty() ? "__EOF__" : "__EOF__:" + last_err_line);
    });
    return true;
  }

  void send(const std::string& line) {
    if (in_fd < 0) return;
    std::string s = line + "\n";
    for (size_t off = 0; off < s.size();) {
      ssize_t w = write(in_fd, s.data() + off, s.size() - off);
      if (w <= 0) break;
      off += static_cast<size_t>(w);
    }
  }

  std::vector<std::string> poll() {
    std::lock_guard<std::mutex> lk(mu);
    std::vector<std::string> out(lines.begin(), lines.end());
    lines.clear();
    return out;
  }

  void stop(bool force = false) {
    if (in_fd >= 0) { if (!force) send(":quit"); close(in_fd); in_fd = -1; }
    if (pid > 0) {
      if (force) kill(-pid, SIGTERM);
      bool reaped = false;
      for (int i = 0; i < 50; ++i) {
        if (waitpid(pid, nullptr, WNOHANG) == pid) { reaped = true; break; }
        usleep(10000);
      }
      if (!reaped) { kill(-pid, SIGKILL); waitpid(pid, nullptr, 0); }
      pid = -1;
    }
    if (reader.joinable()) reader.join();
    if (out_fd >= 0) { close(out_fd); out_fd = -1; }
    if (err_fd >= 0) { close(err_fd); err_fd = -1; }
    std::lock_guard<std::mutex> lk(mu);
    lines.clear();
  }
};

static std::vector<Preset> load_presets() {
  std::vector<Preset> out;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator("models", ec)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".tsv") continue;
    Preset p{entry.path().stem().string()};
    std::ifstream f(entry.path());
    for (std::string line; std::getline(f, line);) {
      if (line.empty() || line[0] == '#') continue;
      auto tab = line.find('\t');
      if (tab == std::string::npos) continue;
      std::string k = line.substr(0, tab), v = line.substr(tab + 1);
      if (k == "steps") p.steps = std::max(1, std::atoi(v.c_str()));
      else if (k == "cfg") p.cfg = std::max(0.0f, static_cast<float>(std::atof(v.c_str())));
    }
    out.push_back(std::move(p));
  }
  std::sort(out.begin(), out.end(), [](const Preset& a, const Preset& b) { return a.name < b.name; });
  return out;
}

static std::vector<Recipe> load_recipes() {
  std::vector<Recipe> out;
  std::ifstream f("recipes.tsv");
  for (std::string line; std::getline(f, line);) {
    if (line.empty() || !std::isdigit(static_cast<unsigned char>(line[0]))) continue;
    std::vector<std::string> c;
    for (size_t s = 0;;) {
      auto t = line.find('\t', s);
      if (t == std::string::npos) { c.push_back(line.substr(s)); break; }
      c.push_back(line.substr(s, t - s)); s = t + 1;
    }
    if (c.size() < 9) continue;
    Recipe r;
    r.id = c[0]; r.model = c[1]; r.w = std::atoi(c[2].c_str()); r.h = std::atoi(c[3].c_str());
    r.steps = std::atoi(c[4].c_str()); r.cfg = static_cast<float>(std::atof(c[5].c_str()));
    r.seed = std::atoll(c[6].c_str()); r.path = c[7];
    if (c.size() == 9) r.prompt = c[8];
    else {
      r.ms = std::atoll(c[8].c_str()); r.prompt = c[9];
      if (c.size() > 10) r.ref = c[10];
      if (c.size() > 11) r.sampler = c[11];
      if (c.size() > 12) r.neg = c[12];
      if (c.size() > 13) r.lora = c[13];
      if (c.size() > 14) r.ts = c[14];
    }
    out.push_back(std::move(r));
  }
  return out;
}

static std::string file_time(const std::string& path) {
  struct stat st{};
  struct tm tm{};
  char b[20] = "";
  if (stat(path.c_str(), &st) == 0 && localtime_r(&st.st_mtime, &tm)) std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", &tm);
  return b;
}

static std::string recipe_time(const Recipe& r) {
  struct tm tm{};
  if (r.ts.size() == 20 && strptime(r.ts.c_str(), "%Y-%m-%dT%H:%M:%SZ", &tm)) {
    time_t t = timegm(&tm);
    struct tm lt{};
    char b[20];
    if (localtime_r(&t, &lt) && std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", &lt)) return b;
  }
  return file_time(r.path);
}

static ImVec4 hex(int v, float a = 1.0f) { return ImVec4(((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f, a); }
static const ImVec4 kCard = hex(0x111215), kChip = hex(0x1A1C21), kChipHi = hex(0x23262D);
static const ImVec4 kText = hex(0xF2F3F5), kMuted = hex(0x8B8F98), kDim = hex(0x5C6068);
static const ImVec4 kNone(0, 0, 0, 0), kLine(1, 1, 1, 0.09f);

static void apply_theme() {
  ImGuiStyle& st = ImGui::GetStyle();
  st.WindowRounding = 0.0f; st.ChildRounding = 16.0f; st.FrameRounding = 8.0f; st.PopupRounding = 12.0f;
  st.GrabRounding = st.ScrollbarRounding = 6.0f;
  st.WindowPadding = ImVec2(0, 0); st.FramePadding = ImVec2(10, 6); st.ItemSpacing = ImVec2(8, 8);
  st.WindowBorderSize = st.ChildBorderSize = st.FrameBorderSize = 0.0f; st.PopupBorderSize = 1.0f;
  auto* c = st.Colors;
  c[ImGuiCol_WindowBg] = c[ImGuiCol_ChildBg] = hex(0x000000);
  c[ImGuiCol_PopupBg] = kCard;
  c[ImGuiCol_Border] = kLine;
  c[ImGuiCol_FrameBg] = c[ImGuiCol_Button] = c[ImGuiCol_Header] = kChip;
  c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = kChipHi;
  c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = kChipHi;
  c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = c[ImGuiCol_SliderGrabActive] = kText;
  c[ImGuiCol_Text] = kText;
  c[ImGuiCol_TextDisabled] = kMuted;
  c[ImGuiCol_ScrollbarBg] = kNone;
}

struct PickerState { std::mutex mu; std::string pending; };
static void SDLCALL on_file_picked(void* ud, const char* const* files, int) {
  if (!files || !files[0]) return;
  auto* ps = static_cast<PickerState*>(ud);
  std::lock_guard<std::mutex> lk(ps->mu);
  ps->pending = files[0];
}

static void set_window_icon(SDL_Window* win) {
  std::string path = "ui/icon.png";
  std::error_code ec;
  if (!fs::exists(path, ec))
    if (const char* base = SDL_GetBasePath()) path = std::string(base) + path;
  int w = 0, h = 0, ch = 0;
  if (unsigned char* px = stbi_load(path.c_str(), &w, &h, &ch, 4)) {
    if (SDL_Surface* sf = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, px, w * 4)) {
      SDL_SetWindowIcon(win, sf);
      SDL_DestroySurface(sf);
    }
    stbi_image_free(px);
  }
}

// Borderless text/pill button; returns true on click.
static bool pill(const char* label, const ImVec4& bg, const ImVec4& fg, float round, ImVec2 size = ImVec2(0, 0)) {
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, round);
  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg.w == 0.0f ? ImVec4(1, 1, 1, 0.06f) : kChipHi);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg.w == 0.0f ? ImVec4(1, 1, 1, 0.10f) : kChipHi);
  ImGui::PushStyleColor(ImGuiCol_Text, fg);
  bool hit = ImGui::Button(label, size);
  ImGui::PopStyleColor(4);
  ImGui::PopStyleVar();
  return hit;
}

int main() {
  mkdir("./cache", 0755);
  setenv("XDG_CACHE_HOME", "./cache", 1);
  setenv("__GL_SHADER_DISK_CACHE_PATH", "./cache", 1);
  std::signal(SIGINT, on_sig);
  std::signal(SIGTERM, on_sig);
  std::signal(SIGPIPE, SIG_IGN);

  SDL_SetAppMetadata("SigmaPulsar", nullptr, "com.sigmapulsar.ui");
  if (!SDL_Init(SDL_INIT_VIDEO)) { std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
  float main_scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
  SDL_Window* win = SDL_CreateWindow("SigmaPulsar", (int)(1280 * main_scale), (int)(800 * main_scale),
                                    SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  SDL_Renderer* ren = win ? SDL_CreateRenderer(win, nullptr) : nullptr;
  if (!win || !ren) {
    std::fprintf(stderr, "SDL window/renderer: %s\n", SDL_GetError());
    if (win) SDL_DestroyWindow(win);
    SDL_Quit();
    return 1;
  }
  SDL_SetRenderVSync(ren, 1);
  set_window_icon(win);
  float ui_scale = SDL_GetWindowDisplayScale(win) / SDL_GetWindowPixelDensity(win);
  if (!(ui_scale > 0.0f)) ui_scale = 1.0f;

  ImFont* font_body = nullptr, *font_small = nullptr, *font_head = nullptr;
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  for (const char* fp : {
         "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
         "/usr/share/fonts/noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/TTF/DejaVuSans.ttf",
         "/usr/share/fonts/liberation/LiberationSans-Regular.ttf"}) {
    if (access(fp, R_OK) == 0) {
      font_body = io.Fonts->AddFontFromFileTTF(fp, 17.5f);
      font_small = io.Fonts->AddFontFromFileTTF(fp, 15.5f);
      break;
    }
  }
  for (const char* fp : {
         "/usr/share/fonts/Adwaita/AdwaitaSans-Medium.ttf",
         "/usr/share/fonts/noto/NotoSans-Medium.ttf",
         "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"}) {
    if (access(fp, R_OK) == 0) { font_head = io.Fonts->AddFontFromFileTTF(fp, 16.5f); break; }
  }
  if (!font_head) font_head = font_body;
  apply_theme();
  ImGui::GetStyle().ScaleAllSizes(ui_scale);
  ImGui::GetStyle().FontScaleDpi = ui_scale;
  ImGui_ImplSDL3_InitForSDLRenderer(win, ren);
  ImGui_ImplSDLRenderer3_Init(ren);

  auto presets = load_presets();
  int model_idx = 0;
  for (size_t i = 0; i < presets.size(); ++i)
    if (presets[i].name == "sdxl-turbo") model_idx = static_cast<int>(i);

  int width = 512, height = 512, steps = presets.empty() ? 4 : presets[model_idx].steps, batch_n = 1;
  float cfg = presets.empty() ? 1.0f : presets[model_idx].cfg, zoom = 1.0f, pan_x = 0.0f, pan_y = 0.0f;
  bool ready = false, busy = false, unloaded = false, pending_gen = false, full_canvas = false, tuning_open = false, insp_focused = false, insp_focus_req = false, prompt_focus_req = false, running = true;
  auto reset_view = [&]() { zoom = 1.0f; pan_x = pan_y = 0.0f; };
  char prompt[4096] = "", neg[1024] = "", lora[512] = "", seed_buf[32] = "";
  std::string ref_path, status_msg = "Loading model...", last_err, time_path, time_str;
  int pending_jobs = 0;
  Uint64 busy_t0 = 0;
  int gen_step = 0, gen_steps = 0;
  bool hl = false, painting = false, mask_any = false, mask_dirty = false, edit_pending = false;
  std::vector<uint8_t> mask;
  int mw = 0, mh = 0;
  std::string mask_for;
  float brush = 6.0f, strength = 0.95f, mask_hue = 0.0f, last_ix = 0, last_iy = 0, box_x0 = 0, box_y0 = 0, box_x1 = 0, box_y1 = 0;
  bool mask_box = false, boxing = false;
  bool stroke_erase = false;
  SDL_Texture* mask_tex = nullptr;
  std::string toast;
  Uint64 toast_until = 0;
  struct stat rst{};
  off_t rec_size = stat("recipes.tsv", &rst) == 0 ? rst.st_size : -1;
  time_t rec_mtime = rst.st_mtime;
  Uint64 rec_check = 0;

  auto mask_reset = [&]() { std::fill(mask.begin(), mask.end(), 0); mask_any = false; painting = false; boxing = false; mask_dirty = true; };
  auto stamp = [&](float cx, float cy, bool erase) {
    int r = static_cast<int>(brush);
    for (int y = std::max(0, static_cast<int>(cy) - r); y <= std::min(mh - 1, static_cast<int>(cy) + r); ++y)
      for (int x = std::max(0, static_cast<int>(cx) - r); x <= std::min(mw - 1, static_cast<int>(cx) + r); ++x)
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= brush * brush) mask[static_cast<size_t>(y) * mw + x] = erase ? 0 : 255;
    mask_dirty = true;
  };
  auto stroke = [&](float x, float y) {
    float dx = x - last_ix, dy = y - last_iy, d = std::sqrt(dx * dx + dy * dy), step = std::max(1.0f, brush * 0.25f);
    for (float t = step; t < d; t += step) stamp(last_ix + dx * t / d, last_iy + dy * t / d, stroke_erase);
    stamp(x, y, stroke_erase);
    last_ix = x; last_iy = y;
    mask_any = std::any_of(mask.begin(), mask.end(), [](uint8_t v) { return v != 0; });
  };
  auto save_mask = [&](const std::string& id) {
    std::string mp = "out/" + id + ".mask.png";
    return stbi_write_png(mp.c_str(), mw, mh, 1, mask.data(), mw) ? mp : std::string();
  };
  auto save_note = [&](const Recipe& r) {
    if (!mask_any || mw <= 0 || mh <= 0) return;
    int x0 = mw, y0 = mh, x1 = -1, y1 = -1;
    for (int y = 0; y < mh; ++y)
      for (int x = 0; x < mw; ++x)
        if (mask[static_cast<size_t>(y) * mw + x]) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
    if (x1 < x0 || y1 < y0) return;
    std::string mp = save_mask(r.id);
    if (mp.empty()) { last_err = "Cannot write mask image"; return; }
    struct stat ns{};
    std::string pre;
    if (stat("notes.txt", &ns) == 0 && ns.st_size > 0) {
      std::ifstream in("notes.txt", std::ios::binary);
      in.seekg(-1, std::ios::end);
      char last = '\n';
      in.get(last);
      pre = last == '\n' ? "\n" : "\n\n";
    }
    std::string text(prompt);
    for (char& ch : text) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    while (!text.empty() && text.back() == ' ') text.pop_back();
    size_t b = text.find_first_not_of(' ');
    text = b == std::string::npos ? "" : text.substr(b);
    std::ofstream out("notes.txt", std::ios::app);
    out << pre << "note " << r.id << "\nimage " << r.path << "\nmask " << mp << "\nregion " << x0 << "," << y0 << ","
        << (x1 - x0 + 1) << "," << (y1 - y0 + 1) << "\n";
    if (!text.empty()) out << "text " << text << "\n";
    toast = "Saved note for " + r.id;
    toast_until = SDL_GetTicks() + 2500;
  };

  PipeWorker worker;
  auto recipes = load_recipes();
  int selected = recipes.empty() ? -1 : static_cast<int>(recipes.size()) - 1;
  if (selected >= 0) {
    if (recipes[selected].w > 0 && recipes[selected].h > 0) { width = recipes[selected].w; height = recipes[selected].h; }
    for (size_t i = 0; i < presets.size(); ++i)
      if (presets[i].name == recipes[selected].model) { model_idx = static_cast<int>(i); steps = presets[i].steps; cfg = presets[i].cfg; }
  }
  worker.start(presets.empty() ? "" : presets[model_idx].name);
  TexCache cache{ren};
  PickerState picker;
  auto apply_recipe = [&](const Recipe& r, bool seed = true) {
    std::snprintf(prompt, sizeof(prompt), "%s", r.prompt.c_str());
    std::snprintf(neg, sizeof(neg), "%s", r.neg.c_str());
    std::snprintf(lora, sizeof(lora), "%s", r.lora.c_str());
    width = r.w; height = r.h; steps = r.steps; cfg = r.cfg;
    if (seed) std::snprintf(seed_buf, sizeof(seed_buf), "%lld", r.seed);
    ref_path = r.ref;
    for (int i = 0; i < static_cast<int>(presets.size()); ++i)
      if (presets[i].name == r.model && i != model_idx && !busy) {
        model_idx = i; if (!unloaded) worker.send(":model " + presets[i].name);
      }
    toast = "Loaded #" + r.id; toast_until = SDL_GetTicks() + 2000;
  };
  const SDL_DialogFileFilter img_filters[] = {{"Images", "png;jpg;jpeg;webp"}};

  auto delete_recipe = [&](int idx) {
    if (idx < 0 || idx >= static_cast<int>(recipes.size())) return;
    std::string id = recipes[idx].id, path = recipes[idx].path;
    std::error_code ec;
    fs::remove(path, ec);
    cache.erase(path);
    if (ref_path == path) ref_path.clear();
    if (mask_for == path) { mask_for.clear(); mask.clear(); mw = mh = 0; mask_reset(); }
    {
      std::ifstream in("recipes.tsv");
      std::ofstream out("recipes.tsv.tmp", std::ios::trunc);
      std::string line;
      while (std::getline(in, line)) {
        size_t tab = line.find('\t');
        if (tab != std::string::npos && line.compare(0, tab, id) == 0) continue;
        out << line << '\n';
      }
    }
    fs::rename("recipes.tsv.tmp", "recipes.tsv", ec);
    struct stat st{};
    if (stat("recipes.tsv", &st) == 0) { rec_mtime = st.st_mtime; rec_size = st.st_size; }
    recipes = load_recipes();
    selected = recipes.empty() ? -1 : std::clamp(idx, 0, static_cast<int>(recipes.size()) - 1);
    reset_view();
    toast = "Deleted #" + id; toast_until = SDL_GetTicks() + 2000;
  };

  auto trigger_generate = [&]() {
    const Recipe* mc = (selected >= 0 && selected < static_cast<int>(recipes.size())) ? &recipes[selected] : nullptr;
    const bool medit = mask_any && mc && mask_for == mc->path;
    if (busy || !prompt[0]) return;
    std::string p(prompt);
    for (char& ch : p) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    if (p.find_first_not_of(' ') == std::string::npos) return;
    if (unloaded) {
      unloaded = false; ready = false; pending_gen = true;
      status_msg = "Loading model...";
      worker.start(presets.empty() ? "" : presets[model_idx].name);
      return;
    }
    if (!ready) return;
    width = std::clamp((width / 64) * 64, 64, 4096);
    height = std::clamp((height / 64) * 64, 64, 4096);
    steps = std::clamp(steps, 1, 100);
    cfg = std::clamp(cfg, 0.0f, 30.0f);
    batch_n = std::clamp(batch_n, 1, 16);
    if (medit) { width = mw; height = mh; }
    if (static_cast<long long>(width) * height > 9437184LL) {
      last_err = "Size exceeds safe pixel limit (max 9437184 px, e.g. 3072x3072 or 3840x2176)";
      return;
    }
    char b[96];
    std::snprintf(b, sizeof(b), ":size %dx%d", width, height); worker.send(b);
    std::snprintf(b, sizeof(b), ":steps %d", steps); worker.send(b);
    std::snprintf(b, sizeof(b), ":cfg %.2f", cfg); worker.send(b);
    if (seed_buf[0]) { std::snprintf(b, sizeof(b), ":seed %lld", std::max(0LL, std::strtoll(seed_buf, nullptr, 10))); worker.send(b); }
    else worker.send(":seed random");
    std::snprintf(b, sizeof(b), ":n %d", batch_n); worker.send(b);
    std::string neg_s(neg);
    for (char& ch : neg_s) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    worker.send(":neg " + neg_s);
    worker.send(std::string(":lora ") + lora);
    worker.send(std::string(":ref ") + ref_path);
    if (medit) {
      std::string mp = save_mask(mc->id);
      if (mp.empty()) { last_err = "Cannot write mask image"; return; }
      char sb[48];
      std::snprintf(sb, sizeof(sb), ":strength %.2f", strength);
      worker.send(":init " + mc->path);
      worker.send(":mask " + mp);
      worker.send(sb);
      edit_pending = true;
    }
    worker.send(p);
    busy = true; pending_jobs = batch_n; last_err.clear(); status_msg = "Generating...";
    busy_t0 = SDL_GetTicks(); gen_step = gen_steps = 0;
  };
  auto cancel_generation = [&]() {
    if (!busy) return;
    worker.stop(true);
    busy = false; pending_jobs = 0; ready = false; unloaded = false; pending_gen = false; gen_step = gen_steps = 0; edit_pending = false;
    last_err.clear();
    status_msg = "Canceled · Reloading model...";
    toast = "Canceled"; toast_until = SDL_GetTicks() + 2500;
    worker.start(presets.empty() ? "" : presets[model_idx].name);
  };

  // Tooltip anchored above the last item (below it near the top edge), with real padding.
  auto hover_tip = [&](const char* text) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) return;
    const float S = ui_scale, W = ImGui::GetIO().DisplaySize.x;
    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    bool below = a.y < 48.0f * S;
    if (font_small) ImGui::PushFont(font_small);
    float tw = ImGui::CalcTextSize(text).x + 20.0f * S + 2.0f;
    float lo = 8.0f * S + tw * 0.5f;
    float cx = std::clamp((a.x + b.x) * 0.5f, lo, std::max(lo, W - 8.0f * S - tw * 0.5f));
    ImGui::SetNextWindowPos(ImVec2(cx, below ? b.y + 6.0f * S : a.y - 6.0f * S), ImGuiCond_Always, ImVec2(0.5f, below ? 0.0f : 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * S, 6.0f * S));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * S);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, hex(0x16181D));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1, 1, 1, 0.12f));
    ImGui::PushStyleColor(ImGuiCol_Text, kText);
    if (ImGui::BeginTooltip()) { ImGui::TextUnformatted(text); ImGui::EndTooltip(); }
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
    if (font_small) ImGui::PopFont();
  };

  while (running && !g_quit) {
    SDL_Event ev;
    if (SDL_WaitEventTimeout(&ev, busy ? 16 : 50)) {
      do {
        ImGui_ImplSDL3_ProcessEvent(&ev);
        if (ev.type == SDL_EVENT_QUIT ||
            (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && ev.window.windowID == SDL_GetWindowID(win)))
          running = false;
        if (ev.type == SDL_EVENT_DROP_FILE && ev.drop.data) ref_path = ev.drop.data;
        if (ev.type == SDL_EVENT_KEY_DOWN) {
          const bool ctrl = (ev.key.mod & SDL_KMOD_CTRL) != 0;
          if (!ev.key.repeat && ((ctrl && ev.key.key == SDLK_L) || (!io.WantTextInput && !insp_focused && ev.key.key == SDLK_SLASH))) {
            full_canvas = false;
            prompt_focus_req = true;
          } else if (!ev.key.repeat && ((ctrl && ev.key.key == SDLK_B) || (!io.WantTextInput && ev.key.key == SDLK_GRAVE))) {
            tuning_open = !tuning_open;
            if (tuning_open) { full_canvas = false; insp_focus_req = true; }
          } else if (!ev.key.repeat && ev.key.key == SDLK_ESCAPE && busy) {
            cancel_generation();
          } else if (!ev.key.repeat && ev.key.key == SDLK_ESCAPE && hl && !io.WantTextInput) {
            hl = false; painting = boxing = false;
          } else if (!ev.key.repeat && ev.key.key == SDLK_ESCAPE && tuning_open && !io.WantTextInput) {
            tuning_open = false;
          } else if (!ev.key.repeat && ctrl && ev.key.key == SDLK_S && mask_any && selected >= 0) {
            save_note(recipes[selected]);
          } else if (!io.WantTextInput && !insp_focused) {
            if (ev.key.key == SDLK_H && !ev.key.repeat) hl = !hl;
            if (hl && ev.key.key == SDLK_LEFTBRACKET) brush = std::max(2.0f, brush - 2.0f);
            if (hl && ev.key.key == SDLK_RIGHTBRACKET) brush = std::min(100.0f, brush + 2.0f);
            if (ev.key.key == SDLK_TAB && !ev.key.repeat) full_canvas = !full_canvas;
            if ((ev.key.key == SDLK_0 || ev.key.key == SDLK_KP_0) && !ev.key.repeat) reset_view();
            if (!recipes.empty() && ev.key.key == SDLK_LEFT && selected + 1 < static_cast<int>(recipes.size())) { ++selected; reset_view(); }
            if (!recipes.empty() && ev.key.key == SDLK_RIGHT && selected > 0) { --selected; reset_view(); }
          }
        }
      } while (SDL_PollEvent(&ev));
    }
    {
      std::lock_guard<std::mutex> lk(picker.mu);
      if (!picker.pending.empty()) { ref_path = std::move(picker.pending); picker.pending.clear(); }
    }
    for (const auto& line : worker.poll()) {
      if (line == "READY") { ready = true; status_msg.clear(); if (pending_gen) { pending_gen = false; trigger_generate(); } }
      else if (line.rfind("PROG ", 0) == 0) std::sscanf(line.c_str(), "PROG %d %d", &gen_step, &gen_steps);
      else if (line.rfind("OK\t", 0) == 0) {
        recipes = load_recipes();
        if (!recipes.empty()) selected = static_cast<int>(recipes.size()) - 1;
        if (--pending_jobs <= 0) { busy = false; pending_jobs = 0; status_msg.clear(); if (edit_pending) { mask_reset(); edit_pending = false; } }
        gen_step = gen_steps = 0;
      } else if (line.rfind("ERR", 0) == 0) {
        last_err = clean_err(line);
        if (last_err.empty()) last_err = "Generation failed";
        busy = false; pending_jobs = 0; status_msg.clear(); gen_step = gen_steps = 0; edit_pending = false;
      } else if (line.rfind("__EOF__", 0) == 0) {
        if (running && !g_quit) {
          std::string detail = line.size() > 8 ? line.substr(8) : "";
          last_err = detail.empty() ? "Worker exited unexpectedly" : detail;
        }
        busy = false; ready = false; pending_jobs = 0; gen_step = gen_steps = 0; edit_pending = false;
      }
    }

    if (float s = SDL_GetWindowDisplayScale(win) / SDL_GetWindowPixelDensity(win); s > 0.0f && s != ui_scale) {
      ImGui::GetStyle().ScaleAllSizes(s / ui_scale);
      ImGui::GetStyle().FontScaleDpi = ui_scale = s;
    }
    if (SDL_GetTicks() - rec_check >= 1000) {
      rec_check = SDL_GetTicks();
      struct stat st{};
      if (!painting && !mask_any && stat("recipes.tsv", &st) == 0 && (st.st_mtime != rec_mtime || st.st_size != rec_size)) {
        rec_mtime = st.st_mtime; rec_size = st.st_size;
        recipes = load_recipes();
        if (!recipes.empty()) { selected = static_cast<int>(recipes.size()) - 1; reset_view(); }
      }
    }
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##root", nullptr,
      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);

    const ImGuiStyle& sty = ImGui::GetStyle();
    const float S = ui_scale, W = io.DisplaySize.x, H = io.DisplaySize.y;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Recipe* cur = (selected >= 0 && selected < static_cast<int>(recipes.size())) ? &recipes[selected] : nullptr;
    if (cur && cur->path != time_path) { time_path = cur->path; time_str = recipe_time(*cur); }
    const float top_h = 52.0f * S, strip_h = 74.0f * S, pad = 14.0f * S;
    const float insp_w = (!full_canvas && tuning_open) ? 348.0f * S : 0.0f;
    const float CW = W - insp_w;
    const float card_w = std::min(760.0f * S, CW - 48.0f * S);
    const bool chips = !ref_path.empty() || seed_buf[0] || neg[0] || lora[0] || batch_n > 1 || mask_any;
    const float prompt_h = 36.0f * S, row_h = ImGui::GetFrameHeight();
    const float card_h = 12.0f * S * 2 + 8.0f * S + prompt_h + 6.0f * S + row_h + (chips ? row_h + 8.0f * S : 0.0f);
    const float card_y = H - strip_h - 10.0f * S - card_h, card_x = (CW - card_w) * 0.5f;

    // Top metadata bar
    if (!full_canvas) {
      dl->AddLine(ImVec2(0, top_h), ImVec2(CW, top_h), IM_COL32(255, 255, 255, 16), 1.0f);
      ImFont* fb = font_body ? font_body : ImGui::GetFont(), *fs = font_small ? font_small : fb, *fh = font_head ? font_head : fb;
      const float ss = fs->LegacySize * S, sh = fh->LegacySize * S, cy = top_h * 0.5f;
      float x = 16.0f * S;
      auto text = [&](ImFont* f, float px, ImU32 col, const char* t, float gap) {
        ImVec2 ts = f->CalcTextSizeA(px, FLT_MAX, 0.0f, t);
        x += gap;
        ImGui::SetCursorPos(ImVec2(x, cy - ts.y * 0.5f));
        ImGui::Dummy(ImVec2(std::max(1.0f, ts.x), ts.y));
        dl->AddText(f, px, ImGui::GetItemRectMin(), col, t);
        x += ts.x;
      };
      auto tag = [&](const char* id, const char* t, bool click) {
        ImVec2 ts = fs->CalcTextSizeA(ss, FLT_MAX, 0.0f, t);
        float pw = ts.x + 18.0f * S, ph = ts.y + 8.0f * S;
        x += 10.0f * S;
        ImGui::SetCursorPos(ImVec2(x, cy - ph * 0.5f));
        bool hit = ImGui::InvisibleButton(id, ImVec2(pw, ph));
        ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        dl->AddRectFilled(a, b, ImGui::GetColorU32(click && ImGui::IsItemHovered() ? kChipHi : kChip), ph * 0.5f);
        dl->AddRect(a, b, IM_COL32(255, 255, 255, 22), ph * 0.5f, 0, 1.0f);
        dl->AddText(fs, ss, ImVec2(a.x + 9.0f * S, cy - ts.y * 0.5f), ImGui::GetColorU32(kText), t);
        x += pw;
        return hit;
      };
      if (cur) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "#%s", cur->id.c_str());
        text(fh, sh, ImGui::GetColorU32(kText), buf, 0.0f);
        hover_tip(cur->prompt.c_str());
        tag("##model_tag", cur->model.c_str(), false);
        std::snprintf(buf, sizeof(buf), "%d×%d  ·  %d steps  ·  cfg %.1f  ·  %.1fs", cur->w, cur->h, cur->steps, cur->cfg, cur->ms / 1000.0);
        text(fs, ss, ImGui::GetColorU32(hex(0xD0D5DE)), buf, 12.0f * S);
        hover_tip(cur->prompt.c_str());
        char snum[32];
        std::snprintf(snum, sizeof(snum), "%lld", cur->seed);
        bool seed_locked = seed_buf[0] && strcmp(seed_buf, snum) == 0;
        std::snprintf(buf, sizeof(buf), seed_locked ? "seed %lld ·" : "seed %lld", cur->seed);
        if (tag("##seed_tag", buf, true)) {
          if (seed_locked) seed_buf[0] = '\0';
          else std::snprintf(seed_buf, sizeof(seed_buf), "%s", snum);
        }
        hover_tip(seed_locked ? "Seed locked — click to unlock" : "Click to lock seed");
        float rx = CW - 16.0f * S;
        if (!time_str.empty()) {
          ImVec2 ts = fs->CalcTextSizeA(ss, FLT_MAX, 0.0f, time_str.c_str());
          rx -= ts.x;
          if (rx > x + 16.0f * S) {
            ImGui::SetCursorPos(ImVec2(rx, cy - ts.y * 0.5f));
            ImGui::Dummy(ImVec2(std::max(1.0f, ts.x), ts.y));
            dl->AddText(fs, ss, ImGui::GetItemRectMin(), ImGui::GetColorU32(hex(0xB6BCC8)), time_str.c_str());
          }
        }
        if (std::fabs(zoom - 1.0f) > 0.02f) {
          std::snprintf(buf, sizeof(buf), "%.0f%%", zoom * 100.0f);
          ImVec2 zs = fs->CalcTextSizeA(ss, FLT_MAX, 0.0f, buf);
          float zw = zs.x + 18.0f * S, zh = zs.y + 8.0f * S;
          rx -= zw + 10.0f * S;
          if (rx > x + 12.0f * S) {
            ImGui::SetCursorPos(ImVec2(rx, cy - zh * 0.5f));
            bool hit = ImGui::InvisibleButton("##zoom_tag", ImVec2(zw, zh));
            ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            dl->AddRectFilled(a, b, ImGui::GetColorU32(ImGui::IsItemHovered() ? kChipHi : kChip), zh * 0.5f);
            dl->AddRect(a, b, IM_COL32(255, 255, 255, 22), zh * 0.5f, 0, 1.0f);
            dl->AddText(fs, ss, ImVec2(a.x + 9.0f * S, cy - zs.y * 0.5f), ImGui::GetColorU32(kText), buf);
            if (hit) reset_view();
            hover_tip("Reset zoom");
          }
        }
      } else {
        text(fs, ss, ImGui::GetColorU32(kMuted), "No images yet — describe an image and press Generate (Tab = full canvas)", 0.0f);
      }
    }

    // Center image canvas
    {
      float mask_bar_h = (!full_canvas && (hl || mask_any)) ? 48.0f * S : 0.0f;
      float y0 = full_canvas ? 0.0f : top_h, y1 = full_canvas ? H : card_y - 8.0f * S - (mask_bar_h > 0 ? mask_bar_h + 8.0f * S : 0.0f);
      ImGui::SetCursorPos(ImVec2(0, y0));
      ImGui::BeginChild("##canvas", ImVec2(CW, y1 - y0), ImGuiChildFlags_None,
                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
      ImVec2 avail = ImGui::GetContentRegionAvail();
      ImVec2 o = ImGui::GetCursorScreenPos();
      if (ImGui::IsWindowHovered()) {
        if (io.MouseWheel != 0.0f && hl && io.KeyCtrl) brush = std::clamp(brush + io.MouseWheel * 2.0f, 2.0f, 100.0f);
        else if (io.MouseWheel != 0.0f) {
          float old_z = zoom;
          zoom = std::clamp(zoom * (io.MouseWheel > 0 ? 1.15f : 1.0f / 1.15f), 1.0f, 8.0f);
          if (zoom <= 1.001f) reset_view();
          else {
            float cx = o.x + avail.x * 0.5f, cy = o.y + avail.y * 0.5f, r = zoom / old_z;
            pan_x = (io.MousePos.x - cx) * (1.0f - r) + pan_x * r;
            pan_y = (io.MousePos.y - cy) * (1.0f - r) + pan_y * r;
          }
        }
        if (zoom > 1.0f && (ImGui::IsMouseDragging(2, 0.0f) || (!hl && ImGui::IsMouseDragging(0, 0.0f)))) {
          pan_x += io.MouseDelta.x;
          pan_y += io.MouseDelta.y;
        }
        if (!hl && ImGui::IsMouseDoubleClicked(0)) reset_view();
      }
      if (cur && mask_for != cur->path) { mask_for = cur->path; mask.clear(); mw = mh = 0; mask_reset(); }
      if (cur) {
        if (TexEntry* te = cache.get(cur->path)) {
          float m = full_canvas ? 0.0f : 16.0f * S;
          float scale = std::min((avail.x - 2 * m) / te->w, (avail.y - 2 * m) / te->h) * zoom;
          ImVec2 sz(te->w * scale, te->h * scale);
          float max_px = std::max(0.0f, (sz.x - avail.x) * 0.5f + m);
          float max_py = std::max(0.0f, (sz.y - avail.y) * 0.5f + m);
          pan_x = std::clamp(pan_x, -max_px, max_px);
          pan_y = std::clamp(pan_y, -max_py, max_py);
          ImVec2 a(o.x + (avail.x - sz.x) * 0.5f + pan_x, o.y + (avail.y - sz.y) * 0.5f + pan_y);
          ImDrawList* cd = ImGui::GetWindowDrawList();
          cd->AddImageRounded(reinterpret_cast<ImTextureID>(te->tex), a, ImVec2(a.x + sz.x, a.y + sz.y),
                              ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, full_canvas ? 0.0f : 8.0f * S);
          if (mw != te->w || mh != te->h) { mw = te->w; mh = te->h; mask.assign(static_cast<size_t>(mw) * mh, 0); mask_reset(); }
          ImVec2 mp = io.MousePos;
          float ix = (mp.x - a.x) / scale, iy = (mp.y - a.y) / scale;
          bool over = ix >= 0 && iy >= 0 && ix < mw && iy < mh;
          bool hov = ImGui::IsWindowHovered() && over && !busy;
          if (hl && !mask_box) {
            if (hov && !painting) {
              if (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1)) {
                painting = true; stroke_erase = ImGui::IsMouseClicked(1) || io.KeyShift;
                last_ix = ix; last_iy = iy; stroke(ix, iy);
              }
            } else if (painting) {
              if (ImGui::IsMouseDown(stroke_erase && !io.KeyShift ? 1 : 0) || ImGui::IsMouseDown(0) || ImGui::IsMouseDown(1)) stroke(ix, iy);
              else painting = false;
            }
          } else if (hl && mask_box) {
            if (hov && !boxing) {
              if (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1)) {
                boxing = true; stroke_erase = ImGui::IsMouseClicked(1) || io.KeyShift;
                box_x0 = box_x1 = ix; box_y0 = box_y1 = iy;
              }
            } else if (boxing) {
              box_x1 = std::clamp(ix, 0.0f, static_cast<float>(mw));
              box_y1 = std::clamp(iy, 0.0f, static_cast<float>(mh));
              if (!ImGui::IsMouseDown(0) && !ImGui::IsMouseDown(1)) {
                int x0 = std::clamp(static_cast<int>(std::floor(std::min(box_x0, box_x1))), 0, mw - 1);
                int y0 = std::clamp(static_cast<int>(std::floor(std::min(box_y0, box_y1))), 0, mh - 1);
                int x1 = std::clamp(static_cast<int>(std::ceil(std::max(box_x0, box_x1))), 0, mw - 1);
                int y1 = std::clamp(static_cast<int>(std::ceil(std::max(box_y0, box_y1))), 0, mh - 1);
                uint8_t val = stroke_erase ? 0 : 255;
                for (int y = y0; y <= y1; ++y)
                  for (int x = x0; x <= x1; ++x)
                    mask[static_cast<size_t>(y) * mw + x] = val;
                mask_any = false;
                for (uint8_t v : mask) if (v) { mask_any = true; break; }
                mask_dirty = true; boxing = false;
              }
            }
          } else { painting = boxing = false; }
          if (mask_any) {
            if (!mask_tex || mask_dirty) {
              if (mask_tex) SDL_DestroyTexture(mask_tex);
              mask_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, mw, mh);
              std::vector<uint8_t> rgba(static_cast<size_t>(mw) * mh * 4);
              float mr, mg, mb;
              ImGui::ColorConvertHSVtoRGB(mask_hue, 0.72f, 1.0f, mr, mg, mb);
              uint8_t cr = static_cast<uint8_t>(mr * 255.0f), cg = static_cast<uint8_t>(mg * 255.0f), cb = static_cast<uint8_t>(mb * 255.0f);
              for (size_t i = 0; i < mask.size(); ++i)
                if (mask[i]) { rgba[i * 4] = cr; rgba[i * 4 + 1] = cg; rgba[i * 4 + 2] = cb; rgba[i * 4 + 3] = 120; }
              if (mask_tex) { SDL_UpdateTexture(mask_tex, nullptr, rgba.data(), mw * 4); SDL_SetTextureBlendMode(mask_tex, SDL_BLENDMODE_BLEND); }
              mask_dirty = false;
            }
            if (mask_tex) cd->AddImage(reinterpret_cast<ImTextureID>(mask_tex), a, ImVec2(a.x + sz.x, a.y + sz.y));
          }
          if (boxing) {
            ImVec2 ba(a.x + std::min(box_x0, box_x1) * scale, a.y + std::min(box_y0, box_y1) * scale);
            ImVec2 bb(a.x + std::max(box_x0, box_x1) * scale, a.y + std::max(box_y0, box_y1) * scale);
            cd->AddRectFilled(ba, bb, stroke_erase ? IM_COL32(0, 0, 0, 60) : IM_COL32(255, 255, 255, 36));
            cd->AddRect(ba, bb, IM_COL32(0, 0, 0, 140), 0.0f, 0, 3.0f);
            cd->AddRect(ba, bb, IM_COL32(255, 255, 255, 220), 0.0f, 0, 1.5f);
          }
          if (hl && hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
            if (!mask_box) {
              cd->AddCircle(mp, brush * scale, IM_COL32(255, 255, 255, 170), 0, 1.5f);
              cd->AddCircle(mp, brush * scale + 1.0f, IM_COL32(0, 0, 0, 110), 0, 1.0f);
            } else {
              float r = 7.0f * S;
              cd->AddLine(ImVec2(mp.x - r, mp.y), ImVec2(mp.x + r, mp.y), IM_COL32(0, 0, 0, 150), 3.0f);
              cd->AddLine(ImVec2(mp.x, mp.y - r), ImVec2(mp.x, mp.y + r), IM_COL32(0, 0, 0, 150), 3.0f);
              cd->AddLine(ImVec2(mp.x - r, mp.y), ImVec2(mp.x + r, mp.y), IM_COL32(255, 255, 255, 220), 1.5f);
              cd->AddLine(ImVec2(mp.x, mp.y - r), ImVec2(mp.x, mp.y + r), IM_COL32(255, 255, 255, 220), 1.5f);
            }
          }
        }
        if (!hl && ImGui::BeginPopupContextWindow("##imgctx", ImGuiPopupFlags_MouseButtonRight)) {
          if (ImGui::MenuItem("Copy prompt")) ImGui::SetClipboardText(cur->prompt.c_str());
          if (ImGui::MenuItem("Use prompt")) apply_recipe(*cur, false);
          if (ImGui::MenuItem("Use as reference")) ref_path = cur->path;
          ImGui::EndPopup();
        }
      }
      if (!full_canvas && !hl && width > 0 && height > 0) {
        TexEntry* cte = cur ? cache.get(cur->path) : nullptr;
        float tr = static_cast<float>(width) / static_cast<float>(height);
        float ir = (cte && cte->h > 0) ? static_cast<float>(cte->w) / static_cast<float>(cte->h) : -1.0f;
        if (!cte || (tuning_open && std::fabs(tr - ir) > 0.02f)) {
          ImVec2 avail = ImGui::GetContentRegionAvail();
          float m = 16.0f * S;
          float fscale = std::min((avail.x - 2 * m) / width, (avail.y - 2 * m) / height);
          if (fscale > 0.0f) {
            ImVec2 fsz(width * fscale, height * fscale);
            ImVec2 o = ImGui::GetCursorScreenPos();
            ImVec2 fa(o.x + (avail.x - fsz.x) * 0.5f, o.y + (avail.y - fsz.y) * 0.5f);
            ImVec2 fb(fa.x + fsz.x, fa.y + fsz.y);
            ImDrawList* cd = ImGui::GetWindowDrawList();
            if (!cte) cd->AddRectFilled(fa, fb, IM_COL32(255, 255, 255, 10), 8.0f * S);
            cd->AddRect(fa, fb, IM_COL32(0, 0, 0, 120), 8.0f * S, 0, 3.0f);
            cd->AddRect(fa, fb, IM_COL32(255, 255, 255, 165), 8.0f * S, 0, 1.5f);
            static const struct { const char* lbl; float r; } kNames[] = {
              {"9:16", 9.0f/16.0f}, {"3:4", 3.0f/4.0f}, {"1:1", 1.0f}, {"4:3", 4.0f/3.0f}, {"16:9", 16.0f/9.0f}};
            const char* rname = nullptr;
            for (const auto& kn : kNames) if (std::fabs(tr - kn.r) < 0.04f) { rname = kn.lbl; break; }
            char fbuf[48];
            if (rname) std::snprintf(fbuf, sizeof(fbuf), "%dx%d · %s", width, height, rname);
            else       std::snprintf(fbuf, sizeof(fbuf), "%dx%d", width, height);
            ImFont* fs = font_small ? font_small : ImGui::GetFont();
            float ss = 15.5f * S;
            ImVec2 ts = fs->CalcTextSizeA(ss, FLT_MAX, 0.0f, fbuf);
            ImVec2 pa(fa.x + 10.0f * S, fa.y + 10.0f * S);
            ImVec2 pb(pa.x + ts.x + 14.0f * S, pa.y + ts.y + 6.0f * S);
            cd->AddRectFilled(pa, pb, IM_COL32(15, 17, 23, 200), 999.0f);
            cd->AddRect(pa, pb, IM_COL32(255, 255, 255, 36), 999.0f, 0, 1.0f);
            cd->AddText(fs, ss, ImVec2(pa.x + 7.0f * S, pa.y + 3.0f * S), IM_COL32(236, 238, 244, 235), fbuf);
          }
        }
      }
      ImGui::EndChild();
    }

    if (!full_canvas) {
      // Floating composer card
      if (hl || mask_any) {
        float mb_h = 48.0f * S, mb_y = card_y - mb_h - 8.0f * S;
        ImGui::SetCursorPos(ImVec2(card_x, mb_y));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, hex(0x13151B));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1, 1, 1, 0.10f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f * S);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * S, 9.0f * S));
        ImGui::BeginChild("##maskbar", ImVec2(card_w, mb_h), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        if (font_small) ImGui::PushFont(font_small);
        if (pill("Brush", !mask_box ? kChipHi : kChip, !mask_box ? hex(0xFFFFFF) : kMuted, 999.0f)) mask_box = false;
        hover_tip("Paint mask (right-click or Shift erases)");
        ImGui::SameLine(0, 4.0f * S);
        if (pill("Box", mask_box ? kChipHi : kChip, mask_box ? hex(0xFFFFFF) : kMuted, 999.0f)) mask_box = true;
        hover_tip("Drag box to mask (right-click or Shift erases)");
        ImGui::SameLine(0, 10.0f * S);
        if (!mask_box) {
          ImGui::SetNextItemWidth(82.0f * S);
          ImGui::SliderFloat("##mb_brush", &brush, 2.0f, 100.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
          hover_tip("Brush size (Ctrl+scroll on canvas)");
          ImGui::SameLine(0, 10.0f * S);
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Strength");
        hover_tip("How strongly to rewrite masked area");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(82.0f * S);
        ImGui::SliderFloat("##mb_str", &strength, 0.10f, 1.00f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        hover_tip("How strongly to rewrite masked area");
        ImGui::SameLine(0, 12.0f * S);
        {
          float cw = 96.0f * S, ch = 16.0f * S;
          ImVec2 cp = ImGui::GetCursorScreenPos();
          float oy = (ImGui::GetFrameHeight() - ch) * 0.5f;
          ImVec2 p0(cp.x, cp.y + oy), p1(cp.x + cw, cp.y + oy + ch);
          ImGui::InvisibleButton("##mb_hue", ImVec2(cw, ImGui::GetFrameHeight()));
          if (ImGui::IsItemActive()) {
            float nh = std::clamp((io.MousePos.x - p0.x) / std::max(1.0f, cw), 0.0f, 1.0f);
            if (nh != mask_hue) { mask_hue = nh; mask_dirty = true; }
          }
          ImDrawList* hd = ImGui::GetWindowDrawList();
          static const ImU32 kHue[7] = {
            IM_COL32(255, 72, 72, 255), IM_COL32(255, 224, 72, 255), IM_COL32(72, 235, 110, 255),
            IM_COL32(72, 224, 255, 255), IM_COL32(92, 112, 255, 255), IM_COL32(235, 72, 235, 255),
            IM_COL32(255, 72, 72, 255)};
          for (int k = 0; k < 6; ++k) {
            float x0 = p0.x + cw * (k / 6.0f), x1 = p0.x + cw * ((k + 1) / 6.0f);
            hd->AddRectFilledMultiColor(ImVec2(x0, p0.y), ImVec2(x1, p1.y), kHue[k], kHue[k + 1], kHue[k + 1], kHue[k]);
          }
          hd->AddRect(p0, p1, IM_COL32(255, 255, 255, 45), 4.0f * S, 0, 1.0f);
          float tx = p0.x + cw * mask_hue;
          hd->AddCircleFilled(ImVec2(tx, (p0.y + p1.y) * 0.5f), 6.5f * S, IM_COL32_WHITE);
          hd->AddCircle(ImVec2(tx, (p0.y + p1.y) * 0.5f), 6.5f * S, IM_COL32(0, 0, 0, 160), 0, 1.5f);
          hover_tip("Drag to change mask color");
        }
        ImGui::SameLine(0, 12.0f * S);
        ImGui::BeginDisabled(!mask_any);
        if (pill("Clear", kChip, kText, 999.0f)) mask_reset();
        ImGui::SameLine();
        if (pill("Save note", kChip, kText, 999.0f) && cur) save_note(*cur);
        hover_tip("Save mask and prompt to notes.txt (Ctrl+S)");
        ImGui::EndDisabled();
        if (hl) {
          ImGui::SameLine();
          if (pill("Done", kChipHi, hex(0xFFFFFF), 999.0f)) hl = false;
        }
        if (font_small) ImGui::PopFont();
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
      }
      ImGui::SetCursorPos(ImVec2(card_x, card_y));
      ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
      ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1, 1, 1, 0.10f));
      ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, 12.0f * S));
      ImGui::BeginChild("##composer", ImVec2(card_w, card_h), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                        ImGuiWindowFlags_NoScrollbar);
      ImVec2 ph = ImGui::GetCursorScreenPos();
      if (!prompt[0])  // drawn first: the multiline input is a child window painted over this list
        ImGui::GetWindowDrawList()->AddText(ImVec2(ph.x + 2.0f * S, ph.y + 4.0f * S), ImGui::GetColorU32(kDim), "Describe an image...  (Ctrl+Enter)");
      ImGui::PushStyleColor(ImGuiCol_FrameBg, kNone);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f * S, 4.0f * S));
      if (prompt_focus_req) { ImGui::SetKeyboardFocusHere(); prompt_focus_req = false; }
      ImGui::InputTextMultiline("##prompt", prompt, sizeof(prompt), ImVec2(-1, prompt_h), ImGuiInputTextFlags_WordWrap);
      ImGui::PopStyleVar(2);
      ImGui::PopStyleColor();
      if (ImGui::IsItemFocused() && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Enter)) trigger_generate();

      if (chips) {
        ImGui::Dummy(ImVec2(0, 6.0f * S - sty.ItemSpacing.y));
        auto chip = [&](const std::string& label, const char* id) {
          std::string t = label + "   ×##" + id;
          bool x = pill(t.c_str(), kChip, kMuted, 999.0f);
          ImGui::SameLine();
          return x;
        };
        if (!ref_path.empty() && chip("Ref: " + fs::path(ref_path).filename().string(), "ref")) ref_path.clear();
        if (seed_buf[0] && chip(std::string("Seed ") + seed_buf, "seed")) seed_buf[0] = '\0';
        if (mask_any && chip("Mask", "mask")) mask_reset();
        std::string locks;
        if (neg[0]) locks += "neg  ";
        if (lora[0]) locks += "lora  ";
        if (batch_n > 1) locks += "n " + std::to_string(batch_n);
        if (!locks.empty()) { ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s", locks.c_str()); ImGui::SameLine(); }
        ImGui::NewLine();
      }
      ImGui::Dummy(ImVec2(0, 4.0f * S - sty.ItemSpacing.y));

      // Toolbar: model, ref, tuning | generate
      ImGui::SetNextItemWidth(140.0f * S);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 999.0f);
      const char* cur_m = presets.empty() ? "default" : presets[model_idx].name.c_str();
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * S, 6.0f * S));
      if (ImGui::BeginCombo("##model", cur_m, ImGuiComboFlags_PopupAlignLeft)) {
        if (font_small) ImGui::PushFont(font_small);
        for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
          bool sel = (i == model_idx);
          if (ImGui::Selectable(presets[i].name.c_str(), sel) && (i != model_idx || unloaded) && !busy) {
            model_idx = i; steps = presets[i].steps; cfg = presets[i].cfg;
            if (unloaded) {
              unloaded = false; ready = false; status_msg = "Loading model...";
              worker.start(presets[i].name);
            } else {
              worker.send(":model " + presets[i].name);
            }
          }
          if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::Separator();
        ImGui::BeginDisabled(busy || unloaded);
        if (ImGui::Selectable("Unload VRAM")) {
          worker.stop();
          ready = false; unloaded = true; pending_gen = false;
          status_msg = "VRAM unloaded";
          toast = "VRAM unloaded"; toast_until = SDL_GetTicks() + 2500;
        }
        ImGui::EndDisabled();
        if (font_small) ImGui::PopFont();
        ImGui::EndCombo();
      }
      ImGui::PopStyleVar();
      ImGui::PopStyleVar();
      ImGui::SameLine();
      bool edit_on = hl || mask_any || !ref_path.empty();
      if (pill(edit_on ? "Edit ·" : "Edit", hl ? kChipHi : kChip, hl ? hex(0xFFFFFF) : kText, 999.0f)) ImGui::OpenPopup("##editpop");
      ImVec2 edit_a = ImGui::GetItemRectMin();
      hover_tip("Paint mask (H) or set reference image");
      ImGui::SameLine();
      if (pill("Options", tuning_open ? kChipHi : kChip, tuning_open ? hex(0xFFFFFF) : kText, 999.0f)) {
        tuning_open = !tuning_open;
        if (tuning_open) insp_focus_req = true;
      }
      hover_tip("Options (` / Ctrl+B)");

      ImGui::SetNextWindowPos(ImVec2(edit_a.x, edit_a.y - 8.0f * S), ImGuiCond_Always, ImVec2(0, 1));
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * S, 6.0f * S));
      if (ImGui::BeginPopup("##editpop")) {
        if (font_small) ImGui::PushFont(font_small);
        bool ref_is_cur = cur && !ref_path.empty() && ref_path == cur->path;
        bool ref_is_file = !ref_path.empty() && !ref_is_cur;
        ImGui::BeginDisabled(!cur);
        if (ImGui::MenuItem("Mask area", "H", hl || mask_any)) hl = !hl;
        if (ImGui::MenuItem("Use current as reference", nullptr, ref_is_cur)) ref_path = ref_is_cur ? "" : cur->path;
        ImGui::EndDisabled();
        if (ImGui::MenuItem("Choose reference image...", nullptr, ref_is_file)) {
          std::string def = fs::exists("out") ? fs::absolute("out").string() : "";
          SDL_ShowOpenFileDialog(on_file_picked, &picker, win, img_filters, 1, def.empty() ? nullptr : def.c_str(), false);
        }
        if (mask_any || !ref_path.empty()) {
          ImGui::Separator();
          if (mask_any && ImGui::MenuItem("Clear mask")) mask_reset();
          if (!ref_path.empty() && ImGui::MenuItem("Clear reference")) ref_path.clear();
        }
        if (font_small) ImGui::PopFont();
        ImGui::EndPopup();
      }
      ImGui::PopStyleVar();


      // Generate / Edit: inverted white pill; dim while the prompt is empty
      char gl[48], tl[16];
      std::snprintf(tl, sizeof(tl), "%.1fs", (SDL_GetTicks() - busy_t0) / 1000.0);
      if (!ready && !unloaded) std::snprintf(gl, sizeof(gl), "Loading model...");
      else if (busy && gen_step > 0) std::snprintf(gl, sizeof(gl), "%d/%d · %s", gen_step, gen_steps, tl);
      else if (busy) std::snprintf(gl, sizeof(gl), "Loading · %s", tl);
      else if (ready && mask_any && selected >= 0 && selected < static_cast<int>(recipes.size()) && mask_for == recipes[selected].path) std::snprintf(gl, sizeof(gl), "Edit Masked");
      else std::snprintf(gl, sizeof(gl), "Generate");
      bool lit = prompt[0] || busy;
      float gw = std::max(104.0f * S, ImGui::CalcTextSize(gl).x + 36.0f * S);
      if (busy) {
        float cw = ImGui::CalcTextSize("Cancel").x + 28.0f * S;
        ImGui::SameLine(card_w - pad - gw - cw - 8.0f * S);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 999.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, hex(0x1E1F24));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.45f, 0.45f, 0.22f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.95f, 0.45f, 0.45f, 0.34f));
        ImGui::PushStyleColor(ImGuiCol_Text, hex(0xF27373));
        if (ImGui::Button("Cancel", ImVec2(cw, 0))) cancel_generation();
        hover_tip("Cancel generation (Esc)");
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar();
      }
      ImGui::SameLine(card_w - pad - gw);
      ImGui::BeginDisabled((!ready && !unloaded) || busy);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 999.0f);
      ImGui::PushStyleColor(ImGuiCol_Button, lit ? hex(0xFFFFFF) : ImVec4(1, 1, 1, 0.20f));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lit ? hex(0xE6E6E6) : ImVec4(1, 1, 1, 0.24f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, lit ? hex(0xCCCCCC) : ImVec4(1, 1, 1, 0.20f));
      ImGui::PushStyleColor(ImGuiCol_Text, lit ? hex(0x000000) : hex(0xC8CDD6));
      if (ImGui::Button(gl, ImVec2(gw, 0))) trigger_generate();
      ImGui::PopStyleColor(4);
      ImGui::PopStyleVar();
      ImGui::EndDisabled();

      // Progress bar along the top edge of the composer while generating
      if (busy) {
        ImDrawList* cd = ImGui::GetWindowDrawList();
        float y = card_y + 1.0f * S, x0 = card_x + 16.0f * S, x1 = card_x + card_w - 16.0f * S;
        cd->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + 2.0f * S), IM_COL32(255, 255, 255, 28), 1.0f * S);
        if (gen_steps > 0 && gen_step > 0) {
          float f = std::min(1.0f, static_cast<float>(gen_step) / gen_steps);
          cd->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + (x1 - x0) * f, y + 2.0f * S), IM_COL32_WHITE, 1.0f * S);
        } else {
          float seg = (x1 - x0) * 0.25f, t = std::fmod((SDL_GetTicks() - busy_t0) / 1200.0f, 1.0f);
          float x = x0 + (x1 - x0 + seg) * t - seg;
          cd->PushClipRect(ImVec2(x0, y), ImVec2(x1, y + 2.0f * S), true);
          cd->AddRectFilled(ImVec2(x, y), ImVec2(x + seg, y + 2.0f * S), IM_COL32_WHITE, 1.0f * S);
          cd->PopClipRect();
        }
      }
      ImGui::EndChild();
      ImGui::PopStyleVar(2);
      ImGui::PopStyleColor(2);

      // Unified floating pill above the composer: error banner, or status/toast
      {
        const bool err = !last_err.empty();
        std::string msg = err ? last_err : !ready ? status_msg : SDL_GetTicks() < toast_until ? toast : "";
        if (!msg.empty()) {
          if (font_small) ImGui::PushFont(font_small);
          float xw = err ? ImGui::CalcTextSize("×").x + 18.0f * S : 0.0f, dot = err ? 16.0f * S : 0.0f;
          float max_tw = std::max(120.0f * S, card_w - 28.0f * S - dot - xw);
          ImVec2 ts = ImGui::CalcTextSize(msg.c_str(), nullptr, false, max_tw);
          float pw = std::min(card_w, ts.x + 28.0f * S + dot + xw), ph = ts.y + 16.0f * S;
          float bx = card_x + (card_w - pw) * 0.5f, by = card_y - ph - 10.0f * S, cy = by + ph * 0.5f, rd = std::min(ph * 0.5f, 16.0f * S);
          ImDrawList* td = ImGui::GetForegroundDrawList();
          for (int i = 3; i >= 1; --i)
            td->AddRectFilled(ImVec2(bx - i * 2.0f * S, by - i * 1.0f * S + 2.0f * S), ImVec2(bx + pw + i * 2.0f * S, by + ph + i * 2.0f * S + 2.0f * S), IM_COL32(0, 0, 0, 28), rd + i * 2.0f * S);
          td->AddRectFilled(ImVec2(bx, by), ImVec2(bx + pw, by + ph), ImGui::GetColorU32(hex(0x16181D)), rd);
          td->AddRect(ImVec2(bx, by), ImVec2(bx + pw, by + ph), err ? IM_COL32(242, 115, 115, 115) : IM_COL32(255, 255, 255, 31), rd);
          if (err) td->AddCircleFilled(ImVec2(bx + 14.0f * S + 3.5f * S, cy), 3.5f * S, ImGui::GetColorU32(hex(0xF27373)));
          td->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(bx + 14.0f * S + dot, cy - ts.y * 0.5f),
                      ImGui::GetColorU32(err ? hex(0xF27373) : kText), msg.c_str(), nullptr, max_tw);
          if (err) {
            ImVec2 zs = ImGui::CalcTextSize("×");
            ImVec2 za(bx + pw - xw - 2.0f * S, cy - ImGui::GetFrameHeight() * 0.5f);
            ImGui::SetCursorScreenPos(za);
            if (ImGui::InvisibleButton("##err_dismiss", ImVec2(xw, ImGui::GetFrameHeight()))) last_err.clear();
            if (ImGui::IsItemHovered()) td->AddRectFilled(za, ImVec2(za.x + xw, za.y + ImGui::GetFrameHeight()), IM_COL32(255, 255, 255, 16), 6.0f * S);
            td->AddText(ImVec2(za.x + (xw - zs.x) * 0.5f, cy - zs.y * 0.5f), ImGui::GetColorU32(kMuted), "×");
          }
          if (font_small) ImGui::PopFont();
        }
      }

      // Right inspector panel (Options + selected Recipe prompt/Copy/Reuse)
      insp_focused = false;
      if (tuning_open) {
        ImGui::SetCursorPos(ImVec2(CW, 0));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, hex(0x0D0E12));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, hex(0x181A20));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1, 1, 1, 0.08f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * S, 16.0f * S));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (insp_focus_req) ImGui::SetNextWindowFocus();
        ImGui::BeginChild("##inspector", ImVec2(insp_w, H), ImGuiChildFlags_AlwaysUseWindowPadding);
        insp_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        dl->AddLine(ImVec2(CW, 0), ImVec2(CW, H), IM_COL32(255, 255, 255, 20), 1.0f);
        const float ipad = 16.0f * S, xw = ImGui::CalcTextSize("×").x + 20.0f * S;
        ImGui::AlignTextToFramePadding();
        if (font_head) ImGui::PushFont(font_head);
        ImGui::TextUnformatted("Options");
        if (font_head) ImGui::PopFont();
        if (font_small) ImGui::PushFont(font_small);
        float rw = ImGui::CalcTextSize("Reset").x + 20.0f * S;
        ImGui::SameLine(insp_w - ipad - xw - 4.0f * S - rw);
        if (pill("Reset", kNone, kMuted, 999.0f)) {
          width = 512; height = 512;
          steps = presets.empty() ? 4 : presets[model_idx].steps;
          cfg = presets.empty() ? 1.0f : presets[model_idx].cfg;
          strength = 0.95f; brush = 6.0f; mask_hue = 0.0f; mask_dirty = true; batch_n = 1;
          seed_buf[0] = neg[0] = lora[0] = '\0';
          ref_path.clear();
          toast = "Options reset"; toast_until = SDL_GetTicks() + 2500;
        }
        hover_tip("Reset to model defaults");
        if (font_small) ImGui::PopFont();
        ImGui::SameLine(insp_w - ipad - xw);
        if (pill("×", kNone, kMuted, 999.0f)) tuning_open = false;
        ImGui::Dummy(ImVec2(0, 4.0f * S));
        auto make_row = [&](const char* label, const char* tip = nullptr) {
          ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); if (font_small) ImGui::PushFont(font_small); ImGui::PushStyleColor(ImGuiCol_Text, kMuted); ImGui::TextUnformatted(label); ImGui::PopStyleColor(); if (font_small) ImGui::PopFont();
          if (tip) hover_tip(tip);
          ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-1);
        };
        auto nudge_int = [](const char* id, int* v, int step, int lo, int hi) {
          ImGui::DragInt(id, v, static_cast<float>(step) * 0.25f, lo, hi, "%d", ImGuiSliderFlags_AlwaysClamp);
          if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))  *v = std::clamp(*v - step, lo, hi);
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) *v = std::clamp(*v + step, lo, hi);
          }
        };
        auto nudge_flt = [](const char* id, float* v, float step, float lo, float hi) {
          ImGui::DragFloat(id, v, step * 0.25f, lo, hi, "%.1f", ImGuiSliderFlags_AlwaysClamp);
          if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))  *v = std::clamp(*v - step, lo, hi);
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) *v = std::clamp(*v + step, lo, hi);
          }
        };
        const float lw = 90.0f * S;
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6.0f * S, 6.0f * S));
        {
          static const struct { const char* lbl; float rw, rh; } kRatios[] = {
            {"9:16", 9, 16}, {"3:4", 3, 4}, {"1:1", 1, 1}, {"4:3", 4, 3}, {"16:9", 16, 9}};
          float cur_r = height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 1.0f;
          if (font_small) ImGui::PushFont(font_small);
          float rw_btn = (ImGui::GetContentRegionAvail().x - 5.0f * S * 4.0f) / 5.0f;
          ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f * S, 4.0f * S));
          for (int i = 0; i < 5; ++i) {
            if (i > 0) ImGui::SameLine(0, 5.0f * S);
            float tr = kRatios[i].rw / kRatios[i].rh;
            bool match = std::fabs(cur_r - tr) < 0.04f;
            if (pill(kRatios[i].lbl, match ? kChipHi : kChip, match ? hex(0xFFFFFF) : kMuted, 999.0f, ImVec2(i == 4 ? -1.0f : rw_btn, 0))) {
              if (match && cur && cur->w > 0 && cur->h > 0) {
                width = cur->w; height = cur->h;
              } else {
                float base = std::max(512.0f, static_cast<float>(std::max(width, height)));
                float nw = tr >= 1.0f ? base : base * tr;
                float nh = tr >= 1.0f ? base / tr : base;
                width  = std::clamp(static_cast<int>(std::round(nw / 64.0f)) * 64, 64, 4096);
                height = std::clamp(static_cast<int>(std::round(nh / 64.0f)) * 64, 64, 4096);
              }
            }
            hover_tip(match ? "Click again to match current image" : "Set aspect ratio");
          }
          ImGui::PopStyleVar();
          if (font_small) ImGui::PopFont();
          ImGui::Dummy(ImVec2(0, 4.0f * S));
        }
        if (ImGui::BeginTable("##tuning", 2, ImGuiTableFlags_SizingStretchProp)) {
          ImGui::TableSetupColumn("l", ImGuiTableColumnFlags_WidthFixed, lw);
          ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
          make_row("Width");  if (insp_focus_req) { ImGui::SetKeyboardFocusHere(); insp_focus_req = false; } nudge_int("##w", &width, 64, 64, 4096);
          make_row("Height"); nudge_int("##h", &height, 64, 64, 4096);
          make_row("Steps",  "More steps = finer detail, slower");     nudge_int("##steps", &steps, 1, 1, 100); hover_tip("More steps = finer detail, slower");
          make_row("Seed",   "Fixed seed repeats layout; blank = random"); ImGui::InputTextWithHint("##seed", "Random seed", seed_buf, sizeof(seed_buf), ImGuiInputTextFlags_CharsDecimal); hover_tip("Fixed seed repeats layout; blank = random");
          ImGui::EndTable();
        }
        auto divider = [&]() {
          ImGui::Dummy(ImVec2(0, 12.0f * S));
          ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(1, 1, 1, 0.08f));
          ImGui::Separator();
          ImGui::PopStyleColor();
          ImGui::Dummy(ImVec2(0, 10.0f * S));
        };
        divider();
        if (font_head) ImGui::PushFont(font_head);
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1, 1, 1, 0.04f));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(1, 1, 1, 0.07f));
        ImGui::PushStyleColor(ImGuiCol_Text, kText);
        bool adv_open = ImGui::TreeNodeEx("Advanced", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen);
        ImGui::PopStyleColor(4);
        if (font_head) ImGui::PopFont();
        if (adv_open) {
          ImGui::Dummy(ImVec2(0, 6.0f * S));
          if (ImGui::BeginTable("##adv", 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("l", ImGuiTableColumnFlags_WidthFixed, lw);
            ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
            make_row("CFG",   "How strictly to follow the prompt");           nudge_flt("##cfg", &cfg, 0.5f, 0.0f, 30.0f); hover_tip("How strictly to follow the prompt");
            make_row("Batch", "Number of variations to generate");            nudge_int("##batch", &batch_n, 1, 1, 16); hover_tip("Number of variations to generate");
            make_row("LoRA",  "Style adapter in models/lora (name[:weight])"); ImGui::InputTextWithHint("##lora", "name[:weight]", lora, sizeof(lora)); hover_tip("Style adapter in models/lora (name[:weight])");
            ImGui::EndTable();
          }
          ImGui::Dummy(ImVec2(0, 8.0f * S));
          if (font_small) ImGui::PushFont(font_small);
          ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
          ImGui::TextUnformatted("Negative");
          ImGui::PopStyleColor();
          if (font_small) ImGui::PopFont();
          hover_tip("Things to keep out of the image");
          ImGui::Dummy(ImVec2(0, 3.0f * S));
          ImVec2 np = ImGui::GetCursorScreenPos();
          ImGui::InputTextMultiline("##neg", neg, sizeof(neg), ImVec2(-1, 76.0f * S), ImGuiInputTextFlags_WordWrap);
          hover_tip("Things to keep out of the image");
          if (!neg[0] && !ImGui::IsItemActive())
            ImGui::GetWindowDrawList()->AddText(ImVec2(np.x + sty.FramePadding.x, np.y + sty.FramePadding.y),
                                                ImGui::GetColorU32(kDim), "Things to avoid (optional)");
        }
        ImGui::PopStyleVar();
        if (cur) {
          divider();
          ImGui::AlignTextToFramePadding();
          if (font_head) ImGui::PushFont(font_head);
          ImGui::Text("#%s Prompt", cur->id.c_str());
          if (font_head) ImGui::PopFont();
          float cbs = 26.0f * S;
          if (font_small) ImGui::PushFont(font_small);
          float upw = ImGui::CalcTextSize("Use prompt").x + 20.0f * S;
          ImGui::SameLine(insp_w - ipad - cbs - 4.0f * S - upw);
          if (pill("Use prompt", kNone, kMuted, 999.0f)) apply_recipe(*cur, false);
          hover_tip("Load this image's prompt and settings");
          if (font_small) ImGui::PopFont();
          ImGui::SameLine(insp_w - ipad - cbs);
          if (ImGui::InvisibleButton("##copy_prompt", ImVec2(cbs, cbs))) {
            ImGui::SetClipboardText(cur->prompt.c_str());
            toast = "Prompt copied"; toast_until = SDL_GetTicks() + 2000;
          }
          {
            ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            ImDrawList* idl = ImGui::GetWindowDrawList();
            if (ImGui::IsItemHovered()) idl->AddRectFilled(a, b, ImGui::GetColorU32(kChip), 6.0f * S);
            ImU32 ic = ImGui::GetColorU32(ImGui::IsItemHovered() ? kText : kMuted);
            float ox = a.x + 6.0f * S, oy = a.y + 5.0f * S, w1 = 9.0f * S, h1 = 11.0f * S;
            idl->AddRect(ImVec2(ox + 3.5f * S, oy), ImVec2(ox + 3.5f * S + w1, oy + h1), ic, 2.0f * S, 0, 1.3f);
            idl->AddRectFilled(ImVec2(ox, oy + 3.5f * S), ImVec2(ox + w1, oy + 3.5f * S + h1), ImGui::GetColorU32(ImGui::IsItemHovered() ? kChip : hex(0x0D0E12)), 2.0f * S);
            idl->AddRect(ImVec2(ox, oy + 3.5f * S), ImVec2(ox + w1, oy + 3.5f * S + h1), ic, 2.0f * S, 0, 1.3f);
          }
          hover_tip("Copy prompt");
          ImGui::Dummy(ImVec2(0, 6.0f * S));
          if (font_small) ImGui::PushFont(font_small);
          ImGui::PushStyleColor(ImGuiCol_Text, hex(0xD8DCE4));
          ImGui::TextWrapped("%s", cur->prompt.c_str());
          ImGui::PopStyleColor();
          if (font_small) ImGui::PopFont();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
      }

      // Filmstrip
      int del_idx = -1;
      ImGui::SetCursorPos(ImVec2(0, H - strip_h));
      ImGui::BeginChild("##strip", ImVec2(CW, strip_h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
      if (ImGui::IsWindowHovered() && io.MouseWheel != 0.0f) ImGui::SetScrollX(ImGui::GetScrollX() - io.MouseWheel * 120.0f * S);
      float th = 58.0f * S, ty = (strip_h - th) * 0.5f;
      ImGui::SetCursorPos(ImVec2(16.0f * S, ty));
      ImDrawList* sd = ImGui::GetWindowDrawList();
      for (int i = static_cast<int>(recipes.size()) - 1; i >= 0; --i) {
        const auto& r = recipes[i];
        ImGui::PushID(i);
        ImVec2 pos = ImGui::GetCursorScreenPos();
        bool vis = ImGui::IsRectVisible(pos, ImVec2(pos.x + th, pos.y + th));
        bool clicked = ImGui::InvisibleButton("##th", ImVec2(th, th));
        bool hov = ImGui::IsItemHovered(), sel = (i == selected);
        if (clicked) { selected = i; reset_view(); }
        if (vis) {
          ImVec2 q(pos.x + th, pos.y + th);
          int v = sel || hov ? 255 : 184;
          if (TexEntry* te = cache.get(r.path))
            sd->AddImageRounded(reinterpret_cast<ImTextureID>(te->tex), pos, q, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(v, v, v, 255), 6.0f * S);
          else
            sd->AddText(ImVec2(pos.x + 6.0f * S, pos.y + th * 0.5f - 8.0f * S), ImGui::GetColorU32(kMuted), r.id.c_str());
          if (sel) sd->AddRect(ImVec2(pos.x - 2.0f * S, pos.y - 2.0f * S), ImVec2(q.x + 2.0f * S, q.y + 2.0f * S), IM_COL32_WHITE, 8.0f * S, 2.0f * S);
        }
        if (ImGui::BeginPopupContextItem()) {
          if (ImGui::MenuItem("Use as reference")) ref_path = r.path;
          if (ImGui::MenuItem("Use prompt")) apply_recipe(r, false);
          ImGui::Separator();
          if (ImGui::MenuItem("Delete")) del_idx = i;
          ImGui::EndPopup();
        } else if (hov) {
          char tip[160];
          std::snprintf(tip, sizeof(tip), "#%s (%s)\n%.80s", r.id.c_str(), r.model.c_str(), r.prompt.c_str());
          hover_tip(tip);
        }
        ImGui::PopID();
        if (i > 0) ImGui::SameLine(0, 10.0f * S);
      }
      ImGui::EndChild();
      if (del_idx >= 0) delete_recipe(del_idx);
    }
    ImGui::End();

    ImGui::Render();
    SDL_SetRenderScale(ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), ren);
    SDL_RenderPresent(ren);
  }

  worker.stop();
  cache.clear();
  if (mask_tex) SDL_DestroyTexture(mask_tex);
  ImGui_ImplSDLRenderer3_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
