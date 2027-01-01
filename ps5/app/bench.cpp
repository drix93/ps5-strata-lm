// SPDX-License-Identifier: GPL-3.0-or-later
#include "bench.hpp"

#include "version.hpp"

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <sstream>

namespace ps5lm {

namespace {

constexpr int kWarmupTimeoutS = 120;
constexpr int kTimedTimeoutS  = 420;
constexpr int kRecvChunkS     = 2;
constexpr int kSendTimeoutS   = 5;
constexpr const char * kDriveBenchTxt = "/data/ps5-drive/benchmarks.txt";

std::string to_lower_ascii(std::string s) {
    for (char & c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool atomic_write_text(const std::string & path, const std::string & text) {
    const std::string tmp = path + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        return false;
    }
    size_t written = 0;
    bool ok = true;
    while (written < text.size()) {
        const ssize_t n = write(fd, text.data() + written, text.size() - written);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            ok = false;
            break;
        }
        written += static_cast<size_t>(n);
    }
    if (ok) {
        (void) fsync(fd);
    }
    close(fd);
    if (!ok) {
        unlink(tmp.c_str());
        return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

bool dir_exists(const char * path) {
    struct stat st = {};
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

void send_all_fd(int fd, const char * data, size_t len, bool & ok) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    size_t sent = 0;
    while (sent < len) {
        const ssize_t n = send(fd, data + sent, len - sent, flags);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            ok = false;
            return;
        }
        sent += static_cast<size_t>(n);
    }
    ok = true;
}

nlohmann::json result_to_json(const BenchResult & r) {
    return {
        { "id", r.id },
        { "timestamp", r.timestamp },
        { "run_id", r.run_id },
        { "app_version", r.app_version },
        { "model_file", r.model_file },
        { "model_label", r.model_label },
        { "model_arch", r.model_arch },
        { "preset", r.preset },
        { "model_size_gib", r.model_size_gib },
        { "status", r.status },
        { "error", r.error },
        { "ctx", r.ctx },
        { "kv_type", r.kv_type },
        { "kv_gib", r.kv_gib },
        { "free_gib", r.free_gib },
        { "moe_cache_gib", r.moe_cache_gib },
        { "moe_cache_pct", r.moe_cache_pct },
        { "strata_moe", r.strata_moe },
        { "use_mtp", r.use_mtp },
        { "headless", r.headless },
        { "quick_prompt", r.quick_prompt },
        { "prompt_target_tokens", r.prompt_target_tokens },
        { "prompt_n", r.prompt_n },
        { "predicted_n", r.predicted_n },
        { "prompt_tps", r.prompt_tps },
        { "gen_tps", r.gen_tps },
        { "ttft_s", r.ttft_s },
        { "total_s", r.total_s },
        { "draft_n", r.draft_n },
        { "draft_n_accepted", r.draft_n_accepted },
        { "mtp_accept_pct", r.mtp_accept_pct },
        { "moe_hits", r.moe_hits },
        { "moe_misses", r.moe_misses },
        { "moe_hit_rate", r.moe_hit_rate },
        { "avg_watts", r.avg_watts },
        { "peak_watts", r.peak_watts },
        { "joules_per_tok", r.joules_per_tok },
        { "peak_soc_c", r.peak_soc_c },
        { "peak_cpu_c", r.peak_cpu_c },
        { "peak_fan_pct", r.peak_fan_pct },
    };
}

BenchResult result_from_json(const nlohmann::json & j) {
    BenchResult r;
    if (!j.is_object()) {
        return r;
    }
    r.id                   = j.value("id", std::string());
    r.timestamp            = j.value("timestamp", std::string());
    r.run_id               = j.value("run_id", std::string());
    r.app_version          = j.value("app_version", std::string());
    r.model_file           = j.value("model_file", std::string());
    r.model_label          = j.value("model_label", std::string());
    r.model_arch           = j.value("model_arch", std::string());
    r.preset               = j.value("preset", std::string());
    r.model_size_gib       = j.value("model_size_gib", 0.0);
    r.status               = j.value("status", std::string("ok"));
    r.error                = j.value("error", std::string());
    r.ctx                  = j.value("ctx", 0u);
    r.kv_type              = j.value("kv_type", std::string());
    r.kv_gib               = j.value("kv_gib", 0.0);
    r.free_gib             = j.value("free_gib", 0.0);
    r.moe_cache_gib        = j.value("moe_cache_gib", 0.0);
    r.moe_cache_pct        = j.value("moe_cache_pct", 0.0);
    r.strata_moe           = j.value("strata_moe", false);
    r.use_mtp              = j.value("use_mtp", false);
    r.headless             = j.value("headless", false);
    r.quick_prompt         = j.value("quick_prompt", false);
    r.prompt_target_tokens = j.value("prompt_target_tokens", 0);
    r.prompt_n             = j.value("prompt_n", 0);
    r.predicted_n          = j.value("predicted_n", 0);
    r.prompt_tps           = j.value("prompt_tps", 0.0);
    r.gen_tps              = j.value("gen_tps", 0.0);
    r.ttft_s               = j.value("ttft_s", 0.0);
    r.total_s              = j.value("total_s", 0.0);
    r.draft_n              = j.value("draft_n", 0);
    r.draft_n_accepted     = j.value("draft_n_accepted", 0);
    r.mtp_accept_pct       = j.value("mtp_accept_pct", -1.0);
    r.moe_hits             = j.value("moe_hits", static_cast<uint64_t>(0));
    r.moe_misses           = j.value("moe_misses", static_cast<uint64_t>(0));
    r.moe_hit_rate         = j.value("moe_hit_rate", -1.0);
    r.avg_watts            = j.value("avg_watts", 0.0);
    r.peak_watts           = j.value("peak_watts", 0.0);
    r.joules_per_tok       = j.value("joules_per_tok", 0.0);
    r.peak_soc_c           = j.value("peak_soc_c", -1000.0);
    r.peak_cpu_c           = j.value("peak_cpu_c", -1000.0);
    r.peak_fan_pct         = j.value("peak_fan_pct", -1.0);
    return r;
}

std::string make_section(int idx) {
    static constexpr const char * kTopics[] = {
        "NVMe storage queue scheduling and aligned direct-read bounce buffers",
        "Unified GDDR6 virtual memory layout across GPU compute and CPU heap",
        "Gated DeltaNet recurrent state checkpointing under bursty multi-turn traffic",
        "Sparse Mixture-of-Experts routing histograms and ClassLRU eviction decay",
        "Multi-token prediction speculative verification with dynamic draft depth",
        "Compiler IR register allocation, instruction scheduling, and loop tiling",
        "Distributed consensus log compaction, leader leases, and snapshot transfer",
        "B-tree page latching, write-ahead log group commit, and recovery replay",
        "Tiled FlashAttention softmax rescaling and quantized KV cache packing",
        "Vectorized packet parsing, zero-copy ring buffers, and TLS record framing",
        "Discrete-event simulation of thermal throttling and fan hysteresis loops",
        "Differential fuzzing, property-based invariants, and deterministic replay",
    };
    static constexpr const char * kVerbs[] = {
        "avoids", "reduces", "bounds", "stabilizes", "isolates", "amortizes",
    };
    static constexpr const char * kTargets[] = {
        "tail latency during dense prefill batches",
        "cache thrashing across domain transitions",
        "fragmentation across long-lived scratch arenas",
        "mutex contention between polling and dispatch threads",
        "redundant pipeline barriers between consecutive layers",
        "unpredictable jitter on constrained Zen 2 cores",
    };
    static constexpr const char * kOutcomes[] = {
        "while preserving deterministic numerical outputs across repeated seeds.",
        "without increasing steady-state RSS or triggering kernel page-cache bloat.",
        "so sustained throughput stays within two percent of peak memory bandwidth.",
        "allowing asynchronous telemetry collectors to snapshot counters lock-free.",
        "while keeping recovery time constant after an unexpected process restart.",
        "and simplifying diagnostics when comparing context scaling across quants.",
    };

    const char * topic   = kTopics[idx % 12];
    const char * verb    = kVerbs[(idx * 5 + 1) % 6];
    const char * target  = kTargets[(idx * 7 + 2) % 6];
    const char * outcome = kOutcomes[(idx * 3 + 4) % 6];

    const int latency_us = 120 + ((idx * 37) % 880);
    const int bw_mbps    = 420 + ((idx * 91) % 1400);
    const int slots      = 64 + ((idx * 19) % 448);
    const int batch      = 16 << (idx % 4);
    const int checksum   = ((idx + 1) * 2654435761u) & 0xffff;

    char buf[768];
    std::snprintf(
        buf, sizeof(buf),
        "## Section %d: %s\n"
        "Subsystem MOD-%03d tracks %d active entries under batch size %d with measured "
        "p99 latency of %d us and sustained throughput near %d MB/s (checksum 0x%04x). "
        "Separating control metadata from bulk payload buffers %s %s %s "
        "In trace review #%d, peak pressure shifted by %d%% after moving hot descriptors "
        "into contiguous 64-byte cache lines and batching completion notifications once per phase.\n\n",
        idx + 1, topic, idx + 1, slots, batch, latency_us, bw_mbps, checksum,
        verb, target, outcome,
        1000 + idx * 17, 4 + (idx * 9) % 27);
    return std::string(buf);
}

struct TelemetryAccum {
    double watts_sum    = 0.0;
    int    watts_count  = 0;
    double peak_watts   = 0.0;
    double peak_soc_c   = -1000.0;
    double peak_cpu_c   = -1000.0;
    double peak_fan_pct = -1.0;

    void add(const Live & lv) {
        if (lv.soc_power_w > 0.0f) {
            watts_sum += static_cast<double>(lv.soc_power_w);
            ++watts_count;
            peak_watts = std::max(peak_watts, static_cast<double>(lv.soc_power_w));
        }
        if (lv.soc_temp > -100.0f) {
            peak_soc_c = std::max(peak_soc_c, static_cast<double>(lv.soc_temp));
        }
        if (lv.cpu_temp > -100.0f) {
            peak_cpu_c = std::max(peak_cpu_c, static_cast<double>(lv.cpu_temp));
        }
        if (lv.fan >= 0.0f) {
            peak_fan_pct = std::max(peak_fan_pct, static_cast<double>(lv.fan) * 100.0);
        }
    }

    double avg_watts() const {
        return watts_count > 0 ? watts_sum / static_cast<double>(watts_count) : 0.0;
    }
};

struct ChunkDecoder {
    bool   enabled = false;
    size_t rem     = 0;
    bool   need_crlf = false;
    bool   done    = false;
    std::string raw;

    std::string feed(const char * data, size_t len) {
        if (!enabled) {
            return std::string(data, len);
        }
        raw.append(data, len);
        std::string out;
        size_t pos = 0;
        while (pos < raw.size() && !done) {
            if (rem > 0) {
                const size_t take = std::min(rem, raw.size() - pos);
                out.append(raw.data() + pos, take);
                pos += take;
                rem -= take;
                if (rem == 0) {
                    need_crlf = true;
                }
                continue;
            }
            if (need_crlf) {
                if (raw.size() - pos < 2) {
                    break;
                }
                if (raw[pos] == '\r' && raw[pos + 1] == '\n') {
                    pos += 2;
                } else if (raw[pos] == '\n') {
                    pos += 1;
                }
                need_crlf = false;
                continue;
            }
            const size_t nl = raw.find('\n', pos);
            if (nl == std::string::npos) {
                break;
            }
            std::string line = raw.substr(pos, nl - pos);
            pos = nl + 1;
            while (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            const size_t semi = line.find(';');
            if (semi != std::string::npos) {
                line.resize(semi);
            }
            if (line.empty()) {
                continue;
            }
            char * end = nullptr;
            const unsigned long sz = std::strtoul(line.c_str(), &end, 16);
            if (end == line.c_str()) {
                continue;
            }
            if (sz == 0) {
                done = true;
                break;
            }
            rem = static_cast<size_t>(sz);
        }
        if (pos > 0) {
            raw.erase(0, pos);
        }
        return out;
    }
};

void extract_timings(const nlohmann::json & ev,
                     int & prompt_n, int & pred_n,
                     double & prompt_tps, double & gen_tps,
                     int & draft_n, int & draft_acc) {
    if (!ev.is_object() || !ev.contains("timings") || !ev["timings"].is_object()) {
        return;
    }
    const auto & tm = ev["timings"];
    if (tm.contains("prompt_n") && tm["prompt_n"].is_number()) {
        prompt_n = tm["prompt_n"].get<int>();
    }
    if (tm.contains("predicted_n") && tm["predicted_n"].is_number()) {
        pred_n = tm["predicted_n"].get<int>();
    }
    if (tm.contains("prompt_per_second") && tm["prompt_per_second"].is_number()) {
        prompt_tps = tm["prompt_per_second"].get<double>();
    }
    if (tm.contains("predicted_per_second") && tm["predicted_per_second"].is_number()) {
        gen_tps = tm["predicted_per_second"].get<double>();
    }
    if (tm.contains("draft_n") && tm["draft_n"].is_number()) {
        draft_n = tm["draft_n"].get<int>();
    }
    if (tm.contains("draft_n_accepted") && tm["draft_n_accepted"].is_number()) {
        draft_acc = tm["draft_n_accepted"].get<int>();
    }
}

}  // namespace

std::string bench_now_iso() {
    const std::time_t now = std::time(nullptr);
    std::tm tm_buf = {};
#ifdef _WIN32
    localtime_s(&tm_buf, &now);
#else
    localtime_r(&now, &tm_buf);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_buf);
    return buf;
}

std::string bench_make_id(const std::string & prefix) {
    static std::atomic<uint32_t> seq{ 0 };
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s-%lld-%u", prefix.c_str(), static_cast<long long>(ms),
                  seq.fetch_add(1));
    return buf;
}

int bench_prompt_target_tokens(uint32_t ctx, bool quick_prompt) {
    if (quick_prompt) {
        return 512;
    }
    if (ctx <= 4096) {
        return 512;
    }
    if (ctx <= 8192) {
        return 1024;
    }
    if (ctx <= 16384) {
        return 2048;
    }
    if (ctx <= 32768) {
        return 4096;
    }
    if (ctx <= 65536) {
        return 6144;
    }
    return 8192;
}

std::string bench_prompt_for_ctx(uint32_t ctx, bool quick_prompt) {
    const int    target_tokens = bench_prompt_target_tokens(ctx, quick_prompt);
    const size_t target_bytes  = static_cast<size_t>(target_tokens) * 4u;
    const std::string header =
        "# PS5LM Strata Technical Benchmark Passage\n"
        "Analyze the systems engineering notes below and continue with concrete optimization steps.\n\n";
    const std::string footer =
        "## Summary Request\n"
        "Synthesize the top three recurring bottlenecks across the sections above and propose a "
        "concrete, numbered remediation plan with pseudocode and expected trade-offs.\n\n"
        "### Analysis\n1.";

    std::string body = header;
    body.reserve(target_bytes + 512);
    int idx = 0;
    while (body.size() + footer.size() < target_bytes) {
        body += make_section(idx++);
    }
    const size_t max_body = target_bytes > footer.size() + 64 ? target_bytes - footer.size() : target_bytes;
    if (body.size() > max_body) {
        const size_t cut = body.rfind('\n', max_body);
        body.resize(cut != std::string::npos && cut > header.size() ? cut + 1 : max_body);
        if (!body.empty() && body.back() != '\n') {
            body.push_back('\n');
        }
    }
    body += footer;
    return body;
}

BenchJob load_bench_job(const std::string & path) {
    BenchJob job;
    std::ifstream in(path);
    if (!in) {
        return job;
    }
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_object()) {
        return job;
    }
    job.active          = j.value("active", false);
    job.loading_started = j.value("loading_started", false);
    job.quick_prompt    = j.value("quick_prompt", false);
    job.run_id          = j.value("run_id", std::string());
    job.model_path      = j.value("model_path", std::string());
    job.model_label     = j.value("model_label", std::string());
    job.mode            = j.value("mode", std::string("all"));
    job.index           = j.value("index", 0);
    if (j.contains("tiers") && j["tiers"].is_array()) {
        for (const auto & v : j["tiers"]) {
            if (v.is_number_unsigned() || v.is_number_integer()) {
                const int64_t t = v.get<int64_t>();
                if (t >= 1024 && t <= 1048576) {
                    job.tiers.push_back(static_cast<uint32_t>(t));
                }
            }
        }
    }
    if (job.model_path.empty() || job.tiers.empty()) {
        job.active = false;
    }
    return job;
}

