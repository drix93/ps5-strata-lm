# PS5LM Strata Roadmap

## PS5LM Strata Milestones (`PPSA99582`, `v0.9.0`–`v0.10.14`)

- [x] **Strata-style NVMe MoE cache & `pread` Engram** (`patches/0006`, `v0.10.0`+): 1-thread serialized `O_DIRECT` `pread` engine, zero-`mmap` Engram, `STRP v1` warm-start profiles, and MTP speculative decoding — runs `Qwen4-35B-A3B-UD-IQ2_XS` at `14.5–20.7 tok/s` (`96.1%` hit rate)
- [x] **Head-to-head benchmarks on FW `14.42`** (`CFI-1015A`): beats PS5LM Plus `v0.8.4` across `Qwen3.6-35B-A3B` (`76.7–77.7 tok/s`), `Qwen3.8-27B-UD-Q2_K_XL` (`20.4–20.7 tok/s`), and `Qwen4-35B-A3B` (unsupported on Plus)
- [x] **Remote Pulse Web Dashboard (`:8082`)**: zero-GPU-load browser mirror with sparklines, 17 sensor pills, model switching, settings, logs, and HTTP `press`/`screenshot` API (`v0.10.3` / `v0.10.7`)
- [x] **TV Screen Sleep & Headless Boot** (`v0.10.3`): instant blanking via `Options` / `:8082` (+1.3–2.4% speed) and opt-in Headless Boot (+370–420 MiB GDDR6)
- [x] **Dual-Source In-App Auto-Updater** (`v0.10.4`–`v0.10.6`): GitHub Releases + `/data/ps5-drive`, fSELF + SHA-256 verified, atomic in-place update with no reboot, click-to-reveal IP overlay
- [x] **FW `14.42` telemetry** (`v0.10.7`): CI builds `Marice/ps5-exporter v0.3.2` against `ps5-payload-dev/sdk` `ca939c8d` for live 8-rail watts, 17 temps, fan %, and real storage space
- [x] **Path-1 MTP memory reserve fix** (`v0.10.8`): `Qwen3.8-27B-UD-Q2_K_XL` auto-loads cleanly at `32k q8_0` from the Model Library without OOMing
- [x] **Configurable ports, 12-connection mbedTLS downloader & Get models Fit badges** (`v0.10.9`): customizable API/Web ports, recursive Hugging Face repo discovery with split-shard grouping, automatic `FITS GPU` / `STRATA NVME` / `WON'T FIT` badges, and `fast_http_test`
- [x] **In-app per-context benchmark suite & concurrent WebDashboard** (`v0.10.10`): deterministic TV/Web benchmark sweeps with `/data/ps5-drive/benchmarks.txt` export, TV port draft confirmation fix, and bounded multi-client `:8082` HTTP handling
- [x] **`inkling2_loop` / `UD-*` Strata MoE & resumable auto-updater** (`v0.10.11`): physical-layer expert dedup for looped models, mandatory ubatch slot floors for small quant groups, and 4 MiB Range resumable update downloads during concurrent model downloads
- [x] **Gemma 4 26B-A4B planner, RADV bank splitting & cropped prefill fix** (`v0.10.12`–`v0.10.13`): exact SWA / shared-KV memory math, Pass 4 `<= 3.5 GiB` bank splitting under RADV's 4 GiB limit, and 0-row cropped final-layer cached-bank binding (`20.76 tok/s` QAT Q4, `67.32 tok/s` Q2)
- [x] **Gemma 4 disk-backed PLE support** (`v0.10.14`): adaptive `32 MiB` `llama_disk_store` row cache in `gemma4.cpp` keeping `gemma-4-E4B_q4_0-it`'s `2.15 GiB` PLE on NVMe (`621.8 pp / 61.56 tg` at `64k q4_0`, `0.41 GiB` peak CPU heap, `7.64 GiB` free VRAM)

### Next Ideas
- [ ] Optional **MTP toggle** in Settings for power users running Headless Boot where `Qwen3.8-27B-UD-Q2_K_XL` may fit closer to the ceiling
- [ ] Multi-token NVMe prefetch hints / batched miss coalescing during `Qwen4` long prefill
- [ ] Vision (`mmproj`) verification on `Gemma 4 E4B` / `Qwen3.8` under FW `14.42`
- [ ] Measure `Qwen4-35B-A3B-UD-IQ2_XXS` (`11.55 GiB`) and `Qwen3.6-35B-A3B-UD-IQ2_M` (Headless Boot)

---

## Original Upstream PS5LM Roadmap (Historical Archive)

*Kept below as historical context from Mert Cobanov's original CPU-first PS5LM roadmap.*

The goal: llama.cpp running natively on a jailbroken PS5, able to load any GGUF model, with **Qwen 3.8 27B** as the first model to run on the console.

The plan goes CPU first, GPU second. The CPU path needs nothing but the payload SDK and gets Qwen 3.8 talking on the console soonest. The GPU path is where the speed is, and it is the part nobody has done with llama.cpp yet.

