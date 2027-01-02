<p align="center"><img src="docs/media/app/icon.png" width="128" alt="PS5LM Strata app icon"></p>

# PS5LM Strata

**Strata-style Qwen4 / Engram / MTP, Gemma 4 (disk-backed PLE), Inkling 2, and full-GPU MoE inference on a jailbroken PlayStation 5.** A native app (`PPSA99582`) built on `llama.cpp` (`b13023`) with Vulkan/RADV, live FW `14.42` hardware telemetry, a TV dashboard, a zero-GPU-load `:8082` Remote Pulse web mirror, configurable API/Web ports, a 12-connection mbedTLS Hugging Face downloader with auto fit badges, an in-app per-context model benchmark suite, a resumable dual-source auto-updater, an in-app NVMe I/O probe, and OpenAI/Anthropic-compatible APIs on your LAN.

> **Credits & Upstream Lineage (GPL-3.0-or-later):**
> PS5LM Strata is a fork of **[PS5LM Plus](https://github.com/abhi245y/PS5LM-Plus)** by **abhi245y** (native PS5 GPU title, TV dashboard, planner, and model market), which itself grew out of **[PS5LM](https://github.com/cobanov/PS5LM)** by **Mert Cobanov** (original PS5 `llama.cpp` port, payload, and console research).
> It also depends on:
> - **[PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan)**, **PS5_Mesa**, and **PS5_PayloadSDK** by **Mihawk-99** (RADV Vulkan 1.4 port & native title tooling)
> - **[ps5-opengl](https://github.com/BlackBearRevived/ps5-opengl)** and **[ps5-homebrew-ui](https://github.com/BlackBearRevived/ps5-homebrew-ui)** by **BlackBearRevived** (OpenGL 4.6 runtime & Pulse UI kit)
> - **[llama.cpp](https://github.com/ggml-org/llama.cpp)** (`ggml-org`), **[ps5-payload-dev SDK](https://github.com/ps5-payload-dev/sdk)** (**John Törnblom**), and **[ps5-exporter](https://github.com/Marice/ps5-exporter)** (**Marice**)
>
> All original copyright notices and the GPL-3.0-or-later license are preserved. The original payload's README is kept in [docs/PAYLOAD.md](docs/PAYLOAD.md).

<p align="center">
  <img src="docs/media/app/dashboard-generating.jpg" width="860" alt="PS5LM Strata v0.10.7 dashboard generating Qwen3.6-35B-A3B-UD-IQ2_XXS at 77.4 tok/s with 176 W SoC power and live thermals on FW 14.42">
  <br><sub>PS5LM Strata <code>v0.10.7</code> on FW <code>14.42</code>: <strong>Qwen3.6-35B-A3B UD-IQ2_XXS</strong> generating at <strong>77.4 tok/s</strong> (153 tok/s prompt, 100% GPU, 176 W SoC, 49 &deg;C SoC / 59 &deg;C CPU, fan 19%)</sub>
</p>

## What it does

A payload gets about 6 GiB of memory and no GPU. A native app (a title) gets the console's 12 GiB of direct memory and the GPU, so PS5LM Strata runs `llama-server` with `ggml-vulkan` on Mihawk-99's RADV port in one 12 GiB unified device heap. For oversized MoEs like **Qwen4-35B-A3B**, it adds a Strata-style **single-thread `O_DIRECT` NVMe expert cache + `pread` Engram** path so models larger than GDDR6 still run on the GPU with zero `mmap` bloat.

## Why PS5LM Strata over PS5LM Plus?

PS5LM Strata builds directly on **[PS5LM Plus](https://github.com/abhi245y/PS5LM-Plus)**'s native GPU foundation and Pulse UI while solving the main limitations hit on newer firmware and oversized MoE models. *(Note: it is a Strata-inspired `llama.cpp` + Vulkan/RADV tiering engine, not a port of the CUDA desktop Strata binary.)*

| Area | PS5LM Plus `v0.8.4` (`PPSA99581`) | **PS5LM Strata `v0.10.14` (`PPSA99582`)** |
|---|---|---|
| **Models > 11.6 GiB & Oversized PLE/MoE** | Rejected (`needs 13.0 GiB; 11.0 free`); no SWA/shared-KV Gemma 4 math | **Strata NVMe + disk-backed PLE:** **Qwen4 + Engram** (`14.5–20.7 tok/s`, `96.1%` hit), **Gemma 4 26B-A4B QAT** (`13.27 GiB`, `20.76 tok/s`, `94.3%` hit, `86 W`, RADV `<= 3.5 GiB` bank splitting), **Gemma 4 E4B disk PLE** (`621.8 pp / 61.56 tg`, `7.64 GiB` free VRAM at `64k q4_0`), and **Inkling-2-Mini** (`inkling2_loop`, `97.1%` hit) |
| **Usable Direct GDDR6 (FW `14.42`)** | `11.03 / 11.44 GiB` free | **`11.59 / 12.00 GiB`** free (**+0.56 GiB** TV; **~11.95 GiB** Headless Boot) — unlocks **`32k q8_0`** on Qwen3.6 (vs `16k q4_0`) & Qwen3.8 (vs `32k q4_0`) |
| **Engine & Speed** | Older `llama.cpp` (Oct 2026) | Newer `llama.cpp` (`b13023`) — **+50.9% short / +7.3% long prompt** & **+2.3–4.0% decode** on Qwen3.6; **+19.3% short / +22.8% long prompt** & **+1.0–1.3% decode** at lower power on Qwen3.8 |
| **FW `14.42` OpenAI / Agent Compatibility** | Crashes on JSON floats (`"temperature": 0.0` triggers `nlohmann::json.hpp:8314` `strtod`/`localeconv` assert) | **CI-gated `localeconv` fix** — works cleanly with OpenCode, DSH, Claude Code, `codex`, and standard OpenAI clients out of the box |
| **Model Store & Downloads** | Single-shot `3–6 MB/s` `libSceHttp2`; misses subdirectory quants | **Recursive HF search + auto `FITS GPU` / `STRATA NVME` / `WON'T FIT` badges** & **12-connection mbedTLS 3.6.7** downloader with `.pieces` resume |
| **Networking & Benchmarking** | Fixed `:8081` port; no built-in benchmark | **Configurable API & Web ports** + **in-app per-context benchmark suite** (TV + `:8082`, exports `/data/ps5-drive/benchmarks.txt`) |
| **Remote Control & Monitoring** | TV dashboard only | **`:8082` Remote Pulse Web Dashboard** — concurrent handlers, live SVG sparklines, 17 temps, logs, model switching & settings from PC/phone with zero PS5 GPU load |
| **Display Overhead & VRAM Mode** | Always renders 60 Hz TV UI | **TV Screen Sleep** (`Options` / `:8082`, **+1.3–2.4%** speed) & opt-in **Headless Boot** (+370–420 MiB GDDR6) |
| **App Updates** | Manual uninstall + PS5 reboot + reinstall | **Resumable dual-source auto-updater** (GitHub Releases + `/data/ps5-drive`, 4 MiB Range `FastHttpClient`, fSELF + SHA-256 verified, **no reboot**, works during concurrent model downloads) |
| **FW `14.42` Telemetry & Coexistence** | Upstream `ps5-exporter` fails above FW `13.60` (`-ENOSYS`) | Bundled **`ps5-exporter v0.3.2`** rebuilt with FW `14.42` SDK offsets (8-rail watts, 17 temps, fan %, real drive space), built-in NVMe I/O probe, and separate `PPSA99582` ID that coexists cleanly with `PPSA99581` (shares `/data/PS5LM/models` + scans `/data/ps5-drive`) |

### Head-to-Head on PS5 (CFI-1015A, FW `14.42`): PS5LM Strata `v0.10.7` vs PS5LM Plus `v0.8.4`

Identical hardware, models, and deterministic streaming prompts (`short_code`: ~50–92 prompt / 384 gen; `long_prefill`: ~1,318–1,360 prompt / 512 gen; `temperature: 0`, `seed: 42`, `cache_prompt: false`). Power & temps sampled live via `ps5-exporter v0.3.2` (`:9100`).

| Model | App / Mode | Context & KV | Prompt (`short` / `long`) | Decode (`short` / `long`) | Peak Power / Temps |
|---|---|---|---:|---:|---|
| **Qwen3.6-35B-A3B UD-IQ2_XXS** (`10.02 GiB`) | **PS5LM Strata `v0.10.7`** (TV Sleep) | `32k q8_0` | **185.8 / 243.2 tok/s** | **77.7 / 76.8 tok/s** | `203 W`, `67 °C`, `2.28–2.40 J/tok` |
| **Qwen3.6-35B-A3B UD-IQ2_XXS** (`10.02 GiB`) | **PS5LM Strata `v0.10.7`** (TV Active) | `32k q8_0` | **182.9 / 237.6 tok/s** | **76.7 / 75.8 tok/s** | `204 W`, `67 °C`, `2.27–2.48 J/tok` |
| **Qwen3.6-35B-A3B UD-IQ2_XXS** (`10.02 GiB`) | PS5LM Plus `v0.8.4` *(int temp)* | `16k q4_0` | `121.2 / 221.4 tok/s` | `75.0 / 72.9 tok/s` | `191 W`, `63 °C`, `2.10–2.47 J/tok` |
| **Qwen3.8-27B UD-Q2_K_XL** (`9.27 GiB`) | **PS5LM Strata `v0.10.7`** (TV Sleep, no MTP\*) | `32k q8_0` | **72.5 / 120.4 tok/s** | **20.7 / 20.6 tok/s** | `223 W`, `75 °C`, fan `31%`, `10.0–10.3 J/tok` |
| **Qwen3.8-27B UD-Q2_K_XL** (`9.27 GiB`) | **PS5LM Strata `v0.10.7`** (TV Active, no MTP\*) | `32k q8_0` | **72.1 / 119.6 tok/s** | **20.4 / 20.3 tok/s** | `221 W`, `69 °C`, `9.71–10.3 J/tok` |
| **Qwen3.8-27B UD-Q2_K_XL** (`9.27 GiB`) | PS5LM Plus `v0.8.4` *(int temp)* | `32k q4_0` | `60.4 / 97.4 tok/s` | `20.2 / 20.0 tok/s` | `231 W`, `72 °C`, `10.0–10.8 J/tok` |
| **Qwen4-35B-A3B UD-IQ2_XS** (`12.11 + 10.73 GiB`) | **PS5LM Strata `v0.10.7`** (Strata NVMe + MTP) | `32k q8_0` (`6.5G` cache) | **12.9 / 24.3 tok/s** | **14.5 / 20.7 tok/s** *(96.1% hit)* | `119 W`, `65 °C`, `4.55–5.20 J/tok` |
| **Qwen4-35B-A3B UD-IQ2_XS** (`12.11 + 10.73 GiB`) | PS5LM Plus `v0.8.4` | — | **won't fit** | `needs 13.0 GiB; 11.0 free` | — |

> **Key takeaways from the live comparison:**
> - **VRAM budget:** **PS5LM Strata `v0.10.7`** exposes **`11.59 / 12.00 GiB`** free direct GDDR6 vs **`11.03 / 11.44 GiB`** on PS5LM Plus `v0.8.4` (`+0.56 GiB`), unlocking **`32k q8_0`** on Qwen3.6 (vs `16k q4_0`) and Qwen3.8 (vs `32k q4_0`).
> - **Speed:** Strata beats Plus on every metric — **+50.9%** short / **+7.3%** long prompt & **+2.3–4.0%** decode on Qwen3.6, and **+19.3%** short / **+22.8%** long prompt & **+1.0–1.3%** decode (at lower power & heat!) on Qwen3.8. Turning on **TV Screen Sleep** adds another **+1.3–2.4%**.
> - **Stability:** PS5LM Plus `v0.8.4` crashes on FW `14.42` whenever an OpenAI request contains a JSON float (`"temperature": 0.0` triggers `nlohmann::json.hpp:8314` `strtod` assertion); integer `"temperature": 0` works around it. Strata fixes `localeconv` cleanly.
> - **\*`v0.10.7` → `v0.10.8` Qwen3.8 MTP fix:** on `v0.10.7`, auto-enabling `--spec-type draft-mtp` on dense `Qwen3.8-27B-UD-Q2_K_XL` added ~`0.65 GiB` CPU heap + `171 MiB` Vulkan compute buffer, exceeding `11.59 GiB` in TV mode even at `16k q4_0`. **`v0.10.8`** adds a `+0.90 GiB` Path-1 MTP reserve check (`model_plan.cpp`), so `Qwen3.8-27B-UD-Q2_K_XL` auto-loads cleanly at **`32k q8_0`** (no MTP) straight from the Model Library while keeping MTP active on Path-2 Strata NVMe (`Qwen4`).

*Earlier upstream PS5LM Plus reference figures (FW `13.00`):* `Gemma 4 E4B QAT q4_0` (`61 tok/s`), `Llama 3.2 3B Instruct Q4_K_M` (`124 tok/s`).

### Gemma 4 & Inkling 2 Benchmarks (`v0.10.11`–`v0.10.14`, FW `14.42`)

Measured via the built-in **Model Benchmark** (`quick` scope, deterministic prompt `n=355–361`, `128` generated tokens, `temperature: 0`, `seed: 42`, live `ps5-exporter v0.3.2` telemetry, exported to `/data/ps5-drive/benchmarks.txt`):

| Model | Size | Ctx / KV | Prefill (`pp`) | Decode (`tg`) | TTFT | Avg Power / J/tok / SoC | Mode & vs PS5LM Plus |
|---|---:|---|---:|---:|---:|---|---|
| **`gemma-4-E4B_q4_0-it`** | `4.80 GiB` | `64k q4_0` | **621.8 tok/s** | **61.56 tok/s** | **0.58s** | `156 W`, `2.53 J/tok`, `47 °C` | GPU resident + disk PLE (`7.64 GiB` free VRAM, `0.41 GiB` peak CPU heap) — ties/edges out Plus's published `61 tok/s` while keeping the `2.15 GiB` PLE on NVMe |
| **`gemma-4-26B-A4B-it-UD-Q2_K_XL`** | `9.82 GiB` | `32k q8_0` | 227.8 tok/s | **67.32 tok/s** | 1.59s | `181 W`, `2.69 J/tok`, `48 °C` | 100% GPU (`0.22 GiB` free; also fits `64k q4_0`) — rejected by Plus's planner |
| **`gemma-4-26B-A4B-it-qat-UD-Q4_K_XL`** | `13.27 GiB` | `32k q8_0` | 40.9 tok/s | 20.76 tok/s | 8.83s | **`86 W`**, `4.16 J/tok`, `46 °C` | Strata NVMe (`8.19 GiB` / `68.5%` cache, **`94.3%` hit**) — won't fit on Plus |
| **`Inkling-2-Mini-UD-IQ3_XXS`** | `10.86 GiB` | `32k q8_0` | 32.0 tok/s | 15.84 tok/s | 11.10s | `119 W`, `7.54 J/tok`, `47 °C` | Strata NVMe (`7.39 GiB` / `77.1%` cache, **`97.1%` hit**) — won't fit on Plus |

<table>
  <tr>
    <td><img src="docs/media/app/library.jpg" alt="Model library showing Qwen3.6-35B-A3B-UD-IQ2_XXS loaded (100% GPU) and Qwen4-35B-A3B-UD-IQ2_XS (Strata NVMe)"></td>
    <td><img src="docs/media/app/dashboard-qwen.jpg" alt="Loaded model details panel for Qwen3.6-35B-A3B-UD-IQ2_XXS showing plan and llama-server arguments"></td>
  </tr>
  <tr>
    <td align="center">Model library: full-GPU Qwen 3.6 &amp; Strata NVMe Qwen 4</td>
    <td align="center">Loaded model details: planner output &amp; exact arguments</td>
  </tr>
  <tr>
    <td><img src="docs/media/app/network-overlay.jpg" alt="Touchpad Network & Endpoints overlay showing PS5 IP address and API/chat/dashboard URLs"></td>
    <td><img src="docs/media/app/settings-updates.jpg" alt="Settings Updates screen showing installed v0.10.7 and up-to-date status"></td>
  </tr>
  <tr>
    <td align="center">Touchpad overlay: click-to-reveal PS5 IP &amp; endpoints</td>
    <td align="center">In-app updater: dual-source atomic updates (no reboot)</td>
  </tr>
  <tr>
    <td><img src="docs/media/app/dashboard-gemma4.jpg" alt="PS5LM Strata v0.10.13 dashboard with Gemma 4 26B-A4B UD-Q2_K_XL generating at 67.8 tok/s (228 tok/s prompt) at 100% GPU residency"></td>
    <td><img src="docs/media/app/benchmarks-modal.jpg" alt="In-app Model Benchmark modal on PS5LM Strata v0.10.14 listing saved results for Gemma 4 E4B, Gemma 4 26B-A4B, Inkling-2-Mini, and Qwen3.6"></td>
  </tr>
  <tr>
    <td align="center">Gemma 4 26B-A4B UD-Q2_K_XL at 67.8 tok/s (100% GPU, 32k q8_0)</td>
    <td align="center">In-app Model Benchmark leaderboard on v0.10.14</td>
  </tr>
</table>

## Features

- **TV Pulse Dashboard (`1920x1080`):** live generation speed & history, GPU/CPU load, SoC power (`W`, `J/tok`, `Wh`), all 17 temperature sensors + fan duty, unified 12 GiB memory breakdown, context usage, real drive free space, and loaded model stats. Header stacks `API :8081` and `Web :8082` compactly without colliding with the tab bar; press **Touchpad** to reveal the PS5 IP and endpoint URLs.
- **Remote Pulse Web Dashboard (default port `8082`):** zero-GPU-load browser mirror (`http://<console IP>:8082/`) with live SVG sparklines, all 17 sensor pills, Strata MoE hit/miss counters, model switching, configurable API/Web ports, full settings control, `app.log`/`llama.log` tailing, TV Screen Sleep toggle, and HTTP `press`/`screenshot`/`bench_dl`/`/api/screen.bmp` endpoints. Click the stacked `API :8081 / Web :8082` button to toggle the PS5 IP inline.
- **Configurable API & Web Ports:** change both the `llama-server` API port (default `8081`) and the Remote Pulse web port (default `8082`) in **Settings > Network** on the TV (preset steppers on Left/Right, fine `±1` tuning on `L2`/`R2`) or via the **Network & Ports** card on the web dashboard.
- **Strata NVMe MoE Cache + `pread` Engram / Disk PLE + MTP:** models larger than GDDR6 automatically use a zero-RAM `DISK` buffer backed by a **1-thread serialized `O_DIRECT` `pread` engine** (tuned to measured PS5 `/data` NVMe throughput: `1,763 MB/s` seq 8 MiB, `1,118 MB/s` random 2 MiB @ 1 thread vs `222 MB/s` @ 4 threads), direct-mapped Engram caching (zero `mmap`), adaptive **32 MiB disk-backed PLE row caching** for both Qwen4 and Gemma 4 E4B/E2B, **Pass 4 `<= 3.5 GiB` bank splitting** to stay under RADV's 4 GiB limit (fixing `Gemma 4 26B-A4B QAT` fused `gate_up_exps`), looped-layer expert deduplication for `inkling2_loop`, ClassLRU+CRF hot expert pool, optional `expert-profile-learned.bin` (`STRP` v1) pre-warming for Qwen4, and built-in MTP speculative decoding.
- **TV Screen Sleep & Headless Boot:** press **Options** (or toggle in **Settings > Display** / `:8082`) to sleep the TV and stop all 60 Hz OpenGL/RADV redraws while inference keeps running. Opt-in **Headless Boot** skips `Display::open()` on launch to reclaim **~370–420 MiB** of direct GDDR6 for extra Strata expert cache (restorable via **Options**, `:8082`, or a `wake-tv` file in `/data/PS5LM` or `/data/ps5-drive`).
- **Native Dual-Source In-App Auto-Updater:** checks `/data/ps5-drive/PPSA99582` (offline) and **GitHub Releases** (`update-manifest.json`) immediately on boot (plus a +12 s retry, 60 s local poll, and 15 min remote poll). When a newer version is found, the **Settings** tab, **Updates** rail item, and **Install update & restart** row pulse in emerald-teal. Verifies fSELF magic (`0x1D3D154F`) and SHA-256, updates `eboot.bin`, `param.json`, and `payloads/ps5-exporter.elf` atomically in-place (**no uninstall, no reboot**), and restarts cleanly preserving your loaded model.
- **FW `14.42` Hardware Telemetry (`ps5-exporter v0.3.2`):** upstream release binaries stopped at FW `13.60` (`-ENOSYS` before `main()`). CI compiles unmodified `Marice/ps5-exporter` `v0.3.2` against `ps5-payload-dev/sdk` (`ca939c8d`, FW `14.42` offsets) and bundles it into `payloads/ps5-exporter.elf`, unlocking Power, Thermals, Fan, CPU Clock, and real storage space automatically on port `9100`.
- **Model Library, Get Models (Auto Fit Badges), Fast Downloads & Logs:** browse `.gguf` files on internal storage, M.2, or USB; recursively search Hugging Face GGUF repos (including subdirectory quants and multi-part splits) with automatic **`FITS GPU` / `STRATA NVME` / `WON'T FIT`** badges; download over **12 parallel keep-alive mbedTLS 3.6.7** connections with `.pieces` bitmap resume and SHA-256 verification; and read scrollable `app.log`/`llama.log` with errors-only filter.
- **In-App Model Benchmark:** press **Square** on any fitting model in the **Model Library**, open **Settings > Model > Model benchmark**, or use the **Benchmarks** tab on the Remote Pulse Web Dashboard to run deterministic `/completion` probes (16-tok warmup + 128-tok timed decode) across every fitting context tier (`4k`–`128k`) or a quick single-tier run. Captures prefill/decode tok/s, TTFT, MTP acceptance %, Strata MoE hit rate, SoC watts, `J/tok`, and peak temperatures; persists results to `/data/PS5LM/benchmarks.json` and `/data/ps5-drive/benchmarks.txt`.
- **NVMe I/O Probe:** built-in **Settings > App > NVMe I/O probe** measures random `0.5–2 MiB` read throughput and writes `/data/ps5-drive/ioprobe-results.txt`.

<p align="center">
  <img src="docs/media/app/web-dashboard.jpg" width="860" alt="Remote Pulse Web Dashboard served on port 8082 showing live sparklines, 17 thermal sensors, and Qwen3.6-35B-A3B metrics">
  <br><sub>Remote Pulse Web Dashboard (<code>http://&lt;console IP&gt;:8082/</code>) with zero PS5 GPU rendering overhead, all 17 sensor pills, and click-to-reveal IP</sub>
</p>

## On your network

- **OpenAI & Anthropic API:** `http://<console IP>:8081/v1` (Chat Completions & Responses) and `http://<console IP>:8081` (Anthropic Messages) — connect **OpenCode**, **DSH**, **codex**, **Claude Code**, or **aider** while keeping 100% of your PC GPU VRAM free. See [docs/CLI.md](docs/CLI.md).
- **Web Chat:** `http://<console IP>:8081/` (`llama.cpp`'s built-in UI, with sandboxed file tools in `/data/PS5LM/scratch` and vision `mmproj` support).
- **Remote Pulse Dashboard:** `http://<console IP>:8082/` (full TV dashboard mirror, model manager, settings, logs, screen sleep, and one-click updater).

## What you need

A jailbroken PS5 (tested on **CFI-1015A, FW `14.42`**), with:

| Payload | Needed for | |
|---|---|---|
| [kstuff-lite](https://github.com/EchoStretch/kstuff-lite) / kstuff | kernel patches homebrew titles run on | required |
| [ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus) | registers `PPSA99582` from `/data/homebrew` on the home screen & opens `/data` | required |
| [elfldr](https://github.com/ps5-payload-dev/elfldr) (port `9021`) | lets the app auto-launch bundled `ps5-exporter v0.3.2` for sensors & free space | strongly recommended |
| [ftpsrv](https://github.com/ps5-payload-dev/ftpsrv) / [ps5upload](https://github.com/phantomptr/ps5upload) | initial install, copying models, or Mesh Drive staging | recommended |

`ps5-exporter v0.3.2` (built with FW `14.42` SDK offsets) is bundled inside the app and auto-launched when not running.

## Install & Update

1. Download `ps5lm-strata-vX.Y.Z.zip` from **[drix93/ps5-strata-lm Releases](https://github.com/drix93/ps5-strata-lm/releases)** and verify it against its `.sha256`.
2. Unzip and copy the `PPSA99582` folder to `/data/homebrew/PPSA99582` (via FTP or PS5Upload). ShadowMountPlus registers **PS5LM Strata** on the home screen.
   *(Optional one-drop USB install: copy `PS5LM-Strata-vX.Y.Z.exfat` from the release into `/homebrew/` on an exFAT USB drive for ShadowMountPlus auto-mounting.)*
3. Copy `.gguf` models to `/data/PS5LM/models`, `/data/ps5-drive/models`, `/data/homebrew/PPSA99582/models`, or `PS5LM/models` on USB/M.2 — or download them directly in **Get models**.
4. **Future updates need no uninstall and no reboot:** open **Settings > Updates** on the TV or `:8082` when the Settings tab pulses emerald-teal, and click **Install update & restart**.

## Controls

| Where | Button | Does |
|---|---|---|
| Everywhere | L1 / R1 | previous / next page |
| Everywhere | Touchpad | show / hide frosted **Network & Endpoints** IP overlay |
| Everywhere | Options | sleep TV screen (or wake TV / exit Headless Boot) |
| Dashboard | D-pad, Cross | move between tiles, expand USAGE / POWER / MODEL details |
| Dashboard (Model) | Triangle | open Model Library |
| Library | Cross, Square | load / unload model, benchmark model across fitting context sizes |
| Get models | L2 / R2, Square, Cross | switch search chip, check fit, open repo / download |
| Downloads | Cross, Square | pause/resume, cancel (twice) / clear finished |
| Logs | Square, Triangle, Cross | switch `app.log`/`llama.log`, errors only, jump to newest |

## Building from source

CI builds automatically on pushes to `main` (ignoring `README.md` and `docs/**`) via [`.github/workflows/build-ps5.yml`](.github/workflows/build-ps5.yml), compiling host unit tests (`model_plan_test`, `web_dashboard_test`, `updater_test`, `fast_http_test`, `bench_test`), `ioprobe.elf`, `Marice/ps5-exporter v0.3.2` (with FW `14.42` SDK offsets), `llama.cpp` + `patches/`, and the `PPSA99582` fSELF package with `update-manifest.json`.

To build locally (Linux/WSL with `PS5_Vulkan` + `ps5-opengl` SDK):

```sh
git clone --recursive https://github.com/drix93/ps5-strata-lm
cd ps5-strata-lm
(cd .deps/src/PS5_Vulkan && tools/setup-native-dependencies.sh && tools/build-radv.sh release && make libc)
PS5_EXPORTER_ELF=/path/to/ps5-exporter.elf scripts/build-app.sh   # build/app-ps5/title/PPSA99582
scripts/release-app.sh                                            # zip, sha256, update-manifest.json
```

| Path | What |
|---|---|
| `ps5/app/` | native title: dashboard, planner, Strata NVMe hooks, web mirror (`:8082`), auto-updater, store |
| `patches/` | PS5 patches to `llama.cpp` (including `0006` zero-RAM `DISK` MoE store, `pread` Engram & MTP) |
| `probes/ioprobe/` | random 0.5–2 MiB NVMe read benchmark payload |
| `scripts/` | build, release (manifest generator), deploy, and preview tools |
| `third_party/` | pinned `llama.cpp` and `ps5-homebrew-ui` submodules |
| `docs/` | [CLI / OpenCode / DSH](docs/CLI.md), [models & sizing](docs/MODELS.md), [console notes](docs/CONSOLE.md), [payload README](docs/PAYLOAD.md) |

## Credits

- **[abhi245y](https://github.com/abhi245y/PS5LM-Plus)** — PS5LM Plus (native PS5 GPU title, Pulse dashboard, planner, model store, and download queue).
- **[Mert Cobanov](https://github.com/cobanov/PS5LM)** — original PS5LM port, payload, and console research.
- **[Mihawk-99](https://github.com/mihawk-99/PS5_Vulkan)** — RADV Vulkan 1.4 port (`PS5_Vulkan`, `PS5_Mesa`, `PS5_PayloadSDK`) and native title tooling.
- **[BlackBearRevived](https://github.com/BlackBearRevived/ps5-opengl)** — `ps5-opengl`, `ps5-homebrew-ui`, and `ps5-homebrew-dev-protocol`.
- **[Marice](https://github.com/Marice/ps5-exporter)** — `ps5-exporter` telemetry payload (compiled from `v0.3.2` source with FW `14.42` SDK offsets).
- **[John Törnblom](https://github.com/ps5-payload-dev/sdk)** — `ps5-payload-dev` SDK, `elfldr`, `ftpsrv`, and `klogsrv`.
- **[ggml-org / llama.cpp](https://github.com/ggml-org/llama.cpp)** — the inference engine underneath everything.

## Licence

GPL-3.0-or-later, see [LICENSE](LICENSE). `llama.cpp` keeps its MIT licence. No Sony SDK files, keys, firmware, or model weights are included in this repository.

PS5LM Strata is not affiliated with Sony Interactive Entertainment or Alibaba. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment.