bool save_bench_job(const std::string & path, const BenchJob & job) {
    const nlohmann::json j = {
        { "active", job.active },
        { "loading_started", job.loading_started },
        { "quick_prompt", job.quick_prompt },
        { "run_id", job.run_id },
        { "model_path", job.model_path },
        { "model_label", job.model_label },
        { "mode", job.mode },
        { "tiers", job.tiers },
        { "index", job.index },
    };
    return atomic_write_text(path, j.dump(2) + "\n");
}

void clear_bench_job(const std::string & path) {
    unlink(path.c_str());
}

std::vector<BenchResult> load_bench_results(const std::string & path) {
    std::vector<BenchResult> out;
    std::ifstream in(path);
    if (!in) {
        return out;
    }
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_array()) {
        return out;
    }
    for (const auto & item : j) {
        if (item.is_object()) {
            out.push_back(result_from_json(item));
        }
    }
    return out;
}

bool save_bench_results(const std::string & path, const std::vector<BenchResult> & results) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto & r : results) {
        arr.push_back(result_to_json(r));
    }
    return atomic_write_text(path, arr.dump(2) + "\n");
}

std::string format_benchmarks_table(const std::vector<BenchResult> & results) {
    std::ostringstream os;
    os << "PS5LM Strata In-App Benchmark Results\n";
    os << "Model                                   Ctx/KV      Prompt  Prefill   Decode    TTFT   Power    J/tok   SoC  Extra               Status\n";
    os << "------------------------------------------------------------------------------------------------------------------------------------------\n";
    for (const auto & r : results) {
        char ctx_buf[24];
        std::snprintf(ctx_buf, sizeof(ctx_buf), "%uk %s", r.ctx / 1024, r.kv_type.empty() ? "-" : r.kv_type.c_str());
        char extra[48];
        if (r.strata_moe && r.moe_hit_rate >= 0.0) {
            std::snprintf(extra, sizeof(extra), "Strata %.0f%%h", r.moe_hit_rate);
        } else if (r.use_mtp && r.mtp_accept_pct >= 0.0) {
            std::snprintf(extra, sizeof(extra), "MTP %.0f%%", r.mtp_accept_pct);
        } else if (r.strata_moe) {
            std::snprintf(extra, sizeof(extra), "Strata %.1fG", r.moe_cache_gib);
        } else if (r.use_mtp) {
            std::snprintf(extra, sizeof(extra), "MTP");
        } else {
            std::snprintf(extra, sizeof(extra), "GPU resident");
        }
        char pwr[16], jtok[16], temp[16];
        if (r.avg_watts > 0.0) {
            std::snprintf(pwr, sizeof(pwr), "%.0fW", r.avg_watts);
        } else {
            std::snprintf(pwr, sizeof(pwr), "-");
        }
        if (r.joules_per_tok > 0.0) {
            std::snprintf(jtok, sizeof(jtok), "%.2f", r.joules_per_tok);
        } else {
            std::snprintf(jtok, sizeof(jtok), "-");
        }
        if (r.peak_soc_c > -100.0) {
            std::snprintf(temp, sizeof(temp), "%.0fC", r.peak_soc_c);
        } else {
            std::snprintf(temp, sizeof(temp), "-");
        }
        std::string label = r.model_label;
        if (label.size() > 38) {
            label.resize(35);
            label += "...";
        }
        char line[320];
        if (r.status == "ok") {
            std::snprintf(
                line, sizeof(line),
                "%-39s %-11s %6d  %7.1f  %7.2f  %5.2fs  %6s  %6s  %4s  %-18s  ok\n",
                label.c_str(), ctx_buf, r.prompt_n, r.prompt_tps, r.gen_tps, r.ttft_s,
                pwr, jtok, temp, extra);
        } else {
            std::snprintf(
                line, sizeof(line),
                "%-39s %-11s %6s  %7s  %7s  %6s  %6s  %6s  %4s  %-18s  %s: %s\n",
                label.c_str(), ctx_buf, "-", "-", "-", "-",
                pwr, jtok, temp, extra, r.status.c_str(), r.error.c_str());
        }
        os << line;
    }
    return os.str();
}

