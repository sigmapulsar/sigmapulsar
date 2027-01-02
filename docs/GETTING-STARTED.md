# Getting Started with OmegaPulsar (60-Second Setup)

OmegaPulsar ships as a `1.4 MiB` static Linux x86-64 release tarball (`4.7 MB` unpacked) of **8 static binaries** (`0` Python, `0` CUDA, `0` Vulkan, `0` `libc`). Because OmegaPulsar is 100% air-gapped and never phones home, you place model weights locally under `models/`. (Want to understand how the pieces fit together? See [ARCHITECTURE.md](ARCHITECTURE.md).)

---

## 1. Extract the Release (or Build from Source)

```bash
echo "cf70a1876815e5573fc06477cac8679883a85fd907c28ee04a4d71a752a2bf48  omegapulsar-1.8.0-linux-x86_64.tar.gz" | sha256sum -c
tar -xzf omegapulsar-1.8.0-linux-x86_64.tar.gz
```

To build from source instead (only dependency is `omc` `2.1.7`):

```bash
./omc-x86_64 --out build < build.om
./build all && ./build ui-drm && ./build ui-rec && ./build gpu-workers
./build test
```

---

## 2. Place Local Model Weights

OmegaPulsar reads preset files in `models/*.tsv`. Place weights at the exact paths below (or edit the `.tsv` preset to point to your existing local files):

### Image Generation — `flux3-klein` (`models/flux3-klein.tsv`)
| Role | Preset Key | Exact Local Path | Approx. Size |
| :--- | :--- | :--- | ---: |
| DiT | `diffusion` | `models/diffusion/flux3-image-klein-Q8_0.gguf` | `5.8 GB` |
| Text Encoder | `llm` | `models/llm/Qwen3VL-4B-Instruct-Q8_0.gguf` | `4.0 GB` |
| VAE | `vae` | `models/vae/flux2-vae.safetensors` | `321 MB` |

### Video + Synchronized Audio — `ltx25-22b` (`models/ltx25-22b.tsv`)
| Role | Preset Key | Exact Local Path | Approx. Size |
| :--- | :--- | :--- | ---: |
| Dual-Stream DiT | `diffusion` | `models/ltx2.5/ltx-2.5-22b-distilled-Q6_K.gguf` | `15.1 GB` |
| Text Encoder | `llm` | `models/ltx2.5/gemma4-12b-with-proj-ltx-2.5-Q8_0.gguf` | `13.4 GB` |
| 3D Video VAE | `vae` | `models/ltx2.5/ltx-2.5-video-vae-conv-bf16.safetensors` | `2.4 GB` |
| Audio VAE + Vocoder | `audio_vae` | `models/ltx2.5/ltx-2.5-audio-vae-bf16.safetensors` | `204 MB` |

---

## 3. Run the Offline Preflight Check

```bash
./omegapulsar --check
```

This offline preflight checks three things in one command:
1. NVIDIA device nodes (`/dev/nvidiactl`, `/dev/nvidia0`, `/dev/nvidia-uvm`).
2. Compiled Pure-Omega binaries (`bin/omega-flux3-worker`, `bin/omega-ltx25-worker`, `bin/om-media`).
3. Every `models/*.tsv` preset — reporting `preset <name> ok` when all declared weights are readable, or `preset <name> missing <first_missing_path>` so you know the exact file to place.

---

## 4. Supported GPUs, VRAM Tiers & Backends

On NVIDIA Ada Lovelace (`sm_89`), OmegaPulsar reads your GPU's real VRAM directly from NVRM and automatically picks full-resident or streamed mode (verified across 8/12/16/24 GB tiers on a stock RTX 4090):

| GPU Tier | Examples | `flux3-klein` (Peak VRAM / Fidelity) | `ltx25-22b` (Peak VRAM / Mode) |
| :--- | :--- | :--- | :--- |
| **24 GB+** | RTX 4090 | `11296 MiB` full-resident · bit-exact SHA-256 (`0.66 s` warm) | `20585 MiB` full-resident + stereo audio (`2.21 s` warm) |
| **16 GB** | RTX 4080 / 4070 Ti Super / 4060 Ti 16 GB | `11296 MiB` full-resident · bit-exact SHA-256 | `13440 MiB` partial resident + rolling block streaming |
| **12 GB** | RTX 4070 / 4070 Super / 4070 Ti | `10016 MiB` resident · bit-exact SHA-256 | `9344 MiB` partial resident + rolling block streaming |
| **8 GB** | RTX 4060 / 4060 Ti 8 GB / Laptop 4070 | `6688 MiB` streamed · bit-exact SHA-256 (`1024²` & `--ref` OK) | `5760 MiB` streamed DiT + Gemma-4 + stereo audio & I2V |

Two optional flags let you control memory and GPU backend explicitly:

