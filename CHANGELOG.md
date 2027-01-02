# Changelog

Versions follow [semver](https://semver.org). The app's version is set in
`ps5/app/version.hpp` and shown on the dashboard; each release is tagged
`v<version>` and ships `ps5lm-strata-v<version>.zip` (see `scripts/release-app.sh`).
v0.1.x are the original PS5LM payload releases by Mert Cobanov.

## [0.10.14]

### Added
- **Gemma 4 disk-backed PLE support (`patches/0006-ps5-strata-disk-moe-and-ple.patch`)**:
  wired `llama_disk_store` `pread` row gathering into `gemma4.cpp` (`llm_graph_input_gemma4_ple`
  / `build_inp_per_layer`) and made `llama_disk_store`'s direct-mapped PLE row cache adaptive
  (32 MiB cap, up to 16 KB/row, covering both Qwen4's 72 B rows and Gemma 4 E4B's 8,820 B rows)
  so Gemma 4 E4B/E2B run cleanly with `--lazy-mode on` without overflowing the 2.14 GiB CPU heap.

## [0.10.13]

### Fixed
- **Multi-ubatch prefill abort on non-MTP `--disk-moe` models (`patches/0006-ps5-strata-disk-moe-and-ple.patch` / `llama-graph.cpp`)**:
  when `crop_before_nextn` narrows the final layer to 0 output rows on non-final prefill
  ubatches (`n_outputs == 0`), `build_lora_mm_id` now binds the cached Vulkan expert bank
  instead of raw `DISK` weights so `ggml_backend_sched_split_graph` never aborts on an empty
  `DISK` leaf (fixes Gemma 4 26B-A4B multi-ubatch prompts).

## [0.10.12]

### Fixed
- **Uniform fused-MoE (`gate_up_exps`) Vulkan 4 GiB bank limit (`patches/0006-ps5-strata-disk-moe-and-ple.patch`)**:
  added Pass 4 in `llama_moe_cache` to automatically split any cache group whose largest
  single bank tensor exceeds 3.5 GiB into contiguous layer sub-groups so every Vulkan bank
  buffer stays safely under PS5 RADV's 4 GiB `maxBufferSize` / `maxStorageBufferRange` cap
  (fixes `gemma-4-26B-A4B-it-qat-UD-Q4_K_XL.gguf` failing with `ErrorOutOfDeviceMemory` at
  `5.21 GiB`).
- **Gemma 4 per-layer SWA / shared-KV memory planning (`model_plan.{hpp,cpp}`, `model_plan_test.cpp`)**:
  parsed `attention.key_length_swa`, `attention.value_length_swa`, `attention.shared_kv_layers`,
  and separate SWA vs full-attention `attention.head_count_kv` arrays so Gemma 4 26B-A4B and
  E4B compute exact KV budgets (unlocks `32k q8_0` KV with larger Strata expert cache on
  Gemma 4 26B-A4B QAT).

## [0.10.11]

### Added
- **Inkling 2 model preset & planning (`model_plan.{hpp,cpp}`, `model_plan_test.cpp`)**: added
  the `Inkling 2` preset, exact `NVFP4`/`Q1_0`/`Q2_0`/`F8_E4M3` GGML tensor layouts, and
  GGUF parsing for `loop.count`/`loop.start`/`loop.end`, `attention.sliding_window` +
  `sliding_window_pattern`, and `shortconv.l_cache` so looped hybrid-SWA models report accurate
  logical layer counts, KV memory, and compute reserves.

### Fixed
- **Inkling-2-Mini (`inkling2_loop`) & Unsloth Dynamic (`UD-*`) mixed-quant Strata crash
  (`patches/0006-ps5-strata-disk-moe-and-ple.patch`)**: fixed `llama_moe_cache` so shared
  physical expert tensors across looped passes are deduplicated and accounted once, alias
  passes get their own host `slot_map` tensors backed by the physical layer's cache group,
  and every `DISK` quant group reserves a mandatory ubatch slot floor (with greedy leftover
  allocation) so small 1-layer groups like `blk.0` never fall back to raw `DISK` tensors.
  Also added an `n_experts` sanity check before STRP pre-warming and stopped `model_plan.cpp`
  from passing Qwen4's legacy `expert-profile-learned.bin` to non-`qwen4exp` models.
- **Auto-updater failing mid-download during concurrent model downloads (`updater.cpp`,
  `updater_test.cpp`, `.github/workflows/build-ps5.yml`)**: switched remote update metadata and
  binary asset downloads from unresumable single-shot `libSceHttp2` calls to `FastHttpClient`
  (mbedTLS) with 4 MiB `Range` segments, automatic resume from exact written offset across up
  to 10 consecutive retries (counter resets on progress), CDN URL re-resolution on expiry/drops,
  and `libSceHttp2` fallback when zero bytes have arrived.

## [0.10.10]

### Added
- **In-App Model Benchmark (`bench.{hpp,cpp}`, `bench_test.cpp`, `model_plan.{hpp,cpp}`,
  `stats.hpp`, `main.cpp`, `dashboard.{hpp,cpp}`, `web_dashboard.{hpp,cpp}`,
  `web_dashboard_html.hpp`)**: benchmark any installed model on internal, M.2, or USB storage
  directly from the PS5 TV UI (**Model Library > `Square`** or **Settings > Model > Model
  benchmark**) or the Remote Pulse Web Dashboard (**Benchmarks** tab + **Models** row button).
- **Per-context-size sweep (`plan_model_contexts`)**: automatically computes all distinct
  fitting context tiers (`4k`, `8k`, `16k`, `32k`, `64k`, `128k`) respecting `n_ctx_train` and
  preset caps, and runs 1 deterministic loopback SSE `/completion` probe per tier (16-token
  warmup + varied engineering prompt scaled to tier + 128-token timed decode, `temperature: 0`,
  `seed: 42`, `cache_prompt: false`, `ignore_eos: true`), or a zero-restart **Quick** /
  single-context run.
- **Crash-safe persistence & telemetry**: persists multi-tier jobs across `LoadExec` restarts
  in `/data/PS5LM/bench-job.json` (never mutates `settings.json`, recovers cleanly on OOM or
  crash), saves every completed result immediately to `/data/PS5LM/benchmarks.json` and mirrors
  a readable summary table to `/data/ps5-drive/benchmarks.txt`, capturing prefill/decode tok/s,
  TTFT, MTP acceptance %, Strata MoE hit-rate delta, average/peak SoC watts, `J/tok`, peak
  SoC/CPU °C, and fan %.

### Fixed
- **Unconfirmed TV port changes silently saved (`dashboard.{hpp,cpp}`, `main.cpp`)**: stepping
  `API port` or `Web dashboard port` in **Settings > Network** now edits local draft values
  only and never writes `/data/PS5LM/settings.json` until **Apply port changes** is explicitly
  pressed; backing out with `Circle` or switching pages discards unapplied drafts. `main.cpp`
  also defensively preserves active ports during unrelated `Request::settings` and
  `toggle_headless` saves.
- **Browser pre-connect head-of-line blocking (`web_dashboard.{hpp,cpp}`)**: switched
  `WebDashboard` from single-threaded synchronous `handle_client()` to a bounded concurrent
  detached-pthread dispatcher (max 16 sockets, 128 KiB stacks, `SO_RCVTIMEO = 3 s`), added
  `204 No Content` for `/favicon.ico`, and added a joinable accept thread for clean shutdown.
- **API status clarity when no model is loaded (`dashboard.cpp`, `web_dashboard_html.hpp`)**:
  dims `API :port` in the TV header and `Open Chat` on the Web dashboard when `state` is
  `no_model` or `failed`, and explains on the Touchpad overlay to load a model to start the
  API port.

## [0.10.9]

### Added
- **Configurable API & Web Dashboard ports (`settings.{hpp,cpp}`, `model_plan.{hpp,cpp}`,
  `dashboard.{hpp,cpp}`, `web_dashboard.{hpp,cpp}`, `web_dashboard_html.hpp`, `main.cpp`)**:
  users can now change both the `llama-server` API port (default `8081`) and the Remote Pulse
  web dashboard port (default `8082`) in **Settings > Network** on the TV (preset steppers on
  Left/Right, fine `±1` tuning on `L2`/`R2`, and **Apply port changes** restart row) or on the
  Web Dashboard (**Network & Ports** card with validation and automatic browser redirect).
  Persisted in `/data/PS5LM/settings.json`.
- **High-speed multi-connection TLS model downloader (`fast_http.{hpp,cpp}`,
  `scripts/build-mbedtls-app.sh`, `market.cpp`)**: replaces the `3–6 MB/s` `libSceHttp2` path
  with **12 parallel keep-alive HTTP/1.1 + mbedTLS 3.6.7** connections, DNS caching via
  `sceNetResolverStartNtoa`, hardware entropy via `sceNetGetRandom`, single-shot CDN redirect
  resolution, `ftruncate` preallocation, 512 KiB coalesced write buffers, atomic `.pieces`
  bitmap resume, and automatic fallback to `libSceHttp2`.
- **Live download speed benchmark (`main.cpp`, `web_dashboard.{hpp,cpp}`)**: added
  `POST /api/action` `{"action":"bench_dl"}` and `/data/PS5LM/bench-dl` trigger comparing
  12-connection `fast-tls` vs 1-connection `libSceHttp2` over 64 MiB.
- **Host unit tests (`fast_http_test.cpp`)**: verifies URL parsing/encoding, recursive Hugging
  Face tree parsing with split-shard grouping, loopback keep-alive/302/chunked/parallel-range
  downloads, custom `api_port` planning, and port validation.

### Fixed
- **Get models empty right pane (`market.{hpp,cpp}`, `dashboard.{hpp,cpp}`)**:
  - Switched Hugging Face tree listing to `/tree/main?recursive=true` so repositories storing
    GGUFs inside subdirectories (such as `unsloth/Qwen4-35B-A3B-GGUF`) now show all quants.
  - Grouped multi-shard split models (`-00001-of-N` .. `-0000N-of-N`) into single entries with
    combined `total_bytes`, filtered `mmproj`/helper files when main models exist, and sorted
    smallest-first.
  - Fixed the silent-drop race in `Market::run()` with a serialized browse queue so opening a
    repo while a search is finishing is never lost.
  - Automatically opens the top repository after search and previews highlighted repos after a
    short 0.35 s debounce (plus `Right` enters the file pane, `Left`/`Circle` returns).
- **Automatic Fit / Won't-Fit badges in Get models (`market.{hpp,cpp}`, `dashboard.cpp`)**:
  automatically probes visible files (early-stopping once the GGUF header + tensor table parse)
  and displays color-coded **`FITS GPU`**, **`STRATA NVME`**, **`WON'T FIT`**, **`CHECKING`**,
  **`QUEUED`**, or **`UNKNOWN`** badges with the exact context/cache plan or reason.

## [0.10.8]

### Fixed
- **Path-1 MTP memory reserve (`model_plan.{hpp,cpp}`, `model_plan_test.cpp`)**: added
  `Plan::use_mtp` and a `+0.90 GiB` reserve check before enabling `--spec-type draft-mtp` on
  full-GPU models. `Qwen3.8-27B-UD-Q2_K_XL` now auto-plans cleanly at **`32k q8_0`** (without
  MTP) from the Model Library instead of OOMing on the draft context (~`+0.65 GiB` CPU heap +
  `171 MiB` Vulkan compute buffer), while smaller MTP models and Path-2 Strata NVMe (`Qwen4`)
  keep `draft-mtp` active.

### Changed
- **Emerald-teal PS5LM Strata icon & background sync**: synced the rendered emerald-teal
  `icon0.png` (`512x512`) into `docs/media/app/icon.png` and `ps5/app/sce_sys/icon0.png`,
  updated `ps5/app/sce_sys/source/background.svg` with the matching 3 strata accent bars and
  bubble palette, and added `sce_sys/icon0.png` to `update-manifest.json` and release assets.
- **Documentation & CI polish**: updated `README.md`, `docs/MODELS.md`, `docs/CLI.md`,
  `docs/CONSOLE.md`, `docs/ROADMAP.md`, `CHANGELOG.md`, and CI step naming from `PS5LM-Plus` to
  `PS5LM Strata`.

## [0.10.7]

### Added
- **FW `14.42` telemetry (`ps5-exporter` `v0.3.2` built from source)**: CI now compiles unmodified
  `Marice/ps5-exporter` `v0.3.2` against `ps5-payload-dev/sdk` `ca939c8d` (including FW `14.42`
  offsets), bundles it in `payloads/ps5-exporter.elf`, and publishes it in `update-manifest.json`
  and release assets so Power, Thermals, Fan, CPU Clock, and Storage metrics work on FW `14.x`.
- **Web Dashboard remote `press` & `screenshot` API (`web_dashboard.{hpp,cpp}`, `main.cpp`)**:
  added `POST /api/action` `{"action":"press","key":"..."}`, `{"action":"screenshot"}`, and
  `GET /api/screen.bmp` so screenshots and UI checks work directly over HTTP on port `8082`.

### Fixed
- **Power reading from `ps5-exporter` `v0.3.2` (`stats.cpp`)**: prefer `ps5_power_watts` (sum of
  the 8 SoC rails) with fallback to `ps5_soc_power_raw_value` for older exporter builds.

### Changed
- **Docs-only CI skip (`.github/workflows/build-ps5.yml`)**: skip full PS5 rebuilds on commits
  touching only `README.md` or `docs/**`.

## [0.10.6]

### Changed
- **Matched port text color (`dashboard.cpp`, `web_dashboard_html.hpp`)**: `Web :8082` now uses the
  exact same color as `API :8081` on both the TV dashboard and the `:8082` web dashboard.
- **Immediate startup update check (`main.cpp`)**: run the full `/data/ps5-drive` + GitHub Releases
  check immediately at app launch (with a one-time +12 s retry if the boot check failed or did not
  complete, and a periodic 15-minute GitHub re-check alongside the 60-second local poll).

## [0.10.5]

### Changed
- **Compact stacked header (`dashboard.cpp`, `web_dashboard_html.hpp`)**: stacked `API :8081` and
  `Web :8082` cleanly beside the version badge and removed the PS5 IP from the header bar so
  there is generous clearance before the `L1` tab bar on all states.
- **Click-to-reveal PS5 IP (`dashboard.{hpp,cpp}`, `main.cpp`, `web_dashboard_html.hpp`)**: press
  `Touchpad` on the DualSense controller (or remote `press touchpad`) to open a frosted **Network &
  Endpoints** overlay showing the PS5 IP, OpenAI API URL, Web Chat URL, and `:8082` Pulse Dashboard
  URL; click the stacked port button in the `:8082` web header to toggle the IP inline.
- **Dynamic CI release tag (`.github/workflows/build-ps5.yml`)**: derive `RELEASE_TAG` and the
  GitHub pre-release tag dynamically from `ps5/app/version.hpp`.

## [0.10.4]

### Added
- **Native Dual-Source Auto-Updater (`updater.{hpp,cpp}`, `updater_test.cpp`)**: checks both
  `/data/ps5-drive/PPSA99582` (instant offline detection via `param.json` `contentVersion`) and
  GitHub Releases (`drix93/ps5-strata-lm` `update-manifest.json` + raw `eboot.bin`/`param.json`)
  automatically on boot and every 60 s locally. Verifies fSELF magic (`0x1D3D154F`) and SHA-256,
  then atomically swaps files in-place into `/data/homebrew/PPSA99582` (no uninstall or PS5
  reboot) and restarts cleanly via `LoadExec`.
- **Highlighted Settings Update UI (`dashboard.{hpp,cpp}`, `web_dashboard_html.hpp`)**:
  no extra top-level tab — when an update is available, the existing **Settings** tab, **Updates**
  rail category, and **Install update & restart** row/card pulse with an emerald-teal highlight
  animation on both the TV dashboard and the port `8082` web mirror.
- **Release update manifest (`scripts/release-app.sh`, `.github/workflows/build-ps5.yml`)**:
  publishes `update-manifest.json`, `eboot.bin`, and `param.json` alongside the zip on CI releases.

## [0.10.3]

### Added
- **Remote Pulse Web Dashboard (`web_dashboard.{hpp,cpp}`, `web_dashboard_html.hpp`)**:
  self-contained responsive web mirror served on port `8082` (`http://<console>:8082/`) with zero
  PS5 GPU rendering overhead — live SVG sparklines, Strata MoE hit rate, thermals, power, memory
  breakdown, model library switching, full settings control, and `app.log`/`llama.log` tailing.
- **TV Screen Sleep & Auto-Sleep (`main.cpp`, `dashboard.{hpp,cpp}`, `settings.{hpp,cpp}`)**:
  instant blanking via DualSense `Options`, **Settings > Display**, or the port `8082` dashboard
  (stops all 60 Hz OpenGL/RADV redraws while keeping inference live), plus optional
  **Auto-sleep while generating**.
- **Headless Boot (`settings.{hpp,cpp}`, `main.cpp`)**: opt-in toggle skipping `Display::open()`
  and the OpenGL renderer on launch to reclaim `~420 MiB` of direct GDDR6 memory for the Strata
  MoE cache (`~72%` cached experts on `Qwen4-35B-A3B-UD-IQ2_XS` at `32k q8_0`, `~75%` with `q4_0`
  KV) while keeping the proven `1.65 + 0.25` unified reserve. Restorable anytime via DualSense
  `Options`, the `:8082` web dashboard, or a `wake-tv` file in `/data/PS5LM` or `/data/ps5-drive`.

### Fixed
- **False `ready` status during loading (`stats.cpp`)**: check for `llamacpp:` in `/metrics`
  instead of `!m.empty()` so `503 Loading model` JSON error responses keep the dashboard in
  `LOADING` state until the model is ready.

## [0.10.2]

### Fixed
- **JSON float crash (`compat_app.c`)**: overrode `localeconv()` with POSIX C-locale conventions
  (`decimal_point = "."`). Sony's `libSceLibcInternal.prx` returns `decimal_point = ""`, which
  caused `nlohmann::json` (`vendor/nlohmann/json.hpp:8323`) to replace `'.'` with `'\0'` and abort
  `llama-server` on every request containing a JSON float (such as `temperature` or `top_p`).

### Changed
- **Cleaner logs & idle polling (`main.cpp`, `stats.cpp`)**: removed the automatic `-lv 4`
  insertion (preventing twice-per-second `SRV_TRC` `all slots are idle` spam and `common_log`
  lag; `-lv 4` can still be passed via `app-args.txt`), and skipped polling `/slots` while idle.

## [0.10.1]

### Fixed
- **Qwen4 QSA/DSA indexer KV accounting (`model_plan.{hpp,cpp}`)**: parsed
  `attention.indexer.key_length` and `attention.compress_ratios` so `kv_bytes_per_token()` includes
  the pooled indexer KV cache (`mem_idx`, ~93.5 MiB at 32k `q8_0`).
- **Calibrated Strata unified-pool reserve (`model_plan.cpp`)**: raised `strata_reserve` to cover
  PS5 unified Direct Memory overhead (CPU heap, RADV staging/alignment, `ctx_tgt` compute,
  `ctx_draft` MTP compute/output, PLE row cache, and shader compilation), fixing the 90.1 MiB
  `ggml_gallocr_reserve_n_impl` OOM observed when loading `Qwen4-35B-A3B-UD-IQ2_XS` on PS5.
- **File tools on LAN (`main.cpp`)**: passed `--allow-unauthenticated-tools` alongside `--tools`
  so enabling File tools in Settings works with `--host 0.0.0.0` under `llama.cpp b13023`.

### Changed
- Added `-lv 4` when no verbosity flag is set so `llama.log` captures `llama_disk_store`,
  `llama_moe_cache` pre-warm speed, and memory breakdown info lines; logged post-load and failure
  Direct Memory / CPU heap stats in `app.log`.

## [0.10.0]

### Added
- **Strata NVMe MoE Expert Cache (`patches/0006-ps5-strata-disk-moe-and-ple.patch`)**: zero-RAM
  `DISK` tensor buffer type backed by a single-thread serialized `O_DIRECT` `pread` engine
  (`llama-disk-store.{h,cpp}`) with a 4 KiB-aligned reusable bounce buffer and automatic buffered
  fallback — tuned directly from real PS5 `/data` NVMe probe measurements (`1,763 MB/s` seq 8 MiB,
  `1,118 MB/s` random 2 MiB @ 1 thread vs `222 MB/s` @ 4 threads).
- **Zero-`mmap` Qwen4 Engram (`per_layer_token_embd.weight`)**: streamed on demand via `pread` into
  a fixed 262K-row (~18–22 MiB) direct-mapped cache so `--lazy-mode on` runs natively on PS5 titles
  without `mmap`.
- **Strata `STRP` v1 expert profile pre-warming and learning**: loads companion
  `expert-profile-learned.bin` or `/data/PS5LM/profiles/<stem>.strp` sorted by file offset for
  sequential NVMe startup warming, and periodically saves updated rankings every 256 decoded tokens
  and on unload.
- Prometheus counters (`moe_cache_hits_total`, `moe_cache_misses_total`,
  `moe_cache_bytes_read_total`) and live cache hit-rate display on the TV dashboard.
- Full GGUF tensor-table parsing in `model_plan.cpp` so oversized MoE GGUFs (`Qwen4-35B-A3B`
  `UD-IQ2_XXS`..`UD-Q4_K_XL`, `Qwen3.6-35B-A3B` `UD-Q3_K_XL`) automatically plan with `--disk-moe`,
  `--moe-cache-mib`, `-lm none`, `-ub 32`, and MTP draft head on GPU.

## [0.9.0]

### Changed
- Rebranded to **PS5LM Strata** (`PPSA99582`, emerald-teal Strata icon & 4K background) with an
  in-app **Settings > Credits** panel and full GPL-3.0 attribution to PS5LM-Plus (`abhi245y`),
  PS5LM (`Mert Cobanov`), PS5_Vulkan/PS5_Mesa (`Mihawk-99`), ps5-opengl/ps5-homebrew-ui
  (`BlackBearRevived`), `llama.cpp`, `ps5-payload-dev` SDK, and `ps5-exporter`.
- Upgraded `third_party/llama.cpp` to `7258196bf` (b13023) with all 5 PS5 patches rebased.
- Migrated `ps5-homebrew-ui` submodule and `ps5-opengl` SDK references to `BlackBearRevived`.
- Updated `model_plan` for Qwen4 (`qwen4exp`), lazy SSD Engram streaming (`-lm mmap --lazy-mode on`),
  and built-in MTP speculative decoding (`--spec-type draft-mtp`) on models carrying `nextn_predict_layers`.
- Scoped `PROVIDE_HIDDEN` weak-symbol nulling to weak-undefined RADV symbols not exported by any
  SDK stub or runtime archive, fixing the startup `SIGSEGV` caused by zeroed `pthread_mutexattr_*`.

### Added
- **Settings > App > NVMe I/O probe** (also triggerable via `/data/ps5-drive/run-ioprobe`): runs the
  random 0.5–2 MiB `pread` benchmark directly inside the title and mirrors results to
  `/data/ps5-drive/ioprobe-results.txt` and `/data/PS5LM/ioprobe-results.txt`.
- Model library also scans `/data/ps5-drive` and `/data/ps5-drive/models`.
- Cached Ubuntu 24.04 GitHub Actions workflow (`.github/workflows/build-ps5.yml`) building both
  `ps5lm-strata-v0.9.0.zip` and `ioprobe.elf`, published to the `v0.9.0-ci` pre-release.

## [Unreleased]

### Changed
- PS5LM Plus is its own project now, at `abhi245y/PS5LM-Plus`, no longer a fork waiting to be
  merged into cobanov/PS5LM. It keeps the original PS5LM history and credits Mert Cobanov for the
  llama.cpp port, the payload and the early research; it stays GPL-3.0.
- About 0.57 GiB more memory for models: 11.58 GiB free before loading,
  from 11.01. `sce_sys/param.json` no longer has the `amm` and `kernel`
  page-table blocks copied from ProsperoAI; their 768 MiB came out of the
  title's own memory, so the pool and RADV's heap are now the whole 12 GiB
  (11.44 GiB before).
- The app logs its direct and flexible memory sizes at start.

### Added
- **Settings > App > Debug report**: one text file for a bug report, with the logs, settings,
  firmware, storage route, drives, models and the payload ports that listen, saved under
  `debug/` in the app's folder; a notification gives its FTP path. `scripts/ps5lm-app.sh
  debug-report` asks for one and copies it to the PC. **Kernel log in reports** (off by default)
  collects klogsrv's log from launch (the last 1 MiB, 1.5 MiB of memory at most) for the reports;
  switching it on asks first, in a popup that says what the log can show. Each report opens with what it holds and a tip to have an LLM check it before posting, and the
  first one asks first: a popup says the same, with Save and Cancel.
- `probes/sysmemprobe`: a read-only payload listing every process by
  resident size and the payload budget's limits (`budget_get`).

### Fixed
- Storage on consoles whose HEN does not open `/data` to the title on its own (OnionHEN;
  cobanov/PS5LM#16). The app now asks when it starts, in every process (the restart for a model
  starts a new one), by writing `{"PID":n}` to `/download0/etahen_jailbreak`, which OnionHEN
  honours for a title on its app jailbreak allowlist. When `/data` stays closed the app keeps its
  state and log in its own `/download0` (`/mnt/sandbox/PPSA99581_000/download0/PS5LM` over FTP)
  instead of starting without them; it waits 10 s for the HEN the first time and 2 s after a
  refusal. Models in the title's own folder, `/data/homebrew/PPSA99581/models`, are found with or
  without the HEN's help.
- A first-start choice when `/data` stays closed, with the firmware shown (and logged at every
  start): get full storage and come back, through a current ShadowMountPlus (v1.7-beta5fix1 mounts
  `/data` and `/mnt/usb0` into homebrew titles itself) or the OnionHEN allowlist (the app closes;
  the choice returns until storage opens), or go on in the app's own space. On that route,
  downloads go to `/download0/PS5LM/models`, shown as **App storage** with its real size and free
  space (ps5-exporter lists the download data image as `/mnt/sandbox/download/<title>`), so a
  download that does not fit is refused before it starts. Title-folder models are listed as
  **App folder**.
- `/data/PS5LM` is created when missing, not only `models` under it.

## [0.8.3] - 2026-10-13

### Changed
- The app is now called **PS5LM Plus**, to tell it apart from Mert Cobanov's
  original PS5LM payload: on the home screen, in the dashboard header and in
  the console's notifications. The title ID (PPSA99581), the data folder
  (`/data/PS5LM`) and the repository stay as they were, so updating keeps
  settings, models and downloads.
- The dashboard header shows the chat's address without "Chat at http://",
  so it clears the page tabs with any IP address.

## [0.8.2] - 2026-10-13

### Changed
- `contentVersion` in `sce_sys/param.json` now follows the app's version
  (major+1, minor, patch: 0.8.2 is `01.008.002`). It had stayed at
  `01.000.000` since the first release, so stores such as ProsperoStore
  could not tell an installed copy was out of date. `scripts/release-app.sh`
  refuses to package a release whose `contentVersion` doesn't match.
- README: new screenshots from v0.8.1 (Qwen 3.8 27B generating, the library,
  the loaded-model panel) and a shorter text.

## [0.8.1] - 2026-10-13

### Fixed
- The chat server stopped answering after the network dropped: when the
  console's link went down, accept() failed with `SCE_NET_EINACTIVEDISABLED`
  (errno 163, the same `0x804101a3` a dropped download reported), cpp-httplib
  took that as fatal and closed the listening socket, and the model stayed
  loaded with nothing to reach it. llama-server now binds again once a second
  until it works (`patches/0005-listener-survives-network-drops.patch`).
  Checked on the console: the listener came back within a second after each
  of dozens of drops. A reply streaming at the moment of a drop is still cut.

### Added
- README: the web UI with a sample chat.

### Found
- The repeated "Ethernet disconnected" notifications are the console's link
  going down and up (`eth0: link state changed to DOWN` in the kernel log,
  up to eight times in a few seconds), with or without PS5LM running: a cable,
  port or switch problem, not the app.

## [0.8.0] - 2026-10-13

### Added
- Downloads page (the fifth on L1/R1): a queue kept in
  `/data/PS5LM/downloads.json`, each entry with its speed, time left and
  state. Cross pauses or resumes (or tries a failed one again), Square twice
  cancels and deletes the partial file, or clears a finished one.
- Downloads survive a dropped connection, a pause and the app restarting: the
  file is fetched in 32 MiB pieces on two connections, the part done from its
  start is saved with the queue, and a lost connection is retried on its own
  (4, 8, 16, 32, then 60 s apart, up to 20 times in a row). The SHA-256 is
  checked once the file is whole.
- Get models: Square checks whether the file under the cursor fits, and the
  row says CHECKING while its header is read.
- A busy screen (a spinner and what is happening) while a model is switched or
  unloaded, before the restart for "unload and download", and while the
  models are planned again after a context or cache change.
- README rewritten around the app: features, the payloads it needs, controls.
  The payload's README moved to `docs/PAYLOAD.md`.

### Fixed
- A download that lost its connection failed and threw away what it had
  (2.0 of 10.4 GB, `sceHttp2ReadData 0x804101a3`); now it carries on.
- A connection that went quiet could hang a download: requests now time out
  after 30 s without data and are asked again.
- Settings froze the app for seconds on every change, each one reading every
  model's header again. Only the context and cache settings re-plan now, in
  the background behind the busy screen; the others apply at once.

### Measured (download speed on the console)
- The PC on the same network: 19.6 MB/s from Hugging Face on one connection.
- libSceHttp2 (HTTP/2), one connection: 2.8 to 5.9 MB/s, varying more from run
  to run than with any setting. Reads of 256 KiB gave 0.65 MB/s (each read
  waits about half a second), 4 MiB and larger 3 to 6 MB/s. Four requests on
  one template share one connection (3.5 to 6 MB/s); on four templates, made
  one at a time, 2.8 MB/s; on two, 4.2 MB/s. Made in four threads at once,
  the templates crashed the app.
- libSceHttp2 takes at most 4 requests (512 KiB pool); 8 or 16 are refused
  (`0x817b121c`).
- libSceHttp (HTTP/1.1): 0.44 MB/s per connection whatever the read or receive
  block size, adding up with more connections (4: 1.6, 8: 2.5 MB/s, one of
  the eight refused).
- In the app, two pieces at once on their own templates: 7.0 to 9.8 MB/s for
  a 1.9 GiB file (v0.7: 3.8 MB/s), still well under the PC's speed. Going
  further needs sockets and TLS of our own, for a later release.

### Checked on the console
- A 1.9 GiB download: paused (the partial file stopped growing), resumed from
  the saved 128 MiB, closed and relaunched mid-download (carried on from
  905 MiB), finished with its SHA-256 matching.
- Get models during a download: search, listing and fit checks work.
- The busy screen on a context change; the library re-planned behind it.
- Payloads stayed up throughout.

## [0.7.0] - 2026-10-10

### Added
- Downloads check free space first: the file and 1 GiB to spare must fit on
  the drive. When it does not, a dialog offers the drive with the most room
  for this one download; the download itself refuses too, for the
  after-restart path.
- M.2 and every mounted USB drive: Download to in Settings steps through the
  drives that are mounted (internal, `/mnt/ext0`, `/mnt/usb0..3`), the
  STORAGE tile and the usage details list each one, and the library groups
  models by drive. Models in `PS5LM/models` on the M.2 drive are found too.
- Before a download while a model holds the memory (under 2 GiB free), a
  dialog offers to unload it first: the app restarts without the model and
  the download starts on its own.

### Fixed
- Storage figures were made up: a title's `statvfs` is a stub that reports
  64 GiB with 16 GiB free for every path, and `statfs` is not exported to
  titles. Free and total space now come from ps5-exporter (bundled since
  v0.4.0), which reads the kernel's; internal storage is `/user`. Without the
  exporter the space shows as unknown and does not block a download.
- Get models opened after a restart now lists the popular repositories.
- A download without a checksum survives the unload-and-download restart.

### Checked on the console
- Real space: internal 166.7 of 627.6 GiB free, USB 461 of 477 GiB, as
  ps5-exporter reports them; the drive's 33 MB second partition is left out.
- A 500 GiB job refused on internal storage; a download to the USB drive;
  Download to stepping between internal and USB, saved; unload and download
  (SmolLM2 Q2_K); the scratch size warning and Clear.
- No M.2 drive is fitted, so that path is checked in the preview only.

## [0.6.0] - 2026-10-10

### Added
- Get models page (the fourth on L1/R1): Hugging Face's GGUF repositories,
  most downloaded or by family (L2/R2), each file's size and whether it fits,
  planned from its first 16 MiB, and downloads to internal storage or USB
  (Settings), SHA-256 checked, added to the library when done. HTTPS through
  the system's own libSceHttp2 and libSceSsl. Checked on the console:
  SmolLM2-135M F16 (271 MB) at 3.4 MB/s.
- Chat tools: the browser chat's model can read, write, edit and search files
  (llama-server's built-in tools), confined to `/data/PS5LM/scratch` by
  `patches/0003-tools-root.patch`. Settings has a switch, a size warning
  (default 2 GiB) and a Clear action.
- Images: a vision model's `mmproj` file beside it is loaded with it
  (`--mmproj`), and the planner counts its memory.
- The planner can plan from the first bytes of a GGUF (a range request), the
  base of the model market's fit column.

### Measured
- Writes from the app: stdio 18.5 MB/s, write() 232 MB/s on /data (USB: 293
  and 621 MB/s). Downloads use write().
- Chat tools on the console: a write to /data/homebrew lands in the scratch
  folder; relative paths start there. Gemma 4 E4B with its projector
  described a test image correctly.

## [0.5.0] - 2026-10-10

### Added
- `docs/CLI.md`: opencode, codex and Claude Code against the model on the
  console, each checked on a small edit with Qwen3.8-27B UD-IQ2_XXS.

### Fixed
- Claude Code got HTTP 500 on every request: it sends system messages in the
  middle of a conversation and Qwen's template refuses them.
  `patches/0004` folds them into the first system message.

## [0.4.0] - 2026-10-10

### Added
- POWER card: the SoC's power (CPU, GPU and memory together), its history,
  energy used this session and joules per generated token; expanded, min,
  average and max, fan duty and every temperature sensor. The reading is
  `sceKernelGetSocPowerConsumption`'s low 32 bits in milliwatts (22 W idle,
  86 W while the 27B generates), through ps5-exporter.
- USAGE card: GPU and CPU on one chart; expanded, GPU, CPU, memory, storage
  and the models on disk.

### Changed
- USAGE replaces the GPU and CPU tiles; THERMALS shows the hottest sensor.

### Fixed
- Speed and GPU use during a long reply: llama-server's counters move only
  when a request ends, so the live figures come from the slot's token count.

## [0.3.0] - 2026-10-10

### Added
- Pages on L1/R1: Dashboard, Settings and Logs, with tabs in the header.
- Settings page (rail and rows after the kit's Control Room design): load a
  model at launch and which one, the planner's longest context and KV cache
  type, interface sounds; saved to `/data/PS5LM/settings.json`.
- Logs page: `app.log` and `llama.log`, scrollable, with an errors-only filter.
- Model details on Cross over the Model tile: every llama-server argument, the
  plan, cache and preset; Triangle opens the library.
- THERMALS tile (SoC and CPU temperature, fan duty), STORAGE tile (free space
  on /data and USB), and the CPU clock. A title may not read the sensors
  (`0x80020002`), so the app bundles Marice's ps5-exporter (GPL-3.0, pinned
  v0.2.0) and sends it to elfldr when it is not running.
- `scripts/ps5lm-app.sh press <button>`: drive the screens from a PC.

### Changed
- One MEMORY tile replaces MEMORY and GPU MEMORY (the GPU and CPU share one
  pool); CONTEXT takes in the session counts.

## [0.2.0] - 2026-10-10

First release of the native app (title PPSA99581), from this fork.

### Added
- Native PS5 app running llama-server on the GPU through ggml-vulkan and RADV,
  with an 11.44 GiB unified device heap.
- Dashboard on the TV (ps5-homebrew-ui): generation speed, GPU busy, CPU use,
  memory pool, GPU memory split, session, context and model tiles.
- Model library with internal storage and USB drive sections; models load
  straight from USB.
- Planner that picks context length and KV cache type for the memory free.
- Sampling presets for Qwen 3.5/3.6/3.8, Gemma 4, gpt-oss, Granite, Nemotron,
  Mistral and Llama.
- Model switching by restarting the app (in-place unload leaks GPU memory).
- `scripts/ps5lm-app.sh` to drive the app from a PC, and the version on the
  dashboard and in the log.

### Fixed
- Unloading during a reply no longer hangs the app: it waits at most 10 s for
  llama-server before restarting.

### Changed
- A plain launch loads no model and opens the library.