bool write_benchmarks_txt(const std::string & dir, const std::vector<BenchResult> & results) {
    const std::string text = format_benchmarks_table(results);
    const bool ok_local = atomic_write_text(dir + "/benchmarks.txt", text);
    if (dir_exists("/data/ps5-drive")) {
        (void) atomic_write_text(kDriveBenchTxt, text);
    }
    return ok_local;
}

BenchRunner::~BenchRunner() {
    stop();
}

void BenchRunner::configure(std::string dir, uint16_t api_port, bool headless, std::function<Live()> get_live,
                            bool mirror_ps5_drive, int predict_tokens, int warmup_tokens) {
    std::lock_guard<std::mutex> lock(mu_);
    dir_              = std::move(dir);
    results_path_     = dir_ + "/benchmarks.json";
    api_port_         = api_port;
    headless_         = headless;
    get_live_         = std::move(get_live);
    mirror_ps5_drive_ = mirror_ps5_drive;
    predict_tokens_   = predict_tokens;
    warmup_tokens_    = warmup_tokens;
    view_.results     = load_bench_results(results_path_);
    if (view_.results.size() > kMaxResults) {
        view_.results.resize(kMaxResults);
    }
}

void BenchRunner::set_api_port(uint16_t api_port) {
    std::lock_guard<std::mutex> lock(mu_);
    api_port_ = api_port;
}

