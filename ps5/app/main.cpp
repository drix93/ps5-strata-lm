// PS5LM native app: llama-server on the PS5's GPU through RADV (ggml-vulkan),
// with a dashboard on the TV drawn by ps5-homebrew-ui through ps5-opengl.
//
// A title gets the console's direct memory (12 GiB) where a payload gets none,
// and RADV turns it into Vulkan device memory, so the whole model sits on the
// GPU. llama-server runs on its own thread on port 8081 (chat page and OpenAI
// API); the main thread draws the dashboard, reads the controller and plays
// the interface sounds. Models come from /data/PS5LM/models and USB drives; the
// planner (model_plan.cpp) picks each one's context and cache for the memory
// free. /data/PS5LM/app-args.txt, one argument per line, overrides all of it.
// The app logs to /data/PS5LM/app.log and llama.log.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <pthread.h>
#include <fcntl.h>
#include <dirent.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <vulkan/vulkan_core.h>

#include <GL/glcorearb.h>

#include "bench.hpp"
#include "dashboard.hpp"
#include "fast_http.hpp"
#include "fetch.hpp"
#include "market.hpp"
#include "display.hpp"
#include "ggml-backend.h"
#include "model_plan.hpp"
#include "settings.hpp"
#include "stats.hpp"
#include "updater.hpp"
#include "version.hpp"
#include "web_dashboard.hpp"

#include <ps5platform/heap.h>
#include <ps5platform/kernel.h>

#include "audio/mixer.hpp"
#include "core/input.hpp"
#include "core/save_file.hpp"
#include "gfx/renderer.hpp"
#include "platform/ps5/audio_out.hpp"
#include "platform/ps5/pad.hpp"
#include "platform/ps5/system.hpp"
#include "ui/fonts.hpp"

int  llama_server(int argc, char ** argv);
void llama_server_terminate();

// ---- Vulkan without a loader ----------------------------------------------------
// RADV is linked in whole, and ggml-vulkan's dispatcher starts from
// vkGetInstanceProcAddr, which the ICD entry point answers for every command.
// The few commands ggml calls by name go to Mesa's common implementations,
// which dispatch through the object's own table.
extern "C" PFN_vkVoidFunction vk_icdGetInstanceProcAddr(VkInstance instance, const char * name);
extern "C" PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char * name) {
    return vk_icdGetInstanceProcAddr(instance, name);
}
extern "C" PFN_vkVoidFunction vk_common_GetDeviceProcAddr(VkDevice device, const char * name);
extern "C" void vk_common_GetPhysicalDeviceFeatures2(VkPhysicalDevice dev, VkPhysicalDeviceFeatures2 * features);
extern "C" void vk_common_CmdCopyBuffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t n,
                                        const VkBufferCopy * regions);
extern "C" PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char * name) {
    return vk_common_GetDeviceProcAddr(device, name);
}
extern "C" void vkGetPhysicalDeviceFeatures2(VkPhysicalDevice dev, VkPhysicalDeviceFeatures2 * features) {
    vk_common_GetPhysicalDeviceFeatures2(dev, features);
}
extern "C" void vkCmdCopyBuffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t n,
                                const VkBufferCopy * regions) {
    vk_common_CmdCopyBuffer(cmd, src, dst, n, regions);
}

extern "C" {
int sceSystemServiceHideSplashScreen(void);
int sceKernelSendNotificationRequest(uint32_t device, void * request, size_t size, int blocking);
int sceKernelUsleep(uint32_t microseconds);
int sceSystemServiceLoadExec(const char * path, const char * const * args);
}

namespace {

using namespace ps5lm;

// The file tools only: a title cannot start processes (no shell command).
constexpr const char * kTools       = "read_file,write_file,edit_file,file_glob_search,grep_search,get_info";
constexpr const char * kAssets      = "/app0/assets";
uint16_t               g_active_api_port = 8081;
uint16_t               g_active_web_port = 8082;

// The app's folder: /data/PS5LM once the HEN opens /data to the title, else
// its own /download0 (a 256 MiB image: room for the state, not for models).
std::string kDir, kLog, kArgs, kChoice, kQuit, kSettings, kScratch, kLlamaLog, kModels, kBenchJob;
std::vector<std::string> kModelDirs;
const std::string kStorageModels = "/download0/PS5LM/models";
// "app" once the user chose to go on without the HEN (the startup prompt).
constexpr const char * kStorageChoice = "/download0/PS5LM/storage.txt";
std::vector<std::string> read_lines(const char * path);

void set_dir(const std::string & dir) {
    kDir      = dir;
    kLog      = dir + "/app.log";
    kArgs     = dir + "/app-args.txt";
    kChoice   = dir + "/model.txt";
    kQuit     = dir + "/quit";
    kSettings = dir + "/settings.json";
    kScratch  = dir + "/scratch";
    kLlamaLog = dir + "/llama.log";
    kModels   = dir + "/models";
    kBenchJob = dir + "/bench-job.json";
    // /app0/models is the title's own folder (/data/homebrew/<title>/models
    // over FTP): a sandboxed title reads it without any HEN.
    kModelDirs = { kModels, "/data/ps5-drive/models", "/data/ps5-drive", "/app0/models",
                   "/mnt/ext0/PS5LM/models", "/mnt/usb0/PS5LM/models", "/mnt/usb1/PS5LM/models",
                   "/mnt/usb0", "/mnt/usb1" };
    if (kModels != kStorageModels) {
        kModelDirs.push_back(kStorageModels);  // downloaded there before the HEN opened /data
    }
}

// A field of /app0/sce_sys/param.json, crudely: the title's own file, one
// field a line.
std::string param_field(const std::string & key) {
    for (const auto & line : read_lines("/app0/sce_sys/param.json")) {
        const size_t at = line.find("\"" + key + "\"");
        if (at == std::string::npos) {
            continue;
        }
        std::string v = line.substr(line.find(':', at) + 1);
        std::erase_if(v, [](char c) { return c == ' ' || c == '"' || c == ','; });
        return v;
    }
    return {};
}

// The last lines of a log, up to about 64 KiB of it, oldest first.
std::vector<std::string> tail_lines(const char * path) {
    std::vector<std::string> lines;
    FILE * f = std::fopen(path, "rb");
    if (!f) {
        return lines;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    const long from = std::max(0L, size - 65536L);
    std::fseek(f, from, SEEK_SET);
    std::string text((size_t) (size - from), '\0');
    text.resize(std::fread(text.data(), 1, text.size(), f));
    std::fclose(f);
    size_t start = from > 0 ? text.find('\n') + 1 : 0;  // the first line is cut
    for (size_t end; start < text.size() && (end = text.find('\n', start)) != std::string::npos; start = end + 1) {
        lines.emplace_back(text, start, end - start);
    }
    return lines;
}

// Probe: download a URL over HTTPS to /data/PS5LM/fetch.out, logging the
// status, size and speed (scripts/ps5lm-app.sh fetch <url>).
void probe_fetch(std::string url) {
    FILE * out = std::fopen((kDir + "/fetch.out").c_str(), "wb");
    const FetchResult r = https_get(url, "", [&](const char * p, size_t n) { return out && std::fwrite(p, 1, n, out) == n; });
    if (out) {
        std::fclose(out);
    }
    std::printf("ps5lm-app: fetch %s: status %d, length %lld, %llu bytes in %.1f s (%.2f MB/s)%s%s\n", url.c_str(),
                r.status, (long long) r.length, (unsigned long long) r.bytes, r.seconds,
                r.seconds > 0 ? r.bytes / 1e6 / r.seconds : 0.0, r.error.empty() ? "" : ", ", r.error.c_str());
}

void probe_bench_dl(std::string url_in) {
    constexpr uint64_t kBytes = 64ull << 20;  // 64 MiB
    constexpr uint64_t kPiece = 8ull << 20;   // 8 MiB
    constexpr int      kConns = 12;
    const std::string url = url_in.empty()
        ? std::string("https://huggingface.co/unsloth/Qwen3.8-27B-GGUF/resolve/main/Qwen3.8-27B-UD-Q2_K_XL.gguf")
        : url_in;
    const std::string tmp = kDir + "/bench-dl.tmp";
    std::printf("ps5lm-app: bench-dl: starting 64 MiB benchmark on %s\n", url.c_str());

    // 1) FastHttpClient (12 parallel mbedTLS connections, 8 MiB pieces, CDN resolved once)
    {
        const auto t0 = std::chrono::steady_clock::now();
        std::string rerr;
        FastHttpClient resolver;
        const std::string cdn = resolver.resolve_url(url, nullptr, &rerr, 20);
        if (cdn.empty()) {
            std::printf("ps5lm-app: bench-dl: fast-tls resolve failed: %s\n", rerr.c_str());
        } else {
            const int fd = open(tmp.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0666);
            if (fd >= 0) {
                (void) ftruncate(fd, static_cast<off_t>(kBytes));
            }
            std::atomic<uint64_t> total_bytes{ 0 };
            std::atomic<int> next_piece{ 0 };
            std::atomic<int> failed{ 0 };
            const int pieces = static_cast<int>(kBytes / kPiece);
            std::vector<pthread_t> tids;
            struct Ctx {
                int fd;
                const std::string * cdn;
                std::atomic<uint64_t> * total_bytes;
                std::atomic<int> * next_piece;
                std::atomic<int> * failed;
                int pieces;
            } ctx{ fd, &cdn, &total_bytes, &next_piece, &failed, pieces };
            auto entry = [](void * arg) -> void * {
                Ctx * c = static_cast<Ctx *>(arg);
                FastHttpClient cli;
                std::vector<char> wbuf(512u * 1024u);
                for (;;) {
                    const int k = c->next_piece->fetch_add(1);
                    if (k >= c->pieces) break;
                    const uint64_t off = static_cast<uint64_t>(k) * kPiece;
                    char range[64];
                    std::snprintf(range, sizeof(range), "bytes=%llu-%llu",
                                  static_cast<unsigned long long>(off),
                                  static_cast<unsigned long long>(off + kPiece - 1));
                    uint64_t got = 0;
                    size_t wused = 0;
                    auto flush = [&]() {
                        if (wused == 0 || c->fd < 0) return;
                        pwrite(c->fd, wbuf.data(), wused, static_cast<off_t>(off + got - wused));
                        wused = 0;
                    };
                    const FastResponse r = cli.request(*c->cdn, range, [&](const char * p, size_t n) {
                        size_t pos = 0;
                        while (pos < n) {
                            const size_t take = std::min(wbuf.size() - wused, n - pos);
                            std::memcpy(wbuf.data() + wused, p + pos, take);
                            wused += take;
                            got += take;
                            pos += take;
                            if (wused == wbuf.size()) flush();
                        }
                        return true;
                    }, 25);
                    flush();
                    c->total_bytes->fetch_add(got);
                    if (r.status != 206 || got != kPiece) {
                        c->failed->fetch_add(1);
                        if (!r.error.empty()) {
                            std::printf("ps5lm-app: bench-dl: fast-tls piece %d err: HTTP %d %s\n", k, r.status, r.error.c_str());
                        }
                    }
                }
                return nullptr;
            };
            const int nw = std::min(kConns, pieces);
            for (int i = 0; i < nw; ++i) {
                pthread_t tid{};
                pthread_attr_t attr;
                pthread_attr_init(&attr);
                pthread_attr_setstacksize(&attr, 256u * 1024u);
                if (pthread_create(&tid, &attr, entry, &ctx) == 0) {
                    tids.push_back(tid);
                }
                pthread_attr_destroy(&attr);
            }
            for (pthread_t t : tids) {
                pthread_join(t, nullptr);
            }
            if (fd >= 0) {
                fsync(fd);
                close(fd);
            }
            unlink(tmp.c_str());
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const uint64_t got = total_bytes.load();
            std::printf("ps5lm-app: bench-dl: fast-tls x%d: %llu bytes in %.2f s (%.2f MB/s, failed=%d)\n",
                        nw, static_cast<unsigned long long>(got), s, s > 0 ? got / 1e6 / s : 0.0, failed.load());
        }
    }

    // 2) Baseline libSceHttp2 (1 connection, 64 MiB)
    {
        const auto t0 = std::chrono::steady_clock::now();
        char range[64];
        std::snprintf(range, sizeof(range), "bytes=0-%llu", static_cast<unsigned long long>(kBytes - 1));
        const int fd = open(tmp.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0666);
        uint64_t got = 0;
        const FetchResult r = https_get(url, range, [&](const char * p, size_t n) {
            if (fd >= 0) {
                (void) write(fd, p, n);
            }
            got += n;
            return got < kBytes;
        });
        if (fd >= 0) {
            close(fd);
        }
        unlink(tmp.c_str());
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("ps5lm-app: bench-dl: libSceHttp2 x1: %llu bytes in %.2f s (%.2f MB/s, status=%d%s%s)\n",
                    static_cast<unsigned long long>(got), s, s > 0 ? got / 1e6 / s : 0.0,
                    r.status, r.error.empty() ? "" : ", ", r.error.c_str());
    }
    std::printf("ps5lm-app: bench-dl: done\n");
}

// Probe: how fast the app can write, by method and place, fsync included
// (scripts/ps5lm-app.sh bench-write). 128 MiB each.
void probe_write() {
    const size_t total = 128u << 20;
    std::vector<char> buf(8u << 20, 'x');
    const std::string dirs[] = { kDir, "/mnt/usb0" };
    for (const std::string & dir : dirs) {
        struct statvfs v = {};
        if (statvfs(dir.c_str(), &v) != 0) {
            continue;
        }
        const std::string path = dir + "/write-bench.tmp";
        struct Method {
            const char * name;
            size_t       chunk;
            bool         stdio;
            int          flags;
        } methods[] = {
            { "stdio 8M", 8u << 20, true, 0 },
            { "write 1M", 1u << 20, false, 0 },
            { "write 8M", 8u << 20, false, 0 },
            { "write 8M direct", 8u << 20, false, O_DIRECT },
        };
        for (const auto & m : methods) {
            const auto t0 = std::chrono::steady_clock::now();
            bool ok = true;
            if (m.stdio) {
                FILE * f = std::fopen(path.c_str(), "wb");
                for (size_t done = 0; f && ok && done < total; done += m.chunk) {
                    ok = std::fwrite(buf.data(), 1, m.chunk, f) == m.chunk;
                }
                ok = f && ok && std::fflush(f) == 0 && fsync(fileno(f)) == 0;
                if (f) {
                    std::fclose(f);
                }
            } else {
                const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | m.flags, 0666);
                for (size_t done = 0; fd >= 0 && ok && done < total; done += m.chunk) {
                    ok = write(fd, buf.data(), m.chunk) == (ssize_t) m.chunk;
                }
                ok = fd >= 0 && ok && fsync(fd) == 0;
                if (fd >= 0) {
                    close(fd);
                }
            }
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("ps5lm-app: write-bench %s %s: %s, %.1f MB/s\n", dir.c_str(), m.name, ok ? "ok" : strerror(errno),
                        ok ? total / 1e6 / s : 0.0);
            unlink(path.c_str());
        }
    }
    std::printf("ps5lm-app: write-bench done\n");
}

// Bytes under a folder, or 0.
uint64_t folder_bytes(const char * path) {
    std::error_code ec;
    uint64_t total = 0;
    for (auto it = std::filesystem::recursive_directory_iterator(path, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            total += it->file_size(ec);
        }
    }
    return total;
}

// A system notification on the TV.
void notify(const char * text) {
    struct {
        uint8_t reserved[45];
        char    message[3075];
    } request = {};
    std::snprintf(request.message, sizeof(request.message), "%s", text);
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

// A title sees only its own /app0 and /download0; /data has to be opened to
// it. On the console this was built on (13.00), ShadowMountPlus
// v1.7-beta5fix1 mounts /data and /mnt/usb0 into the title's sandbox before
// it starts, HEN or not ("[FAKELIB] directory mounted" in its debug.log).
// OnionHEN opens it on request: {"PID":n} in /download0/etahen_jailbreak, for
// a title on its allowlist (#16); etaHEN's request allowlist is fixed,
// without PS5LM. Every process asks, since the restart for a model
// (LoadExec) starts a new one, sandboxed again. Open means the models folder
// lists, which the scan needs: ShadowMountPlus can mount /data so that files
// open but folders do not list.
bool data_open() {
    mkdir("/data/PS5LM", 0777);
    mkdir("/data/PS5LM/models", 0777);
    DIR * d = opendir("/data/PS5LM/models");
    if (!d) {
        return false;
    }
    closedir(d);
    const int fd = open("/data/PS5LM/.probe", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        return false;
    }
    const bool ok = write(fd, "1", 1) == 1;
    close(fd);
    unlink("/data/PS5LM/.probe");
    return ok;
}

// The firmware, "13.00", from kern.sdk_version (0x13000000 there), or empty.
// sceKernelGetSystemSwVersion is no use for it: 13.590.001 on 13.00.
std::string firmware() {
    uint32_t v = 0;
    size_t   n = sizeof(v);
    if (sysctlbyname("kern.sdk_version", &v, &n, nullptr, 0) != 0 || v == 0) {
        return {};
    }
    char text[16];
    std::snprintf(text, sizeof(text), "%x.%02x", v >> 24, (v >> 16) & 0xff);
    return text;
}

// How /data ended up, for the log. A refusal is remembered in /download0:
// the next starts (one per model change) still ask, but wait 2 s, not 10.
std::string open_data() {
    constexpr const char * kRefused = "/download0/PS5LM/data-closed";
    if (access("/data/PS5LM/sandbox-test", F_OK) != 0 && data_open()) {
        unlink(kRefused);
        return "open";
    }
    const int err = errno;
    const bool again = access(kRefused, F_OK) == 0;
    // ponytail: a flag file to walk the sandboxed route on a console whose HEN opens /data
    const bool test = access("/data/PS5LM/sandbox-test", F_OK) == 0;
    std::ofstream("/download0/etahen_jailbreak.tmp") << "{\"PID\":" << getpid() << "}\n";
    rename("/download0/etahen_jailbreak.tmp", "/download0/etahen_jailbreak");
    for (int i = 1; i <= (again ? 8 : 40); i++) {  // OnionHEN answered in about 3 s (#16)
        sceKernelUsleep(250000);
        if (!test && data_open()) {
            unlink(kRefused);
            return "opened by the HEN after " + std::to_string(i / 4.0).substr(0, 4) + " s";
        }
    }
    mkdir("/download0/PS5LM", 0777);
    std::ofstream(kRefused) << "1\n";
    return std::string("closed (") + strerror(err) + "), the HEN did not open it";
}

// The last `bytes` of a file, from a line start, or empty.
std::string file_tail(const std::string & path, long bytes) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return {};
    }
    const long size = (long) in.tellg();
    const long from = std::max(0L, size - bytes);
    in.seekg(from);
    std::string text((size_t) (size - from), '\0');
    in.read(text.data(), (std::streamsize) text.size());
    return from > 0 && text.find('\n') != std::string::npos ? text.substr(text.find('\n') + 1) : text;
}

