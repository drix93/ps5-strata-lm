# Models for PS5LM Strata (`PPSA99582`)

The PS5 gives a native title **~11.59 GiB** free direct GDDR6 in TV mode (**~11.95 GiB** in Headless Boot) on **FW `14.42`**. PS5LM Strata's planner (`ps5/app/model_plan.cpp`) picks between two automatic paths:

1. **Path 1 — Full GPU Residency (fastest, zero SSD streaming):** used whenever weights + KV cache + recurrent state + `0.75 GiB` reserve fit in free GDDR6.
2. **Path 2 — Strata NVMe MoE Cache (`--disk-moe`) & Disk-Backed PLE (`--lazy-mode on`):** used for oversized MoE models (`Qwen4-35B-A3B`, `Gemma 4 26B-A4B QAT`, `Inkling-2-Mini`, larger `Qwen3.6-35B-A3B` quants) and large per-layer embedding tables (`Gemma 4 E4B`). Resident trunk + MTP stay in GDDR6 while cold routed experts and PLE rows stream via a **1-thread serialized `O_DIRECT` `pread` engine** (no `mmap`) into a pooled ClassLRU+CRF expert cache (with Pass 4 `<= 3.5 GiB` RADV bank splitting and an adaptive `32 MiB` PLE row cache).

## Tested Live on PS5 (`CFI-1015A`, FW `14.42`) — Head-to-Head

Measured with identical deterministic streaming prompts (`short_code`: ~50–92 prompt / 384 gen; `long_prefill`: ~1,318–1,360 prompt / 512 gen; `temperature: 0`, `seed: 42`, `cache_prompt: false`) and live `ps5-exporter v0.3.2` telemetry on `:9100`.

| Model | App / Mode | Plan | Prompt (`short` / `long`) | Decode (`short` / `long`) | Avg / Peak Power, Temps, J/tok |
|---|---|---|---:|---:|---|
| **`Qwen3.6-35B-A3B-UD-IQ2_XXS`** (`10.02 GiB`) | **Strata `v0.10.7`** (TV Sleep) | `32k q8_0` (Full GPU) | **185.8 / 243.2 tok/s** | **77.7 / 76.8 tok/s** | `177–185 W` avg / `203 W` pk, `67 °C`, `2.28–2.40 J/tok` |
| **`Qwen3.6-35B-A3B-UD-IQ2_XXS`** (`10.02 GiB`) | **Strata `v0.10.7`** (TV Active) | `32k q8_0` (Full GPU) | **182.9 / 237.6 tok/s** | **76.7 / 75.8 tok/s** | `174–188 W` avg / `204 W` pk, `67 °C`, `2.27–2.48 J/tok` |
| **`Qwen3.6-35B-A3B-UD-IQ2_XXS`** (`10.02 GiB`) | Plus `v0.8.4` *(int temp)* | `16k q4_0` (Full GPU) | `121.2 / 221.4 tok/s` | `75.0 / 72.9 tok/s` | `157–180 W` avg / `191 W` pk, `63 °C`, `2.10–2.47 J/tok` |
| **`Qwen3.8-27B-UD-Q2_K_XL`** (`9.27 GiB`) | **Strata `v0.10.7`** (TV Sleep, no MTP\*) | `32k q8_0` (Full GPU) | **72.5 / 120.4 tok/s** | **20.7 / 20.6 tok/s** | `207–212 W` avg / `223 W` pk, `75 °C` (`31%` fan), `10.0–10.3 J/tok` |
| **`Qwen3.8-27B-UD-Q2_K_XL`** (`9.27 GiB`) | **Strata `v0.10.7`** (TV Active, no MTP\*) | `32k q8_0` (Full GPU) | **72.1 / 119.6 tok/s** | **20.4 / 20.3 tok/s** | `198–209 W` avg / `221 W` pk, `69 °C`, `9.71–10.3 J/tok` |
| **`Qwen3.8-27B-UD-Q2_K_XL`** (`9.27 GiB`) | Plus `v0.8.4` *(int temp)* | `32k q4_0` (Full GPU) | `60.4 / 97.4 tok/s` | `20.2 / 20.0 tok/s` | `203–217 W` avg / `231 W` pk, `72 °C`, `10.0–10.8 J/tok` |
| **`Qwen4-35B-A3B-UD-IQ2_XS`** (`12.11 + 10.73 GiB`) | **Strata `v0.10.7`** (Strata NVMe + MTP) | `32k q8_0`, `6.5 GiB` cache (`68%`) | **12.9 / 24.3 tok/s** | **14.5 / 20.7 tok/s** *(96.1% hit, 61.1–61.5% MTP)* | `76–94 W` avg / `119 W` pk, `53–65 °C`, `4.55–5.20 J/tok` |
| **`Qwen4-35B-A3B-UD-IQ2_XS`** (`12.11 + 10.73 GiB`) | Plus `v0.8.4` | — | **won't fit** | `needs 13.0 GiB with a 4k context; 11.0 GiB is free` | — |

