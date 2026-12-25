# SigmaPulsar Agent Guide

SigmaPulsar is a local image generation studio with a plain-text CLI for coding and local agents.

## Studio layout

- `models/` — model weights and `.tsv` presets
- `out/` — generated PNGs (`0001.png`, ...) and masks (`0001_mask.png`, ...)
- `recipes.tsv` — append-only generation log (id, model, size, steps, cfg, seed, path, duration, prompt, ...)
- `notes.txt` — pending fix notes saved from the UI (`Highlight` + `Save note`)

## Output format

`--models`, `--recipe`, `--notes`, and `--agent` emit 0-space, zero-punctuation plain-text blocks separated by one blank line:

```text
<type> [id]
<key> <value>
```

Errors under `--agent` are printed to stdout as:

```text
error
message <reason>
```

## Commands

```bash
# List available model presets
./sigmapulsar --models

# Inspect a past generation
./sigmapulsar --recipe <id>

# Read pending UI fix notes (empty stdout if none)
./sigmapulsar --notes

# Remove a handled fix note (add --agent for error block on stdout)
./sigmapulsar --note-done <id>

# One-shot generation (prompt is positional)
./sigmapulsar --agent --model <id> [--size WxH] [--steps N] [--cfg F] [--seed N] [--n N] "<prompt>"

# Masked edit with a PNG mask (white = edit, black = keep; default strength 0.95)
./sigmapulsar --agent --model <id> --init out/0001.png --mask out/0001_mask.png --strength 0.95 "<prompt>"

# Masked edit with a rectangle (x,y,w,h)
./sigmapulsar --agent --model <id> --init out/0001.png --region 64,64,256,256 --strength 0.95 "<prompt>"
```

Notes:
- `--mask` also accepts `region:x,y,w,h`.
- `--size` and `--init` allow dimensions `64..4096` (multiples of 64) up to `9437184` total pixels (e.g. `3840x2176`, `3072x3072`); VAE tiling auto-enables above 4 MP.
- Masked edits default to `--strength 0.95` (`0.75` for unmasked `--init`), use a 12 px feathered blend, and record `init`, `mask`, and `strength` in `recipes.tsv` (printed by `--recipe <id>`).
- `ms` reports generation compute time in milliseconds (excluding model load).

## Warm-VRAM sessions (`--pipe`)

Keep the model loaded across multiple generations:

```bash
./sigmapulsar --pipe --model <id>
```

1. Wait for `READY` on stdout.
2. Send one command or prompt per line on stdin.
3. Read responses: `PROG <step> <steps>`, `OK\t<id>\t<path>\t<ms>\t<seed>`, or `ERR <message>`.

Pipe commands (send with no argument to clear `ref`, `init`, `mask`, `strength`, `neg`, or `lora`):
- `:model <id>` `:size WxH` `:steps N` `:cfg F` `:seed <N|random>` `:n N`
- `:neg <text>` `:lora <name[:weight]>` `:ref <path>`
- `:init <path>` `:mask <path|region:x,y,w,h>` `:strength <0.0-1.0>`
- `quit`

## Handling UI fix notes

1. Run `./sigmapulsar --notes`.
2. For each `note <id>`, inspect `image`, `mask`, `region`, and `text` (and optionally `./sigmapulsar --recipe <id>` for original model/seed/prompt).
3. Run a masked edit with `--init <image> --mask <mask>` (or via `--pipe`).
4. Run `./sigmapulsar --note-done <id>` when finished.