// The kernel log for debug reports, while Settings allows it. klogsrv (port
// 3232) sends no backlog, only what comes after a client connects, and the
// same lines to every client (two PC captures beside the app matched line
// for line), so a thread keeps a connection from launch and holds the last
// 1 MiB. Its limits: 1.5 MiB of memory at most, one recv a second when
// quiet, a reconnect every 5 s when klogsrv is gone, and a failure stops it
// rather than the app.
// ponytail: 1 MiB holds a few hours of an idle console; raise it if crashes scroll off
struct KlogTail {
    std::atomic<bool> on{ false };
    std::atomic<int>  generation{ 0 };  // a thread left from an off-and-on again stops
    std::mutex        mutex;
    std::string       text;
    std::string       since;  // when collecting began

    void enable(bool want) {
        if (want && !on.exchange(true)) {
            const int g = ++generation;
            std::thread([this, g] { run(g); }).detach();
        } else if (!want) {
            on = false;
        }
    }

    std::pair<std::string, std::string> take() {
        std::lock_guard<std::mutex> lock(mutex);
        return { since, text };
    }

    void run(int g) {
        const auto live = [&] { return on && generation == g; };
        {
            char t[32];
            const time_t now = time(nullptr);
            std::strftime(t, sizeof(t), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
            std::lock_guard<std::mutex> lock(mutex);
            since = t;
        }
        while (live()) {
            const int fd = socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in to = {};
            to.sin_len = sizeof(to);
            to.sin_family = AF_INET;
            to.sin_port = htons(3232);
            to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (fd >= 0 && connect(fd, (sockaddr *) &to, sizeof(to)) == 0) {
                timeval tv = { 1, 0 };
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                char buf[16384];
                while (live()) {
                    const ssize_t n = recv(fd, buf, sizeof(buf), 0);
                    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                        break;  // klogsrv went away: try again below
                    }
                    if (n > 0) {
                        std::lock_guard<std::mutex> lock(mutex);
                        try {
                            text.append(buf, (size_t) n);
                            // Trimmed at 1.5 MiB back to the last 1 MiB, from a line start.
                            if (text.size() > (3u << 19)) {
                                const size_t cut = text.size() - (1u << 20);
                                const size_t nl = text.find('\n', cut);
                                text.erase(0, nl == std::string::npos ? cut : nl + 1);
                            }
                        } catch (const std::exception &) {
                            text.clear();
                            on = false;  // out of memory: no kernel log rather than no app
                        }
                    }
                }
            }
            if (fd >= 0) {
                close(fd);
            }
            for (int i = 0; i < 10 && live(); i++) {
                sceKernelUsleep(500000);
            }
        }
    }
} g_klog;