void BenchRunner::set_headless(bool headless) {
    std::lock_guard<std::mutex> lock(mu_);
    headless_ = headless;
}

void BenchRunner::set_loading_view(const BenchJob & job, uint32_t ctx, const std::string & kv_type) {
    std::lock_guard<std::mutex> lock(mu_);
    view_.running              = true;
    view_.cancelling           = false;
    view_.finished_event       = false;
    view_.phase                = "loading";
    view_.model_file           = job.model_path;
    view_.model_label          = job.model_label;
    view_.kv_type              = kv_type;
    view_.tier_index           = job.index;
    view_.tier_count           = static_cast<int>(job.tiers.size());
    view_.current_ctx          = ctx;
    view_.prompt_target_tokens = bench_prompt_target_tokens(ctx, job.quick_prompt);
    view_.tokens_done          = 0;
    view_.tokens_target        = predict_tokens_;
    view_.live_tps             = 0.0;
    view_.elapsed_s            = 0.0;
    view_.error.clear();
    char st[128];
    std::snprintf(st, sizeof(st), "Loading %s (%d/%d, %uk %s)",
                  job.model_label.c_str(), job.index + 1, static_cast<int>(job.tiers.size()),
                  ctx / 1024, kv_type.empty() ? "auto" : kv_type.c_str());
    view_.status = st;
}

