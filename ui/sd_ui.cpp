#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include <SDL3/SDL.h>

#include <algorithm>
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

struct PipeWorker {
  pid_t pid = -1;
  int in_fd = -1, out_fd = -1;
  std::thread reader;
  std::mutex mu;
  std::deque<std::string> lines;

  bool start(const std::string& initial_model) {
    int p_in[2], p_out[2];
    if (pipe(p_in) != 0 || pipe(p_out) != 0) return false;
    pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
      dup2(p_in[0], STDIN_FILENO);
      dup2(p_out[1], STDOUT_FILENO);
      close(p_in[0]); close(p_in[1]); close(p_out[0]); close(p_out[1]);
      std::vector<char*> argv = {const_cast<char*>("./sigmapulsar"), const_cast<char*>("--pipe")};
      if (!initial_model.empty()) {
        argv.push_back(const_cast<char*>("--model"));
        argv.push_back(const_cast<char*>(initial_model.c_str()));
      }
      argv.push_back(nullptr);
      execv("./sigmapulsar", argv.data());
      _exit(127);
    }
    close(p_in[0]); close(p_out[1]);
    in_fd = p_in[1]; out_fd = p_out[0];
    reader = std::thread([this]() {
      std::string buf; char tmp[1024]; ssize_t n;
      while ((n = read(out_fd, tmp, sizeof(tmp))) > 0) {
        buf.append(tmp, static_cast<size_t>(n));
        for (size_t pos; (pos = buf.find('\n')) != std::string::npos;) {
          std::lock_guard<std::mutex> lk(mu);
          lines.push_back(buf.substr(0, pos));
          buf.erase(0, pos + 1);
        }
      }
      std::lock_guard<std::mutex> lk(mu);
      lines.push_back("__EOF__");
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

  void stop() {
    if (in_fd >= 0) { send(":quit"); close(in_fd); in_fd = -1; }
    if (pid > 0) { waitpid(pid, nullptr, 0); pid = -1; }
    if (out_fd >= 0) { close(out_fd); out_fd = -1; }
    if (reader.joinable()) reader.join();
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

static void apply_theme() {
  ImGuiStyle& st = ImGui::GetStyle();
  st.WindowRounding = 0.0f; st.ChildRounding = st.FrameRounding = st.PopupRounding = 6.0f;
  st.GrabRounding = st.ScrollbarRounding = 6.0f;
  st.WindowPadding = ImVec2(14, 14); st.FramePadding = ImVec2(10, 7); st.ItemSpacing = ImVec2(8, 8);
  st.WindowBorderSize = 0.0f; st.ChildBorderSize = 1.0f; st.FrameBorderSize = 0.0f;
  auto* c = st.Colors;
  c[ImGuiCol_WindowBg]         = ImVec4(0.078f, 0.078f, 0.086f, 1.0f);
  c[ImGuiCol_ChildBg]          = ImVec4(0.110f, 0.110f, 0.125f, 1.0f);
  c[ImGuiCol_PopupBg]          = ImVec4(0.110f, 0.110f, 0.125f, 1.0f);
  c[ImGuiCol_Border]           = ImVec4(0.175f, 0.175f, 0.205f, 1.0f);
  c[ImGuiCol_FrameBg]          = ImVec4(0.149f, 0.149f, 0.173f, 1.0f);
  c[ImGuiCol_FrameBgHovered]   = ImVec4(0.192f, 0.192f, 0.224f, 1.0f);
  c[ImGuiCol_FrameBgActive]    = ImVec4(0.225f, 0.225f, 0.265f, 1.0f);
  c[ImGuiCol_Button]           = ImVec4(0.165f, 0.165f, 0.196f, 1.0f);
  c[ImGuiCol_ButtonHovered]    = ImVec4(0.215f, 0.215f, 0.255f, 1.0f);
  c[ImGuiCol_ButtonActive]     = ImVec4(0.260f, 0.260f, 0.310f, 1.0f);
  c[ImGuiCol_Header]           = ImVec4(0.149f, 0.149f, 0.173f, 1.0f);
  c[ImGuiCol_HeaderHovered]    = ImVec4(0.196f, 0.196f, 0.231f, 1.0f);
  c[ImGuiCol_HeaderActive]     = ImVec4(0.235f, 0.235f, 0.278f, 1.0f);
  c[ImGuiCol_CheckMark]        = ImVec4(0.227f, 0.478f, 0.996f, 1.0f);
  c[ImGuiCol_SliderGrab]       = ImVec4(0.227f, 0.478f, 0.996f, 1.0f);
  c[ImGuiCol_SliderGrabActive] = ImVec4(0.320f, 0.560f, 1.000f, 1.0f);
  c[ImGuiCol_Text]             = ImVec4(0.925f, 0.925f, 0.940f, 1.0f);
  c[ImGuiCol_TextDisabled]     = ImVec4(0.540f, 0.540f, 0.580f, 1.0f);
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

int main() {
  mkdir("./cache", 0755);
  setenv("XDG_CACHE_HOME", "./cache", 1);
  setenv("__GL_SHADER_DISK_CACHE_PATH", "./cache", 1);
  std::signal(SIGINT, on_sig);
  std::signal(SIGTERM, on_sig);

  SDL_SetAppMetadata("sigmapulsar", nullptr, "com.sigmapulsar.ui");
  if (!SDL_Init(SDL_INIT_VIDEO)) { std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
  float main_scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
  SDL_Window* win = SDL_CreateWindow("sigmapulsar", (int)(1280 * main_scale), (int)(800 * main_scale),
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
    if (access(fp, R_OK) == 0) { io.Fonts->AddFontFromFileTTF(fp, 16.0f); break; }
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
  bool ready = false, busy = false, full_canvas = false, running = true;
  char prompt[4096] = "", neg[1024] = "", lora[512] = "", seed_buf[32] = "";
  std::string ref_path, status_msg = "Loading model...", last_err, time_path, time_str;
  int pending_jobs = 0;

  PipeWorker worker;
  auto recipes = load_recipes();
  int selected = recipes.empty() ? -1 : static_cast<int>(recipes.size()) - 1;
  for (size_t i = 0; selected >= 0 && i < presets.size(); ++i)
    if (presets[i].name == recipes[selected].model) model_idx = static_cast<int>(i);
  worker.start(presets.empty() ? "" : presets[model_idx].name);
  TexCache cache{ren};
  PickerState picker;
  float sidebar_w = 340.0f;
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
    if (!ready || busy || !prompt[0]) return;
    std::string p(prompt);
    for (char& ch : p) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    if (p.find_first_not_of(' ') == std::string::npos) return;
    width = std::clamp((width / 64) * 64, 64, 2048);
    height = std::clamp((height / 64) * 64, 64, 2048);
    steps = std::clamp(steps, 1, 100);
    cfg = std::clamp(cfg, 0.0f, 30.0f);
    batch_n = std::clamp(batch_n, 1, 16);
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
    worker.send(p);
    busy = true; pending_jobs = batch_n; last_err.clear(); status_msg = "Generating...";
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
        if (ev.type == SDL_EVENT_KEY_DOWN && !io.WantTextInput && ev.key.key == SDLK_TAB && !ev.key.repeat)
          full_canvas = !full_canvas;
      } while (SDL_PollEvent(&ev));
    }
    {
      std::lock_guard<std::mutex> lk(picker.mu);
      if (!picker.pending.empty()) { ref_path = std::move(picker.pending); picker.pending.clear(); }
    }
    for (const auto& line : worker.poll()) {
      if (line == "READY") { ready = true; status_msg.clear(); }
      else if (line.rfind("OK\t", 0) == 0) {
        recipes = load_recipes();
        if (!recipes.empty()) selected = static_cast<int>(recipes.size()) - 1;
        if (--pending_jobs <= 0) { busy = false; pending_jobs = 0; status_msg.clear(); }
      } else if (line.rfind("ERR", 0) == 0) {
        last_err = line; busy = false; pending_jobs = 0; status_msg.clear();
      } else if (line == "__EOF__") {
        if (running && !g_quit) last_err = "ERR worker exited unexpectedly";
        busy = false; ready = false;
      }
    }

    if (float s = SDL_GetWindowDisplayScale(win) / SDL_GetWindowPixelDensity(win); s > 0.0f && s != ui_scale) {
      ImGui::GetStyle().ScaleAllSizes(s / ui_scale);
      ImGui::GetStyle().FontScaleDpi = ui_scale = s;
    }
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##root", nullptr,
      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus);

    const Recipe* cur = (selected >= 0 && selected < static_cast<int>(recipes.size())) ? &recipes[selected] : nullptr;
    if (cur && cur->path != time_path) { time_path = cur->path; time_str = recipe_time(*cur); }
    if (!full_canvas) {
      sidebar_w = std::clamp(sidebar_w, 260.0f, std::max(260.0f, io.DisplaySize.x * 0.55f));
      ImGui::BeginChild("##sidebar", ImVec2(sidebar_w, 0), ImGuiChildFlags_Borders);
      ImGui::TextDisabled("MODEL");
      ImGui::SetNextItemWidth(-1);
      const char* cur_m = presets.empty() ? "default" : presets[model_idx].name.c_str();
      if (ImGui::BeginCombo("##model", cur_m)) {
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

      ImGui::Spacing();
      ImGui::TextDisabled("PROMPT  (Ctrl+Enter)");
      ImGui::InputTextMultiline("##prompt", prompt, sizeof(prompt), ImVec2(-1, 120), ImGuiInputTextFlags_WordWrap);
      if (ImGui::IsItemFocused() && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Enter)) trigger_generate();

      ImGui::Spacing();
      ImGui::TextDisabled("REFERENCE");
      if (!ref_path.empty()) {
        if (TexEntry* te = cache.get(ref_path)) {
          ImGui::Image(reinterpret_cast<ImTextureID>(te->tex), ImVec2(44, 44));
          ImGui::SameLine();
        }
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(fs::path(ref_path).filename().string().c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::SmallButton("Clear")) ref_path.clear();
        ImGui::EndGroup();
      }
      float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
      ImGui::BeginDisabled(!cur);
      if (ImGui::Button("Use Current", ImVec2(half, 0))) ref_path = cur->path;
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("File", ImVec2(-1, 0))) {
        std::string def = fs::exists("out") ? fs::absolute("out").string() : "";
        SDL_ShowOpenFileDialog(on_file_picked, &picker, win, img_filters, 1, def.empty() ? nullptr : def.c_str(), false);
      }
      if (seed_buf[0]) {
        ImGui::TextColored(ImVec4(0.55f, 0.74f, 1.0f, 1.0f), "Seed %s", seed_buf); ImGui::SameLine();
        if (ImGui::SmallButton("x##clrseed")) seed_buf[0] = '\0'; }

      ImGui::Spacing();
      ImGui::BeginDisabled(!ready || busy || !prompt[0]);
      ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.227f, 0.478f, 0.996f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.300f, 0.540f, 1.000f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.180f, 0.410f, 0.900f, 1.0f));
      if (ImGui::Button(!ready ? "Loading model..." : (busy ? (ref_path.empty() ? "Generating..." : "Editing...")
                                                   : (ref_path.empty() ? "Generate" : "Edit")), ImVec2(-1, 38)))
        trigger_generate();
      ImGui::PopStyleColor(3);
      ImGui::EndDisabled();

      std::string locks;
      auto add_lock = [&](const std::string& s) { if (!locks.empty()) locks += "  ·  "; locks += s; };
      if (neg[0]) add_lock("neg");
      if (batch_n > 1) add_lock("n " + std::to_string(batch_n));
      if (lora[0]) add_lock("lora");
      if (!locks.empty()) ImGui::TextColored(ImVec4(0.55f, 0.74f, 1.0f, 1.0f), "%s", locks.c_str());

      ImGui::Spacing();
      if (ImGui::CollapsingHeader("Tuning")) {
        float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        if (ImGui::Button("1:1", ImVec2(bw, 0)))  { width = 512;  height = 512;  } ImGui::SameLine();
        if (ImGui::Button("16:9", ImVec2(bw, 0))) { width = 1024; height = 576;  } ImGui::SameLine();
        if (ImGui::Button("9:16", ImVec2(-1, 0))) { width = 576;  height = 1024; }
        if (ImGui::BeginTable("##tuning", 2, ImGuiTableFlags_SizingStretchProp)) {
          ImGui::TableSetupColumn("l", ImGuiTableColumnFlags_WidthFixed);
          ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
          auto row = [](const char* label) {
            ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(label);
            ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-1);
          };
          row("Width");    ImGui::InputInt("##w", &width, 64, 128);
          row("Height");   ImGui::InputInt("##h", &height, 64, 128);
          row("Steps");    ImGui::InputInt("##steps", &steps, 1, 4);
          row("CFG");      ImGui::InputFloat("##cfg", &cfg, 0.5f, 1.0f, "%.1f");
          row("Seed");     ImGui::InputTextWithHint("##seed", "Random seed", seed_buf, sizeof(seed_buf), ImGuiInputTextFlags_CharsDecimal);
          row("Batch");    ImGui::SliderInt("##batch", &batch_n, 1, 16);
          row("Negative"); ImGui::InputTextWithHint("##neg", "Optional", neg, sizeof(neg));
          row("LoRA");     ImGui::InputTextWithHint("##lora", "name[:weight]", lora, sizeof(lora));
          ImGui::EndTable();
        }
      }
      if (!last_err.empty()) { ImGui::Spacing(); ImGui::TextColored(ImVec4(0.98f, 0.45f, 0.45f, 1.0f), "%s", last_err.c_str()); }
      else if (!status_msg.empty()) { ImGui::Spacing(); ImGui::TextDisabled("%s", status_msg.c_str()); }
      ImGui::EndChild();
      ImGui::SameLine(0, 0);
      ImGui::InvisibleButton("##splitter", ImVec2(6.0f, -1.0f));
      if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2((a.x + b.x) * 0.5f, a.y), ImVec2((a.x + b.x) * 0.5f, b.y),
                                            ImGui::GetColorU32(ImGuiCol_SeparatorHovered), 2.0f);
      }
      if (ImGui::IsItemActive()) sidebar_w += io.MouseDelta.x;
      ImGui::SameLine(0, 0);
    }

    ImGui::BeginGroup();
    if (!full_canvas) {
      if (cur) {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("#%s  ·  %s  ·  %dx%d  · ", cur->id.c_str(), cur->model.c_str(), cur->w, cur->h); ImGui::SameLine(0, 0);
        char sl[40]; std::snprintf(sl, sizeof(sl), "seed %lld", cur->seed);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.74f, 1.0f, 1.0f));
        if (ImGui::Button(sl)) std::snprintf(seed_buf, sizeof(seed_buf), "%lld", cur->seed);
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to lock seed");
        ImGui::SameLine(0, 0); ImGui::Text(" ·  %.2fs", cur->ms / 1000.0);
        if (!time_str.empty()) { ImGui::SameLine(0, 0); ImGui::Text("  ·  %s", time_str.c_str()); }
        const ImGuiStyle& st = ImGui::GetStyle();
        float rx = ImGui::GetWindowContentRegionMax().x - (ImGui::CalcTextSize("Load Recipe").x +
                   ImGui::CalcTextSize("Use as Ref").x + st.FramePadding.x * 4.0f + st.ItemSpacing.x);
        ImGui::SameLine(rx > ImGui::GetCursorPosX() ? rx : 0.0f);
        if (ImGui::Button("Load Recipe")) apply_recipe(*cur);
        ImGui::SameLine();
        if (ImGui::Button("Use as Ref")) ref_path = cur->path;
      } else {
        ImGui::TextDisabled("No images yet — enter a prompt and press Generate (Tab = full canvas)");
      }
    }

    const ImGuiStyle& sty = ImGui::GetStyle();
    float foot_h = 0.0f;
    if (!full_canvas && cur) {
      float copy_w = ImGui::CalcTextSize("Load").x + ImGui::CalcTextSize("Copy").x + sty.FramePadding.x * 4.0f + sty.ItemSpacing.x * 2.0f;
      float text_h = ImGui::CalcTextSize(cur->prompt.c_str(), nullptr, false, ImGui::GetContentRegionAvail().x - copy_w - sty.WindowPadding.x * 2.0f).y;
      foot_h = std::clamp(text_h, ImGui::GetTextLineHeight(), ImGui::GetTextLineHeight() * 3.0f) + sty.WindowPadding.y * 2.0f;
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.055f, 0.063f, 1.0f));
    float strip_h = 76.0f + sty.FramePadding.y * 2.0f + sty.WindowPadding.y * 2.0f + sty.ScrollbarSize + sty.ItemSpacing.y;
    ImGui::BeginChild("##canvas", ImVec2(0, full_canvas ? 0.0f : -strip_h - (foot_h > 0.0f ? foot_h + sty.ItemSpacing.y : 0.0f)), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);
    if (ImGui::IsWindowHovered()) {
      if (io.MouseWheel != 0.0f) zoom = std::clamp(zoom * (io.MouseWheel > 0 ? 1.12f : 0.89f), 0.5f, 4.0f);
      if (ImGui::IsMouseDoubleClicked(0)) zoom = 1.0f;
    }
    if (cur) {
      if (TexEntry* te = cache.get(cur->path)) {
        ImVec2 avail = ImGui::GetContentRegionAvail();
        float scale = std::min(avail.x / te->w, avail.y / te->h) * zoom;
        ImVec2 sz(te->w * scale, te->h * scale);
        ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + std::max(0.0f, (avail.x - sz.x) * 0.5f),
                                   ImGui::GetCursorPosY() + std::max(0.0f, (avail.y - sz.y) * 0.5f)));
        ImGui::Image(reinterpret_cast<ImTextureID>(te->tex), sz);
      }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    if (foot_h > 0.0f) {
      ImGui::BeginChild("##curprompt", ImVec2(0, foot_h), ImGuiChildFlags_Borders);
      float copy_w = ImGui::CalcTextSize("Load").x + ImGui::CalcTextSize("Copy").x + sty.FramePadding.x * 4.0f + sty.ItemSpacing.x, x0 = ImGui::GetCursorPosX(), y0 = ImGui::GetCursorPosY();
      float avail_w = ImGui::GetContentRegionAvail().x;
      ImGui::PushTextWrapPos(x0 + avail_w - copy_w - sty.ItemSpacing.x);
      ImGui::TextUnformatted(cur->prompt.c_str());
      ImGui::PopTextWrapPos();
      ImGui::SameLine();
      ImGui::SetCursorPos(ImVec2(x0 + avail_w - copy_w, y0));
      if (ImGui::SmallButton("Load")) apply_recipe(*cur, false);
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load model, prompt, and tuning into sidebar");
      ImGui::SameLine();
      if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText(cur->prompt.c_str());
      ImGui::EndChild();
    }

    if (!full_canvas) {
      ImGui::BeginChild("##strip", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
      for (int i = static_cast<int>(recipes.size()) - 1; i >= 0; --i) {
        const auto& r = recipes[i];
        ImGui::PushID(i);
        ImVec2 pos = ImGui::GetCursorScreenPos(), tsz(76, 76);
        bool vis = ImGui::IsRectVisible(pos, ImVec2(pos.x + tsz.x, pos.y + tsz.y));
        bool is_sel = (i == selected);
        if (is_sel) {
          ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
          ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.227f, 0.478f, 0.996f, 1.0f));
        }
        TexEntry* te = vis ? cache.get(r.path) : nullptr;
        bool clicked = te ? ImGui::ImageButton("##th", reinterpret_cast<ImTextureID>(te->tex), tsz)
                          : ImGui::Button(r.id.c_str(), tsz);
        if (clicked) { selected = i; zoom = 1.0f; }
        if (is_sel) { ImGui::PopStyleColor(); ImGui::PopStyleVar(); }
        if (ImGui::BeginPopupContextItem()) {
          if (ImGui::MenuItem("Use as Ref")) ref_path = r.path;
          if (ImGui::MenuItem("Load Recipe")) apply_recipe(r);
          ImGui::EndPopup();
        } else if (ImGui::IsItemHovered())
          ImGui::SetTooltip("#%s (%s)\n%.80s", r.id.c_str(), r.model.c_str(), r.prompt.c_str());
        ImGui::PopID();
        if (i > 0) ImGui::SameLine();
      }
      ImGui::EndChild();
    }
    ImGui::EndGroup();
    ImGui::End();

    ImGui::Render();
    SDL_SetRenderScale(ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(ren, 20, 20, 22, 255);
    SDL_RenderClear(ren);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), ren);
    SDL_RenderPresent(ren);
  }

  worker.stop();
  cache.clear();
  ImGui_ImplSDLRenderer3_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