// A debug report: one text file with what a bug report needs, in the app's
// folder under debug/, for attaching to an issue (Settings > App > Debug
// report, or a debug-report request file from the PC). Returns its path, or
// empty. The logs hold no prompts; settings and downloads hold no tokens.
std::string write_debug_report(const Live & live, const std::string & data, bool kernel_log) {
    char stamp[32];
    const time_t now = time(nullptr);
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", std::localtime(&now));
    const std::string dir = kDir + "/debug";
    mkdir(dir.c_str(), 0777);
    const std::string path = dir + "/ps5lm-debug-" + stamp + ".txt";
    std::ofstream out(path);
    if (!out) {
        return {};
    }
    const auto section = [&](const char * name) { out << "\n===== " << name << " =====\n"; };
    out << "PS5LM Strata debug report, " << stamp << "\n"
        << "(Fork of PS5LM-Plus by abhi245y and PS5LM by Mert Cobanov, GPL-3.0-or-later)\n"
        << "\nBefore sharing it: it holds the app's logs and settings, the models and drives it sees, the end of\n"
           "ShadowMountPlus's log (which lists the games and images it mounts), OnionHEN's app allowlist, and\n"
           "with Settings > App > Kernel log in reports on, the kernel log (other apps and services, and it\n"
           "can show network addresses and account IDs). No prompts or tokens. Read it, or ask an LLM to\n"
           "point out anything personal, and remove what you would rather not post.\n";
    section("app");
    out << "version " PS5LM_VERSION "\ntitle " << param_field("titleId") << ", content " << param_field("contentId")
        << ", downloadDataSize " << param_field("downloadDataSize") << " MiB\n";
    {
        uint32_t sdk = 0;
        size_t   n = sizeof(sdk);
        sysctlbyname("kern.sdk_version", &sdk, &n, nullptr, 0);
        char raw[16];
        std::snprintf(raw, sizeof(raw), "0x%08x", sdk);
        out << "firmware " << firmware() << " (kern.sdk_version " << raw << ")\n";
    }
    const auto choice = read_lines(kStorageChoice);
    out << "/data " << data << "\napp folder " << kDir << ", storage choice "
        << (choice.empty() ? "none" : choice[0]) << ", sandbox-test " << (access("/data/PS5LM/sandbox-test", F_OK) == 0 ? "on" : "off")
        << "\n";
    {
        int64_t at = 0;
        size_t  avail = 0;
        const int64_t pool = sceKernelGetDirectMemorySize();
        sceKernelAvailableDirectMemorySize(0, pool, 2 * 1024 * 1024, &at, &avail);
        char m[96];
        std::snprintf(m, sizeof(m), "memory: pool %.2f GiB, free %.2f GiB\n", pool / 1073741824.0, avail / 1073741824.0);
        out << m;
    }
    section("payloads (listening on this console)");
    for (const auto & [port, name] : { std::pair{ 2121, "ftpsrv" }, { 3232, "klogsrv" }, { 9021, "elfldr" },
                                       { 9100, "ps5-exporter" }, { (int) g_active_api_port, "llama-server" },
                                       { (int) g_active_web_port, "web-dashboard" } }) {
        out << port << " " << name << ": " << (port_open(port) ? "open" : "closed") << "\n";
    }
    section("server");
    const char * states[] = { "loading", "ready", "generating", "failed", "no model" };
    out << "state " << states[(int) live.state] << ", model " << (live.model_label.empty() ? "none" : live.model_label)
        << "\n";
    for (const auto & a : live.args) {
        out << "  " << a << "\n";
    }
    section("drives");
    for (const auto & d : live.drives) {
        char t[64];
        std::snprintf(t, sizeof(t), "%.1f of %.1f GiB free", d.free, d.total);
        out << d.name << ", " << d.models << ": " << (d.total > 0 ? t : "space unknown") << "\n";
    }
    section("models");
    for (const auto & m : live.models) {
        out << m.file << " (" << m.drive << "): " << (m.fits ? m.plan : "does not fit") << "\n";
    }
    const auto file = [&](const char * name, const std::string & p, long bytes) {
        section(name);
        const std::string text = file_tail(p, bytes);
        out << (text.empty() ? "(missing or unreadable)\n" : text);
    };
    file("settings.json", kSettings, 16384);
    file("downloads.json", kDir + "/downloads.json", 16384);
    file("app.log (the end)", kLog, 262144);
    file("llama.log (the end)", kLlamaLog, 262144);
    // What opens /data on homebrew, when this title can read it.
    file("ShadowMountPlus debug.log (the end)", "/data/shadowmount/debug.log", 32768);
    section("kernel log (klogsrv)");
    if (!kernel_log) {
        out << "not included: Settings > App > Kernel log in reports is off\n";
    } else {
        const auto [since, text] = g_klog.take();
        out << "collected since " << since << (port_open(3232) ? "" : "; klogsrv is not running now (port 3232)")
            << "\n" << (text.empty() ? "(nothing came)\n" : text);
    }
    section("OnionHEN app_jailbreak");
    bool in = false;
    for (const auto & line : read_lines("/data/OnionHEN/config.ini")) {
        if (!line.empty() && line[0] == '[') {
            in = line == "[app_jailbreak]";
        } else if (in) {
            out << line << "\n";
        }
    }
    out.close();
    return out ? path : std::string();
}

// A quit request from the PC (scripts/ps5lm-app.sh close): the app ends
// itself the way the system expects; killing a title that is rendering has
// been followed by lost consoles (ps5-homebrew-ui's AGENTS.md).
void quit_if_asked() {
    if (access(kQuit.c_str(), F_OK) != 0) {
        return;
    }
    unlink(kQuit.c_str());
    std::printf("ps5lm-app: quit requested\n");
    std::fflush(nullptr);
    sceSystemServiceLoadExec("exit", nullptr);
}

// The screen as a 24-bit BMP (glReadPixels of the TV's framebuffer), for
// checking the dashboard from the PC.
bool save_screen(const char * path, int width, int height) {
    std::vector<unsigned char> pixels((size_t) width * height * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    const uint32_t row = ((uint32_t) width * 3 + 3) & ~3u;
    const uint32_t size = 54 + row * (uint32_t) height;
    unsigned char header[54] = { 'B', 'M' };
    auto put = [&](int at, uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            header[at + i] = (unsigned char) (v >> (8 * i));
        }
    };
    put(2, size);
    put(10, 54);
    put(14, 40);
    put(18, (uint32_t) width);
    put(22, (uint32_t) height);
    header[26] = 1;
    header[28] = 24;
    put(34, size - 54);
    FILE * f = std::fopen(path, "wb");
    if (!f) {
        return false;
    }
    bool ok = std::fwrite(header, 1, sizeof(header), f) == sizeof(header);
    std::vector<unsigned char> line(row);
    for (int y = 0; ok && y < height; ++y) {
        const unsigned char * in = pixels.data() + (size_t) y * width * 4;
        for (int x = 0; x < width; ++x) {
            line[(size_t) x * 3 + 0] = in[x * 4 + 2];
            line[(size_t) x * 3 + 1] = in[x * 4 + 1];
            line[(size_t) x * 3 + 2] = in[x * 4 + 0];
        }
        ok = std::fwrite(line.data(), 1, row, f) == row;
    }
    std::fclose(f);
    return ok;
}

// A request file from the PC: its first line, and the file is consumed.
std::string take_request_file(const char * path) {
    if (access(path, F_OK) != 0) {
        return {};
    }
    std::string line;
    std::ifstream(path) >> line;
    unlink(path);
    return line.empty() ? std::string("-") : line;
}

// Where the memory is: the pool's free part, the CPU heap, and what ggml
// says about each device (its GPU figure wraps once the unified heap is
// over-committed; the raw numbers still show a change).
void log_memory(const char * when) {
    int64_t at = 0;
    size_t  avail = 0;
    const int64_t pool = sceKernelGetDirectMemorySize();
    sceKernelAvailableDirectMemorySize(0, pool, 2 * 1024 * 1024, &at, &avail);
    struct ps5_heap_stats heap = {};
    ps5_heap_stats(&heap);
    std::printf("ps5lm-app: memory %s: pool free %.2f GiB, cpu heap %.2f GiB (peak %.2f)", when, avail / 1073741824.0,
                heap.mapped_bytes / 1073741824.0, heap.peak_bytes / 1073741824.0);
    for (size_t i = 0; i < ggml_backend_dev_count(); i++) {
        size_t free = 0, total = 0;
        ggml_backend_dev_memory(ggml_backend_dev_get(i), &free, &total);
        std::printf(", %s free %zu total %zu", ggml_backend_dev_name(ggml_backend_dev_get(i)), free, total);
    }
    std::printf("\n");
}

std::vector<std::string> read_lines(const char * path) {
    std::vector<std::string> out;
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        if (!line.empty() && line[0] != '#') {
            out.push_back(line);
        }
    }
    return out;
}

// Free GiB on the drive whose models folder is `dir`, or -1 when unknown.
double free_gib(const std::string & dir) {
    for (const auto & d : mounted_drives()) {
        if (d.models == dir && d.total > 0) {
            return d.free;
        }
    }
    return -1;
}

std::string base_name(const std::string & path) {
    std::string n = path.substr(path.find_last_of('/') + 1);
    if (n.size() > 5 && n.compare(n.size() - 5, 5, ".gguf") == 0) {
        n.resize(n.size() - 5);
    }
    return n;
}

// ---- the server thread ------------------------------------------------------------

std::atomic<int> g_server_rc{ -1 };   // llama-server's exit code once it returns; -1 while it runs
std::vector<std::string> g_server_args;

void * run_server(void *) {
    std::vector<char *> argv;
    argv.push_back(const_cast<char *>("llama-server"));
    for (auto & a : g_server_args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);
    int rc = 1;
    try {
        rc = llama_server((int) argv.size() - 1, argv.data());
    } catch (const std::exception & e) {
        std::printf("ps5lm-app: exception: %s\n", e.what());
    } catch (...) {
        std::printf("ps5lm-app: unknown exception\n");
    }
    std::printf("ps5lm-app: llama_server returned %d\n", rc);
    std::fflush(nullptr);
    g_server_rc = rc == 0 ? 0 : 1;
    return nullptr;
}

// ---- models -------------------------------------------------------------------------

struct Models {
    double                 budget_gib = 0;   // GPU memory free before any model
    std::vector<ModelRow>  rows;
    std::string            running;          // path of the model llama-server has
    bool                   running_use_mtp = false;
    double                 running_size_gib = 0.0;
    pthread_t              server{};
    bool                   server_started = false;
    Settings               settings;

    const char * kv_force() const { return settings.kv_type == "auto" ? nullptr : settings.kv_type.c_str(); }

    void scan(StatsCollector & stats) {
        rows = plan_rows(settings, budget_gib, running);
        publish(stats);
    }

    // scan() on its own thread, for a settings change: the dashboard shows it
    // working instead of freezing while every header is read.
    std::mutex             scan_mutex;
    std::vector<ModelRow>  scanned;
    std::atomic<int>       scan_state{ 0 };  // 0 idle, 1 running, 2 done
    bool                   scan_again = false;
    bool                   scan_shown = true;  // the dashboard says it is working

    void rescan(StatsCollector & stats, bool shown = true) {
        scan_shown = shown;
        if (scan_state != 0) {
            scan_again = true;  // the running one read the old settings
            return;
        }
        scan_state = 1;
        std::thread([this, s = settings, b = budget_gib, r = running] {
            std::vector<ModelRow> out = plan_rows(s, b, r);
            std::lock_guard<std::mutex> lock(scan_mutex);
            scanned = std::move(out);
            scan_state = 2;
        }).detach();
        (void) stats;
    }

    // Takes a finished rescan; true while one is still running.
    bool poll_rescan(StatsCollector & stats) {
        if (scan_state == 2) {
            {
                std::lock_guard<std::mutex> lock(scan_mutex);
                rows = std::move(scanned);
            }
            scan_state = 0;
            publish(stats);
            if (scan_again) {
                scan_again = false;
                rescan(stats);
            }
        }
        return scan_state != 0;
    }

    static std::vector<ModelRow> plan_rows(const Settings & settings, double budget_gib, const std::string & running) {
        std::vector<ModelRow> rows;
        const char * kv = settings.kv_type == "auto" ? nullptr : settings.kv_type.c_str();
        for (const auto & path : find_models(kModelDirs)) {
            const ModelInfo m = read_model_info(path);
            ModelRow row;
            row.file = path;
            row.label = base_name(path);
            row.drive = drive_name(path);
            if (!m.ok) {
                row.plan = m.error;
                rows.push_back(row);
                continue;
            }
            const Plan p = plan_model(m, budget_gib, settings.ctx_cap, kv, settings.api_port);
            const Preset * pre = find_preset(m);
            row.arch = m.arch;
            row.plan = p.why;
            row.fits = p.fits;
            row.size_gib = m.file_bytes / 1073741824.0;
            row.preset = pre ? pre->label : "";
            row.current = path == running;
            for (const auto & cp : plan_model_contexts(m, budget_gib, kv, settings.api_port)) {
                row.ctx_plans.push_back({ cp.ctx, cp.kv_type, cp.strata_moe, cp.moe_cache_gib, cp.moe_cache_pct,
                                          cp.use_mtp, cp.why });
            }
            rows.push_back(row);
            std::printf("ps5lm-app: model %s (%s): %s\n", m.file_name.c_str(), m.arch.c_str(), p.why.c_str());
        }
        return rows;
    }

    void publish(StatsCollector & stats) {
        std::vector<ModelRow> out = rows;
        for (auto & r : out) {
            r.current = r.file == running;
        }
        stats.set_models(out);
    }

    // The arguments for a model: the planner's, or app-args.txt's verbatim.
    std::vector<std::string> args_for(const std::string & path, Live & model_part) {
        const ModelInfo m = read_model_info(path);
        const Plan p = plan_model(m, budget_gib, settings.ctx_cap, kv_force(), settings.api_port);
        const Preset * pre = find_preset(m);
        model_part.model_label = base_name(path);
        model_part.model_file  = path;
        model_part.plan        = p.why;
        model_part.args        = p.args;
        model_part.model_arch  = m.arch;
        model_part.preset      = pre ? pre->label : "";
        model_part.model_gib     = p.weights_gib + p.moe_cache_gib;
        model_part.moe_cache_gib = p.moe_cache_gib;
        model_part.moe_cache_pct = p.moe_cache_pct;
        model_part.ctx           = p.ctx;
        model_part.kv_type       = p.kv_type;
        model_part.kv_gib        = p.kv_gib;
        running_use_mtp          = p.use_mtp;
        running_size_gib         = m.file_bytes / 1073741824.0;
        return p.fits ? p.args : std::vector<std::string>{};
    }

