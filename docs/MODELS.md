# Models for PS5LM Strata (`PPSA99582`)

The PS5 gives a native title **~11.59 GiB** free direct GDDR6 in TV mode (**~11.95 GiB** in Headless Boot) on **FW `14.42`**. PS5LM Strata's planner (`ps5/app/model_plan.cpp`) picks between two automatic paths:

1. **Path 1 — Full GPU Residency (fastest, zero SSD streaming):** used whenever weights + KV cache + recurrent state + `0.75 GiB` reserve fit in free GDDR6.
2. **Path 2 — Strata NVMe MoE Cache (`--disk-moe`):** used for oversized MoE models (`Qwen4-35B-A3B`, larger `Qwen3.6-35B-A3B` quants). Resident trunk + MTP stay in GDDR6 while cold routed experts stream via a **1-thread serialized `O_DIRECT` `pread` engine** (no `mmap`) into a pooled ClassLRU+CRF expert cache.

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

## Qwen4-35B-A3B Notes (Multi-Shard Engram)

- Download **both shards** (`-00001-of-00002.gguf` trunk and `-00002-of-00002.gguf` Engram) into the same folder (`/data/PS5LM/models/`).
- On `unsloth/Qwen4-35B-A3B-GGUF`, shard 2 (`10.73 GiB` Engram) is **bit-for-bit identical** across `UD-IQ2_XXS`, `UD-IQ2_XS`, `UD-IQ2_S`, `UD-Q2_K_XL`, and `UD-Q4_K_XL` — copy/rename it instead of re-downloading.
- Drop an optional `expert-profile-learned.bin` (`STRP` v1) beside the GGUF to pre-warm hot experts sequentially at startup. Updated profiles save automatically to `/data/PS5LM/profiles/`.

## Upstream Reference Models (Path 1 Full GPU)

| Model | Quant | Size | Notes |
|---|---|---:|---|
| **Qwen 3.8 27B** | `UD-Q2_K_XL` / `UD-IQ2_XXS` | `9.15` / `6.77 GiB` | `~20.3–20.7 tok/s` (`32k q4_0` / `64k q8_0`) |
| **Gemma 4 E4B QAT** | `Q4_0` | `4.28 GiB` | `~61 tok/s`, supports `mmproj` vision |
| **Llama 3.2 3B Instruct** | `Q4_K_M` | `1.9 GiB` | `~124 tok/s` |
| **Qwen 3.5 9B / Ornith 1.5 9B** | `Q4_K_M` | `5.3 GiB` | fast long-context hybrid options |
| **Granite 4.2 3B / 8B** | `Q4_K_M` | `2.09` / `4.98 GiB` | small smoke-test models |

## Where Models Go

PS5LM Strata scans:
- `/data/PS5LM/models` (recommended internal location)
- `/data/ps5-drive/models` and `/data/ps5-drive` (PS5Upload Mesh Drive staging)
- `/app0/models` (`/data/homebrew/PPSA99582/models`)
- `/mnt/ext0/PS5LM/models`, `/mnt/usb0/PS5LM/models`, `/mnt/usb1/PS5LM/models`