## The model and the memory

Qwen 3.8's smallest open model is the 27B (dense, hybrid Gated DeltaNet and gated attention, GGUF architecture `qwen35`). The PS5 has 16 GB of GDDR6 shared by the CPU, the GPU and the system, so only the low-bit quants fit ([unsloth/Qwen3.8-27B-GGUF](https://huggingface.co/unsloth/Qwen3.8-27B-GGUF)):

| Quant | Size | Role |
|---|---|---|
| UD-IQ1_M | 6.27 GiB | fallback if memory is tight |
| **UD-IQ2_XXS** | 6.77 GiB | first light candidate |
| UD-IQ2_S | 7.80 GiB | |
| **UD-Q2_K_XL** | 9.15 GiB | main target: K-quants are the cheapest to decode on CPU and GPU |
| UD-IQ3_XXS | 10.18 GiB | stretch, if a process can hold ~11 GiB |
| UD-Q4_K_M | 15.33 GiB | does not fit |

Only one layer in four keeps a KV cache (the others are Gated DeltaNet with a fixed state), so long contexts stay cheap. The vision encoder (`mmproj`, 0.86 GiB) is left out until the text model runs.

Decoding is bound by memory bandwidth: tokens per second ≈ effective bandwidth / bytes read per token (about the model size). The GDDR6 peaks at 448 GB/s (576 GB/s on the Pro), so the GPU ceiling for Q2_K_XL is around 45 tok/s. What the CPU can pull is what Phase 0 measures.

## Phase 0: toolchain and console facts

