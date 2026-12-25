![Creating the @sigmapulsar profile image locally with SigmaPulsar 0.0.1 (Omega 1.6.0) and FLUX.3 Klein.](docs/hero.png)

*Creating the @sigmapulsar profile image locally with SigmaPulsar 0.0.1 (Omega 1.6.0) and FLUX.3 Klein.*

# SigmaPulsar

**SigmaPulsar** is a minimal, self-contained local image studio for Linux, with a terminal CLI and an optional SDL3/Dear ImGui desktop UI. Its core is a single Pure-Omega static x86-64 binary (`3,975` lines, `107,302` bytes — no Python, libc, `.sh` scripts, or dotfiles) talking to a warm-VRAM [`stable-diffusion.cpp`](https://github.com/leejet/stable-diffusion.cpp/tree/d47b15f) GPU worker (or an optional Pure-Omega CPU worker) over plain stdin/stdout pipes. It generates and edits images 100% offline under SRCL-1.3 — zero API calls, zero telemetry, zero network sockets — with inline previews in Konsole, Kitty, Ghostty, or WezTerm, or in `./sigmapulsar-ui`.

Pinned stack:

- **Pure Omega `v1.7.1`** (`omc-x86_64`, Drake Stapleton's [`drakestapleton/omega-mv` v1.7.1](https://github.com/drakestapleton/omega-mv/tree/v1.7.1)), SHA-256 `c2db71f522477acf74676f40faa5de0cbe5685d1ae04f320242001545368445b`
- **[`stable-diffusion.cpp`](https://github.com/leejet/stable-diffusion.cpp/tree/d47b15f) commit `d47b15f`**, built with Vulkan and linked statically into `bin/sd-worker`
- **Models:** FLUX.3 Image Klein (`flux3-image-klein-Q8_0.gguf` + `Qwen3VL-4B-Instruct-Q4_K_M.gguf` + `flux2-vae.safetensors`) and SDXL Turbo 1.0 fp16 (`sd_xl_turbo_1.0_fp16.safetensors`)

[Quick Start](#quick-start) · [Showcase](#showcase) · [How it works](#how-it-works-in-3-ideas) · [Benchmarks](#benchmarks) · [Models & presets](#models-and-presets) · [Usage](#usage) · [Build](#build) · [Honest scope](#honest-scope-what-is-not-done-yet)

## Quick Start

Run from the studio folder, after [building](#build) and adding [models](#models-and-presets).

```bash
./sigmapulsar --model sdxl-turbo "a lighthouse on a rocky coast at dusk"
./sigmapulsar --model flux3-klein --size 1024x576
```

Then, inside the interactive session:

```
:edit out/0001.png make the sky purple
```

## Showcase

Two text-to-image renders made locally with SigmaPulsar. Settings and prompts are from their `recipes.tsv` rows.

| Red fox in snow | Sailboat at sunset |
|---|---|
| ![A red fox in snow](docs/showcase-fox.png) | ![A sailboat at sunset](docs/showcase-sailboat.png) |
| FLUX.3 Klein · 512×512 · 16 steps · cfg 1.0 · seed 42 · 1555 ms (1.56 s) | FLUX.3 Klein · 512×512 · 16 steps · cfg 1.0 · seed 42 · 1653 ms (1.65 s) |
| Prompt: `a red fox in snow` | Prompt: `a sailboat at sunset` |

## How it works in 3 ideas

1. **Pure-Omega static ELF CLI.** The `src/*.om` modules are compiled with Drake Stapleton's [`omega-mv` v1.7.1](https://github.com/drakestapleton/omega-mv/tree/v1.7.1) into one static x86-64 Linux binary.
2. **Warm-VRAM `sd-worker` over plain pipes.** The CLI starts `./bin/sd-worker` once and talks to it over stdin/stdout. The model stays loaded in VRAM between prompts. There are no HTTP ports and no background daemons; `:q` stops the worker and frees VRAM immediately.
3. **One self-contained folder.** Code, worker, models, images, and the `recipes.tsv` ledger live in one folder.

## Benchmarks

Measured on a 24 GB Vulkan GPU with `stable-diffusion.cpp` commit `d47b15f`. "Warm" is the time for an image after the model is loaded; "cold" includes starting the worker and loading the model.

| Model | Mode | Resolution | Steps | Time |
|---|---|---|---:|---:|
| SDXL Turbo fp16 | text-to-image | 512×512 | 4 | `0.44–0.47 s` warm / `2.45 s` cold |
| FLUX.3 Image Klein Q8_0 | text-to-image | 512×512 | 16 | `1.55–1.65 s` warm |
| FLUX.3 Image Klein Q8_0 | `:edit` | 1024×576 | 16 | `6.09 s` warm |
| FLUX.3 Image Klein Q8_0 | one-shot `--ref` | 1024×576 | 16 | `8.66 s` |
| FLUX.3 Image Klein Q8_0 | `:edit`, cold | 1024×576 | 16 | `32.90 s` (incl. `13.14 s` VAE upload) |

Footprint: `src/*.om` (`3,975` lines) compiles to a `107,302`-byte static x86-64 ELF; `worker/sd_worker.cpp` is `284` lines.

## Models and presets

`--model` accepts a single-file checkpoint or a `.tsv` preset.

- A bare name `<name>` loads `models/<name>.tsv` if it exists, otherwise `models/<name>`.
- A value ending in `.tsv` is loaded as a preset; a value containing `/` is used as given.
- The default is SDXL Turbo 1.0 fp16, `models/sd_xl_turbo_1.0_fp16.safetensors`.

A preset is a list of `key<TAB>value` lines. Path keys: `model`, `diffusion`, `llm`, `llm_vision`, `clip_l`, `clip_g`, `t5xxl`, `vae`, `taesd`. Optional defaults: `steps`, `cfg`, `sampler` (default `euler_a`). `--steps` and `--cfg` override preset defaults.

`models/sdxl-turbo.tsv` (SDXL Turbo 1.0 fp16):

```
model	models/sd_xl_turbo_1.0_fp16.safetensors
steps	4
cfg	1.0
sampler	euler_a
```

`models/flux3-klein.tsv` (FLUX.3 Image Klein Q8_0 + Qwen3-VL-4B text encoder + FLUX.2 VAE):

```
diffusion	models/diffusion/flux3-image-klein-Q8_0.gguf
llm	models/llm/Qwen3VL-4B-Instruct-Q4_K_M.gguf
vae	models/vae/flux2-vae.safetensors
steps	16
cfg	1.0
sampler	euler
```

FLUX.3 Klein weights:

- [Black Forest Labs FLUX.3 Image Klein](https://huggingface.co/black-forest-labs/flux-3-image-klein)
- FLUX.3 Klein GGUF: [`flux3-image-klein-Q8_0.gguf`](https://huggingface.co/leejet/flux-3-image-klein-GGUF) → `models/diffusion/`
- Text encoder: [`Qwen3VL-4B-Instruct-Q4_K_M.gguf`](https://huggingface.co/Qwen/Qwen3-VL-4B-Instruct-GGUF) → `models/llm/`
- VAE: [`flux2-vae.safetensors`](https://huggingface.co/Comfy-Org/Flux-2-Klein-4B) → `models/vae/`

## Usage

```
Usage: ./sigmapulsar [--model <name-or-path>] [--worker <path>] [--cfg <float>] [--size WxH] [--steps N] [--seed N] [--n N] [--neg <text>] [--lora <name[:weight]>] [--ref <image>] ["<prompt>"]
```

With a prompt, SigmaPulsar makes one image, prints `out/NNNN.png (X.XXs)`, and exits `0`. Without a prompt, it starts interactive mode. An invalid option or value prints an error and exits `1`.

| Option | Meaning |
|---|---|
| `--model <name-or-path>` | Checkpoint or preset (see [Models and presets](#models-and-presets)). |
| `--worker <path>` | Override the worker binary path. When omitted, SigmaPulsar uses `./bin/sd-worker` if executable, otherwise falls back to `./bin/omega-sd-worker`. |
| `--size WxH` | Width and height, each 64 to 2048 and a multiple of 64 (default `512x512`). |
| `--steps N` | Sampling steps, 1 to 100 (default `4`, or the preset default). |
| `--cfg <float>` | Guidance scale, 0.0 to 30.0 (default `1.0`, or the preset default). |
| `--seed N` | Fixed seed, 0 to 2147483647. Without it, each image gets a new random seed from `/dev/urandom`. |
| `--n N` | Images per prompt, 1 to 16 (default `1`; sequential seeds if `--seed` is set). |
| `--neg <text>` | Negative prompt (takes effect when `--cfg` > `1.0`). |
| `--lora <name[:weight]>` | Apply one LoRA (weight defaults to `1.0`). A bare name loads `models/lora/<name>`, trying `.safetensors` then `.gguf` if needed; a path with `/` is used as given. |
| `--ref <image>` | One-shot only: edit this image, with the prompt as the instruction. Needs a model with native image editing, such as FLUX.3 Klein. In interactive mode use `:edit`. |
| `--pipe` | Machine-readable stdin/stdout mode used by `./sigmapulsar-ui` (`READY`, `OK\t<id>\t<path>\t<ms>\t<seed>`, `ERR <msg>`). |

Interactive mode prints one hint line, then a status bar and a `> ` prompt before each input:

`type a prompt, or :size :steps :cfg :seed :n :neg :lora :model :edit :replay :history :open :help :q`, then e.g. `sigmapulsar · flux3-klein · 1024x576 · 16 steps · cfg 1.0 · seed random` above each `> `.

Empty lines are ignored. `quit`, `exit`, or Ctrl+D ends the session. Each success prints `  out/NNNN.png (X.XXs · seed N)`, followed by an inline preview when the terminal supports it. A line starting with `:` is a command:

| Command | Effect |
|---|---|
| `:size WxH` | Change the size (same rules as `--size`). |
| `:steps N` | Change the steps (1 to 100). |
| `:cfg F` | Change the cfg (same rules as `--cfg`). |
| `:seed N` / `:seed random` | Lock a seed, or go back to a new random seed per image. |
| `:n N` | Images per prompt (1 to 16; sequential seeds if locked). |
| `:neg [text]` | Set negative prompt (omit text to clear; takes effect when `cfg` > `1.0`). |
| `:lora [name[:weight]]` | Set the LoRA (same lookup as `--lora`); omit the name to clear it. `:replay` restores it. |
| `:model <name-or-path>` | Switch model or preset. An invalid model is rejected and the current warm worker stays loaded. |
| `:edit <path\|last> <instruction>` | Edit an image with the current model. `last` is the last image made in this session. |
| `:replay <id>` | Re-run a recipe from `recipes.tsv` with its exact settings (model, size, steps, cfg, seed, ref, prompt). |
| `:history` | Show the last 10 rows of `recipes.tsv`. |
| `:open` | Open the last image in the desktop viewer with `xdg-open`. |
| `:help` | List these commands. |
| `:quit` / `:q` | Unload the model and exit. |

## Build

Neither worker is needed to **build** `./sigmapulsar` or `./sigmapulsar-ui`. You only need **one** worker in `bin/` at runtime (`bin/sd-worker` for GPU, `bin/omega-sd-worker` for CPU, or both with `--worker <path>`). Keep upstream clones and CMake build directories outside `sigmapulsar/` if you want the studio folder clean.

### 1. Core CLI (`./sigmapulsar`)

Compile with Pure Omega `v1.7.1` (`omc-x86_64` from [`drakestapleton/omega-mv` v1.7.1](https://github.com/drakestapleton/omega-mv/releases/tag/v1.7.1)):

```bash
git clone https://github.com/sigmapulsar/sigmapulsar.git && cd sigmapulsar
curl -fsSLO https://github.com/drakestapleton/omega-mv/releases/download/v1.7.1/omc-x86_64
echo "c2db71f522477acf74676f40faa5de0cbe5685d1ae04f320242001545368445b  omc-x86_64" | sha256sum -c
chmod +x omc-x86_64
make OMC=./omc-x86_64
```

### 2. Runtime worker (pick GPU, CPU, or both)

**Option A — GPU worker (`bin/sd-worker`, recommended):** Vulkan `stable-diffusion.cpp` (`d47b15f`), statically linked. Supports FLUX.3 Klein, SDXL Turbo, `--ref`/`:edit`, `--neg`, and `--lora`.

```bash
sudo pacman -S --needed cmake gcc vulkan-headers vulkan-icd-loader shaderc
git clone --recursive https://github.com/leejet/stable-diffusion.cpp.git ../stable-diffusion.cpp
git -C ../stable-diffusion.cpp checkout d47b15f && git -C ../stable-diffusion.cpp submodule update --init --recursive
cmake -S ../stable-diffusion.cpp -B ../sd-cpp-build -DSD_VULKAN=ON -DCMAKE_BUILD_TYPE=Release
cmake --build ../sd-cpp-build -j
cmake -S worker -B ../sd-worker-build -DSD_CPP_ROOT="$PWD/../stable-diffusion.cpp" -DSD_CPP_BUILD="$PWD/../sd-cpp-build" -DCMAKE_BUILD_TYPE=Release
cmake --build ../sd-worker-build -j
mkdir -p bin && cp ../sd-worker-build/sd-worker bin/sd-worker
```

**Option B — CPU-only worker (`bin/omega-sd-worker`, zero C++/Vulkan):** Pure-Omega SDXL Turbo text-to-image worker from [`drakestapleton/omega-mv` `main` (`apps/omega-diffusion`)](https://github.com/drakestapleton/omega-mv/tree/main/apps/omega-diffusion). Auto-selected when `bin/sd-worker` is absent, or forced via `--worker ./bin/omega-sd-worker`. Requires `models/clip_bpe.bin` (`195,832` B packed OpenAI CLIP BPE merge table) next to the SDXL Turbo checkpoint.

```bash
# Inside a checkout of drakestapleton/omega-mv (main, x86-64 Linux):
{ printf 'target x86linux\nom2\n'; grep -hv '^om2$' \
  apps/omega-diffusion/src/hot_bufs.om apps/omega-diffusion/src/png.om \
  apps/omega-diffusion/src/safetensors.om apps/omega-diffusion/src/vae_math.om \
  apps/omega-diffusion/src/bpe.om apps/omega-diffusion/src/clip.om \
  apps/omega-diffusion/src/clip_simd_x86.om apps/omega-diffusion/src/unet.om \
  apps/omega-diffusion/src/unet_simd_x86.om apps/omega-diffusion/src/vae.om \
  apps/omega-diffusion/src/vae_simd_x86.om apps/omega-diffusion/src/sampler.om \
  apps/omega-diffusion/src/worker.om; } > omega-sd-worker.om
omc < omega-sd-worker.om > ../sigmapulsar/bin/omega-sd-worker && chmod +x ../sigmapulsar/bin/omega-sd-worker
```

### 3. Optional Desktop UI (`./sigmapulsar-ui`)

Minimal SDL3 + Dear ImGui frontend talking to `./sigmapulsar --pipe` (zero browser, zero HTTP, zero `imgui.ini`, shaders cached in `./cache`):

```bash
sudo pacman -S --needed sdl3
git clone --depth 1 --branch v1.92.9b https://github.com/ocornut/imgui.git ../imgui
cmake -S ui -B ../sigmapulsar-ui-build -DCMAKE_BUILD_TYPE=Release -DIMGUI_ROOT="$PWD/../imgui" -DSD_CPP_ROOT="$PWD/../stable-diffusion.cpp"
cmake --build ../sigmapulsar-ui-build -j
cp ../sigmapulsar-ui-build/sigmapulsar-ui ./sigmapulsar-ui
./sigmapulsar-ui
```

Shortcuts: `Ctrl+Enter` generates, `Tab` toggles full-screen canvas, scroll zooms (`0.5x–4.0x`), double-click resets zoom, and dropping an image sets the reference.

![Desktop UI, default view, showing #0105, a red fox sitting in fresh snow](docs/ui-main.png)

| Desktop UI (Tuning expanded) | Desktop UI (full-screen canvas, Tab) |
|---|---|
| ![Desktop UI with the Tuning menu expanded](docs/ui-tuning.png) | ![Desktop UI in full-screen canvas mode](docs/ui-fullscreen.png) |

### Internals

```
sigmapulsar/
  Makefile              builds ./sigmapulsar from src/*.om
  src/*.om              Pure Omega CLI source modules
  worker/               sd_worker.cpp, CMakeLists.txt
  ui/                   sd_ui.cpp, CMakeLists.txt (optional SDL3 + Dear ImGui frontend)
  bin/sd-worker         static Vulkan worker (default when present)
  bin/omega-sd-worker   optional Pure-Omega CPU worker (fallback or via --worker)
  models/               checkpoints, .tsv presets, and diffusion/, llm/, vae/ for split models, lora/ for LoRAs
  out/                  generated PNG files (out/0001.png, …)
  cache/                local Vulkan shader cache
  recipes.tsv           one tab-separated row per successful run
  sigmapulsar           compiled CLI binary
  sigmapulsar-ui        optional compiled desktop UI binary
```

For each image, the CLI sends the worker one 9-column tab-separated line (or 11 columns when `--neg` or `--lora` is set; `sd-worker` accepts both):

```
out/<NNNN>.png	<width>	<height>	<steps>	<cfg>	<seed>	<sampler>	<ref_path>	<prompt>
out/<NNNN>.png	<width>	<height>	<steps>	<cfg>	<seed>	<sampler>	<ref_path>	<neg>	<prompt>	<lora>
```

`<ref_path>` is empty for text-to-image. The worker answers `OK` or `ERR <reason>`. Each successful run appends one 15-column row to `recipes.tsv` and `fsync`s it (`<model>` is the preset name without `.tsv`, or the checkpoint file name; unused fields are empty; `<ts>` is UTC ISO `YYYY-MM-DDTHH:MM:SSZ`):

```
<NNNN>	<model>	<width>	<height>	<steps>	<cfg>	<seed>	out/<NNNN>.png	<duration_ms>	<prompt>	<ref_path>	<sampler>	<neg>	<lora>	<ts>
```

## Honest scope: what is not done yet

- Linux x86-64 only (Vulkan GPU via `sd-worker`, or CPU-only SDXL Turbo via `omega-sd-worker`). No macOS or Windows builds.
- `sd-worker` is a 284-line C++ wrapper around `stable-diffusion.cpp`, not pure-Omega GPU kernels.
- A cold FLUX.3 Klein start takes about 15.5 s; about 13.1 s of that is the FLUX.2 VAE upload on Vulkan.

## License

SigmaPulsar is licensed under the Sovereign Resource Commons License 1.3 (`LicenseRef-SRCL-1.3`). See [LICENSE](LICENSE).

`stable-diffusion.cpp` and Dear ImGui are MIT licensed; SDL3 is zlib licensed. The optional `omega-sd-worker` in `drakestapleton/omega-mv` (`apps/omega-diffusion`) is also licensed under `LicenseRef-SRCL-1.3`. Downloaded model weights are governed by each model's own license.
