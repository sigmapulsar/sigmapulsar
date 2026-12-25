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
    if (access(fp, R_OK) == 0) { io.Fonts->AddFontFromFileTTF(fp, 17.0f); break; }
  }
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
  float cfg = presets.empty() ? 1.0f : presets[model_idx].cfg, zoom = 1.0f;
  bool ready = false, busy = false, full_canvas = false, tuning_open = false, insp_focused = false, insp_focus_req = false, prompt_focus_req = false, running = true;
  char prompt[4096] = "", neg[1024] = "", lora[512] = "", seed_buf[32] = "";
  std::string ref_path, status_msg = "Loading model...", last_err, time_path, time_str;
  int pending_jobs = 0;
  Uint64 busy_t0 = 0;
  int gen_step = 0, gen_steps = 0;
  bool hl = false, painting = false, mask_any = false, mask_dirty = false, edit_pending = false;
  std::vector<uint8_t> mask;
  int mw = 0, mh = 0;
  std::string mask_for;
  float brush = 48.0f, strength = 0.85f, last_ix = 0, last_iy = 0;
  bool stroke_erase = false;
  SDL_Texture* mask_tex = nullptr;
  std::string toast;
  Uint64 toast_until = 0;
  struct stat rst{};
  off_t rec_size = stat("recipes.tsv", &rst) == 0 ? rst.st_size : -1;
  time_t rec_mtime = rst.st_mtime;
  Uint64 rec_check = 0;

  auto mask_reset = [&]() { std::fill(mask.begin(), mask.end(), 0); mask_any = false; painting = false; mask_dirty = true; };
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
    std::string mp = save_mask(r.id);
    if (mp.empty()) { last_err = "Cannot write mask image"; return; }
    int x0 = mw, y0 = mh, x1 = -1, y1 = -1;
    for (int y = 0; y < mh; ++y)
      for (int x = 0; x < mw; ++x)
        if (mask[static_cast<size_t>(y) * mw + x]) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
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
  for (size_t i = 0; selected >= 0 && i < presets.size(); ++i)
    if (presets[i].name == recipes[selected].model) model_idx = static_cast<int>(i);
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
        model_idx = i; worker.send(":model " + presets[i].name);
      }
  };
  const SDL_DialogFileFilter img_filters[] = {{"Images", "png;jpg;jpeg;webp"}};

  auto trigger_generate = [&]() {
    const Recipe* mc = (selected >= 0 && selected < static_cast<int>(recipes.size())) ? &recipes[selected] : nullptr;
    const bool medit = mask_any && mc && mask_for == mc->path;
    if (!ready || busy || !prompt[0]) return;
    std::string p(prompt);
    for (char& ch : p) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    if (p.find_first_not_of(' ') == std::string::npos) return;
    width = std::clamp((width / 64) * 64, 64, 2048);
    height = std::clamp((height / 64) * 64, 64, 2048);
    steps = std::clamp(steps, 1, 100);
    cfg = std::clamp(cfg, 0.0f, 30.0f);
    batch_n = std::clamp(batch_n, 1, 16);
    if (medit) { width = mw; height = mh; }
    char b[96];
    std::snprintf(b, sizeof(b), ":size %dx%d", width, height); worker.send(b);
    std::snprintf(b, sizeof(b), ":steps %d", steps); worker.send(b);
    std::snprintf(b, sizeof(b), ":cfg %.2f", cfg); worker.send(b);
    if (seed_buf[0]) { std::snprintf(b, sizeof(b), ":seed %lld", std::max(0LL, std::strtoll(seed_buf, nullptr, 10))); worker.send(b); }
    else worker.send(":seed random");
    std::snprintf(b, sizeof(b), ":n %d", batch_n); worker.send(b);
    worker.send(std::string(":neg ") + neg);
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
    busy = false; pending_jobs = 0; ready = false; gen_step = gen_steps = 0; edit_pending = false;
    last_err.clear();
    status_msg = "Canceled · Reloading model...";
    toast = "Canceled"; toast_until = SDL_GetTicks() + 2500;
    worker.start(presets.empty() ? "" : presets[model_idx].name);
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
          } else if (!ev.key.repeat && ev.key.key == SDLK_ESCAPE && tuning_open && !io.WantTextInput) {
            tuning_open = false;
          } else if (!ev.key.repeat && ctrl && ev.key.key == SDLK_S && mask_any && selected >= 0) {
            save_note(recipes[selected]);
          } else if (!io.WantTextInput && !insp_focused) {
            if (ev.key.key == SDLK_H && !ev.key.repeat) hl = !hl;
            if (hl && ev.key.key == SDLK_LEFTBRACKET) brush = std::max(12.0f, brush - 8.0f);
            if (hl && ev.key.key == SDLK_RIGHTBRACKET) brush = std::min(160.0f, brush + 8.0f);
            if (ev.key.key == SDLK_TAB && !ev.key.repeat) full_canvas = !full_canvas;
            if (!recipes.empty() && ev.key.key == SDLK_LEFT && selected + 1 < static_cast<int>(recipes.size())) { ++selected; zoom = 1.0f; }
            if (!recipes.empty() && ev.key.key == SDLK_RIGHT && selected > 0) { --selected; zoom = 1.0f; }
          }
        }
      } while (SDL_PollEvent(&ev));
    }
    {
      std::lock_guard<std::mutex> lk(picker.mu);
      if (!picker.pending.empty()) { ref_path = std::move(picker.pending); picker.pending.clear(); }
    }
    for (const auto& line : worker.poll()) {
      if (line == "READY") { ready = true; status_msg.clear(); }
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
        if (!recipes.empty()) { selected = static_cast<int>(recipes.size()) - 1; zoom = 1.0f; }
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
    const float top_h = 36.0f * S, strip_h = 74.0f * S, pad = 14.0f * S;
    const float insp_w = (!full_canvas && tuning_open) ? 288.0f * S : 0.0f;
    const float CW = W - insp_w;
    const float card_w = std::min(760.0f * S, CW - 48.0f * S);
    const bool chips = !ref_path.empty() || seed_buf[0] || neg[0] || lora[0] || batch_n > 1;
    const float prompt_h = 36.0f * S, row_h = ImGui::GetFrameHeight();
    const float card_h = 8.0f * S * 2 + 6.0f * S + prompt_h + 4.0f * S + row_h + (chips ? row_h + 6.0f * S : 0.0f);
    const float card_y = H - strip_h - 10.0f * S - card_h, card_x = (CW - card_w) * 0.5f;

    // Top metadata bar
    if (!full_canvas) {
      ImGui::SetCursorPos(ImVec2(16.0f * S, (top_h - row_h) * 0.5f));
      if (cur) {
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
        ImGui::Text("#%s  ·  %s  ·  %d×%d  · ", cur->id.c_str(), cur->model.c_str(), cur->w, cur->h);
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", cur->prompt.c_str());
        ImGui::SameLine(0, 0);
        char sl[40]; std::snprintf(sl, sizeof(sl), "seed %lld", cur->seed);
        if (pill(sl, kNone, hex(0xD4D8E0), 6.0f * S)) std::snprintf(seed_buf, sizeof(seed_buf), "%lld", cur->seed);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to lock seed");
        ImGui::SameLine(0, 0);
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("  ·  %.2fs", cur->ms / 1000.0);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", cur->prompt.c_str());
        if (!time_str.empty()) { ImGui::SameLine(0, 0); ImGui::Text("  ·  %s", time_str.c_str()); }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", cur->prompt.c_str());

      } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("No images yet — describe an image and press Generate (Tab = full canvas)");
      }
    }

    // Center image canvas
    {
      float y0 = full_canvas ? 0.0f : top_h, y1 = full_canvas ? H : card_y - 8.0f * S;
      ImGui::SetCursorPos(ImVec2(0, y0));
      ImGui::BeginChild("##canvas", ImVec2(CW, y1 - y0), ImGuiChildFlags_None,
                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
      if (ImGui::IsWindowHovered()) {
        if (io.MouseWheel != 0.0f) zoom = std::clamp(zoom * (io.MouseWheel > 0 ? 1.12f : 0.89f), 0.5f, 4.0f);
        if (ImGui::IsMouseDoubleClicked(0)) zoom = 1.0f;
      }
      if (cur && mask_for != cur->path) { mask_for = cur->path; mask.clear(); mw = mh = 0; mask_reset(); }
      if (cur) {
        if (TexEntry* te = cache.get(cur->path)) {
          ImVec2 avail = ImGui::GetContentRegionAvail();
          float m = full_canvas ? 0.0f : 16.0f * S;
          float scale = std::min((avail.x - 2 * m) / te->w, (avail.y - 2 * m) / te->h) * zoom;
          ImVec2 sz(te->w * scale, te->h * scale);
          ImVec2 o = ImGui::GetCursorScreenPos();
          ImVec2 a(o.x + (avail.x - sz.x) * 0.5f, o.y + (avail.y - sz.y) * 0.5f);
          ImDrawList* cd = ImGui::GetWindowDrawList();
          cd->AddImageRounded(reinterpret_cast<ImTextureID>(te->tex), a, ImVec2(a.x + sz.x, a.y + sz.y),
                              ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, full_canvas ? 0.0f : 8.0f * S);
          if (mw != te->w || mh != te->h) { mw = te->w; mh = te->h; mask.assign(static_cast<size_t>(mw) * mh, 0); mask_reset(); }
          ImVec2 mp = io.MousePos;
          float ix = (mp.x - a.x) / scale, iy = (mp.y - a.y) / scale;
          bool over = ix >= 0 && iy >= 0 && ix < mw && iy < mh;
          bool hov = ImGui::IsWindowHovered() && over && !busy;
          if (hl && hov && !painting) {
            if (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1)) {
              painting = true; stroke_erase = ImGui::IsMouseClicked(1) || io.KeyShift;
              last_ix = ix; last_iy = iy; stroke(ix, iy);
            }
          } else if (painting) {
            if (ImGui::IsMouseDown(stroke_erase && !io.KeyShift ? 1 : 0) || ImGui::IsMouseDown(0) || ImGui::IsMouseDown(1)) stroke(ix, iy);
            else painting = false;
          }
          if (mask_any) {
            if (!mask_tex || mask_dirty) {
              if (mask_tex) SDL_DestroyTexture(mask_tex);
              mask_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, mw, mh);
              std::vector<uint8_t> rgba(static_cast<size_t>(mw) * mh * 4);
              for (size_t i = 0; i < mask.size(); ++i)
                if (mask[i]) { rgba[i * 4] = 255; rgba[i * 4 + 1] = 80; rgba[i * 4 + 2] = 80; rgba[i * 4 + 3] = 110; }
              if (mask_tex) { SDL_UpdateTexture(mask_tex, nullptr, rgba.data(), mw * 4); SDL_SetTextureBlendMode(mask_tex, SDL_BLENDMODE_BLEND); }
              mask_dirty = false;
            }
            if (mask_tex) cd->AddImage(reinterpret_cast<ImTextureID>(mask_tex), a, ImVec2(a.x + sz.x, a.y + sz.y));
          }
          if (hl && hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
            cd->AddCircle(mp, brush * scale, IM_COL32(255, 255, 255, 170), 0, 1.5f);
            cd->AddCircle(mp, brush * scale + 1.0f, IM_COL32(0, 0, 0, 110), 0, 1.0f);
          }
        }
        if (!hl && ImGui::BeginPopupContextWindow("##imgctx", ImGuiPopupFlags_MouseButtonRight)) {
          if (ImGui::MenuItem("Copy Prompt")) ImGui::SetClipboardText(cur->prompt.c_str());
          if (ImGui::MenuItem("Reuse")) apply_recipe(*cur, false);
          if (ImGui::MenuItem("Use as Ref")) ref_path = cur->path;
          ImGui::EndPopup();
        }
      }
      ImGui::EndChild();
    }

    if (!full_canvas) {
      // Floating composer card
      ImGui::SetCursorPos(ImVec2(card_x, card_y));
      ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
      ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1, 1, 1, 0.10f));
      ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, 8.0f * S));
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
      if (ImGui::BeginCombo("##model", cur_m, ImGuiComboFlags_PopupAlignLeft)) {
        for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
          bool sel = (i == model_idx);
          if (ImGui::Selectable(presets[i].name.c_str(), sel) && i != model_idx && !busy) {
            model_idx = i; steps = presets[i].steps; cfg = presets[i].cfg;
            worker.send(":model " + presets[i].name);
          }
          if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
      }
      ImGui::PopStyleVar();
      ImGui::SameLine();
      if (pill(ref_path.empty() ? "Ref" : "Ref ·", kChip, kText, 999.0f)) ImGui::OpenPopup("##refpop");
      ImVec2 ref_a = ImGui::GetItemRectMin();
      ImGui::SameLine();
      if (pill("Highlight", hl ? kChipHi : kChip, hl ? hex(0xFFFFFF) : kText, 999.0f)) hl = !hl;
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Highlight (H) — drag to paint, right-drag to erase, [ ] brush");
      ImGui::SameLine();
      if (mask_any) {
        if (pill("Clear", kChip, kText, 999.0f)) mask_reset();
        ImGui::SameLine();
        if (pill("Save note", kChip, kText, 999.0f) && cur) save_note(*cur);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Append to notes.txt (Ctrl+S)");
        ImGui::SameLine();
      }
      if (pill("Options", tuning_open ? kChipHi : kChip, tuning_open ? hex(0xFFFFFF) : kText, 999.0f)) {
        tuning_open = !tuning_open;
        if (tuning_open) insp_focus_req = true;
      }
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Options (` / Ctrl+B)");
      
      auto above = [&](ImVec2 a) { ImGui::SetNextWindowPos(ImVec2(a.x, a.y - 8.0f * S), ImGuiCond_Always, ImVec2(0, 1)); };
      above(ref_a);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * S, 8.0f * S));
      if (ImGui::BeginPopup("##refpop")) {
        ImGui::BeginDisabled(!cur);
        if (ImGui::MenuItem("Use Current")) ref_path = cur->path;
        ImGui::EndDisabled();
        if (ImGui::MenuItem("Choose File...")) {
          std::string def = fs::exists("out") ? fs::absolute("out").string() : "";
          SDL_ShowOpenFileDialog(on_file_picked, &picker, win, img_filters, 1, def.empty() ? nullptr : def.c_str(), false);
        }
        ImGui::EndPopup();
      }
      ImGui::PopStyleVar();


      // Generate / Edit: inverted white pill; dim while the prompt is empty
      char gl[48], tl[16];
      std::snprintf(tl, sizeof(tl), "%.1fs", (SDL_GetTicks() - busy_t0) / 1000.0);
      if (!ready) std::snprintf(gl, sizeof(gl), "Loading model...");
      else if (busy && gen_step > 0) std::snprintf(gl, sizeof(gl), "%d/%d · %s", gen_step, gen_steps, tl);
      else if (busy) std::snprintf(gl, sizeof(gl), "Loading · %s", tl);
      else std::snprintf(gl, sizeof(gl), "%s", ref_path.empty() && !mask_any ? "Generate" : "Edit");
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
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cancel generation (Esc)");
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar();
      }
      ImGui::SameLine(card_w - pad - gw);
      ImGui::BeginDisabled(!ready || busy);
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

      // Dismissible inline error banner (or status/toast pill) above the composer
      if (!last_err.empty()) {
        float xw = ImGui::CalcTextSize("×").x + 16.0f * S;
        float max_tw = std::max(120.0f * S, card_w - 44.0f * S - xw);
        ImVec2 ts = ImGui::CalcTextSize(last_err.c_str(), nullptr, false, max_tw);
        float pw = std::min(card_w, ts.x + 42.0f * S + xw), ph = std::max(ts.y + 16.0f * S, 32.0f * S);
        float bx = card_x + (card_w - pw) * 0.5f, by = card_y - ph - 10.0f * S;
        ImGui::SetCursorPos(ImVec2(bx, by));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.95f, 0.45f, 0.45f, 0.45f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f * S);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * S, 7.0f * S));
        ImGui::BeginChild("##err_banner", ImVec2(pw, ph), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        ImDrawList* ed = ImGui::GetWindowDrawList();
        ed->AddCircleFilled(ImVec2(bx + 14.0f * S, by + ph * 0.5f), 3.5f * S, ImGui::GetColorU32(hex(0xF27373)));
        ImGui::SetCursorPosX(24.0f * S);
        ImGui::PushTextWrapPos(pw - xw - 10.0f * S);
        ImGui::PushStyleColor(ImGuiCol_Text, hex(0xF27373));
        ImGui::TextUnformatted(last_err.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        ImGui::SameLine(pw - xw - 6.0f * S);
        ImGui::SetCursorPosY((ph - ImGui::GetFrameHeight()) * 0.5f);
        if (pill("×##err_dismiss", kNone, kMuted, 6.0f * S)) last_err.clear();
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
      } else {
        std::string msg = !ready ? status_msg : SDL_GetTicks() < toast_until ? toast : "";
        if (!msg.empty()) {
          ImVec2 ts = ImGui::CalcTextSize(msg.c_str());
          float pw = ts.x + 28.0f * S, ph = ts.y + 12.0f * S;
          ImVec2 a(card_x + (card_w - pw) * 0.5f, card_y - ph - 8.0f * S), b(a.x + pw, a.y + ph);
          dl->AddRectFilled(a, b, ImGui::GetColorU32(kCard), ph * 0.5f);
          dl->AddRect(a, b, ImGui::GetColorU32(kLine), ph * 0.5f);
          dl->AddText(ImVec2(a.x + 14.0f * S, a.y + 6.0f * S), ImGui::GetColorU32(kText), msg.c_str());
        }
      }

      // Right inspector panel (Options + selected Recipe prompt/Copy/Reuse)
      insp_focused = false;
      if (tuning_open) {
        ImGui::SetCursorPos(ImVec2(CW, 0));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, hex(0x0B0C0F));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * S, 16.0f * S));
        if (insp_focus_req) ImGui::SetNextWindowFocus();
        ImGui::BeginChild("##inspector", ImVec2(insp_w, H), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        insp_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        dl->AddLine(ImVec2(CW, 0), ImVec2(CW, H), IM_COL32(255, 255, 255, 20), 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted); ImGui::TextUnformatted("OPTIONS"); ImGui::PopStyleColor();
        ImGui::SameLine(insp_w - 32.0f * S - ImGui::CalcTextSize("×").x);
        if (pill("×", kNone, kMuted, 6.0f * S)) tuning_open = false;
        ImGui::Dummy(ImVec2(0, 4.0f * S));
        float bw = (ImGui::GetContentRegionAvail().x - sty.ItemSpacing.x * 2.0f) / 3.0f;
        if (ImGui::Button("1:1", ImVec2(bw, 0)))  { width = 512;  height = 512;  } ImGui::SameLine();
        if (ImGui::Button("16:9", ImVec2(bw, 0))) { width = 1024; height = 576;  } ImGui::SameLine();
        if (ImGui::Button("9:16", ImVec2(-1, 0))) { width = 576;  height = 1024; }
        ImGui::Dummy(ImVec2(0, 4.0f * S));
        auto make_row = [](const char* label) {
          ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::PushStyleColor(ImGuiCol_Text, hex(0xB2B7C0)); ImGui::TextUnformatted(label); ImGui::PopStyleColor();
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
        if (ImGui::BeginTable("##tuning", 2, ImGuiTableFlags_SizingStretchProp)) {
          ImGui::TableSetupColumn("l", ImGuiTableColumnFlags_WidthFixed);
          ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
          make_row("Width");  if (insp_focus_req) { ImGui::SetKeyboardFocusHere(); insp_focus_req = false; } nudge_int("##w", &width, 64, 64, 2048);
          make_row("Height"); nudge_int("##h", &height, 64, 64, 2048);
          make_row("Steps");  nudge_int("##steps", &steps, 1, 1, 100);
          make_row("Seed");   ImGui::InputTextWithHint("##seed", "Random seed", seed_buf, sizeof(seed_buf), ImGuiInputTextFlags_CharsDecimal);
          make_row("Strength"); nudge_flt("##strength", &strength, 0.05f, 0.10f, 1.00f);
          ImGui::EndTable();
        }
        ImGui::Dummy(ImVec2(0, 2.0f * S));
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, hex(0xB2B7C0));
        bool adv = ImGui::TreeNodeEx("Advanced", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen);
        ImGui::PopStyleColor(2);
        if (adv && ImGui::BeginTable("##adv", 2, ImGuiTableFlags_SizingStretchProp)) {
          ImGui::TableSetupColumn("l", ImGuiTableColumnFlags_WidthFixed);
          ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
          make_row("CFG");      nudge_flt("##cfg", &cfg, 0.5f, 0.0f, 30.0f);
          make_row("Batch");    nudge_int("##batch", &batch_n, 1, 1, 16);
          make_row("Negative"); ImGui::InputTextWithHint("##neg", "Optional", neg, sizeof(neg));
          make_row("LoRA");     ImGui::InputTextWithHint("##lora", "name[:weight]", lora, sizeof(lora));
          ImGui::EndTable();
        }
        if (cur) {
          ImGui::Dummy(ImVec2(0, 12.0f * S));
          ImGui::PushStyleColor(ImGuiCol_Text, kMuted); ImGui::TextUnformatted("RECIPE"); ImGui::PopStyleColor();
          ImGui::Dummy(ImVec2(0, 2.0f * S));
          ImGui::PushStyleColor(ImGuiCol_Text, hex(0xC8CCD4));
          ImGui::TextWrapped("%s", cur->prompt.c_str());
          ImGui::PopStyleColor();
          ImGui::Dummy(ImVec2(0, 6.0f * S));
          float hw = (ImGui::GetContentRegionAvail().x - sty.ItemSpacing.x) * 0.5f;
          if (ImGui::Button("Copy Prompt", ImVec2(hw, 0))) ImGui::SetClipboardText(cur->prompt.c_str());
          ImGui::SameLine();
          if (ImGui::Button("Reuse", ImVec2(-1, 0))) apply_recipe(*cur, false);
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
      }

      // Filmstrip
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
        if (clicked) { selected = i; zoom = 1.0f; }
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
          if (ImGui::MenuItem("Use as Ref")) ref_path = r.path;
          if (ImGui::MenuItem("Reuse")) apply_recipe(r);
          ImGui::EndPopup();
        } else if (hov)
          ImGui::SetTooltip("#%s (%s)\n%.80s", r.id.c_str(), r.model.c_str(), r.prompt.c_str());
        ImGui::PopID();
        if (i > 0) ImGui::SameLine(0, 10.0f * S);
      }
      ImGui::EndChild();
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
