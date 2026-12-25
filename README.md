# SigmaPulsar

Local AI image generation studio. Fast, private, offline generation and editing on Linux. No node graphs, no config or UI maze — no runtime, containers, or web server needed. Open source, self-contained, zero telemetry, zero ads. Licensed under SRCL-1.3.

![SigmaPulsar desktop UI](docs/ui-main.png)

![SigmaPulsar Options panel](docs/ui-options.png)

- **Pure-Omega Linux x86-64 CLI and native Wayland desktop UI** (`src/*.om`, `src/img/`, `src/ui/` via [`omega-mv` v1.7.2](https://github.com/drakestapleton/omega-mv/tree/v1.7.2)) — zero SDL3, Dear ImGui, or OpenGL runtime dependencies, no `.sh` scripts or dotfiles.
- **Warm-VRAM [`stable-diffusion.cpp`](https://github.com/leejet/stable-diffusion.cpp/tree/d47b15f) GPU worker** (or optional Pure-Omega CPU worker) over plain stdin/stdout pipes — zero HTTP ports, zero daemons, instant VRAM release on exit.
- **Self-contained** — models, outputs, and `recipes.tsv` stay together with no dotfiles or scattered state.

## Download (Linux x86-64)

Get `sigmapulsar-0.4.0-linux-x86_64.tar.gz` from [GitHub Releases](https://github.com/sigmapulsar/sigmapulsar/releases/latest), then:

```bash
tar -xzf sigmapulsar-0.4.0-linux-x86_64.tar.gz
cd sigmapulsar
```

Requires Linux x86-64, glibc 2.35+, an x86-64-v2+ CPU, a Vulkan driver, and `libgomp`; `./sigmapulsar-ui` also needs a Wayland session. No compiling needed; add [models](#models) and run.

**Verified**

| | Tested |
|---|---|
| Distros | Arch Linux (live Vulkan GPU, UI, and editing); Rocky Linux 9 and Debian 12 (clean-container CLI and offscreen UI) |
| Models | `flux3-klein` (txt2img, `--ref`, masked edits, up to `3072×3072` / `3840×2176`); `sdxl-turbo` (txt2img, fast 4-step) |

## Quick Start

Run from the studio folder, after [downloading](#download-linux-x86-64) or [building](#build-from-source) and adding [models](#models).

```bash
./sigmapulsar-ui                                          # desktop UI
./sigmapulsar --model sdxl-turbo "a lighthouse on a rocky coast at dusk"   # one-shot
./sigmapulsar --model flux3-klein --size 1024x576          # interactive session
:edit out/0001.png make the sky purple                    # inside the interactive session
```

## Samples

Generated locally with `flux3-klein` (exact prompts and parameters below):

![GT endurance race car in pouring rain (1600x896, flux3-klein)](docs/sample-0113.webp)

> `flux3-klein` · `1600×896` · `24 steps` · `cfg 1.0` · `seed 720368322`
>
> `dramatic low-angle motorsport photography of a carbon-black and silver GT endurance race car tearing through pouring rain on a wet circuit at twilight, massive rooster-tail water spray exploding off slick tires, blazing yellow LED headlights cutting through rain mist, glowing red-hot brake discs, drenched asphalt reflecting trackside floodlights, crisp panning motion blur, 70mm telephoto lens, no text`

![Rocket booster descending at golden sunrise (1600x896, flux3-klein)](docs/sample-0119.webp)

> `flux3-klein` · `1600×896` · `24 steps` · `cfg 1.0` · `seed 298426078`
>
> `dramatic aerospace photography of a tall scorched stainless-steel rocket booster descending vertically on a bright orange-blue hover-slam engine flame through coastal morning fog toward a towering steel catch tower at golden sunrise, warm low sunlight piercing misty air, crisp metallic soot texture and grid fins, 200mm telephoto compression, authentic documentary clarity, no text or logos`

![Christmas Eve watercolor storybook illustration (1024x576, flux3-klein)](docs/sample-0089.webp)

> `flux3-klein` · `1024×576` · `16 steps` · `cfg 1.0` · `seed 566351697`
>
> `minimal watercolor and delicate ink storybook illustration of Christmas Eve in Bethlehem, loose velvety washes of deep midnight blue and subtle cyan-violet starlight across a vast quiet sky, a radiant Star of Bethlehem glowing brightly at top center with a gentle beam falling onto a tiny humble stone stable and glowing manger on a curved olive hillside, two simple sheep resting nearby, soft textured watercolor paper, light minimal linework, poetic and serene, no text`

![Futuristic sunlit megacity promenade with humanoid companion robot (1920x1088, flux3-klein)](docs/sample-0127.webp)

> `flux3-klein` · `1920×1088` · `28 steps` · `cfg 1.0` · `seed 319845656`
>
> `35mm Leica candid documentary street photography on a sunlit multi-level futuristic megacity promenade in bright golden-morning light, a smiling young woman in structured sand-and-graphite futuristic street fashion walking casually beside a sleek articulated white-ceramic and brushed-titanium humanoid companion robot with warm amber optical sensors, other stylish pedestrians strolling past cantilevered glass skywalks, colossal terraced megastructures rising into a pale blue sky, and silent streamlined maglev pods gliding overhead, crisp natural sunlight reflecting off brushed metal and glass, real skin pores and fabric weave, shallow depth of field, authentic 35mm film grain, no text or floating holograms`

## Benchmarks

Measured on a 24 GB Vulkan GPU with `stable-diffusion.cpp` commit `d47b15f`. "Warm" is the time for an image after the model is loaded; "cold" includes starting the worker and loading the model.

| Model | Mode | Resolution | Steps | Time |
|---|---|---|---:|---:|
| SDXL Turbo fp16 | text-to-image | 512×512 | 4 | `0.44–0.47 s` warm / `2.45 s` cold |
| FLUX.3 Image Klein Q8_0 | text-to-image | 512×512 | 16 | `1.55–1.65 s` warm |
| FLUX.3 Image Klein Q8_0 | `:edit` | 1024×576 | 16 | `6.09 s` warm |
| FLUX.3 Image Klein Q8_0 | one-shot `--ref` | 1024×576 | 16 | `8.66 s` |
| FLUX.3 Image Klein Q8_0 | `:edit`, cold | 1024×576 | 16 | `32.90 s` (incl. `13.14 s` VAE upload) |

<details>
<summary>Build from source (Linux)</summary>

## Build from source

Neither worker is needed to build `./sigmapulsar` or `./sigmapulsar-ui`; at runtime you need **one** worker in `bin/`. Keep upstream clones and CMake build directories outside the studio folder.

```bash
git clone https://github.com/sigmapulsar/sigmapulsar.git && cd sigmapulsar
curl -fsSLO https://github.com/drakestapleton/omega-mv/releases/download/v1.7.2/omc-x86_64
echo "d9abdcb9d245702df554b9891edbf9ee2e499ba7ada171e67c4e0598546cb2db  omc-x86_64" | sha256sum -c
chmod +x omc-x86_64
make OMC=./omc-x86_64
```

**GPU worker `bin/sd-worker`** (recommended; FLUX.3 Klein, SDXL Turbo, `--ref`/`:edit`, `--neg`, `--lora`):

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

**CPU worker `bin/omega-sd-worker`** (optional, Pure-Omega SDXL Turbo text-to-image from [`omega-mv` `apps/omega-diffusion`](https://github.com/drakestapleton/omega-mv/tree/main/apps/omega-diffusion); used when `bin/sd-worker` is absent or via `--worker`): build it from an `omega-mv` checkout (commands in [Reference](#reference)). It needs `models/clip_bpe.bin` (packed OpenAI CLIP BPE merge table).

**Desktop UI `./sigmapulsar-ui`** (native Wayland): built by the same `make OMC=./omc-x86_64` command above; no SDL3 or Dear ImGui needed.

UI shortcuts: `Ctrl+L` or `/` focuses the prompt, `Ctrl+Enter` generates, `Ctrl+B` toggles `Options`, `Ctrl+E` toggles `Edit` (mask / reference image), `Tab` cycles `Options` fields when focused or toggles full-screen canvas elsewhere, hover-scroll / drag / type on dials (or `Up`/`Down`/`+`/`-` when focused), `Esc` closes one layer per press (popup, field edit, generation, mask, or `Options`), `Left`/`Right` browses the filmstrip, scroll zooms (`1x–8x`), drag pans when zoomed (middle-drag in Mask mode), `0` or double-click resets zoom, right-click filmstrip thumbnails to delete, and dropping an image sets the reference.

## Models

Layout: `models/{diffusion,llm,vae,lora}` for split weights and LoRAs, plus `.tsv` presets in `models/`. `--model` takes a preset or checkpoint name: a bare `<name>` loads `models/<name>.tsv` if it exists, otherwise `models/<name>`; a value ending in `.tsv` is a preset; a value containing `/` is used as given. The default is SDXL Turbo 1.0 fp16, `models/sd_xl_turbo_1.0_fp16.safetensors`.

| Preset | Files |
|---|---|
| `models/sdxl-turbo.tsv` | `models/sd_xl_turbo_1.0_fp16.safetensors` (steps 4, cfg 1.0, sampler `euler_a`) |
| `models/flux3-klein.tsv` | [`flux3-image-klein-Q8_0.gguf`](https://huggingface.co/leejet/flux-3-image-klein-GGUF) → `models/diffusion/`, [`Qwen3VL-4B-Instruct-Q4_K_M.gguf`](https://huggingface.co/Qwen/Qwen3-VL-4B-Instruct-GGUF) → `models/llm/`, [`flux2-vae.safetensors`](https://huggingface.co/Comfy-Org/Flux-2-Klein-4B) → `models/vae/` (steps 16, cfg 1.0, sampler `euler`) |

Model page: [Black Forest Labs FLUX.3 Image Klein](https://huggingface.co/black-forest-labs/flux-3-image-klein).

## Editing (Mask & Image Ref)

- **Mask only** (leave **Image Ref** empty): Select an image in the filmstrip, turn on mask mode with **Edit** (`Ctrl+E`) → **Mask area** or `H`, paint with **Brush** or **Box**, and prompt what should go inside the mask. Pixels outside the mask stay untouched, size locks to the selected image, default strength is `0.95`, and the mask clears when done. To remove an object, mask slightly past its edges and describe the replacement background (not *"remove X"*).
- **Image Ref only** (no mask): Set a reference from **Edit** (`Ctrl+E`) with **Use current as reference** or **Choose reference image...**, or drop an image onto the window, to guide a new generation's subject, character, or style — or run whole-image instruction edits on models that support them (such as FLUX.3 Klein). Uses your current Options `Width` and `Height`.
- **Both (Mask + Image Ref)**: Edit only the masked region using the reference image for what goes inside the mask.
- **Options persistence**: All Options (`steps`, `cfg`, `seed`, `batch`, `neg`, `lora`, `Image Ref`) apply to every run until you change or clear them. Zoom with the mouse wheel (`1x–8x`), pan with left-drag (or middle-drag while masking), and reset with `0` or double-click.

## Reference

<details>
<summary>CLI options and interactive commands</summary>

```
Usage: ./sigmapulsar [--model <name-or-path>] [--worker <path>] [--cfg <float>] [--size WxH] [--steps N] [--seed N] [--n N] [--neg <text>] [--lora <name[:weight]>] [--ref <image>] [--init <image> --mask <png>|--region x,y,w,h [--strength F]] [--agent] ["<prompt>"]
```
With a prompt, SigmaPulsar makes one image, prints `out/NNNN.png (X.XXs)`, and exits `0`. Without a prompt, it starts interactive mode. An invalid option or value prints an error and exits `1`.
| Option | Meaning |
|---|---|
| `--model <name-or-path>` | Checkpoint or preset (see [Models](#models)). |
| `--worker <path>` | Override the worker binary path. When omitted, SigmaPulsar uses `./bin/sd-worker` if executable, otherwise falls back to `./bin/omega-sd-worker`. |
| `--size WxH` | Width and height, each 64 to 4096 (multiple of 64), max 9,437,184 px (default `512x512`; VAE tiling auto-enables above 4 MP). |
| `--steps N` | Sampling steps, 1 to 100 (default `4`, or the preset default). |
| `--cfg <float>` | Guidance scale, 0.0 to 30.0 (default `1.0`, or the preset default). |
| `--seed N` | Fixed seed, 0 to 2147483647. Without it, each image gets a new random seed from `/dev/urandom`. |
| `--n N` | Images per prompt, 1 to 16 (default `1`; sequential seeds if `--seed` is set). |
| `--neg <text>` | Negative prompt (takes effect when `--cfg` > `1.0`). |
| `--lora <name[:weight]>` | Apply one LoRA (weight defaults to `1.0`). A bare name loads `models/lora/<name>`, trying `.safetensors` then `.gguf` if needed; a path with `/` is used as given. |
| `--ref <image>` | One-shot only: edit this image, with the prompt as the instruction. Needs a model with native image editing, such as FLUX.3 Klein. In interactive mode use `:edit`. |
| `--init <image>` | Base image for masked inpainting (paired with `--mask` or `--region`). |
| `--mask <png>` | Grayscale mask PNG (white = edit, black = keep) for masked editing. |
| `--region x,y,w,h` | Rectangular mask region in pixels for masked editing. |
| `--strength F` | Edit strength, 0.0 to 1.0 (default `0.95` for masked edits, `0.75` for img2img). |
| `--models` | List available presets and checkpoints and exit. |
| `--recipe <id>` | Print a saved recipe from `recipes.tsv` (`last` for latest). |
| `--notes` / `--note-done <id>` | List open UI correction notes from `notes.txt`, or mark one done. |
| `--agent` | Emit plain-text key-value blocks for agent tooling (see `AGENTS.md`). |
| `--pipe` | Machine-readable stdin/stdout mode used by `./sigmapulsar-ui` (`READY`, `OK\t<id>\t<path>\t<ms>\t<seed>`, `ERR <msg>`). |
Interactive mode prints a hint line, then a status bar (e.g. `sigmapulsar · flux3-klein · 1024x576 · 16 steps · cfg 1.0 · seed random`) and a `> ` prompt before each input. Empty lines are ignored. `quit`, `exit`, or Ctrl+D ends the session. Each success prints `  out/NNNN.png (X.XXs · seed N)`, followed by an inline preview in Konsole, Kitty, Ghostty, or WezTerm.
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

</details>

<details>
<summary>Preset keys</summary>

A preset is a list of `key<TAB>value` lines. Path keys: `model`, `diffusion`, `llm`, `llm_vision`, `clip_l`, `clip_g`, `t5xxl`, `vae`, `taesd`. Optional defaults: `steps`, `cfg`, `sampler` (default `euler_a`). `--steps` and `--cfg` override preset defaults.
```
diffusion	models/diffusion/flux3-image-klein-Q8_0.gguf
llm	models/llm/Qwen3VL-4B-Instruct-Q4_K_M.gguf
vae	models/vae/flux2-vae.safetensors
steps	16
cfg	1.0
sampler	euler
```

</details>

<details>
<summary>Wire protocol, <code>recipes.tsv</code>, and folder layout</summary>

For each image, the CLI sends the worker one 9-column tab-separated line (or 11 columns when `--neg` or `--lora` is set; `sd-worker` accepts both):
```
out/<NNNN>.png	<width>	<height>	<steps>	<cfg>	<seed>	<sampler>	<ref_path>	<prompt>
out/<NNNN>.png	<width>	<height>	<steps>	<cfg>	<seed>	<sampler>	<ref_path>	<neg>	<prompt>	<lora>
```
`<ref_path>` is empty for text-to-image. During sampling the worker may report `PROG <step> <steps>`; it finishes with `OK` or `ERR <reason>`. Each successful run appends one 15-column row to `recipes.tsv` (18 columns when `--init` is used, appending `init`, `mask`, `strength`) and `fsync`s it (`<model>` is the preset name without `.tsv`, or the checkpoint file name; unused fields are empty; `<ts>` is UTC ISO `YYYY-MM-DDTHH:MM:SSZ`):
```
<NNNN>	<model>	<width>	<height>	<steps>	<cfg>	<seed>	out/<NNNN>.png	<duration_ms>	<prompt>	<ref_path>	<sampler>	<neg>	<lora>	<ts>
```
```
sigmapulsar/
  Makefile              builds ./sigmapulsar and ./sigmapulsar-ui from src/
  AGENTS.md             agent-first CLI and masked-edit workflow
  src/*.om              Pure-Omega CLI source modules
  src/img/              Pure-Omega PNG/QOI image codec
  src/ui/               Pure-Omega native Wayland UI and window icon (icon.png)
  worker/               sd_worker.cpp, CMakeLists.txt
  bin/sd-worker         static Vulkan worker (default when present)
  bin/omega-sd-worker   optional Pure-Omega CPU worker (fallback or via --worker)
  models/               checkpoints, .tsv presets, diffusion/, llm/, vae/, lora/
  out/                  generated PNG files (out/0001.png, …)
  cache/                local Vulkan shader cache
  recipes.tsv           one tab-separated row per successful run
```

</details>

<details>
<summary>CPU worker build (<code>bin/omega-sd-worker</code>)</summary>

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

</details>

</details>

## Milestones

- **`0.1.0`** — Pure-Omega CLI, warm Vulkan GPU (`sd-worker`) and CPU (`omega-sd-worker`) workers over pipes, interactive REPL, `recipes.tsv`, FLUX.3 Klein & SDXL Turbo presets, `--ref` / `:edit`, `--lora`, `--neg`, and inline terminal previews.
- **`0.2.0`** — Optional SDL3 + Dear ImGui desktop UI (`./sigmapulsar-ui`) with live step progress, keyboard-driven `Options` panel, filmstrip browsing, and reference editing.
- **`0.3.0`** — Masked editing (`--init`, `--mask`, `--region`, `--strength`, feathered blend, UI `Brush` / `Box` mask bar), agent-first plain-text block CLI (`--agent`, `--models`, `--recipe`, `--notes`, `AGENTS.md`), cancel + error banner, `4096` size cap, ratio frame preview, and UI polish.
- **`0.3.1`** — Portable Linux x86-64 tarball, automatic VAE tiling above 4 MP, `9,437,184` pixel cap, default masked strength `0.95`, edit fields in `recipes.tsv`, `--help` exit `0`, UI zoom/pan, `Edit Masked` button, filmstrip delete, and `Unload VRAM`.
- **`0.4.0`** — Pure-Omega native Wayland UI and PNG/QOI codec replacing SDL3/Dear ImGui, zero UI runtime deps, partial redraws + lazy gallery thumbnails, hover-scroll/drag/type dials, area-preserving aspect presets, `Ctrl+B`/`Ctrl+E`/single-layer `Esc`, and crop-to-mask inpainting with seam color matching.
- **Next** — Optional `Guide` drawer for SI + human collaboration.

## License

SigmaPulsar is licensed under the Sovereign Resource Commons License 1.3 (`LicenseRef-SRCL-1.3`). See [LICENSE](LICENSE).

`stable-diffusion.cpp` is MIT licensed. The optional `omega-sd-worker` in `drakestapleton/omega-mv` is also `LicenseRef-SRCL-1.3`. Model weights are governed by each model's own license.