void BenchRunner::set_switching_view(const BenchJob & job, uint32_t next_ctx) {
    std::lock_guard<std::mutex> lock(mu_);
    view_.running              = true;
    view_.cancelling           = false;
    view_.phase                = "switching";
    view_.model_file           = job.model_path;
    view_.model_label          = job.model_label;
    view_.tier_index           = job.index;
    view_.tier_count           = static_cast<int>(job.tiers.size());
    view_.current_ctx          = next_ctx;
    view_.prompt_target_tokens = bench_prompt_target_tokens(next_ctx, job.quick_prompt);
    view_.tokens_done          = 0;
    view_.live_tps             = 0.0;
    char st[128];
    std::snprintf(st, sizeof(st), "Switching to %uk context (%d/%d)...",
                  next_ctx / 1024, job.index + 1, static_cast<int>(job.tiers.size()));
    view_.status = st;
}

void BenchRunner::set_idle_message(const std::string & phase, const std::string & status, const std::string & error) {
    std::lock_guard<std::mutex> lock(mu_);
    view_.running        = false;
    view_.cancelling     = false;
    view_.phase          = phase;
    view_.status         = status;
    view_.error          = error;
    view_.tokens_done    = 0;
    view_.live_tps       = 0.0;
}

bool BenchRunner::start_tier(const BenchJob & job, const Live & live_snapshot,
                             double model_size_gib, bool use_mtp) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (thread_joinable_) {
            return false;
        }
        cancel_.store(false);
        worker_done_.store(false);
        worker_status_.clear();

        const uint32_t ctx = (job.index >= 0 && job.index < static_cast<int>(job.tiers.size()))
                                 ? job.tiers[static_cast<size_t>(job.index)]
                                 : live_snapshot.ctx;
        view_.running              = true;
        view_.cancelling           = false;
        view_.finished_event       = false;
        view_.phase                = "warming";
        view_.model_file           = job.model_path;
        view_.model_label          = job.model_label;
        view_.kv_type              = live_snapshot.kv_type;
        view_.tier_index           = job.index;
        view_.tier_count           = static_cast<int>(job.tiers.size());
        view_.current_ctx          = ctx;
        view_.prompt_target_tokens = bench_prompt_target_tokens(ctx, job.quick_prompt);
        view_.tokens_done          = 0;
        view_.tokens_target        = predict_tokens_;
        view_.live_tps             = 0.0;
        view_.elapsed_s            = 0.0;
        view_.error.clear();
        char st[128];
        std::snprintf(st, sizeof(st), "Warming up (%d/%d, %uk %s)",
                      job.index + 1, static_cast<int>(job.tiers.size()),
                      ctx / 1024, live_snapshot.kv_type.empty() ? "auto" : live_snapshot.kv_type.c_str());
        view_.status = st;

        auto ctx_ptr = std::make_unique<WorkerCtx>();
        ctx_ptr->self           = this;
        ctx_ptr->job            = job;
        ctx_ptr->live_snapshot  = live_snapshot;
        ctx_ptr->model_size_gib = model_size_gib;
        ctx_ptr->use_mtp        = use_mtp;

        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256u * 1024u);
        const int rc = pthread_create(&thread_, &attr, &BenchRunner::worker_entry, ctx_ptr.get());
        pthread_attr_destroy(&attr);
        if (rc != 0) {
            view_.running = false;
            view_.phase   = "failed";
            view_.error   = "Failed to start benchmark thread";
            view_.status  = view_.error;
            return false;
        }
        ctx_ptr.release();
        thread_joinable_ = true;
    }
    return true;
}

void * BenchRunner::worker_entry(void * arg) {
    std::unique_ptr<WorkerCtx> w(static_cast<WorkerCtx *>(arg));
    w->self->run_tier(w->job, w->live_snapshot, w->model_size_gib, w->use_mtp);
    return nullptr;
}

void BenchRunner::set_active_fd(int fd) {
    std::lock_guard<std::mutex> lock(fd_mu_);
    active_fd_ = fd;
}

void BenchRunner::shutdown_active_fd() {
    std::lock_guard<std::mutex> lock(fd_mu_);
    if (active_fd_ >= 0) {
        shutdown(active_fd_, SHUT_RDWR);
    }
}

void BenchRunner::cancel() {
    cancel_.store(true);
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (view_.running) {
            view_.cancelling = true;
            view_.status     = "Cancelling benchmark...";
        }
    }
    shutdown_active_fd();
}

void BenchRunner::stop() {
    cancel();
    pthread_t th{};
    bool join = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (thread_joinable_) {
            th               = thread_;
            join             = true;
            thread_joinable_ = false;
        }
    }
    if (join) {
        pthread_join(th, nullptr);
    }
    worker_done_.store(false);
}

bool BenchRunner::poll_tier_finished(std::string & status_out) {
    if (!worker_done_.load()) {
        return false;
    }
    pthread_t th{};
    bool join = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        status_out       = worker_status_;
        if (thread_joinable_) {
            th               = thread_;
            join             = true;
            thread_joinable_ = false;
        }
    }
    if (join) {
        pthread_join(th, nullptr);
    }
    worker_done_.store(false);
    return true;
}