> **Notes:**
> - **VRAM budget:** **PS5LM Strata `v0.10.7`** gets **`11.59 / 12.00 GiB`** free (`12,204 MiB` process memory on Qwen3.6) vs **`11.03 / 11.44 GiB`** on **PS5LM Plus `v0.8.4`** (`11,740 MiB` on Qwen3.6, `11,308 MiB` on Qwen3.8).
> - **Qwen3.6 vs Qwen3.8 efficiency:** Qwen3.6 MoE (3B active) decodes **3.8× faster** than dense Qwen3.8-27B at **~4× lower energy per token** (`2.3–2.5` vs `9.7–10.3 J/tok`) and **8–11 °C cooler**.
> - **Qwen3.8-27B-UD-Q2_K_XL MTP fix (`v0.10.8`):** on `v0.10.7`, `model_plan.cpp` auto-enabled `--spec-type draft-mtp` whenever `nextn_predict_layers > 0`, adding ~`0.65 GiB` CPU heap + `171 MiB` Vulkan compute buffer and OOMing in TV mode even at `16k q4_0` (`vk::Device::allocateMemory: ErrorOutOfDeviceMemory`). **`v0.10.8`** adds a `+0.90 GiB` Path-1 MTP reserve check (`Plan::use_mtp`), so `Qwen3.8-27B-UD-Q2_K_XL` auto-plans cleanly at **`32k q8_0`** (no MTP) with `0.57 GiB` free while Path-2 Strata NVMe (`Qwen4`) keeps `draft-mtp` active.
> - **PS5LM Plus `v0.8.4` FW `14.42` JSON float bug:** any request with a floating-point JSON number (e.g. `"temperature": 0.0`) aborts at `nlohmann::json.hpp:8314` (`strtod` assertion). Passing integer `"temperature": 0` bypasses it. Strata fixes `localeconv` cleanly.
> - **Tip:** `Qwen3.6-35B-A3B-UD-IQ2_XXS` also fits `64k q4_0` completely in GDDR6 (`11.23 / 11.59 GiB`) if you bump **Settings > Model > Longest context** to `64k`. For `UD-IQ2_M` (`10.73 GiB`), Headless Boot fits 100% GPU (`11.93 / 11.95 GiB`).

## Gemma 4 & Inkling 2 — Live In-App Benchmarks (`v0.10.11`–`v0.10.14`, FW `14.42`)

Measured via the built-in **Model Benchmark** (`quick` scope, prompt `n=355–361`, `128` generated tokens, `temperature: 0`, `seed: 42`, live `ps5-exporter v0.3.2` telemetry, saved to `/data/ps5-drive/benchmarks.txt`):