    void start(const std::string & path, std::vector<std::string> args, StatsCollector & stats, const Live & model_part) {
        // llama.cpp's own log, written as it goes (it survives a crash), and
        // the metrics the dashboard reads.
        args.insert(args.begin(), { "--log-file", kLlamaLog });
        if (std::find(args.begin(), args.end(), "--metrics") == args.end()) {
            args.push_back("--metrics");
        }
        // The browser chat's file tools, confined to the scratch folder by
        // patches/0003 (LLAMA_TOOLS_ROOT) and working there by default.
        if (settings.tools && std::find(args.begin(), args.end(), "--tools") == args.end()) {
            std::error_code ec;
            std::filesystem::create_directories(kScratch, ec);
            setenv("LLAMA_TOOLS_ROOT", kScratch.c_str(), 1);
            chdir(kScratch.c_str());
            args.insert(args.end(), { "--tools", kTools, "--allow-unauthenticated-tools" });
        }
        for (const auto & a : args) {
            std::printf("ps5lm-app: arg %s\n", a.c_str());
        }
        g_server_args = args;
        g_server_rc = -1;
        running = path;
        stats.set_model(model_part);
        stats.set_state(ServerState::loading);
        publish(stats);
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 16u << 20);  // the console's default stack is small
        pthread_create(&server, &attr, run_server, nullptr);
        server_started = true;
        notify("PS5LM Strata: loading the model onto the GPU");
    }

    void stop() {
        if (!server_started) {
            return;
        }
        llama_server_terminate();
        // With a reply in flight llama-server can stay inside its HTTP thread
        // pool forever (unload during generation hung the app). We are about
        // to be replaced by LoadExec anyway, so wait 10 s at most.
        for (int i = 0; i < 100 && g_server_rc < 0; ++i) {
            usleep(100 * 1000);
        }
        if (g_server_rc >= 0) {
            pthread_join(server, nullptr);
        } else {
            std::printf("ps5lm-app: llama_server did not return in 10 s; restarting anyway\n");
        }
        server_started = false;
        running.clear();
        log_memory("after unloading");
    }
};

bool load_font(hui::gfx::Renderer & renderer, const char * name, hui::gfx::Font * font, hui::ui::FontRef * ref) {
    std::string data;
    const std::string path = std::string(kAssets) + "/fonts/" + name;
    if (!hui::save::read_file(path, &data) || !font->load(data)) {
        std::printf("ps5lm-app: font %s failed\n", name);
        return false;
    }
    ref->font = font;
    ref->texture = renderer.batch().create_font_texture(*font);
    return true;
}

}  // namespace

// ---- In-app NVMe I/O probe (Settings > App > NVMe I/O probe) ----------------
// Runs the same random 0.5 / 1 / 2 MiB pread benchmark as probes/ioprobe, right
// inside the title so it works without a payload manager CLI and measures real
// title-budget Zen 2 NVMe speed. Mirrors results to /data/ps5-drive/ioprobe-results.txt.
std::atomic<bool> g_ioprobe_running{ false };
std::mutex        g_ioprobe_mutex;
std::string       g_ioprobe_note = "Press Cross to run";

void set_ioprobe_note(const std::string & s) {
    std::lock_guard<std::mutex> lock(g_ioprobe_mutex);
    g_ioprobe_note = s;
}

std::string get_ioprobe_note() {
    std::lock_guard<std::mutex> lock(g_ioprobe_mutex);
    return g_ioprobe_note;
}

void ioprobe_find_largest(const char * dir_path, uint64_t min_bytes, std::string & best_path, uint64_t & best_size) {
    DIR * dir = opendir(dir_path);
    if (!dir) {
        return;
    }
    struct dirent * ent;
    while ((ent = readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        const std::string cand = std::string(dir_path) + "/" + ent->d_name;
        struct stat st = {};
        if (stat(cand.c_str(), &st) == 0 && S_ISREG(st.st_mode) && (uint64_t) st.st_size >= min_bytes &&
            (uint64_t) st.st_size > best_size) {
            best_path = cand;
            best_size = (uint64_t) st.st_size;
        }
    }
    closedir(dir);
}

void probe_nvme_read(std::string fallback_dir) {
    constexpr uint64_t kMiB   = 1024ULL * 1024ULL;
    constexpr uint64_t kTotal = 512ULL * kMiB;
    constexpr uint64_t kTmpSz = 3ULL * kTotal;  // 1.5 GiB
    const char *       kDriveResults = "/data/ps5-drive/ioprobe-results.txt";
    const std::string  kLocalResults = fallback_dir + "/ioprobe-results.txt";
    const char *       kTmpPath      = "/data/ioprobe-tmp.bin";

    struct Guard {
        ~Guard() { g_ioprobe_running.store(false); }
    } guard;

    FILE * f_drive = std::fopen(kDriveResults, "w");
    FILE * f_local = std::fopen(kLocalResults.c_str(), "w");
    auto emit = [&](const std::string & line) {
        std::printf("ps5lm-app: ioprobe: %s\n", line.c_str());
        if (f_drive) {
            std::fputs(line.c_str(), f_drive);
            std::fputc('\n', f_drive);
            std::fflush(f_drive);
            fsync(fileno(f_drive));
        }
        if (f_local) {
            std::fputs(line.c_str(), f_local);
            std::fputc('\n', f_local);
            std::fflush(f_local);
            fsync(fileno(f_local));
        }
    };

    set_ioprobe_note("Running NVMe I/O probe...");
    notify("PS5LM Strata: NVMe I/O probe started (~20-40 s)");

    std::string target_path;
    uint64_t    target_size = 0;
    bool        created_tmp = false;

    ioprobe_find_largest("/data/PS5LM/models", 2ULL * kTotal, target_path, target_size);
    ioprobe_find_largest("/data/ps5-drive/models", 2ULL * kTotal, target_path, target_size);
    ioprobe_find_largest("/data/ps5-drive", 2ULL * kTotal, target_path, target_size);

    if (target_path.empty()) {
        emit("no >= 1 GiB file found; creating temporary 1.50 GiB /data/ioprobe-tmp.bin");
        constexpr size_t kChunk = 8ULL * kMiB;
        std::vector<uint8_t> buf(kChunk);
        uint32_t x = 0x9e3779b9u;
        for (size_t i = 0; i < kChunk; i += 4) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            std::memcpy(buf.data() + i, &x, 4);
        }
        const int fd = open(kTmpPath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) {
            emit(std::string("open(/data/ioprobe-tmp.bin) failed: ") + std::strerror(errno));
            set_ioprobe_note("Failed: cannot create temp file");
            if (f_drive) std::fclose(f_drive);
            if (f_local) std::fclose(f_local);
            return;
        }
        const auto t0 = std::chrono::steady_clock::now();
        bool ok = true;
        for (uint64_t written = 0; ok && written < kTmpSz; written += kChunk) {
            const size_t todo = (size_t) std::min<uint64_t>(kChunk, kTmpSz - written);
            for (size_t off = 0; off < todo;) {
                const ssize_t w = write(fd, buf.data() + off, todo - off);
                if (w <= 0) {
                    ok = false;
                    break;
                }
                off += (size_t) w;
            }
        }
        if (ok) {
            (void) fsync(fd);
        }
        close(fd);
        if (!ok) {
            unlink(kTmpPath);
            emit(std::string("write(/data/ioprobe-tmp.bin) failed: ") + std::strerror(errno));
            set_ioprobe_note("Failed: temp write error");
            if (f_drive) std::fclose(f_drive);
            if (f_local) std::fclose(f_local);
            return;
        }
        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        char msg[160];
        std::snprintf(msg, sizeof(msg), "created temp 1.50 GiB %s (%.0f MB/s write)", kTmpPath,
                      dt > 0 ? kTmpSz / dt / 1e6 : 0.0);
        emit(msg);
        target_path = kTmpPath;
        target_size = kTmpSz;
        created_tmp = true;
    }

    {
        char hdr[320];
        std::snprintf(hdr, sizeof(hdr), "PS5LM Strata ioprobe: %s, %.2f GiB", target_path.c_str(),
                      target_size / (double) (1024ULL * kMiB));
        emit(hdr);
    }

    struct IoJob {
        int      fd;
        off_t    file_len;
        size_t   chunk;
        size_t   reads;
        unsigned seed;
        bool     seq;
        int      failed;
    };
    auto reader = [](void * arg) -> void * {
        IoJob * j = (IoJob *) arg;
        void *  buf = nullptr;
        if (posix_memalign(&buf, 4096, j->chunk) != 0) {
            j->failed = 1;
            return nullptr;
        }
        const off_t span = (j->file_len - (off_t) j->chunk) / 4096;
        for (size_t i = 0; i < j->reads; ++i) {
            const off_t off = j->seq ? (off_t) (i * j->chunk) : (off_t) (rand_r(&j->seed) % span) * 4096;
            if (pread(j->fd, buf, j->chunk, off) != (ssize_t) j->chunk) {
                j->failed = 1;
                break;
            }
        }
        free(buf);
        return nullptr;
    };

    double direct_1m_x4 = 0.0;
    double buf_1m_x4 = 0.0;
    static const size_t chunks[] = { kMiB / 2, kMiB, 2ULL * kMiB };
    static const int    threads_list[] = { 1, 4, 8 };

    auto run_case = [&](int direct, bool seq, size_t chunk, int nth) {
        pthread_t th[8];
        IoJob     jobs[8];
        int       fds[8];
        for (int i = 0; i < nth; ++i) {
            fds[i] = open(target_path.c_str(), O_RDONLY | (direct ? O_DIRECT : 0));
            if (fds[i] < 0) {
                char msg[128];
                std::snprintf(msg, sizeof(msg), "%-8s open failed: %s", direct ? "direct" : "buffered",
                              std::strerror(errno));
                emit(msg);
                for (int k = 0; k < i; ++k) {
                    close(fds[k]);
                }
                return;
            }
            jobs[i] = { fds[i], (off_t) target_size, chunk, kTotal / chunk / (size_t) nth,
                        12345u + (unsigned) i * 7919u, seq, 0 };
        }
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < nth; ++i) {
            pthread_create(&th[i], nullptr, reader, &jobs[i]);
        }
        int failed = 0;
        for (int i = 0; i < nth; ++i) {
            pthread_join(th[i], nullptr);
            failed |= jobs[i].failed;
            close(fds[i]);
        }
        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double mbps = dt > 0 ? kTotal / dt / 1e6 : 0.0;
        if (!seq && chunk == kMiB && nth == 4) {
            if (direct) {
                direct_1m_x4 = mbps;
            } else {
                buf_1m_x4 = mbps;
            }
        }
        char line[160];
        std::snprintf(line, sizeof(line), "%-8s %-10s %4zu KiB x %d threads: %7.0f MB/s%s",
                      direct ? "direct" : "buffered", seq ? "sequential" : "random",
                      chunk / 1024, nth, mbps, failed ? " (a read failed)" : "");
        emit(line);
    };

    for (int direct = 1; direct >= 0; --direct) {
        run_case(direct, true, 8ULL * kMiB, 1);
        for (size_t c = 0; c < 3; ++c) {
            for (size_t t = 0; t < 3; ++t) {
                run_case(direct, false, chunks[c], threads_list[t]);
            }
        }
    }

    if (created_tmp) {
        if (unlink(kTmpPath) == 0) {
            emit("removed temporary file /data/ioprobe-tmp.bin");
        }
    }
    emit("done");
    if (f_drive) std::fclose(f_drive);
    if (f_local) std::fclose(f_local);

    char note[128];
    std::snprintf(note, sizeof(note), "Direct 1M x4: %.0f MB/s | Buf: %.0f MB/s", direct_1m_x4, buf_1m_x4);
    set_ioprobe_note(note);
    char toast[192];
    std::snprintf(toast, sizeof(toast), "PS5LM Strata: I/O probe done (%.0f / %.0f MB/s). Saved ioprobe-results.txt",
                  direct_1m_x4, buf_1m_x4);
    notify(toast);
}