void BenchRunner::save_results_locked() {
    if (results_path_.empty()) {
        return;
    }
    (void) save_bench_results(results_path_, view_.results);
    const std::string text = format_benchmarks_table(view_.results);
    (void) atomic_write_text(dir_ + "/benchmarks.txt", text);
    if (mirror_ps5_drive_ && dir_exists("/data/ps5-drive")) {
        (void) atomic_write_text(kDriveBenchTxt, text);
    }
}

void BenchRunner::record_result(BenchResult res) {
    std::lock_guard<std::mutex> lock(mu_);
    if (res.id.empty()) {
        res.id = bench_make_id("b");
    }
    if (res.timestamp.empty()) {
        res.timestamp = bench_now_iso();
    }
    if (res.app_version.empty()) {
        res.app_version = PS5LM_VERSION;
    }
    view_.results.insert(view_.results.begin(), std::move(res));
    if (view_.results.size() > kMaxResults) {
        view_.results.resize(kMaxResults);
    }
    save_results_locked();
}

void BenchRunner::clear_results() {
    std::lock_guard<std::mutex> lock(mu_);
    view_.results.clear();
    save_results_locked();
}

BenchView BenchRunner::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return view_;
}

bool BenchRunner::run_completion(const std::string & prompt, int n_predict, int timeout_s, bool timed,
                                 std::string & error_out,
                                 int & prompt_n_out, int & pred_n_out,
                                 double & prompt_tps_out, double & gen_tps_out,
                                 double & ttft_s_out, double & wall_s_out,
                                 int & draft_n_out, int & draft_acc_out,
                                 double & avg_w_out, double & peak_w_out,
                                 double & peak_soc_out, double & peak_cpu_out, double & peak_fan_out) {
    error_out.clear();
    prompt_n_out = pred_n_out = draft_n_out = draft_acc_out = 0;
    prompt_tps_out = gen_tps_out = ttft_s_out = wall_s_out = 0.0;
    avg_w_out = peak_w_out = 0.0;
    peak_soc_out = peak_cpu_out = -1000.0;
    peak_fan_out = -1.0;

    uint16_t port = 8081;
    std::function<Live()> get_live;
    {
        std::lock_guard<std::mutex> lock(mu_);
        port     = api_port_;
        get_live = get_live_;
    }

    const nlohmann::json body_json = {
        { "prompt", prompt },
        { "n_predict", n_predict },
        { "temperature", 0.0 },
        { "seed", 42 },
        { "cache_prompt", false },
        { "ignore_eos", true },
        { "stream", true },
        { "timings_per_token", false },
    };
    const std::string body = body_json.dump();

    std::string req;
    req.reserve(body.size() + 256);
    req += "POST /completion HTTP/1.0\r\n";
    req += "Host: 127.0.0.1:" + std::to_string(port) + "\r\n";
    req += "Content-Type: application/json\r\n";
    req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    req += "Connection: close\r\n\r\n";
    req += body;

    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        error_out = std::string("socket() failed: ") + std::strerror(errno);
        return false;
    }
    timeval rtv = { kRecvChunkS, 0 };
    timeval stv = { kSendTimeoutS, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    set_active_fd(fd);

    sockaddr_in addr = {};
#ifdef __FreeBSD__
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    const auto t0 = std::chrono::steady_clock::now();
    auto last_sample = t0;
    TelemetryAccum tel;
    if (timed && get_live) {
        tel.add(get_live());
    }

    if (cancel_.load()) {
        set_active_fd(-1);
        close(fd);
        error_out = "Cancelled";
        return false;
    }

    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
        const int err = errno;
        set_active_fd(-1);
        close(fd);
        error_out = std::string("connect() failed: ") + std::strerror(err);
        return false;
    }

    bool send_ok = false;
    send_all_fd(fd, req.data(), req.size(), send_ok);
    if (!send_ok) {
        set_active_fd(-1);
        close(fd);
        error_out = cancel_.load() ? "Cancelled" : "Failed to send request to llama-server";
        return false;
    }

    std::vector<char> rbuf(8192);
    std::string hdr_buf;
    std::string sse_buf;
    std::string full_body;
    bool hdr_done     = false;
    int  http_status  = 0;
    bool is_sse       = false;
    ChunkDecoder chunk_dec;
    bool got_first    = false;
    int  tokens_seen  = 0;
    auto t_first      = t0;

    auto handle_event = [&](const std::string & payload) {
        if (payload.empty() || payload == "[DONE]") {
            return;
        }
        const nlohmann::json ev = nlohmann::json::parse(payload, nullptr, false);
        if (!ev.is_object()) {
            return;
        }
        if (ev.contains("error")) {
            if (ev["error"].is_string()) {
                error_out = ev["error"].get<std::string>();
            } else if (ev["error"].is_object()) {
                error_out = ev["error"].value("message", std::string("Server error"));
            }
            return;
        }
        extract_timings(ev, prompt_n_out, pred_n_out, prompt_tps_out, gen_tps_out, draft_n_out, draft_acc_out);
        const std::string content = ev.value("content", std::string());
        if (!content.empty()) {
            const auto now = std::chrono::steady_clock::now();
            if (!got_first) {
                got_first = true;
                t_first   = now;
                ttft_s_out = std::chrono::duration<double>(t_first - t0).count();
                if (timed) {
                    std::lock_guard<std::mutex> lock(mu_);
                    view_.phase = "generating";
                }
            }
            ++tokens_seen;
            if (timed) {
                const double gen_s = std::chrono::duration<double>(now - t_first).count();
                const double elap  = std::chrono::duration<double>(now - t0).count();
                std::lock_guard<std::mutex> lock(mu_);
                view_.tokens_done = tokens_seen;
                view_.elapsed_s   = elap;
                if (gen_s > 0.1) {
                    view_.live_tps = static_cast<double>(tokens_seen) / gen_s;
                }
            }
        }
    };

    auto consume_body = [&](const std::string & chunk) {
        if (chunk.empty()) {
            return;
        }
        if (!is_sse) {
            full_body.append(chunk);
            if (full_body.size() > (1u << 20)) {
                full_body.resize(1u << 20);
            }
            return;
        }
        sse_buf.append(chunk);
        size_t pos = 0;
        while (pos < sse_buf.size()) {
            const size_t nl = sse_buf.find('\n', pos);
            if (nl == std::string::npos) {
                break;
            }
            std::string line = sse_buf.substr(pos, nl - pos);
            pos = nl + 1;
            while (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.rfind("data:", 0) == 0) {
                std::string payload = line.substr(5);
                if (!payload.empty() && payload.front() == ' ') {
                    payload.erase(payload.begin());
                }
                handle_event(payload);
            }
        }
        if (pos > 0) {
            sse_buf.erase(0, pos);
        }
    };

    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(now - t0).count();
        if (cancel_.load()) {
            error_out = "Cancelled";
            break;
        }
        if (elapsed > static_cast<double>(timeout_s)) {
            error_out = "Timed out after " + std::to_string(timeout_s) + " s";
            break;
        }
        if (timed) {
            {
                std::lock_guard<std::mutex> lock(mu_);
                view_.elapsed_s = elapsed;
            }
            if (get_live && std::chrono::duration<double>(now - last_sample).count() >= 0.5) {
                tel.add(get_live());
                last_sample = now;
            }
        }

        const ssize_t n = recv(fd, rbuf.data(), rbuf.size(), 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            if (cancel_.load()) {
                error_out = "Cancelled";
            } else if (!hdr_done) {
                error_out = std::string("recv() failed: ") + std::strerror(errno);
            }
            break;
        }
        if (n == 0) {
            break;
        }
        if (!hdr_done) {
            hdr_buf.append(rbuf.data(), static_cast<size_t>(n));
            const size_t sep = hdr_buf.find("\r\n\r\n");
            if (sep == std::string::npos) {
                if (hdr_buf.size() > 16384) {
                    error_out = "Malformed HTTP header";
                    break;
                }
                continue;
            }
            hdr_done = true;
            const std::string hdr = hdr_buf.substr(0, sep);
            const std::string rest = hdr_buf.substr(sep + 4);
            const size_t sp = hdr.find(' ');
            if (sp != std::string::npos) {
                http_status = std::atoi(hdr.c_str() + sp + 1);
            }
            const std::string low_hdr = to_lower_ascii(hdr);
            is_sse = (low_hdr.find("text/event-stream") != std::string::npos);
            chunk_dec.enabled = (low_hdr.find("transfer-encoding: chunked") != std::string::npos);
            hdr_buf.clear();
            consume_body(chunk_dec.feed(rest.data(), rest.size()));
        } else {
            consume_body(chunk_dec.feed(rbuf.data(), static_cast<size_t>(n)));
        }
        if (chunk_dec.done) {
            break;
        }
    }

    set_active_fd(-1);
    close(fd);

    if (timed && get_live) {
        tel.add(get_live());
    }
    const auto t_end = std::chrono::steady_clock::now();
    wall_s_out   = std::chrono::duration<double>(t_end - t0).count();
    avg_w_out    = tel.avg_watts();
    peak_w_out   = tel.peak_watts;
    peak_soc_out = tel.peak_soc_c;
    peak_cpu_out = tel.peak_cpu_c;
    peak_fan_out = tel.peak_fan_pct;

    if (cancel_.load()) {
        error_out = "Cancelled";
        return false;
    }
    if (!hdr_done && error_out.empty()) {
        error_out = "Empty HTTP response from llama-server";
        return false;
    }
    if (http_status != 200) {
        if (error_out.empty()) {
            error_out = "HTTP " + std::to_string(http_status);
        }
        return false;
    }
    if (!is_sse && !full_body.empty()) {
        handle_event(full_body);
    } else if (is_sse && !sse_buf.empty() && sse_buf.rfind("data:", 0) == 0) {
        std::string payload = sse_buf.substr(5);
        while (!payload.empty() && (payload.front() == ' ' || payload.back() == '\r')) {
            if (payload.front() == ' ') {
                payload.erase(payload.begin());
            } else {
                payload.pop_back();
            }
        }
        handle_event(payload);
    }
    if (!error_out.empty()) {
        return false;
    }
    if (pred_n_out <= 0 && tokens_seen > 0) {
        pred_n_out = tokens_seen;
    }
    if (gen_tps_out <= 0.0 && pred_n_out > 0 && got_first) {
        const double gen_s = std::chrono::duration<double>(t_end - t_first).count();
        if (gen_s > 0.01) {
            gen_tps_out = static_cast<double>(pred_n_out) / gen_s;
        }
    }
    return true;
}

