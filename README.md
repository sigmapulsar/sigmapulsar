<div align="center">

<img alt="omegapulsar" src="docs/banner-dark.svg" width="100%">

<br/>

### **0 Python. 0 PyTorch. 0 C/C++. 0 Rust. 0 CUDA. 0 Vulkan. 0 libc. 0 FFmpeg.**

*A local AI image, video, and audio studio in a `1.4 MiB` static Pure-Omega release tarball (`4.7 MB` unpacked). Verified on Linux x86-64 with a stock RTX 4090.*

**[Download 1.8.0](https://github.com/chungpulsar/omega-pulsar/releases/tag/1.8.0)** · **[GitHub Sponsors](https://github.com/sponsors/chungpulsar)** · **[Getting Started](docs/GETTING-STARTED.md)** · **[Architecture](docs/ARCHITECTURE.md)** · **[Showcase](https://chungpulsar.com/omega-pulsar/)**

<br/>

![OmegaPulsar — Golden-Hour Kyoto Garden generated locally by ltx25-22b](docs/hero-kyoto.webp)

*Generated locally on a stock RTX 4090 with `ltx25-22b`.*

| **0.66 s** | **2.21 s** | **1.4 MiB** |
|:---:|:---:|:---:|
| FLUX.3 Klein 512² warm | LTX-2.5 22B video warm | static release tarball |

<br/>

![OmegaPulsar — Pulsar Bokeh Studio UI](docs/ui-pulsar.png)

</div>

---

## Quick start

Download [`omegapulsar-1.8.0-linux-x86_64.tar.gz`](https://github.com/chungpulsar/omega-pulsar/releases/download/1.8.0/omegapulsar-1.8.0-linux-x86_64.tar.gz) from the [1.8.0 release](https://github.com/chungpulsar/omega-pulsar/releases/tag/1.8.0), check the SHA-256, then place the local weights named in [Getting Started](docs/GETTING-STARTED.md).

```bash
echo "cf70a1876815e5573fc06477cac8679883a85fd907c28ee04a4d71a752a2bf48  omegapulsar-1.8.0-linux-x86_64.tar.gz" | sha256sum -c
tar -xzf omegapulsar-1.8.0-linux-x86_64.tar.gz
./omegapulsar --check
./omegapulsar-ui
./omegapulsar --model flux3-klein --size 1024x576 "a red fox in snow"
```

Verified path: Linux x86-64 with a stock RTX 4090. Other GPUs and operating systems stay listed in the [compatibility docs](docs/COMPATIBILITY.md) until they are tested on real hardware.

---

## Benchmarks (Stock RTX 4090, `sm_89`)

Warm times stay `0.66 s` and `2.21 s`. Cold CLI times for `1.8.0` are `5.11 s` for FLUX.3 Klein `512²` and `22.66 s` for LTX-2.5 text-to-video. The charts compare warm runs with `0.8.0`.

<div align="center">

![OmegaPulsar 0.8.0 vs 1.8.0 Inference Latency on RTX 4090](docs/bench-latency.svg)

![OmegaPulsar 1.8.0 Stock RTX 4090 Benchmark Overview](docs/bench-overview.svg)

![OmegaPulsar 1.8.0 Kernel and Memory Gains on RTX 4090](docs/bench-kernels-170.svg)

![OmegaPulsar Energy Efficiency and CUDA vs Pure Omega Footprint](docs/bench-energy.svg)

![OmegaPulsar 1.8.0 Direct-to-Silicon SM_89 Hardware Utilization on Stock RTX 4090](docs/bench-silicon.svg)

</div>

Silicon-verified on one stock `NVIDIA GeForce RTX 4090` (`24 GiB`, Linux x86-64, driver `620.85.02`, `ZERO_XID`) · Clean-commit receipt [`evidence/gpu-gate-d62e316.14f6f29fb2b7.tsv`](evidence/gpu-gate-d62e316.14f6f29fb2b7.tsv) (`dirty=0`, `9/9` runnable `PASS`, `08_f3_lora` `BLOCKED_HARDWARE`) · `./bin/gpu-bench` (`12/12` `PASS`).

> Cold CLI matrix timings from `1.3.0+` include fresh process startup + disk weight load + prompt encode; persistent `--daemon` / REPL warm latency remains **`0.66 s`** (`flux3-klein 512²`), **`2.45 s`** (`1024²`), and **`2.21 s`** (`ltx25-22b` video). Full ablation & `SM_89` ISA breakdown: [docs/SM89-BENCHMARKS-AND-POSTMORTEM.md](docs/SM89-BENCHMARKS-AND-POSTMORTEM.md) · Hardware receipt: [evidence/gpu-gate-d62e316.14f6f29fb2b7.tsv](evidence/gpu-gate-d62e316.14f6f29fb2b7.tsv).

---

## Samples

Generated locally on stock RTX 4090 with `flux3-klein`:

![GT endurance race car in pouring rain (1600x896, flux3-klein)](docs/sample-0113.webp)

`flux3-klein` · `1600×896` · `24 steps` · `cfg 1.0` · `seed 720368322`
<details>
<summary>Prompt</summary>

`dramatic low-angle motorsport photography of a carbon-black and silver GT endurance race car tearing through pouring rain on a wet circuit at twilight, massive rooster-tail water spray exploding off slick tires, blazing yellow LED headlights cutting through rain mist, glowing red-hot brake discs, drenched asphalt reflecting trackside floodlights, crisp panning motion blur, 70mm telephoto lens, no text`
</details>

![Rocket booster descending at golden sunrise (1600x896, flux3-klein)](docs/sample-0119.webp)

`flux3-klein` · `1600×896` · `24 steps` · `cfg 1.0` · `seed 298426078`
<details>
<summary>Prompt</summary>

`dramatic aerospace photography of a tall scorched stainless-steel rocket booster descending vertically on a bright orange-blue hover-slam engine flame through coastal morning fog toward a towering steel catch tower at golden sunrise, warm low sunlight piercing misty air, crisp metallic soot texture and grid fins, 200mm telephoto compression, authentic documentary clarity, no text or logos`
</details>

![Christmas Eve watercolor storybook illustration (1024x576, flux3-klein)](docs/sample-0089.webp)

`flux3-klein` · `1024×576` · `16 steps` · `cfg 1.0` · `seed 566351697`
<details>
<summary>Prompt</summary>

`minimal watercolor and delicate ink storybook illustration of Christmas Eve in Bethlehem, loose velvety washes of deep midnight blue and subtle cyan-violet starlight across a vast quiet sky, a radiant Star of Bethlehem glowing brightly at top center with a gentle beam falling onto a tiny humble stone stable and glowing manger on a curved olive hillside, two simple sheep resting nearby, soft textured watercolor paper, light minimal linework, poetic and serene, no text`
</details>

![Futuristic sunlit megacity promenade with humanoid companion robot (1920x1088, flux3-klein)](docs/sample-0127.webp)

`flux3-klein` · `1920×1088` · `28 steps` · `cfg 1.0` · `seed 319845656`
<details>
<summary>Prompt</summary>

`35mm Leica candid documentary street photography on a sunlit multi-level futuristic megacity promenade in bright golden-morning light, a smiling young woman in structured sand-and-graphite futuristic street fashion walking casually beside a sleek articulated white-ceramic and brushed-titanium humanoid companion robot with warm amber optical sensors, other stylish pedestrians strolling past cantilevered glass skywalks, colossal terraced megastructures rising into a pale blue sky, and silent streamlined maglev pods gliding overhead, crisp natural sunlight reflecting off brushed metal and glass, real skin pores and fabric weave, shallow depth of field, authentic 35mm film grain, no text or floating holograms`
</details>

---

## More commands

OmegaPulsar binaries are 100% offline. After the weights from [Getting Started](docs/GETTING-STARTED.md) are in place, these extra commands cover the Studio UIs, VRAM tiers, video, and the warm REPL:

```bash
./omegapulsar-drm                                                                # zero-socket DRM/KMS + ALSA UI (VT)
./omegapulsar --model flux3-klein --init out/0001.png --refine-2x "crisp fur"    # 2x tiled AI refine
./omegapulsar --model flux3-klein --vram 8192 --size 1024x576 "misty cedar wood" # 8 GB VRAM tier cap
./omegapulsar --model ltx25-22b --size 512x320 --frames 9 --audio "rain on neon" # 22B video + stereo audio
./omegapulsar --model ltx25-22b --audio-only "warm ambient synth pad over rain"  # audio-only fast path
./omegapulsar --model flux3-klein                                                # interactive warm-VRAM REPL
```

### Coding Agent & Pure-Omega Media Workflows

Built for **Claude Code**, **Cursor**, **Antigravity**, and local agents — zero-punctuation key-value stdout, bounded `--auto-tune`, and warm `--daemon` reuse ([AGENT-STUDIO.md](docs/AGENT-STUDIO.md)):

```bash
./omegapulsar --daemon --model flux3-klein &                                     # keep model warm (0.66 s/img)
./omegapulsar --agent --model flux3-klein --size 1024x576 "minimalist app icon"
./omegapulsar --agent --auto-tune 3 --model flux3-klein "crisp geometric emblem" # bounded critic + auto-tune loop
./bin/om-media svg2png docs/icon.svg out/icon.png --size 1024x1024               # Pure-Omega SVG -> PNG
./bin/om-media master out/0002.wav --out out/0002_master.wav --sr 48000          # DSP master + 24->48 kHz upsampler
./bin/om-media audio out/0002_master.wav --out out/0002.m4a                      # Pure-Omega AAC-LC .m4a export
./bin/om-media encode out/0002.spv --out out/0002.mp4 --audio auto               # universal H.264 + AAC-LC MP4
./omegapulsar --daemon-stop --model flux3-klein
```

### Build from Source (Linux x86-64)

Everything builds with the single pinned `omc-x86_64` (`2.1.7`) binary and the self-hosted Pure-Omega `./build` coordinator (`build.om` — zero `make`, zero `cmake`, zero `libc`):

```bash
git clone https://github.com/chungpulsar/omega-pulsar.git && cd omega-pulsar
echo "e0589639a33a7f3abefa8d7de56f1b1ae548695a33b21530be8d82e488907ec9  omc-x86_64" | sha256sum -c
chmod +x omc-x86_64
./omc-x86_64 --target x86linux --out build < build.om
OMC=./omc-x86_64 ./build all
OMC=./omc-x86_64 ./build gpu-workers
OMC=./omc-x86_64 ./build ui-drm
OMC=./omc-x86_64 ./build ui-rec
OMC=./omc-x86_64 ./build release-gate
OMC=./omc-x86_64 ./build test
```

---

## `0.8.0 → 1.8.0` Release Progression (RTX 4090, `bench/HISTORY.tsv` & `evidence/`)

| Version | Commit | `flux3-klein` `512²` | `flux3-klein` `1024²` | `ltx25-22b` `t2v` / `i2v` | Key Milestones & Live GPU Verification |
|---|---|---:|---:|---:|---|
| **`0.8.0`** | `105686a` | `27.33 s` *(cold)* | — | `172.19 s` *(i2v)* | First zero-`.so` direct `sm_89` NVRM/QMDv3/SASS static ELFs |
| **`1.0.0`** | `2abfac6` | `2.93 s` | `4.57 s` | `13.84 s` / `15.36 s` | Async `STAGE` DMA, full-VRAM residency, DRM UI, `om-media`, `ADR-0007` freeze |
| **`1.1.0`** | `cb684fc` | `3.06 s` *(`0.66 s` warm)* | `4.58 s` *(`2.45 s` warm)* | `11.21 s` / `12.37 s` *(`2.21 s` warm)* | `omc 2.1.7`, Step 9–10 fusions (`143.24 TF`, `908.5 GB/s`), `--daemon`, Pulsar UI |
| **`1.2.0`** | `63db666` | `3.05 s` | `4.56 s` | `19.79 s` / `21.11 s` | `8–24 GB` VRAM tiers, `--backend vk`, Export MP4, multi-arch host foundations |
| **`1.3.0`** | `ec0189d` | `5.05 s` *(cold CLI)* | `6.59 s` | `21.95 s` / `23.12 s` | Pure-Omega `om-media` audio/mastering, `6/6` Drake's Laws `PASS` |
| **`1.4.0`** | `547857a` | `5.05 s` | `6.59 s` | `22.06 s` / `23.23 s` | Studio UI Accept/Reject proposal queue, GPU JPEG init decode |
| **`1.5.0`** | `1e0b90f` | `5.12 s` | `6.74 s` | `22.68 s` / `23.78 s` | `6/6` live GPU suites (`FP8`, `NVFP4`, `FA2`, `DiT Ops`), prompt cache, Kokoro-82M |
| **`1.6.0`** | `dcd5fb1` | *(kernel verified)* | *(kernel verified)* | *(kernel verified)* | `8/8` GPU suites, embedded `8.3 KB` Bezier font, `6/6` `omega-space` practices, zero-wake UI |
| **`1.7.0`** | `373d3ca` | `5.19 s` *(`0.66 s` warm)* | `6.75 s` *(`2.45 s` warm)* | `22.74 s` / `23.86 s` *(`2.21 s` warm)* | `13/13` live GPU suites + `FP8_LOADER_TEST`, `38/38` REQS, HMMA FA2 (`19.3×`), E2E FP8/NVFP4, Stream-DMA (`1.28×`), `--auto-tune`, UI TTS/mux |
| **`1.8.0`** | `d62e316` | `5.11 s` *(`0.66 s` warm)* | `6.75 s` *(`2.45 s` warm)* | `22.66 s` / `24.05 s` *(`2.21 s` warm)* | **`243.04 TF` 1-cycle `HMMA F16`, `85.92 TF` `FP8`, `72.49 TF` `NVFP4`, `HMMA` VAE (`60.7–62.2 dB`), live `ltx25` Stream-DMA (`1.42–2.40×`), `20/20` GPU suites, `47/47` REQS** |

---

## What's Inside

<div align="center">

![Zero-Layer Architecture: Typical 12 GB AI Stack vs OmegaPulsar 1.8.0 Static ELFs](docs/stack-compare.svg)

</div>

| Dimension | Verified Scale | Enforcement |
|---|---|---|
| **Static Binaries** | **`14/14` auto-built ELFs + `4/4` GPU workers** | `ldd`: `not a dynamic executable` on native stack · `0` `/bin/sh` · `0` `Makefile` |
| **Source Architecture** | **`138/138` units** (`9` zero-syscall pure leaves) | `6`-layer one-way dependency graph (`LAYER_AUDIT_TEST PASS`) · `0` unbounded `while` loops |
| **Requirements & Gates** | **`47/47` `spec/REQS.tsv`** (1:1 bijection) | `SPEC_AUDIT_TEST PASS rows=47` · `127/127` fail-closed `UB_AUDIT_TEST` · `RELEASE_GATE 18/18` (`17/17` mutants) + 2-build ELF identity · `OMC_STANDARD_TEST PASS` |
| **Live GPU & Cross-OS** | **`20/20` RTX 4090 GPU suites** + **`3/3` cross-OS** | `FP8_LOADER_TEST PASS` · `12/12` `./bin/gpu-bench PASS` · `x86linux`/`a64linux`/`a64macos` (`OS_CROSS_COMPILE_TEST 3/3`) · `4/4` non-`sm89` `spv_ir.om` backends |

- **Direct `SM_89` GPU Stack:** In-memory SPIR-V → Ada SASS compiler (`~4 ms`), 1-cycle `HMMA.16816.F16.F16` (`243.04 TF` / `269.5 TF` K-loop) + overflow-saturated `HMMA` VAE (`60.7–62.2 dB` PSNR), live Tensor-Core `FP8` (`85.92 TF`, `47.6×`) & `NVFP4` (`72.49 TF`, `37.3×`) via shared `spv_hmma_tile.om`, `O(N)` `HMMA` FlashAttention-2 (`19.3×`), live ping-pong `Stream-DMA` overlap (`1.42–2.40×`, `0 ULP`), and `spv_ir.om` across all 4 non-`sm89` vendor backends.
- **Zero-VRAM Studio UIs:** Wayland (`omegapulsar-ui`) & zero-socket DRM/KMS + ALSA (`omegapulsar-drm`), zero-wake `IDLE` (`0%` idle GPU/CPU) + `16×16` dirty-tile damage, embedded `8.3 KB` Bezier font (`0` system font opens), Human-Gated Proposal Queue, and live Kokoro-82M TTS + `om-media` mux.
- **All-in-One Media & Agent CLI:** Clean-room H.264/AAC-LC `.mp4` recorder (`omegapulsar-rec`), `bin/om-media` (`encode`, `audio`, `master`, `mix`, `inspect`, `diff`, `grid`, `grade`, `jpg`, `svg2png`, `drawtext`), `--agent --auto-tune <1..8>`, `bin/gpu-bench` (`12/12`), `bin/pulsar-doctor`, `bin/sbom-gen`, and zero-`/bin/sh` `bin/pack-tar`.
- **Auditable Compiler & Release Discipline:** `./build check` (`OMC_DIAGNOSTICS=2`) & `./build receipts` (`OMC_RECEIPT=1`) gated on every test & release, `0` unbounded `while` loops, `0` eager-`and`/`or` OOB traps, `6/6` Drake's Laws, and frozen `1.0.0` schemas ([ADR-0007](docs/adr/0007-v1-schema-and-cli-contract-freeze.md)).

### Core Binaries (`1.4 MiB` Release Tarball · `4.7 MB` Unpacked)

| Binary | Size | Role |
|---|---:|---|
| `omegapulsar` | `143 KB` | Core CLI, warm-VRAM REPL, `--daemon`, `--agent --auto-tune`, and `--pipe` IPC |
| `omegapulsar-ui` | `652 KB` | Desktop Wayland Studio UI (`wl_shm` + PipeWire/Pulse UNIX-socket WAV) |
| `omegapulsar-drm` | `670 KB` | Zero-socket direct Linux DRM/KMS + `evdev` + raw ALSA PCM Studio UI |
| `omegapulsar-rec` | `801 KB` | Scripted offscreen Studio UI + H.264/AAC-LC `.mp4` & lossless `.spv` recorder |
| `bin/om-media` | `613 KB` | Pure-Omega media & vector CLI (`encode`, `audio`, `master`, `mix`, `inspect`, `diff`, `grid`, `grade`, `jpg`, `svg2png`, `drawtext`, `fit`, `overlay`, `png2spv`, `spv-edit`) |
| `bin/spv2mp4` | `108 KB` | `SPV1` (+ `.wav`) → ISO BMFF H.264 + FLAC `.mp4` muxer & `oMGa` `--verify` |
| `bin/omega-flux3-worker` | `873 KB` | Direct `sm_89` FLUX.3 Image Klein (`Q8_0` DiT + Qwen3-VL-4B + FLUX.2 VAE) worker |
| `bin/omega-ltx25-worker` | `937 KB` | Direct `sm_89` LTX-2.5 22B Distilled (`Q6_K` DiT + Gemma-4 12B + Video/Audio VAEs) worker |

> Plus `8` auto-built studio & release ELFs (`bin/gpu-bench`, `bin/tts-synth`, `bin/pulsar-doctor`, `bin/sbom-gen`, `bin/pack-tar`, `bin/propose-edit`, `bin/auto-tune`, `bin/vlm-critic`) and `2` opt-in Vulkan 1.1 bridge workers (`bin/omega-{flux3,ltx25}-vk-worker`).

---

## GPU & Platform Support

<p align="center">
  <img alt="OmegaPulsar 1.8.0 Badges: Pure Omega 2.1.7, MIT License, Zero Dependencies, RTX 4090 243.04 TFLOPs, Formats, GPUs, and OS Targets" src="docs/badges-bar.svg" width="100%">
</p>

| Platform / Subsystem | Status | Notes |
|---|---|---|
| **Linux x86-64 (AMD / Intel CPUs)** | `PASS` | Primary qualified static ELF target (`0` Python, `0` CUDA, `0` libc) |
| **NVIDIA Ada (`sm_89`: RTX 4060–4090, 8–24 GB)** | `PASS` / `VISUALLY_VERIFIED` | Receipt [`d62e316`](evidence/gpu-gate-d62e316.14f6f29fb2b7.tsv), `20/20` live GPU suites + `FP8_LOADER_TEST`, `8–24 GB` tiers, `flux3-klein` & `ltx25-22b` |
| **NVIDIA Ampere (`sm_86`: RTX 3060–3090, 8–24 GB)** | Host `PASS` · Silicon `BLOCKED_HARDWARE` | Direct `AMPERE_COMPUTE_B (0xc7c0)` + `sm86_arch.om` (`SM86_TEST PASS`) — hardware testers welcome |
| **NVIDIA Blackwell (`sm_120`: RTX 5070–5090)** | Host `PASS` · Silicon `BLOCKED_HARDWARE` | `bw_arch.om` + `sm120_enc.om` + `qmd_v5.om` + `spv_sm120_cc.om` (`spv_ir.om` `PASS`) + `NVFP4` — hardware testers welcome |
| **AMD RDNA 3/4 (RX 7000 / 9000)** | Host `PASS` · Silicon `BLOCKED_HARDWARE` | Direct `/dev/kfd` HSA AQL (`rdna3_arch.om`, `rdna3_enc.om`, `kfd_ctx.om`, `spv_rdna3_cc.om` on `spv_ir.om` `PASS`) |
| **Intel Arc Xe2 (Alchemist / Battlemage)** | Host `PASS` · Silicon `BLOCKED_HARDWARE` | Direct `DRM_IOCTL_XE_*` `COMPUTE_WALKER` (`xe2_arch.om`, `xe2_enc.om`, `xe_ctx.om`, `spv_xe2_cc.om` on `spv_ir.om` `PASS`) |
| **Apple Silicon (`G13–G16`: M1–M4 AGX)** | Host `PASS` · Silicon `BLOCKED_HARDWARE` | Bare-metal AGX foundation (`agx_*.om` + `spv_agx_cc.om` on `spv_ir.om` `PASS`) + `os_abi.om` `a64macos`/`a64linux` cross-compile (`PASS`) |
| **Opt-in Vulkan 1.1 (`./build vk-workers`, `--backend vk`)** | `PASS` / `VISUALLY_VERIFIED` *(RTX 4090 ICD)* | `flux3-klein` (8 GB bit-exact) & `ltx25-22b` (25f + audio) live `VISUALLY_VERIFIED`; non-4090 ICDs `BLOCKED_HARDWARE` |
| **Windows 11 WSL2 (`x86linux` + `/dev/dxg`)** | Host `PASS` · WSL2 GPU `NOT_RUN` | Run Linux x86-64 CLI & `--backend vk` on Windows 11 ([WSL2 Quickstart](docs/WSL2-QUICKSTART.md)) |
| **Linux DRM/KMS + ALSA UI (`omegapulsar-drm`)** | Host `PASS` · Live VT `NOT_RUN` | `--offscreen` + zero-socket ELF scan `PASS`; live VT console scanout `NOT_RUN` |
| **Audio, Mastering & Voice TTS Studio** | `PASS` *(LTX-2.5 / Mastering)* · Weights `BLOCKED_HARDWARE` | `--audio-only`, `om-media master --sr 48000`, `auto-tune` `PASS`; Stable Audio Open 1.0, ACE-Step 3.5B & Kokoro-82M host engines `PASS`, weights `BLOCKED_HARDWARE` |
| **Windows / macOS Native ABI Foundations** | Host `PASS` · Desktop UI `NOT_RUN` | `win32_abi.om` & `macos_metal_abi.om` host `PASS`; native Cocoa/Win32 UI adapters `NOT_RUN` |

See the full per-model qualification and fail-closed matrix in [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

---

## Models & 8–24 GB VRAM Tiers

Layout: `models/{diffusion,llm,vae,ltx2.5,lora}` for local weights, plus `.tsv` presets in `models/`. `--model` takes a preset stem (`flux3-klein` or `ltx25-22b`), `.tsv` path, or checkpoint file.

| Preset | Local Weights | Preset Defaults | RTX 4090 Max | Status |
|---|---|---|---|---|
| `models/flux3-klein.tsv` | `flux3-image-klein-Q8_0.gguf`, `Qwen3VL-4B-Instruct-Q8_0.gguf`, `flux2-vae.safetensors` | `512x512`, `16 steps`, `cfg 1.0`, `euler` | `2048x2048` | `VISUALLY_VERIFIED` |
| `models/ltx25-22b.tsv` | `models/ltx2.5/` (`ltx-2.5-22b-distilled-Q6_K.gguf`, `gemma4-12b-with-proj-ltx-2.5-Q8_0.gguf`, video + audio VAEs) | `512x512`, `8 steps`, `cfg 1.0`, `24 fps` | `1024x640` HD, `256 frames` | `VISUALLY_VERIFIED` |

| VRAM Tier | `flux3-klein` (Peak VRAM / Fidelity) | `ltx25-22b` (Peak VRAM / Mode) |
|---|---|---|
| **8 GB** (`--vram 8192`) | `6688 MiB` streamed · bit-exact SHA-256 (`1024²` & `--ref` `VISUALLY_VERIFIED`) | `5760 MiB` streamed DiT + Gemma-4 + stereo audio & I2V (`VISUALLY_VERIFIED`) |
| **12 GB** | `10016 MiB` resident · bit-exact SHA-256 | `9344 MiB` partial resident + rolling block streaming + stereo audio |
| **16 GB** | `11296 MiB` full-resident · bit-exact SHA-256 | `13440 MiB` partial resident + rolling block streaming + stereo audio |
| **24 GB** | `11296 MiB` full-resident · `0.66 s` warm `512²` | `20585 MiB` full-resident + stereo audio (`2.21 s` warm video) |

Controls: `--vram <MiB>` (`2048..131072`), `--backend <auto|ada|vk>` (`auto` uses direct Ada on NVIDIA and falls back to `./bin/omega-*-vk-worker`), and clickable Studio UI `VRAM: Auto / 16 GB / 12 GB / 8 GB` + `Export MP4`.

## Reference

UI shortcuts: `Ctrl+L` focuses the prompt, `Ctrl+Enter` manifests/runs, `Ctrl+B` toggles `Pro Options`, `Ctrl+I` toggles the local `Agent` panel, `Ctrl+K` opens the Command Palette, `Ctrl+/` opens the Keyboard Shortcuts modal, `Ctrl+M` toggles the Mask bar (`B` brush, `M` box, `[ / ]` brush size), `\` toggles Before/After split-curtain compare, `Tab` toggles Zen full-screen canvas, `Up`/`Down` browses `FRAMES`, scroll zooms (`1x–8x`), `0` resets zoom, `Esc` closes one layer per press.

<details>
<summary>CLI options & interactive commands (frozen per ADR-0007)</summary>

```text
Usage: ./omegapulsar [--model <name-or-path>] [--worker <path>] [--cfg <float>] [--size WxH] [--steps N] [--seed N] [--n N] [--neg <text>] [--lora <name[:weight]>] [--ref <image>] [--vram <MiB>] [--backend <auto|ada|vk>] [--check] [--debug] [--version] ["<prompt>"]
```

| Option | Meaning |
|---|---|
| `--model <name-or-path>` | Preset (`flux3-klein`, `ltx25-22b`), `.tsv` path, or `.gguf`/`.safetensors` file. |
| `--worker <path>` | Override the worker binary path (default auto-selects `./bin/omega-{flux3,ltx25}-worker`). |
| `--size WxH` | Width and height, each `64..4096` (multiple of `64`), max `9,437,184` px (default `512x512`). |
| `--steps N` / `--cfg <float>` / `--seed N` / `--n N` | Steps `1..100`, CFG `0.0..30.0` (Auto-CFG `1.0 → 2.5` with `--neg`), seed `0..2147483647`, batch `1..16`. |
| `--neg <text>` / `--lora <name[:weight]>` | Negative prompt concepts; local LoRA adapter from `models/lora/` or path (`-10.0..10.0`). |
| `--ref <png\|jpg>` / `--init <png\|jpg>` / `--refine-2x` | Style reference, source image for img2img/I2V, or 2× tiled AI refine (`flux3-klein`). |
| `--mask <spec>` / `--region x,y,w,h` / `--strength <F>` | Mask PNG or rectangle for 12 px feathered inpainting (`0.95` masked, `0.75` unmasked). |
| `--video` / `--frames N` / `--fps N` / `--audio` / `--audio-only` | Video (`1..256` frames, `1..60` fps), stereo 24 kHz `.wav`, or `ltx25-22b` audio-only fast path. |
| `--vram <MiB>` / `--backend <auto\|ada\|vk>` / `--check` | VRAM budget (`2048..131072`), backend selector, and offline device/binary/weight preflight. |
| `--agent` / `--auto-tune <1..8>` / `--pipe` / `--daemon` | Key-value agent output, closed-loop `vlm-critic` + `auto-tune`, warm-VRAM pipe IPC & daemon. |
| `--models` / `--recipe <id\|last>` / `--version` | List presets, print saved `recipes.tsv` entry, or print version (`omegapulsar 1.8.0`). |

Interactive commands: `:size WxH`, `:steps N`, `:cfg F`, `:seed N|random`, `:n N`, `:model <preset>`, `:neg [text]`, `:lora [spec]`, `:ref [png]`, `:init [png]`, `:mask [spec]`, `:strength [F]`, `:replay <id>`, `:history`, `:open`, `:help`, `:quit`.

</details>

<details>
<summary>Folder layout & source map</summary>

```text
omega-pulsar/
  build.om              100% Pure-Omega self-hosted build, test, and release coordinator
  AGENTS.md             Agent-first CLI workflow & pinned omc SHA-256
  release/CURRENT.tsv   Pinned release metadata, omc 2.1.7 & LICENSE SHA-256
  spec/REQS.tsv         47/47 1:1 Requirement <-> Gate <-> Mutant bijection ledger
  src/UNITS.tsv         1:1 registry of all 138/138 Pure-Omega modules & owning gates
  src/*.om              Core CLI, REPL, presets, recipes, and --agent/--auto-tune/--pipe/--daemon IPC
  src/core/             Shared Pure-Omega primitives (fs_atomic, sha256, tsv, proc_supervise)
  src/os/               Unified OS ABI (os_abi, win32_abi, macos_metal_abi) & raw syscalls
  src/gpu/              Direct-to-silicon backends (SM_89, SM_86, SM_120, RDNA 3/4, Xe2, AGX), SPIR-V IR & Vulkan 1.1
  src/img/              Pure-Omega PNG/JPG/QOI/SVG/SPV1/WAV/H.264/AAC-LC/FLAC/MP4 codecs & mastering
  src/ui/               Lunar/Pulsar/Darkroom/Daylight UI, embedded Bezier font, dirty-tile, Wayland, DRM & rec
  tests/                Pure-Omega governance, 6-layer dep audit, 127-check UB audit, UI, CLI & GPU gates
  tools/                Pure-Omega tools (report, release_lock, pack_tar, doctor, gpu_bench, tts_synth, sbom_gen, auto_tune, propose_edit, vlm_critic)
  bin/omega-*-worker    4/4 GPU workers (omega-flux3-worker, omega-ltx25-worker, omega-flux3-vk-worker, omega-ltx25-vk-worker)
  bin/om-media          Pure-Omega media & vector CLI
  bin/spv2mp4           Pure-Omega SPV1 (+ WAV) -> MP4 muxer & oMGa verifier
  models/               .tsv presets + local diffusion/, llm/, vae/, ltx2.5/, lora/
  evidence/             Append-only clean-commit hardware qualification receipts
```

</details>

## Help Build & Test OmegaPulsar

OmegaPulsar is **100% MIT open-source**. Issues, hardware reports, and PRs are warmly welcome across **NVIDIA RTX 3000 / 4000 / 5000**, **AMD RDNA 3/4**, **Intel Arc Xe2**, **Apple Silicon (`G13–G16`)**, and **Windows 11 WSL2**:

- **[GitHub Discussions](https://github.com/chungpulsar/omega-pulsar/discussions)** — questions, showcase, and hardware bring-up threads.
- **[Hardware Test Report](https://github.com/chungpulsar/omega-pulsar/issues/new?template=hardware-report.yml)** — submit 3-minute GPU/OS/WSL2 test results (`./omegapulsar --check`, `./build test`, `./build vk-workers`).
- **[Model / Music Preset Request](https://github.com/chungpulsar/omega-pulsar/issues/new?template=model-request.yml)** — propose or vote on new image, video, music/audio, or upscaler workers.
- **[Windows 11 WSL2 Quickstart](docs/WSL2-QUICKSTART.md)** — run static Linux x86-64 binaries on Windows 11 via WSL2.

## Guides & Contributing

- [Docs Hub](docs/README.md) — 1-page index of guides, architecture docs, ADRs, and historical snapshots.
- [Getting Started (60-Second Setup)](docs/GETTING-STARTED.md) — local weight paths, `--check`, `--vram`, `--backend`, and `worker=` presets.
- [Windows 11 WSL2 Quickstart](docs/WSL2-QUICKSTART.md) — Windows 11 WSL2 + `--backend vk` setup and verification.
- [Test Your GPU in 3 Minutes](docs/HARDWARE-TESTING.md) — copy-paste commands for RTX 3000/4000/5000, AMD RX 7000/9000, and Intel Arc.
- [Architecture & Contributor Map](docs/ARCHITECTURE.md) — 4-layer diagram and "Where do I make my change?" table.
- [Agent-Native Media Studio](docs/AGENT-STUDIO.md) — `--daemon`, `--agent`, `--pipe`, masked edits, and `om-media` recipes.
- [Contributing](CONTRIBUTING.md) — Pure-Omega `2.1.7` rules, `0 Python` / `0 .sh` / `0 Makefile`, `src/UNITS.tsv`, and gates.

## License & Contact

OmegaPulsar's entire source tree (`src/`, `build.om`, `tests/`, `tools/`) is licensed under the MIT License ([LICENSE](LICENSE)). The only build dependency is `omc` (`2.1.7`). Local model weights are governed by their respective upstream licenses.

- X: [@chungpulsar](https://x.com/chungpulsar) · Website: [chungpulsar.com](https://chungpulsar.com/) · [GitHub Sponsors](https://github.com/sponsors/chungpulsar) · Built in [Omega `2.1.7`](https://omegese.com/) ([`omega-compiler`](https://github.com/drakestapleton/omega-compiler) by [Drake Stapleton](https://x.com/drakestapleton))