| Model | Plan | Prefill (`pp`) | Decode (`tg`) | TTFT | Avg Power / J/tok / SoC | Free VRAM / Notes |
|---|---|---:|---:|---:|---|---|
| **`gemma-4-E4B_q4_0-it`** (`4.80 GiB`) | `64k q4_0` (GPU + disk PLE) | **621.8 tok/s** | **61.56 tok/s** | **0.58s** | `156 W`, `2.53 J/tok`, `47 °C` | **`7.64 GiB` free**; `2.15 GiB` PLE kept on NVMe (`0.41 GiB` peak CPU heap) |
| **`gemma-4-26B-A4B-it-UD-Q2_K_XL`** (`9.82 GiB`) | `32k q8_0` (Full GPU) | 227.8 tok/s | **67.32 tok/s** | 1.59s | `181 W`, `2.69 J/tok`, `48 °C` | `0.22 GiB` free (also fits `64k q4_0`); first cold load takes ~2.5 min for Vulkan shader compile |
| **`gemma-4-26B-A4B-it-qat-UD-Q4_K_XL`** (`13.27 GiB`) | `32k q8_0`, `8.19 GiB` cache (`68.5%`) | 40.9 tok/s | 20.76 tok/s | 8.83s | **`86 W`**, `4.16 J/tok`, `46 °C` | `0.67 GiB` free; `94.3%` expert hit rate; requires Pass 4 `<= 3.5 GiB` RADV bank splitting |
| **`Inkling-2-Mini-UD-IQ3_XXS`** (`10.86 GiB`) | `32k q8_0`, `7.39 GiB` cache (`77.1%`) | 32.0 tok/s | 15.84 tok/s | 11.10s | `119 W`, `7.54 J/tok`, `47 °C` | `1.36 GiB` free; `97.1%` expert hit rate; `inkling2_loop` physical-layer deduplication |

> **Note:** On **Gemma 4 E4B**, `per_layer_token_embd.weight` is `2.153 GiB`, which exceeds the PS5's `2.14 GiB` CPU heap. **`v0.10.14`** routes Gemma 4 PLE lookups through `llama_disk_store` with an adaptive `32 MiB` cache (`2,048` slots × `8,820` B = `17.2 MiB`), dropping peak CPU heap to `0.41 GiB` and leaving `7.64 GiB` free at `64k q4_0`.

## Qwen4-35B-A3B Notes (Multi-Shard Engram)

- Download **both shards** (`-00001-of-00002.gguf` trunk and `-00002-of-00002.gguf` Engram) into the same folder (`/data/PS5LM/models/`).
- On `unsloth/Qwen4-35B-A3B-GGUF`, shard 2 (`10.73 GiB` Engram) is **bit-for-bit identical** across `UD-IQ2_XXS`, `UD-IQ2_XS`, `UD-IQ2_S`, `UD-Q2_K_XL`, and `UD-Q4_K_XL` — copy/rename it instead of re-downloading.
- Drop an optional `expert-profile-learned.bin` (`STRP` v1) beside the GGUF to pre-warm hot experts sequentially at startup. Updated profiles save automatically to `/data/PS5LM/profiles/`.

## Upstream Reference Models (Path 1 Full GPU)

| Model | Quant | Size | Notes |
|---|---|---:|---|
| **Qwen 3.8 27B** | `UD-Q2_K_XL` / `UD-IQ2_XXS` | `9.15` / `6.77 GiB` | `~20.3–20.7 tok/s` (`32k q4_0` / `64k q8_0`) |
| **Gemma 4 E4B QAT** | `Q4_0` | `4.80 GiB` | `61.56 tok/s` decode / `621.8 tok/s` prefill at `64k q4_0` (disk PLE, `7.64 GiB` free), supports `mmproj` vision |
| **Llama 3.2 3B Instruct** | `Q4_K_M` | `1.9 GiB` | `~124 tok/s` |
| **Qwen 3.5 9B / Ornith 1.5 9B** | `Q4_K_M` | `5.3 GiB` | fast long-context hybrid options |
| **Granite 4.2 3B / 8B** | `Q4_K_M` | `2.09` / `4.98 GiB` | small smoke-test models |

## Where Models Go

PS5LM Strata scans:
- `/data/PS5LM/models` (recommended internal location)
- `/data/ps5-drive/models` and `/data/ps5-drive` (PS5Upload Mesh Drive staging)
- `/app0/models` (`/data/homebrew/PPSA99582/models`)
- `/mnt/ext0/PS5LM/models`, `/mnt/usb0/PS5LM/models`, `/mnt/usb1/PS5LM/models`