- [x] ps5-payload-dev SDK v0.43, pinned by checksum (`scripts/setup-sdk.sh`)
- [x] macOS host toolchain: Homebrew `llvm@21` and `lld` (`scripts/env.sh`)
- [x] `probes/memprobe` builds
- [x] `scripts/host-relapse.sh` serves the exploit page from macOS or Linux; `scripts/console-setup.sh` sends ftpsrv, klogsrv and shsrv after it
- [x] Console jailbroken (Relapse, firmware 13.60 or lower), with ftpsrv (2121), shsrv (2323) and klogsrv (3232)
- [x] memprobe and threadprobe on the console: results in [CONSOLE.md](CONSOLE.md)
  - direct, flexible and malloc ceilings for one payload process
  - the largest single allocation (llama.cpp's CPU backend puts all weights in one buffer)
  - read bandwidth with 1 to 8 threads, on malloc and on direct memory
  - AVX2 FMA GFLOPS
  - file read and mmap speed on a GGUF in `/data/PS5LM/models`

**Done when** we know how many GiB one process can hold and how fast it can read them.

## Phase 1: llama.cpp on the CPU, first light

- [x] ggml and libllama cross-compile with no source changes
- [x] `llama-cli`, `llama-server` and `llama-bench` link ([PORTING.md](PORTING.md) lists the three build fixes)
- [x] Smoke test: Qwen3.5 0.8B generates text on the PS5 CPU, 14.2 tok/s on two threads
- [x] Safe CPU defaults for the PS5 (`patches/0001`): threads = allowed CPUs minus two, no busy-waiting
- [x] `llama-server` on the console with a chat page in the PS5's own browser (`scripts/ps5-chat.sh`, `ps5/webui`); phones and laptops use the same page on port 8081
- [ ] `llama-bench` numbers for the small model
- [x] **First light: Qwen3.8-27B generates text on the PS5** (2026-10-09). UD-IQ1_S (5.77 GiB) in a payload, mapped from `/data` and paged in from the SSD, so about one token a minute (`-fit off`: llama.cpp's fit step asks for one 525 MB block a payload cannot get). The GPU app below is the real result.
- [ ] A video of it, posted with the repo.

Expect 1 to 3 tok/s here. Slow, but it is Qwen 3.8 running on a PS5, and the claim we want first.

**Done when** Qwen 3.8 answers a prompt on the console.

## Phase 1.5: the launcher and the model library

An Ollama-like way to get models and chat, without a PC in the loop. One payload, `ps5lm.elf` (v0.1):

- [x] A small web server (port 8082) with the **model library** page, opened in the PS5's own browser on start (`sceSystemServiceLaunchWebBrowser`). The same page works from a phone or laptop on the network.
- [x] The library: a catalog of models measured on the console, plus whatever is already in `/data/PS5LM/models`, with files over the payload limit (1.6 GB locked) refused
- [x] **Download** from Hugging Face straight to `/data/PS5LM/models`, with progress and resume: cpp-httplib over mbedTLS, 16 connections in parallel (the kernel caps one connection at 0.9 MB/s), about 12.5 MB/s
- [x] **Run**: llama-server runs inside the same process (`llama_server()`), and switching models stops it (`llama_server_terminate()`) and starts it again, with the model locked in memory
- [x] **Chat** in a plain page (llama.cpp's own UI renders blank in the PS5 browser), on the TV or from any device on the network, and the OpenAI-compatible API on port 8081

**Done when** a model can be picked, downloaded and chatted with using only the DualSense. Done in v0.1.0 (2026-10-02); v0.1.1 restyled the pages. Payload Manager installs it from `https://ps5lm.cobanov.dev/payloads.json`, and a listing in the default mirror is requested (itsPLK/ps5-payloads-mirror#19).

## Phase 2: fit and speed on the CPU

- [ ] Weights in direct memory if malloc's ceiling is too low: a ggml CPU buffer type on `sceKernelAllocateDirectMemory`, as a patch in `patches/`. Needs the native app: a payload's budget has no direct memory ([CONSOLE.md](CONSOLE.md)); the recipe is in [RESEARCH.md](RESEARCH.md)
- [ ] Loading: mmap or `--no-mmap`, from `/data` or a USB drive, whichever Phase 0 shows is faster
- [ ] Threads: the best `-t` for the cores a payload is allowed, with pinning (`patches/0002` makes `-C` and `--prio` work, #7)
- [ ] Qwen 3.8's native MTP block for speculative decoding
- [ ] Context budget: 8k to 32k tokens

**Done when** Q2_K_XL runs at the best speed the CPU allows, and the numbers are in `docs/CONSOLE.md`.

## Phase 3: the GPU through Vulkan

The route: ggml's Vulkan backend on [Mihawk-99's PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan), whose RADV driver (Mesa 26.2 from [PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa), on a PS5 winsys over the console's AGC functions) reports Vulkan 1.4 and compiles shaders with ACO on the console. llama.cpp keeps its own kernels, so every model and quant comes along. RADV has everything ggml-vulkan requires but no cooperative matrix and no accelerated integer dot product, so matrix products take the fp16 shaders ([RESEARCH.md](RESEARCH.md)).

- [x] Build RADV: `tools/setup-native-dependencies.sh`, then `tools/build-radv.sh release` in PS5_Vulkan. Built on Fedora 44 (needs `spirv-tools-devel` and the LLVM, Clang, libclc and SPIR-V translator development packages). Output: `libvulkan_radeon.ps5.a`; its smoke title passed 101 of 102 checks on the console (the miss is a display mode)
- [x] App shell: `eboot.bin` with `sce_sys/param.json` (PPSA99581), linked as PS5_Vulkan's titles are, mounted by ShadowMountPlus from `/data/homebrew`. No jailbreak request needed: the title reads `/data/PS5LM` and serves on the network as it is (`scripts/build-app.sh`, `ps5/app`)
- [x] ggml-vulkan cross-compiled, its shaders compiled to SPIR-V on the host, linked as `tools/radv-link.sh` does. No Vulkan loader: `vkGetInstanceProcAddr` forwards to RADV's ICD entry point, and the three commands ggml calls by name go to Mesa's `vk_common_*`
- [ ] `test-backend-ops` on the console: every op the `qwen35` graph uses matches the CPU
- [ ] Prompt processing in small batches: a submit that makes no progress for 10 s loses the device, and Gated DeltaNet loops over every token of a batch in one dispatch
- [x] Weights in device memory: with `radv_enable_unified_heap_on_apu` RADV reports one 11.44 GiB device heap over the title's 12 GiB direct memory (2/3 of it by default). UD-IQ2_XXS (6.77 GiB) loads in 82 s
- [ ] UD-Q2_K_XL (9.15 GiB) on the GPU
- [x] Qwen3.8-27B decoding on the GPU (2026-10-09): 21 tok/s on a short prompt, 9 tok/s in the web UI, prompts at 35 to 50 tok/s, through llama-server on port 8081

**Done when** the GPU decodes at least five times faster than the CPU.

## Phase 4: the app

- [ ] A chat screen on the TV, with the DualSense and the system keyboard
- [ ] Model picker over `/data/PS5LM/models` and USB drives
- [ ] `llama-server` always on, so the PS5 serves an OpenAI-compatible API to the home network
- [ ] Releases: payload ELFs and the app folder, with an install guide

**Done when** someone who is not a developer can install it and chat.

## Later

- Qwen3.8-Flash-Next (180B total, 6B active) with experts streamed from the SSD
- Vision input for the 27B (`mmproj`)
- Upstream the small portability fixes to llama.cpp

## Risks

| Risk | Plan B |
|---|---|
| A payload process gets far less than 7 GiB (**confirmed: about 6 GiB, shared with the system**) | Move to the native app shell (Phase 3's) sooner, where direct memory is available; smaller models meanwhile |
| The CPU is too slow for a 27B | Still first light; Phase 3 is the fix |
| ggml-vulkan needs a feature the driver lacks | Its feature switches (`GGML_VK_DISABLE_*`), or fix it in the driver with its author |
| Someone else gets there first | Keep Phase 1 short and publish as soon as it talks |
| A firmware update closes the exploit | Keep the console on 13.60 or lower, automatic updates off |