void start_ioprobe_if_idle(const std::string & dir) {
    if (!g_ioprobe_running.exchange(true)) {
        std::thread(probe_nvme_read, dir).detach();
    }
}

int main(int, char **) {
    // /data first: the log, the settings and the model to load live there.
    const std::string data = open_data();
    set_dir(data.rfind("closed", 0) == 0 ? "/download0/PS5LM" : "/data/PS5LM");
    mkdir(kDir.c_str(), 0777);
    mkdir(kModels.c_str(), 0777);
    mkdir((kDir + "/profiles").c_str(), 0777);
    // stdout and stderr to a file the PC can fetch over FTP.
    if (std::freopen(kLog.c_str(), "w", stdout) != nullptr) {
        setvbuf(stdout, nullptr, _IOLBF, 0);
    }
    if (std::freopen(kLog.c_str(), "a", stderr) != nullptr) {
        setvbuf(stderr, nullptr, _IONBF, 0);
    }
    std::printf("ps5lm-app: PS5LM Strata version " PS5LM_VERSION "\n");
    {
        // What the title was given: param.json's kernel block sets the
        // flexible part.
        size_t flex_cfg = 0, flex_free = 0;
        sceKernelConfiguredFlexibleMemorySize(&flex_cfg);
        sceKernelAvailableFlexibleMemorySize(&flex_free);
        std::printf("ps5lm-app: direct memory %.2f GiB, flexible %.2f GiB configured, %.2f GiB free\n",
                    sceKernelGetDirectMemorySize() / 1073741824.0, flex_cfg / 1073741824.0, flex_free / 1073741824.0);
    }
    {
        ps5_kernel_sw_version sw = {};
        sw.size = sizeof(sw);
        uint32_t sdk = 0;
        size_t   n = sizeof(sdk);
        sysctlbyname("kern.sdk_version", &sdk, &n, nullptr, 0);
        std::printf("ps5lm-app: firmware %s (kern.sdk_version 0x%08x, system software %s)\n", firmware().c_str(), sdk,
                    sceKernelGetSystemSwVersion(&sw) == 0 ? sw.text : "?");
    }
    std::printf("ps5lm-app: /data %s; the app's folder is %s\n", data.c_str(), kDir.c_str());
    // One device-local heap over the whole pool (RADV splits an APU's 2/3 to
    // 1/3), and a HOME for llama.cpp, which throws without one.
    setenv("radv_enable_unified_heap_on_apu", "true", 1);
    setenv("HOME", kDir.c_str(), 0);
    setenv("LLAMA_CACHE", (kDir + "/cache").c_str(), 0);
    std::printf("ps5lm-app: start\n");

    // Load settings before Display::open() so headless boot can skip the
    // OpenGL UI and return ~420 MiB of direct GDDR6 to the Strata MoE cache.
    Models models;
    models.settings = load_settings(kSettings.c_str());
    g_active_api_port = models.settings.api_port;
    g_active_web_port = models.settings.web_port;
    if (unlink("/data/PS5LM/wake-tv") == 0 || unlink("/data/ps5-drive/wake-tv") == 0) {
        if (models.settings.headless) {
            models.settings.headless = false;
            save_settings(kSettings.c_str(), models.settings);
            std::printf("ps5lm-app: wake-tv flag cleared headless boot\n");
        }
    }
    g_klog.enable(models.settings.kernel_log);

    // The screen first (unless headless boot is enabled): it takes from the
    // same direct memory pool as the model.
    Display display;
    std::unique_ptr<hui::gfx::Renderer> renderer;
    hui::gfx::Font regular, semibold, headline, mono;
    hui::ui::Fonts fonts;
    bool ui_ok = false;
    if (models.settings.headless) {
        sceSystemServiceHideSplashScreen();
        std::printf("ps5lm-app: headless boot active (skipped TV OpenGL UI, web dashboard on port %u; press Options on controller to restore TV UI)\n",
                    static_cast<unsigned>(g_active_web_port));
    } else {
        if (!display.open(1920, 1080)) {
            std::printf("ps5lm-app: no display\n");
        } else {
            renderer = std::make_unique<hui::gfx::Renderer>();
            ui_ok = renderer->init() && load_font(*renderer, "inter-regular.huifont", &regular, &fonts.regular) &&
                    load_font(*renderer, "inter-semibold.huifont", &semibold, &fonts.semibold) &&
                    load_font(*renderer, "montserrat-medium.huifont", &headline, &fonts.display) &&
                    load_font(*renderer, "dejavu-sans-mono.huifont", &mono, &fonts.mono);
            fonts.pixel = fonts.mono;
            fonts.hand  = fonts.regular;
            std::printf("ps5lm-app: dashboard %s\n", ui_ok ? "ready" : "failed");
        }
    }

    for (size_t i = 0; i < ggml_backend_dev_count(); i++) {
        ggml_backend_dev_t dev = ggml_backend_dev_get(i);
        size_t free = 0, total = 0;
        ggml_backend_dev_memory(dev, &free, &total);
        std::printf("ps5lm-app: device %zu %s (%s): %.2f / %.2f GiB free\n", i, ggml_backend_dev_name(dev),
                    ggml_backend_dev_description(dev), free / 1073741824.0, total / 1073741824.0);
        // The PS5 is an APU: ggml calls its GPU integrated.
        const auto type = ggml_backend_dev_type(dev);
        if (type == GGML_BACKEND_DEVICE_TYPE_GPU || type == GGML_BACKEND_DEVICE_TYPE_IGPU) {
            models.budget_gib = free / 1073741824.0;
        }
    }

    const bool sandboxed = kDir != "/data/PS5LM";
    if (sandboxed) {
        set_internal_drive("App storage", kModels, "/mnt/sandbox/download/" + param_field("titleId"));
        if (models.settings.download_dir.rfind("/data/", 0) == 0) {
            models.settings.download_dir = kModels;  // the only place a sandboxed title can write
        }
    }
    std::vector<std::string> args = read_lines(kArgs.c_str());
    if (!args.empty()) {
        for (size_t i = 0; i + 1 < args.size(); ++i) {
            if (args[i] == "--port") {
                const long p = std::strtol(args[i + 1].c_str(), nullptr, 10);
                if (p >= 1024 && p <= 65535) {
                    g_active_api_port = static_cast<uint16_t>(p);
                }
            }
        }
    }
    StatsCollector stats;
    stats.start(g_active_api_port, g_active_web_port);
    models.scan(stats);

    BenchRunner bench;
    bench.configure(kDir, g_active_api_port, models.settings.headless, [&] { return stats.snapshot(); }, true);

    std::string last_debug_note = "Logs, settings and the console's state in one file";
    Updater updater;
    {
        UpdaterConfig ucfg;
        ucfg.current_version = PS5LM_VERSION;
        const std::string tid = param_field("titleId");
        ucfg.title_id   = tid.empty() ? std::string("PPSA99582") : tid;
        ucfg.staged_dir = "/data/ps5-drive/" + ucfg.title_id;
        updater.configure(ucfg);
        updater.check_async(false);
    }
    WebDashboard web_dash;
    web_dash.set_notes(get_ioprobe_note(), last_debug_note);
    web_dash.set_update(updater.snapshot());
    web_dash.set_bench(bench.snapshot());
    web_dash.start(g_active_web_port, g_active_api_port, [&] { return stats.snapshot(); }, kLog, kLlamaLog, models.settings,
                   { ui_ok, false, models.settings.auto_sleep_screen, models.settings.headless });

    // Crash-safe in-app benchmark job recovery (survives LoadExec without touching settings.json).
    BenchJob bench_job = load_bench_job(kBenchJob);
    bool     bench_tier_started   = false;
    double   bench_model_size_gib = 0.0;
    bool     bench_use_mtp        = false;
    uint32_t bench_loaded_ctx     = 0;
    std::string bench_loaded_kv;
    if (bench_job.active && bench_job.loading_started) {
        const uint32_t failed_ctx = (bench_job.index >= 0 && bench_job.index < static_cast<int>(bench_job.tiers.size()))
                                        ? bench_job.tiers[static_cast<size_t>(bench_job.index)]
                                        : 0;
        BenchResult fail_res;
        fail_res.run_id        = bench_job.run_id;
        fail_res.model_file    = bench_job.model_path;
        fail_res.model_label   = bench_job.model_label;
        fail_res.ctx           = failed_ctx;
        fail_res.quick_prompt  = bench_job.quick_prompt;
        fail_res.headless      = models.settings.headless;
        fail_res.status        = "failed";
        fail_res.error         = "App crashed while loading model at " + std::to_string(failed_ctx / 1024) + "k";
        bench.record_result(fail_res);
        bench.set_idle_message("failed", fail_res.error, fail_res.error);
        std::printf("ps5lm-app: benchmark crash recovery: %s\n", fail_res.error.c_str());
        notify(("PS5LM Strata: " + fail_res.error).c_str());
        clear_bench_job(kBenchJob);
        bench_job = {};
    }

    // Which model: active benchmark job, else app-args.txt verbatim, else
    // model.txt (written before restarting for a switch), else the default
    // model when Settings asks for it at launch. A plain launch otherwise
    // loads nothing and opens the library.
    Live model_part;
    std::string path;
    if (bench_job.active && bench_job.index >= 0 && bench_job.index < static_cast<int>(bench_job.tiers.size())) {
        const uint32_t tier_ctx = bench_job.tiers[static_cast<size_t>(bench_job.index)];
        const ModelInfo info = read_model_info(bench_job.model_path);
        const Plan p = info.ok ? plan_model(info, models.budget_gib, tier_ctx, models.kv_force(), g_active_api_port) : Plan{};
        if (!info.ok || !p.fits) {
            BenchResult fail_res;
            fail_res.run_id        = bench_job.run_id;
            fail_res.model_file    = bench_job.model_path;
            fail_res.model_label   = bench_job.model_label;
            fail_res.ctx           = tier_ctx;
            fail_res.quick_prompt  = bench_job.quick_prompt;
            fail_res.headless      = models.settings.headless;
            fail_res.status        = "failed";
            fail_res.error         = info.ok ? p.why : info.error;
            bench.record_result(fail_res);
            bench.set_idle_message("failed", fail_res.error, fail_res.error);
            clear_bench_job(kBenchJob);
            bench_job = {};
        } else {
            const Preset * pre = find_preset(info);
            path                     = bench_job.model_path;
            args                     = p.args;
            model_part.model_label   = base_name(path);
            model_part.model_file    = path;
            model_part.plan          = p.why;
            model_part.args          = p.args;
            model_part.model_arch    = info.arch;
            model_part.preset        = pre ? pre->label : "";
            model_part.model_gib     = p.weights_gib + p.moe_cache_gib;
            model_part.moe_cache_gib = p.moe_cache_gib;
            model_part.moe_cache_pct = p.moe_cache_pct;
            model_part.ctx           = p.ctx;
            model_part.kv_type       = p.kv_type;
            model_part.kv_gib        = p.kv_gib;
            models.running_use_mtp   = p.use_mtp;
            models.running_size_gib  = info.file_bytes / 1073741824.0;
            bench_model_size_gib     = models.running_size_gib;
            bench_use_mtp            = p.use_mtp;
            bench_loaded_ctx         = p.ctx;
            bench_loaded_kv          = p.kv_type;
            bench_job.model_label    = model_part.model_label;
            bench_job.loading_started = true;
            save_bench_job(kBenchJob, bench_job);
            bench.set_loading_view(bench_job, p.ctx, p.kv_type);
            std::printf("ps5lm-app: benchmark loading %s tier %d/%zu (%uk %s)\n",
                        path.c_str(), bench_job.index + 1, bench_job.tiers.size(),
                        p.ctx / 1024, p.kv_type.c_str());
        }
    } else if (!args.empty()) {
        const auto m = std::find(args.begin(), args.end(), "-m");
        path = m != args.end() && m + 1 != args.end() ? *(m + 1) : "";
        model_part.model_label = base_name(path);
        const ModelInfo info = read_model_info(path);
        model_part.model_arch = info.arch;
        model_part.model_gib = info.file_bytes / 1073741824.0;
        model_part.model_file = path;
        model_part.args = args;
        std::printf("ps5lm-app: app-args.txt overrides the planner\n");
    } else {
        auto chosen = read_lines(kChoice.c_str());
        unlink(kChoice.c_str());
        if (chosen.empty() && models.settings.auto_load && !models.settings.default_model.empty()) {
            chosen = { models.settings.default_model };  // "none" after an unload keeps it from coming back
        }
        for (const auto & r : models.rows) {
            if (r.fits && !chosen.empty() && r.file == chosen[0]) {
                path = r.file;
            }
        }
        if (!path.empty()) {
            args = models.args_for(path, model_part);
        }
    }
    log_memory("before loading");
    if (!args.empty()) {
        models.start(path, args, stats, model_part);
    } else {
        stats.set_state(ServerState::no_model);
        if (models.rows.empty()) {
            notify("PS5LM Strata: no models; copy a .gguf to /data/PS5LM/models, /data/ps5-drive, or USB");
        }
    }

    // Input always opens so Options can wake the TV or exit headless boot.
    hui::ps5::Pad pad;
    pad.open();
    hui::InputTracker tracker;
    std::unique_ptr<hui::audio::Mixer> mixer;
    std::unique_ptr<hui::ps5::AudioOut> audio_out;
    std::unique_ptr<hui::audio::SoundBank> sounds;
    std::unique_ptr<Dashboard> dash;
    if (ui_ok) {
        mixer = std::make_unique<hui::audio::Mixer>();
        audio_out = std::make_unique<hui::ps5::AudioOut>();
        audio_out->start(*mixer);
        sounds = std::make_unique<hui::audio::SoundBank>();
        sounds->load(std::string(kAssets) + "/audio/sfx");
        dash = std::make_unique<Dashboard>(fonts);
        dash->set_settings(models.settings);
        dash->set_update(updater.snapshot());
        dash->set_bench(bench.snapshot());
    }

    Market    market;
    market.start(models.budget_gib);
    market.set_plan_limits(models.settings.ctx_cap, models.settings.kv_type);
    int  saved_seen = 0;  // downloads finished, as last seen
    if (dash && sandboxed && read_lines(kStorageChoice).empty()) {
        const long mib = std::strtol(param_field("downloadDataSize").c_str(), nullptr, 10);
        dash->ask_storage(param_field("titleId"),
                          mib >= 1024 ? std::to_string(mib / 1024) + " GiB" : std::to_string(mib) + " MiB", firmware());
    }
    bool      library_shown = false;  // opened once at launch when no model is loaded
    bool      scratch_warned = false;
    if (dash && bench_job.active) {
        dash->open_bench(bench_job.model_path);
        library_shown = true;
    }
    // Downloads left queued or running carry on, on their own page.
    unlink((kDir + "/download.txt").c_str());  // the queue file replaced this one (v0.7.0)
    market.load_queue();
    for (const auto & d : market.snapshot().downloads) {
        // Running already, maybe: the queue's thread starts it at once.
        if (d.state == DownloadState::queued || d.state == DownloadState::running) {
            if (dash) {
                dash->show_page(Dashboard::kDownloadsPage);
            }
            library_shown = true;  // stay on Downloads, not the library
            break;
        }
    }
    DashboardFrame frame;
    hui::ui::Feedback feedback;
    hui::PadSample samples[64];
    int64_t last = hui::sys::monotonic_us();
    const int64_t boot_us = last;
    int64_t last_local_upd_us = last;
    int64_t last_full_upd_us = last;
    bool boot_upd_retried = false;
    bool update_busy_shown = false;
    bool was_serving = false;
    bool rescanning = false;
    bool manual_screen_sleep = false;
    bool screen_is_black = false;
    bool web_screenshot_req = false;
    std::string web_press_key;
    int64_t last_gen_us = 0;
    uint64_t restart_at = 0;  // the frame to stop the model and restart on, or 0
    for (uint64_t n = 0;; ++n) {
        const int64_t now = hui::sys::monotonic_us();
        const float dt = n == 0 ? 1.0f / 60.0f : std::min(0.05f, (float) (now - last) / 1e6f);
        last = now;

        const size_t count = pad.read(samples);
        const hui::InputFrame input = tracker.update(std::span<const hui::PadSample>(samples, count), (uint64_t) now);
        Live live = stats.snapshot();
        if (live.state == ServerState::generating) {
            last_gen_us = now;
        }
        if (g_server_rc >= 0 && live.state != ServerState::failed && live.state != ServerState::no_model) {
            log_memory("after server failed");
            stats.set_state(ServerState::failed);
            notify("PS5LM Strata: the server stopped, see /data/PS5LM/llama.log");
        }
        const bool serving = live.state == ServerState::ready || live.state == ServerState::generating;
        if (serving && !was_serving) {
            log_memory("when ready");
            notify("PS5LM Strata: ready, chat in a browser on this network");
        }
        was_serving = serving;
        if (n % 30 == 0) {
            models.publish(stats);
        }
        if (n % 15 == 0) {
            const std::string io_note = get_ioprobe_note();
            const UpdateView uv = updater.snapshot();
            const BenchView bv = bench.snapshot();
            if (dash) {
                dash->set_io_probe_note(io_note);
                dash->set_update(uv);
                dash->set_bench(bv);
            }
            web_dash.set_notes(io_note, last_debug_note);
            web_dash.set_update(uv);
            web_dash.set_bench(bv);
            const bool busy_upd = uv.state == UpdateState::downloading ||
                                  uv.state == UpdateState::verifying ||
                                  uv.state == UpdateState::applying;
            if (dash && busy_upd) {
                dash->set_busy("Updating to v" + uv.latest_version, uv.status);
                update_busy_shown = true;
            } else if (dash && update_busy_shown && uv.state == UpdateState::failed) {
                dash->set_busy("");
                update_busy_shown = false;
            }
            if (uv.state == UpdateState::ready_restart && restart_at == 0) {
                clear_bench_job(kBenchJob);
                std::ofstream(kChoice) << (models.running.empty() ? std::string("none") : models.running) << "\n";
                std::printf("ps5lm-app: update v%s applied; restarting via LoadExec\n", uv.latest_version.c_str());
                if (dash) {
                    dash->set_busy("Updated to v" + uv.latest_version, "Restarting PS5LM Strata cleanly...");
                }
                manual_screen_sleep = false;
                screen_is_black = false;
                restart_at = n + (ui_ok ? 3 : 1);
            }
        }
        // In-app benchmark state machine: start tier once ready, record load OOM, advance multi-context sweep.
        if (bench_job.active && !bench_tier_started && restart_at == 0) {
            if (live.state == ServerState::ready) {
                bench_job.loading_started = false;
                save_bench_job(kBenchJob, bench_job);
                bench_tier_started = bench.start_tier(bench_job, live, bench_model_size_gib, bench_use_mtp);
            } else if (live.state == ServerState::failed) {
                const uint32_t fail_ctx = bench_loaded_ctx > 0 ? bench_loaded_ctx
                                        : (bench_job.index >= 0 && bench_job.index < static_cast<int>(bench_job.tiers.size())
                                               ? bench_job.tiers[static_cast<size_t>(bench_job.index)] : 0);
                BenchResult fail_res;
                fail_res.run_id       = bench_job.run_id;
                fail_res.model_file   = bench_job.model_path;
                fail_res.model_label  = bench_job.model_label;
                fail_res.ctx          = fail_ctx;
                fail_res.kv_type      = bench_loaded_kv;
                fail_res.quick_prompt = bench_job.quick_prompt;
                fail_res.headless     = models.settings.headless;
                fail_res.status       = "failed";
                fail_res.error        = "Failed to load at " + std::to_string(fail_ctx / 1024) + "k (see llama.log)";
                bench.record_result(fail_res);
                bench.set_idle_message("failed", fail_res.error, fail_res.error);
                notify(("PS5LM Strata: " + fail_res.error).c_str());
                clear_bench_job(kBenchJob);
                bench_job = {};
            }
        }
        if (std::string bstatus; bench.poll_tier_finished(bstatus)) {
            bench_tier_started = false;
            if (bstatus == "cancelled") {
                clear_bench_job(kBenchJob);
                bench_job = {};
                notify("PS5LM Strata: benchmark cancelled");
            } else if (bench_job.active) {
                bench_job.index++;
                if (bench_job.index < static_cast<int>(bench_job.tiers.size())) {
                    bench_job.loading_started = false;
                    save_bench_job(kBenchJob, bench_job);
                    const uint32_t next_ctx = bench_job.tiers[static_cast<size_t>(bench_job.index)];
                    bench.set_switching_view(bench_job, next_ctx);
                    if (dash) {
                        char msg[128];
                        std::snprintf(msg, sizeof(msg), "Step %d/%zu: switching to %uk context...",
                                      bench_job.index + 1, bench_job.tiers.size(), next_ctx / 1024);
                        dash->set_busy("Benchmarking " + bench_job.model_label, msg);
                    }
                    restart_at = n + (ui_ok ? 3 : 1);
                } else {
                    const std::string done_label = bench_job.model_label;
                    clear_bench_job(kBenchJob);
                    bench_job = {};
                    notify(("PS5LM Strata: benchmark done (" + done_label + ")").c_str());
                }
            }
        }
        if (!boot_upd_retried && (now - boot_us) >= 12000000) {
            boot_upd_retried = true;
            const UpdateView uv_chk = updater.snapshot();
            if (!uv_chk.checked || !uv_chk.error.empty()) {
                last_full_upd_us = now;
                last_local_upd_us = now;
                updater.check_async(false);
            }
        } else if ((now - last_full_upd_us) >= 900000000) {
            last_full_upd_us = now;
            last_local_upd_us = now;
            updater.check_async(false);
        } else if ((now - last_local_upd_us) >= 60000000) {
            last_local_upd_us = now;
            updater.check_async(true);
        }
        if (dash) {
            dash->set_live(live);
            if (!library_shown && !live.models.empty()) {
                library_shown = true;
                if (live.state == ServerState::no_model) {
                    dash->open_library();
                }
            }
        }
        feedback.clear();
        // A button pressed from the PC (scripts/ps5lm-app.sh press r1), for
        // testing the screens without a controller in hand.
        hui::InputFrame in = input;
        if (!ui_ok) {
            // Headless boot: Options restores the TV UI via a clean restart.
            if (input.is_pressed(hui::Action::menu) && restart_at == 0) {
                models.settings.headless = false;
                save_settings(kSettings.c_str(), models.settings);
                web_dash.set_settings(models.settings);
                std::ofstream(kChoice) << (models.running.empty() ? std::string("none") : models.running) << "\n";
                std::printf("ps5lm-app: Options pressed in headless mode; restoring TV UI\n");
                restart_at = n + 1;
            }
        } else {
            if (screen_is_black) {
                if (input.pressed != 0 || input.nav != hui::Direction::none) {
                    manual_screen_sleep = false;
                    last_gen_us = 0;
                    in = {};  // wake press does not activate the focused tile
                }
            } else if (input.is_pressed(hui::Action::menu)) {
                manual_screen_sleep = true;
                in = {};
            }
            if (!screen_is_black && (!web_press_key.empty() || n % 20 == 10)) {
                std::string key;
                if (!web_press_key.empty()) {
                    key = std::move(web_press_key);
                    web_press_key.clear();
                } else {
                    key = take_request_file((kDir + "/press").c_str());
                }
                const struct {
                    const char *   name;
                    hui::Action    action;
                    hui::Direction nav;
                } keys[] = {
                    { "up", hui::Action::up, hui::Direction::up },
                    { "down", hui::Action::down, hui::Direction::down },
                    { "left", hui::Action::left, hui::Direction::left },
                    { "right", hui::Action::right, hui::Direction::right },
                    { "cross", hui::Action::confirm, hui::Direction::none },
                    { "circle", hui::Action::back, hui::Direction::none },
                    { "triangle", hui::Action::north, hui::Direction::none },
                    { "square", hui::Action::west, hui::Direction::none },
                    { "l1", hui::Action::page_prev, hui::Direction::none },
                    { "r1", hui::Action::page_next, hui::Direction::none },
                    { "l2", hui::Action::jump_prev, hui::Direction::none },
                    { "r2", hui::Action::jump_next, hui::Direction::none },
                    { "touchpad", hui::Action::touch, hui::Direction::none },
                };
                for (const auto & k : keys) {
                    if (key == k.name) {
                        in.connected = true;
                        in.pressed |= hui::action_bit(k.action);
                        in.nav = k.nav;
                    }
                }
            }
            if (dash) {
                dash->update(in, dt, feedback);
                for (const auto & cue : feedback.cues) {
                    if (!models.settings.sounds || screen_is_black) {
                        break;
                    }
                    sounds->play(*mixer, cue.set == hui::audio::SoundSet::count ? hui::audio::SoundSet::glass : cue.set, cue);
                }
            }
            if (feedback.rumble_strength > 0.0f && !screen_is_black) {
                pad.rumble(feedback.rumble_strength, feedback.rumble_seconds);
            }
            pad.tick(dt);
        }

        // The scratch folder: its size for the dashboard, and one warning each
        // time it grows past the limit.
        if (n % 600 == 300) {
            const double gib = folder_bytes(kScratch.c_str()) / 1073741824.0;
            stats.set_scratch(gib);
            const bool over = gib > models.settings.scratch_limit_gib;
            if (over && !scratch_warned) {
                char text[128];
                std::snprintf(text, sizeof(text), "PS5LM Strata: the chat's scratch folder holds %.1f GiB; clear it in Settings", gib);
                notify(text);
                std::printf("ps5lm-app: %s\n", text + 7);
            }
            scratch_warned = over;
        }
        if (n % 10 == 0) {
            MarketView mv = market.snapshot();
            // A finished download joins the library.
            if (mv.saved != saved_seen) {
                saved_seen = mv.saved;
                models.rescan(stats, false);
                notify(("PS5LM Strata: " + mv.note).c_str());
            }
            if (dash) {
                dash->set_market(std::move(mv));
            }
        }
        if (dash && dash->page() == Dashboard::kLogsPage && n % 60 == 0) {
            dash->set_logs(tail_lines(kLog.c_str()), tail_lines(kLlamaLog.c_str()));
        }

        // A settings rescan in the background: say so until it lands.
        if (models.poll_rescan(stats) && models.scan_shown) {
            char text[96];
            std::snprintf(text, sizeof(text), "Planning every model again for %uk tokens and the %s cache",
                          models.settings.ctx_cap / 1024, models.settings.kv_type.c_str());
            if (dash) {
                dash->set_busy("Applying the new limits", text);
            }
            rescanning = true;
        } else if (rescanning) {
            rescanning = false;
            if (dash) {
                dash->set_busy("");
            }
        }
        // A restart asked for a few frames ago, once the busy screen is up.
        if (restart_at != 0 && n >= restart_at) {
            std::fflush(nullptr);
            bench.stop();
            web_dash.stop();
            models.stop();
            sceSystemServiceLoadExec("/app0/eboot.bin", nullptr);
        }

        Dashboard::Request req = dash ? dash->take_request() : Dashboard::Request{};
        if (req.kind == Dashboard::Request::settings) {
            // The planner's limits change every row's plan; the loaded model
            // keeps its settings until it is loaded again.
            // Only the context and cache limits change the plans; rescanning
            // reads every model's header, seconds with a USB drive.
            // Defensively preserve active ports: only restart_ports (or Web
            // set_settings) may persist port changes to settings.json.
            const Settings was = models.settings;
            const uint16_t saved_api = models.settings.api_port;
            const uint16_t saved_web = models.settings.web_port;
            models.settings = dash->settings();
            models.settings.api_port = saved_api;
            models.settings.web_port = saved_web;
            g_klog.enable(models.settings.kernel_log);
            save_settings(kSettings.c_str(), models.settings);
            web_dash.set_settings(models.settings);
            if (was.ctx_cap != models.settings.ctx_cap || was.kv_type != models.settings.kv_type) {
                market.set_plan_limits(models.settings.ctx_cap, models.settings.kv_type);
                models.rescan(stats);
            }
            std::printf("ps5lm-app: settings saved\n");
        } else if (req.kind == Dashboard::Request::restart_ports) {
            clear_bench_job(kBenchJob);
            if (dash) {
                models.settings.api_port = dash->settings().api_port;
                models.settings.web_port = dash->settings().web_port;
            }
            save_settings(kSettings.c_str(), models.settings);
            web_dash.set_settings(models.settings);
            std::ofstream(kChoice) << (models.running.empty() ? std::string("none") : models.running) << "\n";
            std::printf("ps5lm-app: restarting for ports api=%u web=%u\n",
                        static_cast<unsigned>(models.settings.api_port),
                        static_cast<unsigned>(models.settings.web_port));
            if (dash) {
                char msg[96];
                std::snprintf(msg, sizeof(msg), "Restarting on API :%u, Web :%u",
                              static_cast<unsigned>(models.settings.api_port),
                              static_cast<unsigned>(models.settings.web_port));
                dash->set_busy("Applying new ports", msg);
            }
            restart_at = n + (ui_ok ? 3 : 1);
        } else if (req.kind == Dashboard::Request::sleep_screen) {
            manual_screen_sleep = true;
        } else if (req.kind == Dashboard::Request::check_update) {
            updater.check_async(false);
        } else if (req.kind == Dashboard::Request::install_update) {
            updater.install_async();
        } else if (req.kind == Dashboard::Request::toggle_headless) {
            clear_bench_job(kBenchJob);
            const uint16_t saved_api = models.settings.api_port;
            const uint16_t saved_web = models.settings.web_port;
            models.settings = dash->settings();
            models.settings.api_port = saved_api;
            models.settings.web_port = saved_web;
            save_settings(kSettings.c_str(), models.settings);
            web_dash.set_settings(models.settings);
            manual_screen_sleep = false;
            screen_is_black = false;
            std::ofstream(kChoice) << (models.running.empty() ? std::string("none") : models.running) << "\n";
            std::printf("ps5lm-app: restarting for headless=%d\n", models.settings.headless ? 1 : 0);
            if (dash) {
                dash->set_busy(models.settings.headless ? "Switching to headless boot" : "Restoring TV dashboard",
                               models.settings.headless ? "Restarting without TV OpenGL UI; manage at :8082"
                                                        : "Restarting with TV OpenGL UI");
            }
            restart_at = n + (ui_ok ? 3 : 1);
        }

        // Drain remote commands from the port 8082 web dashboard.
        WebCommand wcmd;
        while (web_dash.pop_command(wcmd)) {
            switch (wcmd.kind) {
                case WebCommand::Kind::screen_sleep:
                    manual_screen_sleep = wcmd.bool_val;
                    if (!wcmd.bool_val) {
                        last_gen_us = 0;
                    }
                    break;
                case WebCommand::Kind::set_settings: {
                    bool headless_changed = false;
                    bool planner_changed  = false;
                    bool ports_changed    = false;
                    if (apply_settings_json_patch(models.settings, wcmd.text, headless_changed, planner_changed, &ports_changed)) {
                        save_settings(kSettings.c_str(), models.settings);
                        g_klog.enable(models.settings.kernel_log);
                        if (dash) {
                            dash->set_settings(models.settings);
                        }
                        web_dash.set_settings(models.settings);
                        if (planner_changed) {
                            market.set_plan_limits(models.settings.ctx_cap, models.settings.kv_type);
                            models.rescan(stats, ui_ok && !screen_is_black);
                        }
                        if (headless_changed || ports_changed) {
                            clear_bench_job(kBenchJob);
                            manual_screen_sleep = false;
                            screen_is_black = false;
                            std::ofstream(kChoice) << (models.running.empty() ? std::string("none") : models.running) << "\n";
                            if (ports_changed) {
                                std::printf("ps5lm-app: web requested ports api=%u web=%u; restarting\n",
                                            static_cast<unsigned>(models.settings.api_port),
                                            static_cast<unsigned>(models.settings.web_port));
                                if (dash) {
                                    char msg[96];
                                    std::snprintf(msg, sizeof(msg), "Restarting on API :%u, Web :%u",
                                                  static_cast<unsigned>(models.settings.api_port),
                                                  static_cast<unsigned>(models.settings.web_port));
                                    dash->set_busy("Applying new ports", msg);
                                }
                            } else {
                                std::printf("ps5lm-app: web requested headless=%d; restarting\n", models.settings.headless ? 1 : 0);
                                if (dash) {
                                    dash->set_busy(models.settings.headless ? "Switching to headless boot" : "Restoring TV dashboard",
                                                   models.settings.headless ? "Restarting without TV OpenGL UI; manage via Web dashboard"
                                                                            : "Restarting with TV OpenGL UI");
                                }
                            }
                            restart_at = n + (ui_ok ? 3 : 1);
                        }
                        std::printf("ps5lm-app: settings updated via web dashboard\n");
                    }
                    break;
                }
                case WebCommand::Kind::load:
                    if (req.kind == Dashboard::Request::none) {
                        req = { Dashboard::Request::load, wcmd.text };
                    }
                    break;
                case WebCommand::Kind::unload:
                    if (req.kind == Dashboard::Request::none) {
                        req = { Dashboard::Request::unload, "" };
                    }
                    break;
                case WebCommand::Kind::io_probe:
                    if (req.kind == Dashboard::Request::none) {
                        req = { Dashboard::Request::io_probe, "" };
                    }
                    break;
                case WebCommand::Kind::clear_scratch:
                    if (req.kind == Dashboard::Request::none) {
                        req = { Dashboard::Request::clear_scratch, "" };
                    }
                    break;
                case WebCommand::Kind::debug_report:
                    if (req.kind == Dashboard::Request::none) {
                        req = { Dashboard::Request::debug_report, "" };
                    }
                    break;
                case WebCommand::Kind::rescan:
                    models.rescan(stats, false);
                    break;
                case WebCommand::Kind::restart:
                    clear_bench_job(kBenchJob);
                    std::ofstream(kChoice) << (models.running.empty() ? std::string("none") : models.running) << "\n";
                    if (dash) {
                        dash->set_busy("Restarting PS5LM Strata", "Reloading the title cleanly");
                    }
                    restart_at = n + (ui_ok ? 3 : 1);
                    break;
                case WebCommand::Kind::quit:
                    clear_bench_job(kBenchJob);
                    std::printf("ps5lm-app: quit requested via web dashboard\n");
                    std::fflush(nullptr);
                    bench.stop();
                    web_dash.stop();
                    models.stop();
                    sceSystemServiceLoadExec("exit", nullptr);
                    break;
                case WebCommand::Kind::check_update:
                    updater.check_async(false);
                    break;
                case WebCommand::Kind::install_update:
                    updater.install_async();
                    break;
                case WebCommand::Kind::press:
                    web_press_key = wcmd.text;
                    break;
                case WebCommand::Kind::screenshot:
                    web_screenshot_req = true;
                    break;
                case WebCommand::Kind::bench_dl:
                    std::thread(probe_bench_dl, wcmd.text).detach();
                    break;
                case WebCommand::Kind::bench_start:
                    if (req.kind == Dashboard::Request::none) {
                        req.kind  = Dashboard::Request::bench_start;
                        req.path  = wcmd.text;
                        req.extra = wcmd.text2;
                    }
                    break;
                case WebCommand::Kind::bench_cancel:
                    if (req.kind == Dashboard::Request::none) {
                        req = { Dashboard::Request::bench_cancel, "" };
                    }
                    break;
                case WebCommand::Kind::bench_clear:
                    if (req.kind == Dashboard::Request::none) {
                        req = { Dashboard::Request::bench_clear, "" };
                    }
                    break;
                default:
                    break;
            }
        }

        switch (req.kind) {
            case Dashboard::Request::market_search: market.search(req.path); break;
            case Dashboard::Request::market_open: market.open_repo(req.repo); break;
            case Dashboard::Request::market_plan: market.plan_file(req.repo, req.file); break;
            case Dashboard::Request::market_download: {
                std::vector<MarketJob> jlist;
                const std::string dir = req.path.empty() ? models.settings.download_dir : req.path;
                if (market.jobs(req.repo, req.file, dir, &jlist)) {
                    market.enqueue_all(jlist, free_gib(dir));
                }
                break;
            }
            case Dashboard::Request::download_pause: market.pause(req.repo); break;
            case Dashboard::Request::download_resume: market.resume(req.repo); break;
            case Dashboard::Request::download_remove: market.remove(req.repo); break;
            case Dashboard::Request::market_download_unload: {
                // Unload by restarting (as the library does); the queue,
                // saved to disk, starts the download in the new process.
                std::vector<MarketJob> jlist;
                const std::string dir = req.path.empty() ? models.settings.download_dir : req.path;
                if (market.jobs(req.repo, req.file, dir, &jlist) &&
                    market.enqueue_all(jlist, free_gib(dir))) {
                    clear_bench_job(kBenchJob);
                    std::ofstream(kChoice) << "none\n";
                    std::printf("ps5lm-app: restarting to download %s/%s without a model\n", jlist[0].repo.c_str(), jlist[0].file.c_str());
                    if (dash) {
                        dash->set_busy("Unloading " + base_name(models.running), "The app restarts without it, then the download starts");
                    }
                    restart_at = n + (ui_ok ? 3 : 1);
                }
                break;
            }
            default: break;
        }
        if (req.kind == Dashboard::Request::clear_scratch) {
            std::error_code ec;
            for (const auto & e : std::filesystem::directory_iterator(kScratch, ec)) {
                std::filesystem::remove_all(e.path(), ec);
            }
            stats.set_scratch(folder_bytes(kScratch.c_str()) / 1073741824.0);
            notify("PS5LM Strata: scratch folder cleared");
            std::printf("ps5lm-app: scratch folder cleared\n");
        }
        if (req.kind == Dashboard::Request::io_probe) {
            start_ioprobe_if_idle(kDir);
        }
        // The same requests from the PC (scripts/ps5lm-app.sh load|unload).
        if (n % 60 == 30 && req.kind == Dashboard::Request::none) {
            if (unlink("/data/ps5-drive/run-ioprobe") == 0) {
                start_ioprobe_if_idle(kDir);
            }
            if (std::string p = take_request_file((kDir + "/load").c_str()); !p.empty()) {
                req = { Dashboard::Request::load, p };
            } else if (!take_request_file((kDir + "/unload").c_str()).empty()) {
                req = { Dashboard::Request::unload, "" };
            } else if (!take_request_file((kDir + "/debug-report").c_str()).empty()) {
                req = { Dashboard::Request::debug_report, "" };
            } else if (std::string u = take_request_file((kDir + "/fetch").c_str()); !u.empty()) {
                std::thread(probe_fetch, u).detach();
            } else if (!take_request_file((kDir + "/bench-write").c_str()).empty()) {
                std::thread(probe_write).detach();
            } else if (std::string b = take_request_file((kDir + "/bench-dl").c_str()); !b.empty()) {
                std::thread(probe_bench_dl, b == "-" ? std::string() : b).detach();
            } else if (std::string q = take_request_file((kDir + "/search").c_str()); !q.empty()) {
                market.search(q == "-" ? std::string() : q);  // a query typed on the PC
            }
        }
        if (req.kind == Dashboard::Request::debug_report) {
            if (dash && dash->settings().debug_report_seen && !models.settings.debug_report_seen) {
                models.settings.debug_report_seen = true;  // the popup was confirmed: not again
                save_settings(kSettings.c_str(), models.settings);
                web_dash.set_settings(models.settings);
            }
            const std::string p = write_debug_report(live, data, models.settings.kernel_log);
            // Over FTP the app's own space is under its sandbox.
            const std::string ftp = p.rfind("/download0/", 0) == 0
                                        ? "/mnt/sandbox/" + param_field("titleId") + "_000" + p
                                        : p;
            last_debug_note = p.empty() ? "Could not save it" : "Saved " + p.substr(p.find_last_of('/') + 1);
            if (dash) {
                dash->set_debug_note(last_debug_note);
            }
            web_dash.set_notes(get_ioprobe_note(), last_debug_note);
            const bool klog = models.settings.kernel_log;
            notify(p.empty() ? "PS5LM Strata: the debug report could not be saved"
                             : ("PS5LM Strata: debug report saved" + std::string(klog ? ", with the kernel log" : "") +
                                ". Over FTP: " + ftp).c_str());
            std::printf("ps5lm-app: debug report %s\n", p.empty() ? "failed" : ftp.c_str());
        }
        if (req.kind == Dashboard::Request::storage_app) {
            std::ofstream(kStorageChoice) << "app\n";
        } else if (req.kind == Dashboard::Request::storage_hen) {
            // Closed, for the HEN to be set up; the next start asks again.
            std::fflush(nullptr);
            web_dash.stop();
            sceSystemServiceLoadExec("exit", nullptr);
        }
        if (req.kind == Dashboard::Request::bench_cancel) {
            bench.cancel();
            clear_bench_job(kBenchJob);
            bench_job = {};
        } else if (req.kind == Dashboard::Request::bench_clear) {
            bench.clear_results();
        } else if (req.kind == Dashboard::Request::bench_start) {
            if (!bench.snapshot().running && !bench_job.active) {
                const std::string target_model = req.path;
                const std::string scope = req.extra.empty() ? std::string("all") : req.extra;
                const ModelInfo info = read_model_info(target_model);
                if (!info.ok) {
                    bench.set_idle_message("failed", "Cannot read model: " + info.error, info.error);
                } else {
                    std::vector<uint32_t> tiers;
                    bool quick_prompt = false;
                    std::string mode = "all";
                    if (scope == "quick") {
                        mode = "quick";
                        quick_prompt = true;
                        if (models.running == target_model && live.state == ServerState::ready && live.ctx > 0) {
                            tiers.push_back(live.ctx);
                        } else {
                            const Plan p = plan_model(info, models.budget_gib, models.settings.ctx_cap,
                                                      models.kv_force(), g_active_api_port);
                            if (p.fits) {
                                tiers.push_back(p.ctx);
                            }
                        }
                    } else if (scope == "all") {
                        mode = "all";
                        for (const auto & cp : plan_model_contexts(info, models.budget_gib, models.kv_force(), g_active_api_port)) {
                            tiers.push_back(cp.ctx);
                        }
                    } else {
                        mode = "single";
                        const long parsed = std::strtol(scope.c_str(), nullptr, 10);
                        if (parsed >= 1024 && parsed <= 1048576) {
                            const Plan p = plan_model(info, models.budget_gib, static_cast<uint32_t>(parsed),
                                                      models.kv_force(), g_active_api_port);
                            if (p.fits && p.ctx == static_cast<uint32_t>(parsed)) {
                                tiers.push_back(p.ctx);
                            }
                        }
                    }
                    if (tiers.empty()) {
                        bench.set_idle_message("failed", "No fitting context size for this model", "No fitting context size");
                    } else {
                        BenchJob nj;
                        nj.active       = true;
                        nj.loading_started = false;
                        nj.quick_prompt = quick_prompt;
                        nj.run_id       = bench_make_id("run");
                        nj.model_path   = target_model;
                        nj.model_label  = base_name(target_model);
                        nj.mode         = mode;
                        nj.tiers        = std::move(tiers);
                        nj.index        = 0;

                        if (models.running == target_model && live.state == ServerState::ready &&
                            live.ctx == nj.tiers[0]) {
                            bench_job = nj;
                            bench_model_size_gib = models.running_size_gib > 0.0
                                                       ? models.running_size_gib
                                                       : (info.file_bytes / 1073741824.0);
                            bench_use_mtp    = models.running_use_mtp;
                            bench_loaded_ctx = live.ctx;
                            bench_loaded_kv  = live.kv_type;
                            if (bench_job.tiers.size() > 1) {
                                save_bench_job(kBenchJob, bench_job);
                            }
                            bench_tier_started = bench.start_tier(bench_job, live, bench_model_size_gib, bench_use_mtp);
                            std::printf("ps5lm-app: benchmark fast-start in-place: %s (%uk %s)\n",
                                        bench_job.model_label.c_str(), live.ctx / 1024, live.kv_type.c_str());
                        } else {
                            save_bench_job(kBenchJob, nj);
                            std::printf("ps5lm-app: benchmark queued (%zu tiers), restarting to load %s at %uk\n",
                                        nj.tiers.size(), nj.model_label.c_str(), nj.tiers[0] / 1024);
                            if (dash) {
                                char msg[128];
                                std::snprintf(msg, sizeof(msg), "Loading %s at %uk context (1/%zu)...",
                                              nj.model_label.c_str(), nj.tiers[0] / 1024, nj.tiers.size());
                                dash->set_busy("Starting benchmark", msg);
                            }
                            restart_at = n + (ui_ok ? 3 : 1);
                        }
                    }
                }
            }
        }
        if (req.kind == Dashboard::Request::unload || req.kind == Dashboard::Request::load) {
            clear_bench_job(kBenchJob);
            // Unloading in place leaves part of the model's GPU memory held
            // (about 5 GiB of a 6.8 GiB model, measured), so a model change
            // restarts the app: the system replaces the process (LoadExec on
            // our own eboot.bin, "Kill for LoadExec" in the log) and the new
            // one starts from the whole pool, with model.txt saying what to load.
            std::ofstream(kChoice) << (req.kind == Dashboard::Request::load ? req.path : std::string("none")) << "\n";
            if (req.kind == Dashboard::Request::load) {
                unlink(kArgs.c_str());  // the library's choice replaces a manual override
            }
            std::printf("ps5lm-app: restarting for %s\n", req.kind == Dashboard::Request::load ? req.path.c_str() : "no model");
            const bool loaded = !models.running.empty();
            if (dash) {
                if (req.kind == Dashboard::Request::load) {
                    dash->set_busy(loaded ? "Switching models" : "Loading " + base_name(req.path),
                                   loaded ? "Unloading " + base_name(models.running) + ", then the app restarts with " + base_name(req.path)
                                          : "The app restarts to give the model the whole memory");
                } else {
                    dash->set_busy("Unloading " + base_name(models.running), "The app restarts without a model, about 30 seconds");
                }
            }
            restart_at = n + (ui_ok ? 3 : 1);  // frames with the busy screen on the TV first
        }

        if (ui_ok) {
            const bool auto_sleeping = models.settings.auto_sleep_screen && last_gen_us > 0 && (now - last_gen_us) < 3000000;
            const bool want_sleep = manual_screen_sleep || auto_sleeping;
            if (want_sleep && !screen_is_black) {
                display.clear(0.0f, 0.0f, 0.0f);
                display.swap();
                display.clear(0.0f, 0.0f, 0.0f);
                display.swap();
                screen_is_black = true;
                std::printf("ps5lm-app: TV screen sleeping\n");
            } else if (!want_sleep && screen_is_black) {
                screen_is_black = false;
                std::printf("ps5lm-app: TV screen awake\n");
            }
            web_dash.set_display_state({ ui_ok, screen_is_black, models.settings.auto_sleep_screen, models.settings.headless });
            if (screen_is_black) {
                sceKernelUsleep(80000);
            } else {
                frame.backdrop = {};
                frame.scene.clear();
                frame.overlay.clear();
                frame.glass = false;
                frame.glass_texture = renderer->glass_texture();
                dash->draw(frame);
                renderer->begin();
                renderer->backdrop(frame.backdrop);
                renderer->draw(frame.scene);
                if (frame.glass) {
                    renderer->glass();
                }
                renderer->draw(frame.overlay);
                display.present(*renderer);
                if (web_screenshot_req || (n % 60 == 45 && !take_request_file((kDir + "/screenshot").c_str()).empty())) {
                    web_screenshot_req = false;
                    const bool ok = save_screen((kDir + "/screen.bmp").c_str(), display.width(), display.height());
                    std::printf("ps5lm-app: screenshot %s\n", ok ? "saved" : "failed");
                }
                display.swap();
                if (n == 0) {
                    sceSystemServiceHideSplashScreen();  // the first picture is up
                }
            }
        } else {
            web_dash.set_display_state({ false, true, models.settings.auto_sleep_screen, models.settings.headless });
            sceKernelUsleep(50000);
        }
        if (n % 60 == 0) {
            quit_if_asked();
        }
    }
}