void BenchRunner::run_tier(const BenchJob & job, const Live & live_snapshot,
                           double model_size_gib, bool use_mtp) {
    const uint32_t ctx = (job.index >= 0 && job.index < static_cast<int>(job.tiers.size()))
                             ? job.tiers[static_cast<size_t>(job.index)]
                             : live_snapshot.ctx;
    const int target_prompt_tok = bench_prompt_target_tokens(ctx, job.quick_prompt);
    const std::string prompt    = bench_prompt_for_ctx(ctx, job.quick_prompt);

    bool     headless_val = false;
    int      pred_target  = kDefaultPredictTokens;
    int      warm_target  = kWarmupPredictTokens;
    std::function<Live()> get_live;
    {
        std::lock_guard<std::mutex> lock(mu_);
        headless_val = headless_;
        pred_target  = predict_tokens_;
        warm_target  = warmup_tokens_;
        get_live     = get_live_;
    }

    BenchResult res;
    res.id                   = bench_make_id("b");
    res.timestamp            = bench_now_iso();
    res.run_id               = job.run_id;
    res.app_version          = PS5LM_VERSION;
    res.model_file           = job.model_path;
    res.model_label          = job.model_label.empty() ? live_snapshot.model_label : job.model_label;
    res.model_arch           = live_snapshot.model_arch;
    res.preset               = live_snapshot.preset;
    res.model_size_gib       = model_size_gib > 0.0 ? model_size_gib : live_snapshot.model_gib;
    res.ctx                  = live_snapshot.ctx > 0 ? live_snapshot.ctx : ctx;
    res.kv_type              = live_snapshot.kv_type;
    res.kv_gib               = live_snapshot.kv_gib;
    res.free_gib             = live_snapshot.free_gib;
    res.moe_cache_gib        = live_snapshot.moe_cache_gib;
    res.moe_cache_pct        = live_snapshot.moe_cache_pct;
    res.strata_moe           = live_snapshot.moe_cache_gib > 0.0;
    res.use_mtp              = use_mtp;
    res.headless             = headless_val;
    res.quick_prompt         = job.quick_prompt;
    res.prompt_target_tokens = target_prompt_tok;

    int pn = 0, gn = 0, dn = 0, da = 0;
    double ptps = 0, gtps = 0, ttft = 0, wall = 0;
    double avg_w = 0, pk_w = 0, pk_soc = -1000, pk_cpu = -1000, pk_fan = -1;
    std::string err;

    // 1) Warmup run (discarded from timings).
    bool ok = run_completion("Warmup check: list three numbers.", warm_target, kWarmupTimeoutS, false,
                             err, pn, gn, ptps, gtps, ttft, wall, dn, da,
                             avg_w, pk_w, pk_soc, pk_cpu, pk_fan);
    if (!ok && cancel_.load()) {
        res.status = "cancelled";
        res.error  = "Cancelled during warmup";
        record_result(res);
        std::lock_guard<std::mutex> lock(mu_);
        view_.running  = false;
        view_.phase    = "cancelled";
        view_.status   = "Benchmark cancelled";
        view_.error.clear();
        worker_status_ = "cancelled";
        worker_done_.store(true);
        return;
    }

    // 2) Timed run with Strata MoE counter delta.
    const Live before = get_live ? get_live() : live_snapshot;
    {
        std::lock_guard<std::mutex> lock(mu_);
        view_.phase       = "prefilling";
        view_.tokens_done = 0;
        view_.live_tps    = 0.0;
        view_.elapsed_s   = 0.0;
        char st[128];
        std::snprintf(st, sizeof(st), "Prefilling ~%d tok (%d/%d, %uk %s)",
                      target_prompt_tok, job.index + 1, static_cast<int>(job.tiers.size()),
                      res.ctx / 1024, res.kv_type.empty() ? "auto" : res.kv_type.c_str());
        view_.status = st;
    }

    pn = gn = dn = da = 0;
    ptps = gtps = ttft = wall = 0;
    avg_w = pk_w = 0;
    pk_soc = pk_cpu = -1000;
    pk_fan = -1;
    err.clear();

    ok = run_completion(prompt, pred_target, kTimedTimeoutS, true,
                        err, pn, gn, ptps, gtps, ttft, wall, dn, da,
                        avg_w, pk_w, pk_soc, pk_cpu, pk_fan);
    const Live after = get_live ? get_live() : before;

    res.prompt_n         = pn;
    res.predicted_n      = gn;
    res.prompt_tps       = ptps;
    res.gen_tps          = gtps;
    res.ttft_s           = ttft;
    res.total_s          = wall;
    res.draft_n          = dn;
    res.draft_n_accepted = da;
    if (dn > 0) {
        res.mtp_accept_pct = 100.0 * static_cast<double>(da) / static_cast<double>(dn);
    }
    res.avg_watts    = avg_w;
    res.peak_watts   = pk_w;
    res.peak_soc_c   = pk_soc;
    res.peak_cpu_c   = pk_cpu;
    res.peak_fan_pct = pk_fan;
    if (avg_w > 0.0 && gtps > 0.0) {
        res.joules_per_tok = avg_w / gtps;
    }
    res.free_gib = after.free_gib > 0.0 ? after.free_gib : live_snapshot.free_gib;
    if (after.moe_hits >= before.moe_hits && after.moe_misses >= before.moe_misses) {
        const uint64_t dh = after.moe_hits - before.moe_hits;
        const uint64_t dm = after.moe_misses - before.moe_misses;
        if (dh + dm > 0) {
            res.moe_hits     = dh;
            res.moe_misses   = dm;
            res.moe_hit_rate = 100.0 * static_cast<double>(dh) / static_cast<double>(dh + dm);
        }
    }

    if (ok) {
        res.status = "ok";
    } else if (cancel_.load()) {
        res.status = "cancelled";
        res.error  = "Cancelled";
    } else {
        res.status = "failed";
        res.error  = err.empty() ? "Benchmark request failed" : err;
    }

    record_result(res);
    {
        std::lock_guard<std::mutex> lock(mu_);
        view_.running  = false;
        view_.cancelling = false;
        view_.phase    = (res.status == "ok") ? "done" : res.status;
        view_.error    = res.error;
        if (res.status == "ok") {
            char st[128];
            std::snprintf(st, sizeof(st), "Done %uk %s: %.1f pp / %.2f tg tok/s",
                          res.ctx / 1024, res.kv_type.c_str(), res.prompt_tps, res.gen_tps);
            view_.status = st;
        } else {
            view_.status = res.error;
        }
        worker_status_ = res.status;
    }
    worker_done_.store(true);
}

}  // namespace ps5lm