- **`--vram <MiB>` (`2048..131072`):** Caps the VRAM budget manually (for example, to leave headroom for a desktop or another job) and forwards `OMEGAPULSAR_VRAM_MB=<N>` directly to the worker. You can also set `OMEGAPULSAR_VRAM_MB=<N>` in your shell, or click `VRAM: Auto / 16 GB / 12 GB / 8 GB` in the Studio UI.
- **`--backend <auto|ada|vk>`:** Defaults to `auto` (uses direct zero-`.so` Ada workers on NVIDIA and automatically falls back to `./bin/omega-*-vk-worker` on AMD/Intel or when direct Ada is absent). Build the opt-in Vulkan 1.1 bridge with `./build vk-workers` (both `flux3-klein` 8 GB bit-exact and `ltx25-22b` 25f + stereo audio are live `VISUALLY_VERIFIED` on RTX 4090 Vulkan ICD; non-4090 hardware `BLOCKED_HARDWARE`); pass `--backend vk` (or set `OMEGAPULSAR_BACKEND=ada|vk`) to select explicitly — fails closed if an explicit `vk` worker is missing.

```bash
./omegapulsar --vram 8192 --agent --model flux3-klein "golden hour Kyoto garden"
./build vk-workers && ./omegapulsar --backend vk --model flux3-klein "golden hour Kyoto garden"
```

> **Windows 11 + WSL2:** Direct NVRM (`/dev/nvidia*`) is unavailable in WSL2 (`/dev/dxg`); see [WSL2-QUICKSTART.md](WSL2-QUICKSTART.md) for `--backend vk` and CPU fallback instructions (`NOT_RUN` / `BLOCKED_HARDWARE`).

---

## 5. Generate Your First Image or Video

```bash
# Launch the desktop Studio UI (Wayland)
./omegapulsar-ui

# Or zero-socket Linux console UI (Direct DRM/KMS + ALSA)
./omegapulsar-drm

# CLI one-shot image generation
./omegapulsar --agent --model flux3-klein --size 1024x1024 --steps 16 "sunlit botanical conservatory, 35mm film"

# Warm-VRAM daemon (0.66 s per subsequent image)
./omegapulsar --daemon --model flux3-klein &
./omegapulsar --agent --model flux3-klein "misty mountain temple at dawn"

# Video + synchronized stereo audio (SPV1 + universal H.264/AAC MP4)
./omegapulsar --agent --model ltx25-22b --size 768x512 --frames 121 --fps 24 --steps 8 "cinematic gliding shot through Kyoto maple garden, gentle solo piano"
./bin/om-media encode out/0002.spv --out out/0002.mp4 --audio auto
```

`bin/om-media encode` produces universal **CAVLC H.264 + AAC-LC** MP4 files that play cleanly in browsers, phones, Discord, and QuickTime — with zero FFmpeg. The Studio UI's **Export MP4** button runs the exact same encoder automatically.

---

## 6. Everyday Workflows: 2× Refine, Audio Mastering, JPEG & Human-Gated Edits

```bash
# 2x tiled AI refine over an existing PNG or JPEG (flux3-klein)
./omegapulsar --model flux3-klein --init out/0001.png --refine-2x "crisp natural texture, fine detail"

# Audio-only fast path with LTX-2.5 (skips video VAE)
./omegapulsar --model ltx25-22b --audio-only "warm ambient synth pad over soft rain"

# Pure-Omega DSP audio mastering + 24 kHz -> 48 kHz stereo upsampling
./bin/om-media master out/0002.wav --out out/0002_master.wav --sr 48000

# Pure-Omega baseline JPEG export (and JPEG -> PNG decode; zero libjpeg)
./bin/om-media jpg out/0001.png --out out/0001.jpg --q 92
./bin/om-media jpg2png out/0001.jpg --out out/0001_copy.png

# Human-Gated Edit Proposals (never overwrites original until you --accept or click Accept in Studio UI)
./bin/propose-edit --propose-mask --id fix01 --orig out/0001.png --region 128,128,256,256 --text "replace sign with blank stone"
./bin/propose-edit --verify-proposal --id fix01 --orig out/0001.png --prop out/0002.png --region 128,128,256,256
./bin/propose-edit --list
./bin/propose-edit --accept --id fix01   # or --reject --id fix01

# Inspect any PNG/JPG/SPV1/WAV/MP4/M4A asset (headers, dimensions, sample rate, duration)
./bin/om-media inspect out/0002.mp4

# Mix background + foreground stereo WAV tracks with custom gain and offset
./bin/om-media mix out/bg.wav out/voice.wav --out out/mix.wav --bg-gain 0.4 --fg-gain 1.0 --offset-ms 500

# Offline studio doctor (verifies binaries, ELF magic, pinned SHA-256 anchors & GPU nodes)
./bin/pulsar-doctor

# Live RTX 4090 SM_89 GPU kernel microbenchmarks (8 kernels: FP8, NVFP4, FlashAttention-2, DiT Ops)
./bin/gpu-bench --run
```

---

## 7. Custom / Community Workers (`worker=` in `models/*.tsv`)

Any Pure-Omega worker implementing the OmegaPulsar TSV pipe protocol can be plugged into a preset without editing core CLI code by adding a `worker` key to `models/<name>.tsv`:

```tsv
kind	img
worker	bin/omega-my-worker
diffusion	models/diffusion/my-model.gguf
steps	20
cfg	4.0
```
