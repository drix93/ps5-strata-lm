# Models for PS5LM Strata (`PPSA99582`)

The PS5 gives a native title **~11.59 GiB** free direct GDDR6 in TV mode (**~11.95 GiB** in Headless Boot) on **FW `14.42`**. PS5LM Strata's planner (`ps5/app/model_plan.cpp`) picks between two automatic paths:

1. **Path 1 — Full GPU Residency (fastest, zero SSD streaming):** used whenever weights + KV cache + recurrent state + `0.75 GiB` reserve fit in free GDDR6.
2. **Path 2 — Strata NVMe MoE Cache (`--disk-moe`):** used for oversized MoE models (`Qwen4-35B-A3B`, larger `Qwen3.6-35B-A3B` quants). Resident trunk + MTP stay in GDDR6 while cold routed experts stream via a **1-thread serialized `O_DIRECT` `pread` engine** (no `mmap`) into a pooled ClassLRU+CRF expert cache.

## Tested Live on PS5 (`CFI-1015A`, FW `14.42`)

| Model | File Size | Mode | Plan | Prompt | Decode | Peak Power / Temps |
|---|---:|---|---|---:|---:|---|
| **`Qwen3.6-35B-A3B-UD-IQ2_XXS`** | `10.02 GiB` | **Full GPU (TV)** | `32k q8_0` (`11.2 / 11.6 GiB`) | **153.2 tok/s** | **76.3–77.4 tok/s** *(max 78.5)* | `177.4 W`, `51 °C` SoC / `61 °C` CPU |
| **`Qwen4-35B-A3B-UD-IQ2_XS`** *(2 shards)* | `12.11 GiB` + `10.73 GiB` Engram | **Strata NVMe (Headless)** | `32k q8_0`, `6,968 MiB` cache (`71.8%` experts, MTP) | **13.2 tok/s** | **13.6 tok/s** *(96.8% hit)* | `43 °C` CPU / `40 °C` SoC |
| **`Qwen4-35B-A3B-UD-IQ2_XS`** *(2 shards)* | `12.11 GiB` + `10.73 GiB` Engram | **Strata NVMe (TV)** | `32k q8_0`, `6,606 MiB` cache (`68.0%` experts, MTP) | **10.7 tok/s** | **14.4 tok/s** *(92.8% hit, 72% MTP)* | — |

> **Tip:** `Qwen3.6-35B-A3B-UD-IQ2_XXS` also fits `64k q4_0` completely in GDDR6 (`11.23 / 11.59 GiB`) if you bump **Settings > Model > Longest context** to `64k`. For `UD-IQ2_M` (`10.73 GiB`), Headless Boot fits 100% GPU (`11.93 / 11.95 GiB`).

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
