// SPDX-License-Identifier: GPL-3.0-or-later
#include "market.hpp"

#include "fast_http.hpp"
#ifndef PS5LM_HOST_TEST
#include "fetch.hpp"
#endif
#include "model_plan.hpp"

#include <nlohmann/json.hpp>

extern "C" {
#include "hash/sha256/sha256.h"
}

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ps5lm {

namespace {

constexpr const char * kHub = "https://huggingface.co";
constexpr double       kMaxMarketModelGib = 45.0;
constexpr uint64_t     kPieceSize = 8ull << 20;  // 8 MiB pieces
constexpr int          kFastConnections = 12;
constexpr int          kHttp2Connections = 2;
constexpr size_t       kWriteBufBytes = 512u * 1024u;

std::string lower_copy(std::string s) {
    for (char & c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string url_encode_query(const std::string & s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[(c >> 4) & 0x0F];
            out += kHex[c & 0x0F];
        }
    }
    return out;
}

// Fetches a URL via FastHttpClient, falling back to libSceHttp2 on PS5.
std::string get_bytes(const std::string & url, const std::string & range, std::string * error,
                      size_t limit = 16u << 20,
                      const std::function<bool(const std::string &)> & early_stop = {}) {
    std::string body;
    FastHttpClient cli;
    std::string cur = url;
    FastResponse r;
    for (int hop = 0; hop < 8; ++hop) {
        body.clear();
        r = cli.request(
            cur, range,
            [&](const char * p, size_t n) {
                body.append(p, n);
                if (body.size() >= limit) {
                    return false;
                }
                if (early_stop && early_stop(body)) {
                    return false;
                }
                return true;
            },
            25);
        if (r.status >= 300 && r.status < 400 && !r.location.empty()) {
            const std::string & loc = r.location;
            if (loc.rfind("http://", 0) == 0 || loc.rfind("https://", 0) == 0) {
                cur = loc;
            } else {
                const FastUrl u = parse_fast_url(cur);
                const bool def_port = (u.scheme == "https" && u.port == 443) || (u.scheme == "http" && u.port == 80);
                cur = u.scheme + "://" + u.host + (def_port ? std::string() : (":" + std::to_string(u.port))) + loc;
            }
            continue;
        }
        break;
    }
    if (r.status >= 200 && r.status < 300 && (!body.empty() || r.bytes == 0)) {
        return body;
    }
#ifndef PS5LM_HOST_TEST
    body.clear();
    const FetchResult fr = https_get(url, range, [&](const char * p, size_t n) {
        body.append(p, n);
        if (body.size() >= limit) {
            return false;
        }
        if (early_stop && early_stop(body)) {
            return false;
        }
        return true;
    });
    if (fr.status >= 200 && fr.status < 300) {
        return body;
    }
    char text[220];
    std::snprintf(text, sizeof(text), "HTTP %d%s%s", fr.status, fr.error.empty() ? "" : ": ", fr.error.c_str());
    if (error) {
        *error = text;
    }
    return {};
#else
    char text[220];
    std::snprintf(text, sizeof(text), "HTTP %d%s%s", r.status, r.error.empty() ? "" : ": ", r.error.c_str());
    if (error) {
        *error = text;
    }
    return {};
#endif
}

// Parses "<prefix>-<NNNNN>-of-<MMMMM>.gguf" (case-insensitive ".gguf").
bool parse_split_shard(const std::string & path, std::string & prefix, int & idx, int & total) {
    const std::string low = lower_copy(path);
    if (low.size() < 16 || low.compare(low.size() - 5, 5, ".gguf") != 0) {
        return false;
    }
    const size_t of_pos = low.rfind("-of-");
    if (of_pos == std::string::npos || of_pos < 2) {
        return false;
    }
    const std::string total_str = low.substr(of_pos + 4, low.size() - 5 - (of_pos + 4));
    if (total_str.empty() || !std::all_of(total_str.begin(), total_str.end(), [](unsigned char c) { return std::isdigit(c); })) {
        return false;
    }
    const size_t idx_dash = low.rfind('-', of_pos - 1);
    if (idx_dash == std::string::npos || idx_dash + 1 >= of_pos) {
        return false;
    }
    const std::string idx_str = low.substr(idx_dash + 1, of_pos - (idx_dash + 1));
    if (idx_str.empty() || !std::all_of(idx_str.begin(), idx_str.end(), [](unsigned char c) { return std::isdigit(c); })) {
        return false;
    }
    idx    = std::atoi(idx_str.c_str());
    total  = std::atoi(total_str.c_str());
    prefix = path.substr(0, idx_dash);
    return idx >= 1 && total >= 2 && idx <= total;
}

bool is_helper_gguf(const std::string & path) {
    const std::string low = lower_copy(path);
    if (low.rfind("mtp/", 0) == 0 || low.find("/mtp/") != std::string::npos) {
        return true;
    }
    const size_t slash = low.find_last_of('/');
    const std::string base = (slash == std::string::npos) ? low : low.substr(slash + 1);
    return base.rfind("mtp-", 0) == 0 || base.find("dflash") != std::string::npos ||
           base.find("-lora") != std::string::npos || base.find("_lora") != std::string::npos;
}

bool pwrite_all(int fd, const char * buf, size_t len, uint64_t off, std::atomic<bool> & disk_full) {
    size_t written = 0;
    while (written < len) {
        const ssize_t n = pwrite(fd, buf + written, len - written, static_cast<off_t>(off + written));
        if (n > 0) {
            written += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && errno == ENOSPC) {
            disk_full = true;
        }
        return false;
    }
    return true;
}

constexpr const char * kQueue = "/data/PS5LM/downloads.json";

const char * state_name(DownloadState s) {
    switch (s) {
        case DownloadState::queued: return "queued";
        case DownloadState::running: return "running";
        case DownloadState::retrying: return "retrying";
        case DownloadState::paused: return "paused";
        case DownloadState::failed: return "failed";
        case DownloadState::done: return "done";
    }
    return "queued";
}

std::string part_path(const Download & d) {
    const size_t slash = d.file.find_last_of('/');
    return d.dir + "/" + d.file.substr(slash == std::string::npos ? 0 : slash + 1) + ".part";
}

std::string pieces_path(const Download & d) {
    const std::string p = part_path(d);
    return p.substr(0, p.size() - 5) + ".pieces";
}

uint64_t file_size(const std::string & path) {
    struct stat st = {};
    return stat(path.c_str(), &st) == 0 ? static_cast<uint64_t>(st.st_size) : 0;
}

bool write_pieces_atomic(const std::string & path, const std::vector<char> & bits) {
    const std::string tmp = path + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        return false;
    }
    size_t sent = 0;
    bool ok = true;
    while (sent < bits.size()) {
        const ssize_t n = write(fd, bits.data() + sent, bits.size() - sent);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            ok = false;
            break;
        }
        sent += static_cast<size_t>(n);
    }
    ok = ok && fsync(fd) == 0;
    close(fd);
    if (!ok) {
        unlink(tmp.c_str());
        return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

struct WorkerCtx {
    std::function<void()> fn;
};

void * worker_trampoline(void * arg) {
    WorkerCtx * ctx = static_cast<WorkerCtx *>(arg);
    ctx->fn();
    delete ctx;
    return nullptr;
}

bool spawn_worker(std::function<void()> fn, pthread_t * out_tid) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
#ifdef __PROSPERO__
    pthread_attr_setstacksize(&attr, 256u * 1024u);
#endif
    auto * ctx = new WorkerCtx{ std::move(fn) };
    const int rc = pthread_create(out_tid, &attr, worker_trampoline, ctx);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        delete ctx;
        return false;
    }
    return true;
}

}  // namespace

std::vector<MarketFile> parse_hf_tree_ggufs(const std::string & json_body) {
    const nlohmann::json j = nlohmann::json::parse(json_body, nullptr, false);
    if (!j.is_array()) {
        return {};
    }

    struct RawEntry {
        std::string path;
        std::string sha256;
        uint64_t    bytes  = 0;
        bool        helper = false;
    };
    std::vector<RawEntry> raw;
    bool has_main = false;
    for (const auto & e : j) {
        if (!e.is_object()) {
            continue;
        }
        const std::string type = e.value("type", std::string("file"));
        if (type == "directory") {
            continue;
        }
        const std::string path = e.value("path", std::string());
        const std::string low  = lower_copy(path);
        if (low.size() < 6 || low.compare(low.size() - 5, 5, ".gguf") != 0) {
            continue;
        }
        if (low.find("mmproj") != std::string::npos) {
            continue;
        }
        RawEntry re;
        re.path  = path;
        re.bytes = e.value("size", static_cast<uint64_t>(0));
        if (e.contains("lfs") && e["lfs"].is_object()) {
            re.sha256 = e["lfs"].value("oid", std::string());
            re.bytes  = e["lfs"].value("size", re.bytes);
        }
        re.helper = is_helper_gguf(path);
        if (!re.helper) {
            has_main = true;
        }
        raw.push_back(std::move(re));
    }

    struct SplitGroup {
        std::map<int, MarketFilePart> parts;
        int total_shards = 0;
    };
    std::map<std::string, SplitGroup> splits;
    std::vector<MarketFile> out;

    for (const auto & re : raw) {
        if (has_main && re.helper) {
            continue;
        }
        std::string prefix;
        int idx = 0, total = 0;
        if (parse_split_shard(re.path, prefix, idx, total)) {
            auto & g = splits[prefix + "|" + std::to_string(total)];
            g.total_shards = total;
            g.parts[idx]   = { re.path, re.sha256, re.bytes };
            continue;
        }
        MarketFile f;
        f.name        = re.path;
        f.sha256      = re.sha256;
        f.bytes       = re.bytes;
        f.total_bytes = re.bytes;
        out.push_back(std::move(f));
    }

    for (auto & [_, g] : splits) {
        auto it1 = g.parts.find(1);
        if (it1 == g.parts.end()) {
            continue;
        }
        MarketFile f;
        f.name        = it1->second.name;
        f.sha256      = it1->second.sha256;
        f.bytes       = it1->second.bytes;
        f.total_bytes = f.bytes;
        for (const auto & [idx, part] : g.parts) {
            if (idx == 1) {
                continue;
            }
            f.extra_parts.push_back(part);
            f.total_bytes += part.bytes;
        }
        out.push_back(std::move(f));
    }

    std::sort(out.begin(), out.end(), [](const MarketFile & a, const MarketFile & b) {
        if (a.total_bytes != b.total_bytes) {
            return a.total_bytes < b.total_bytes;
        }
        return a.name < b.name;
    });

    for (auto & f : out) {
        const double gib = f.total_bytes / 1073741824.0;
        if (gib > kMaxMarketModelGib) {
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Won't fit: %.1f GiB exceeds PS5 limit", gib);
            f.fits = 0;
            f.plan = msg;
        } else {
            f.fits = -1;
        }
    }
    return out;
}

Market::~Market() {
    {
        std::lock_guard<std::mutex> lock(browse_mu_);
        browse_shutdown_ = true;
    }
    browse_cv_.notify_all();
    if (browse_thread_.joinable()) {
        browse_thread_.join();
    }
}

void Market::start(double budget_gib) {
    std::lock_guard<std::mutex> lock(mutex_);
    budget_gib_ = budget_gib;
}

void Market::set_plan_limits(uint32_t ctx_cap, const std::string & kv_type) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ctx_cap_ == ctx_cap && kv_type_ == kv_type) {
        return;
    }
    ctx_cap_ = ctx_cap;
    kv_type_ = kv_type;
    for (auto & r : view_.repos) {
        for (auto & f : r.files) {
            if (f.total_bytes / 1073741824.0 <= kMaxMarketModelGib) {
                f.fits       = -1;
                f.strata_moe = false;
                f.plan.clear();
            }
        }
    }
}

MarketView Market::snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    MarketView v = view_;
    v.busy = browsing_;
    return v;
}

void Market::ensure_browse_thread() {
    if (browse_started_) {
        return;
    }
    browse_started_ = true;
    browse_thread_ = std::thread([this] {
        for (;;) {
            std::function<void(uint64_t)> job;
            uint64_t gen = 0;
            {
                std::unique_lock<std::mutex> lock(browse_mu_);
                browse_cv_.wait(lock, [&] { return browse_shutdown_ || static_cast<bool>(pending_browse_); });
                if (browse_shutdown_) {
                    return;
                }
                job = std::move(pending_browse_);
                pending_browse_ = nullptr;
                gen = browse_gen_;
                browsing_ = true;
            }
            job(gen);
            {
                std::lock_guard<std::mutex> lock(browse_mu_);
                if (!pending_browse_) {
                    browsing_ = false;
                }
            }
        }
    });
}

void Market::submit_browse(std::function<void(uint64_t gen)> job) {
    {
        std::lock_guard<std::mutex> lock(browse_mu_);
        ensure_browse_thread();
        ++browse_gen_;
        pending_browse_ = std::move(job);
        browsing_ = true;
    }
    browse_cv_.notify_one();
}

void Market::search(const std::string & query) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        view_.query  = query;
        view_.status = "Searching Hugging Face...";
        view_.repos.clear();
        view_.open = -1;
    }
    submit_browse([this, query](uint64_t gen) {
        std::string error;
        const std::string url = std::string(kHub) + "/api/models?filter=gguf&sort=downloads&direction=-1&limit=30" +
                                (query.empty() ? "" : "&search=" + url_encode_query(query));
        const std::string body = get_bytes(url, "", &error, 8u << 20);
        const nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
        std::vector<MarketRepo> repos;
        if (j.is_array()) {
            for (const auto & m : j) {
                MarketRepo r;
                r.id        = m.value("id", std::string());
                r.downloads = m.value("downloads", static_cast<uint64_t>(0));
                if (!r.id.empty()) {
                    repos.push_back(std::move(r));
                }
            }
        }
        std::string first_id;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (view_.query != query) {
                return;
            }
            view_.repos  = std::move(repos);
            view_.open   = -1;
            view_.status = !error.empty() ? error : view_.repos.empty() ? "Nothing found" : "";
            if (!view_.repos.empty()) {
                first_id = view_.repos[0].id;
            }
        }
        if (!first_id.empty()) {
            bool stale = false;
            {
                std::lock_guard<std::mutex> lock(browse_mu_);
                stale = (gen != browse_gen_) || static_cast<bool>(pending_browse_);
            }
            if (!stale) {
                do_open_repo(0, first_id, gen);
            }
        }
    });
}

void Market::do_open_repo(int index, const std::string & id, uint64_t gen) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (index < 0 || index >= static_cast<int>(view_.repos.size()) || view_.repos[static_cast<size_t>(index)].id != id) {
            return;
        }
        view_.open   = index;
        view_.status = "Listing GGUF files...";
    }
    std::string error;
    const std::string url = std::string(kHub) + "/api/models/" + url_encode_path(id) + "/tree/main?recursive=true";
    const std::string body = get_bytes(url, "", &error, 16u << 20);
    std::vector<MarketFile> files = parse_hf_tree_ggufs(body);

    bool stale = false;
    {
        std::lock_guard<std::mutex> lock(browse_mu_);
        stale = (gen != browse_gen_) || static_cast<bool>(pending_browse_);
    }

    int auto_plan_count = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (view_.open == index && index < static_cast<int>(view_.repos.size()) &&
            view_.repos[static_cast<size_t>(index)].id == id) {
            view_.repos[static_cast<size_t>(index)].files = files;
            view_.status = !error.empty() ? error : files.empty() ? "No GGUF files in this repository" : "";
            if (!stale && !dl_active_) {
                const int n = std::min<int>(8, static_cast<int>(files.size()));
                for (int i = n - 1; i >= 0; --i) {
                    MarketFile & f = view_.repos[static_cast<size_t>(index)].files[static_cast<size_t>(i)];
                    if (f.fits == -1 && !f.checking) {
                        f.checking = true;
                        plans_.push_back({ id, f.name, f.bytes, f.total_bytes ? f.total_bytes : f.bytes });
                        ++auto_plan_count;
                    }
                }
            }
        }
    }
    if (auto_plan_count > 0) {
        start_plan_worker();
    }
}

void Market::open_repo(int index) {
    std::string id;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (index < 0 || index >= static_cast<int>(view_.repos.size())) {
            return;
        }
        id = view_.repos[static_cast<size_t>(index)].id;
        view_.open   = index;
        view_.status = "Listing GGUF files...";
    }
    submit_browse([this, index, id](uint64_t gen) {
        do_open_repo(index, id, gen);
    });
}

void Market::start_plan_worker() {
    if (planning_.exchange(true)) {
        return;
    }
    std::thread([this] {
        for (;;) {
            PlanJob job;
            double budget = 0;
            uint32_t ctx_cap = 65536;
            std::string kv_type;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (plans_.empty()) {
                    planning_ = false;
                    return;
                }
                job = plans_.back();  // newest first: what the cursor is on
                plans_.pop_back();
                budget  = budget_gib_;
                ctx_cap = ctx_cap_;
                kv_type = kv_type_;
            }
            std::string error;
            const std::string url = std::string(kHub) + "/" + url_encode_path(job.repo) + "/resolve/main/" +
                                    url_encode_path(job.file);
            size_t next_probe_at = 1u << 20;
            const std::string head = get_bytes(
                url, "bytes=0-16777215", &error, 16u << 20,
                [&](const std::string & partial) {
                    if (partial.size() < next_probe_at) {
                        return false;
                    }
                    next_probe_at = partial.size() + (2u << 20);
                    const ModelInfo probe = read_model_header(job.file, partial, job.bytes);
                    return probe.ok && probe.parsed_tensors;
                });
            ModelInfo m = read_model_header(job.file, head, job.bytes);
            if (m.ok && !m.has_ple && job.total_bytes > job.bytes) {
                const uint64_t extra = job.total_bytes - job.bytes;
                m.file_bytes = job.total_bytes;
                if (m.trunk_expert_bytes > 0 && m.resident_bytes > 0) {
                    const double scale = static_cast<double>(job.total_bytes) / static_cast<double>(job.bytes);
                    m.trunk_expert_bytes = static_cast<uint64_t>(m.trunk_expert_bytes * scale);
                    m.resident_bytes     = static_cast<uint64_t>(m.resident_bytes * scale);
                } else if (m.trunk_expert_bytes > 0) {
                    m.trunk_expert_bytes += extra;
                } else {
                    m.resident_bytes += extra;
                }
            }
            const char * kv = (kv_type == "auto" || kv_type.empty()) ? nullptr : kv_type.c_str();
            const Plan p = plan_model(m, budget, ctx_cap, kv);
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto & r : view_.repos) {
                for (auto & f : r.files) {
                    if (r.id == job.repo && f.name == job.file) {
                        f.fits       = m.ok ? (p.fits ? 1 : 0) : -2;
                        f.strata_moe = m.ok && p.fits && p.strata_moe;
                        f.checking   = false;
                        f.plan       = m.ok ? p.why : (!error.empty() ? error : m.error);
                    }
                }
            }
        }
    }).detach();
}

void Market::plan_file(int repo, int file) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (repo < 0 || repo >= static_cast<int>(view_.repos.size()) || file < 0 ||
            file >= static_cast<int>(view_.repos[static_cast<size_t>(repo)].files.size())) {
            return;
        }
        MarketFile & f = view_.repos[static_cast<size_t>(repo)].files[static_cast<size_t>(file)];
        if ((f.fits != -1 && f.fits != -2) || f.checking) {
            return;
        }
        f.checking = true;
        plans_.push_back({ view_.repos[static_cast<size_t>(repo)].id, f.name, f.bytes,
                           f.total_bytes ? f.total_bytes : f.bytes });
    }
    start_plan_worker();
}

bool Market::job(int repo, int file, const std::string & dir, MarketJob * out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (repo < 0 || repo >= static_cast<int>(view_.repos.size()) || file < 0 ||
        file >= static_cast<int>(view_.repos[static_cast<size_t>(repo)].files.size())) {
        return false;
    }
    const MarketFile & f = view_.repos[static_cast<size_t>(repo)].files[static_cast<size_t>(file)];
    *out = { view_.repos[static_cast<size_t>(repo)].id, f.name, f.sha256, dir, f.bytes };
    return true;
}

bool Market::jobs(int repo, int file, const std::string & dir, std::vector<MarketJob> * out, uint64_t * total_bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!out || repo < 0 || repo >= static_cast<int>(view_.repos.size()) || file < 0 ||
        file >= static_cast<int>(view_.repos[static_cast<size_t>(repo)].files.size())) {
        return false;
    }
    const auto & r = view_.repos[static_cast<size_t>(repo)];
    const MarketFile & f = r.files[static_cast<size_t>(file)];
    out->clear();
    out->push_back({ r.id, f.name, f.sha256, dir, f.bytes });
    uint64_t total = f.bytes;
    for (const auto & ep : f.extra_parts) {
        out->push_back({ r.id, ep.name, ep.sha256, dir, ep.bytes });
        total += ep.bytes;
    }
    if (total_bytes) {
        *total_bytes = total;
    }
    return true;
}

void Market::save_queue() {
    nlohmann::json j = nlohmann::json::array();
    for (const auto & d : view_.downloads) {
        j.push_back({ { "repo", d.repo }, { "file", d.file }, { "sha256", d.sha256 }, { "dir", d.dir }, { "bytes", d.bytes },
                      { "state", state_name(d.state) }, { "note", d.note }, { "resume", d.resume } });
    }
    std::ofstream(kQueue) << j.dump(1) << "\n";
}

void Market::load_queue() {
    std::ifstream in(kQueue);
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_array()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto & e : j) {
        Download d;
        d.repo   = e.value("repo", std::string());
        d.file   = e.value("file", std::string());
        d.sha256 = e.value("sha256", std::string());
        d.dir    = e.value("dir", std::string());
        d.bytes  = e.value("bytes", static_cast<uint64_t>(0));
        d.note   = e.value("note", std::string());
        const std::string st = e.value("state", std::string());
        d.state  = st == "paused" ? DownloadState::paused : st == "failed" ? DownloadState::failed
                 : st == "done" ? DownloadState::done : DownloadState::queued;
        d.resume = e.value("resume", file_size(part_path(d)));
        d.done   = d.state == DownloadState::done ? d.bytes : d.resume;
        if (!d.repo.empty() && !d.file.empty()) {
            view_.downloads.push_back(std::move(d));
        }
    }
    if (!working_.exchange(true)) {
        std::thread([this] { worker(); }).detach();
    }
}

bool Market::enqueue(const MarketJob & job, double free) {
    return enqueue_all({ job }, free);
}

bool Market::enqueue_all(const std::vector<MarketJob> & job_list, double free) {
    if (job_list.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    uint64_t total_new = 0;
    int added = 0;
    for (const auto & job : job_list) {
        bool exists = false;
        for (const auto & d : view_.downloads) {
            if (d.repo == job.repo && d.file == job.file && d.state != DownloadState::done) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            total_new += job.bytes;
        }
    }
    if (total_new == 0) {
        view_.note = job_list[0].file + " is in Downloads already";
        return false;
    }
    if (free >= 0 && free < total_new / 1073741824.0 + 1.0) {
        char text[256];
        std::snprintf(text, sizeof(text), "Not enough space: needs %.1f GiB and 1 GiB spare, %s has %.1f GiB free",
                      total_new / 1073741824.0, job_list[0].dir.c_str(), free);
        view_.note = text;
        std::printf("ps5lm-app: download %s/%s: %s\n", job_list[0].repo.c_str(), job_list[0].file.c_str(), text);
        return false;
    }
    for (const auto & job : job_list) {
        bool exists = false;
        for (const auto & d : view_.downloads) {
            if (d.repo == job.repo && d.file == job.file && d.state != DownloadState::done) {
                exists = true;
                break;
            }
        }
        if (exists) {
            continue;
        }
        Download d;
        static_cast<MarketJob &>(d) = job;
        d.resume = d.done = 0;
        view_.downloads.push_back(std::move(d));
        ++added;
    }
    if (added == 0) {
        return false;
    }
    const size_t slash = job_list[0].file.find_last_of('/');
    const std::string short_name = job_list[0].file.substr(slash == std::string::npos ? 0 : slash + 1);
    view_.note = added > 1 ? (short_name + " (" + std::to_string(added) + " parts) added to Downloads")
                           : (short_name + " added to Downloads");
    save_queue();
    if (!working_.exchange(true)) {
        std::thread([this] { worker(); }).detach();
    }
    return true;
}

void Market::pause(int i) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (i < 0 || i >= static_cast<int>(view_.downloads.size())) {
        return;
    }
    Download & d = view_.downloads[static_cast<size_t>(i)];
    if (d.state == DownloadState::running || d.state == DownloadState::retrying) {
        stop_ = 1;
    } else if (d.state == DownloadState::queued) {
        d.state = DownloadState::paused;
        save_queue();
    }
}

void Market::resume(int i) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (i < 0 || i >= static_cast<int>(view_.downloads.size())) {
        return;
    }
    Download & d = view_.downloads[static_cast<size_t>(i)];
    if (d.state == DownloadState::paused || d.state == DownloadState::failed) {
        d.state   = DownloadState::queued;
        d.attempt = 0;
        d.note.clear();
        save_queue();
        if (!working_.exchange(true)) {
            std::thread([this] { worker(); }).detach();
        }
    }
}

void Market::remove(int i) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (i < 0 || i >= static_cast<int>(view_.downloads.size())) {
        return;
    }
    Download & d = view_.downloads[static_cast<size_t>(i)];
    if (d.state == DownloadState::running || d.state == DownloadState::retrying) {
        stop_ = 2;
        return;
    }
    if (d.state != DownloadState::done) {
        unlink(part_path(d).c_str());
        unlink(pieces_path(d).c_str());
    }
    view_.downloads.erase(view_.downloads.begin() + i);
    save_queue();
}

void Market::worker() {
    for (;;) {
        Download d;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = std::find_if(view_.downloads.begin(), view_.downloads.end(),
                                   [](const Download & x) { return x.state == DownloadState::queued; });
            if (it == view_.downloads.end()) {
                working_   = false;
                dl_active_ = false;
                return;
            }
            it->state  = DownloadState::running;
            d          = *it;
            stop_      = 0;
            dl_active_ = true;
        }
        fetch(d);
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = std::find_if(view_.downloads.begin(), view_.downloads.end(),
                               [&](const Download & x) { return x.repo == d.repo && x.file == d.file; });
        if (stop_ == 2) {
            unlink(part_path(d).c_str());
            unlink(pieces_path(d).c_str());
            if (it != view_.downloads.end()) {
                view_.downloads.erase(it);
            }
        } else if (it != view_.downloads.end()) {
            *it = d;
            if (d.state == DownloadState::done) {
                ++view_.saved;
                view_.note = d.note;
            }
        }
        stop_      = 0;
        dl_active_ = false;
        save_queue();
    }
}

bool Market::fetch(Download & d) {
    const std::string part    = part_path(d);
    const std::string pc_path = pieces_path(d);
    const std::string to      = part.substr(0, part.size() - 5);
    const std::string url     = std::string(kHub) + "/" + url_encode_path(d.repo) + "/resolve/main/" +
                                url_encode_path(d.file);
    std::error_code ec;
    std::filesystem::create_directories(d.dir, ec);

    const auto publish = [&](bool save) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto & x : view_.downloads) {
            if (x.repo == d.repo && x.file == d.file) {
                x.state   = d.state;
                x.done    = d.done;
                x.resume  = d.resume;
                x.mbps    = d.mbps;
                x.attempt = d.attempt;
                x.note    = d.note;
            }
        }
        if (save) {
            save_queue();
        }
    };

    if (d.bytes == 0) {
        d.state = DownloadState::failed;
        d.note  = "Failed: the repository does not give this file's size";
        publish(true);
        return false;
    }

    const uint64_t existing_part_size = file_size(part);
    const size_t   pieces = static_cast<size_t>((d.bytes + kPieceSize - 1) / kPieceSize);
    std::vector<char> bits(pieces, '0');
    bool have_bitmap = false;
    {
        FILE * bf = std::fopen(pc_path.c_str(), "rb");
        if (bf) {
            if (std::fread(bits.data(), 1, pieces, bf) == pieces && existing_part_size == d.bytes) {
                have_bitmap = true;
            } else {
                std::fill(bits.begin(), bits.end(), '0');
            }
            std::fclose(bf);
        }
    }
    if (!have_bitmap && d.resume > 0 && d.resume <= d.bytes && existing_part_size >= d.resume) {
        // Legacy prefix resume migration (from v0.8-v0.10.8 queues).
        const size_t done_prefix = static_cast<size_t>(d.resume / kPieceSize);
        for (size_t i = 0; i < done_prefix && i < pieces; ++i) {
            bits[i] = '1';
        }
    }

    const int fd = open(part.c_str(), O_RDWR | O_CREAT, 0666);
    if (fd < 0) {
        d.state = DownloadState::failed;
        d.note  = "Failed: cannot write to " + d.dir;
        publish(true);
        return false;
    }
    if (existing_part_size != d.bytes && ftruncate(fd, static_cast<off_t>(d.bytes)) != 0) {
        close(fd);
        d.state = DownloadState::failed;
        d.note  = "Failed: cannot allocate file (disk full?)";
        publish(true);
        return false;
    }

    auto run_engine = [&](bool use_fast) -> bool {
        // 0 to fetch, 1 in flight, 2 written
        std::vector<uint8_t> state(pieces, 0);
        uint64_t initial_done = 0;
        for (size_t i = 0; i < pieces; ++i) {
            if (bits[i] == '1') {
                state[i] = 2;
                const uint64_t off = i * kPieceSize;
                initial_done += std::min<uint64_t>(kPieceSize, d.bytes - off);
            }
        }

        // Resolve the Hugging Face redirect to the signed CDN URL once.
        std::string resolve_err;
        std::string cdn_url;
        if (use_fast) {
            FastHttpClient resolver;
            cdn_url = resolver.resolve_url(url, nullptr, &resolve_err, 20);
        } else {
#ifndef PS5LM_HOST_TEST
            cdn_url = https_resolve_redirect(url, nullptr, &resolve_err);
#endif
        }
        if (cdn_url.empty()) {
            std::printf("ps5lm-app: download %s: %s resolve failed: %s\n", d.file.c_str(),
                        use_fast ? "fast-tls" : "http2", resolve_err.c_str());
            return false;
        }
        std::printf("ps5lm-app: download %s: starting via %s (%d connections, 8 MiB pieces, %.1f GiB total)\n",
                    d.file.c_str(), use_fast ? "fast-tls (mbedTLS)" : "libSceHttp2",
                    use_fast ? kFastConnections : kHttp2Connections, d.bytes / 1073741824.0);

        std::mutex            mu;
        std::string           shared_cdn = cdn_url;
        std::atomic<uint64_t> received{ initial_done };
        std::atomic<uint64_t> session_bytes{ 0 };
        std::atomic<int>      failures{ 0 };
        std::atomic<int>      waiting{ 0 };
        std::atomic<bool>     fatal{ false };
        std::atomic<bool>     disk_full{ false };
        std::string           last_error;

        const int n_workers = std::min<int>(use_fast ? kFastConnections : kHttp2Connections,
                                            std::max<int>(1, static_cast<int>(pieces)));

        auto worker_fn = [&](int worker_id) {
            std::vector<char> wbuf(kWriteBufBytes);
            FastHttpClient cli;
#ifndef PS5LM_HOST_TEST
            int h2_tmpl = -1;
            if (!use_fast) {
                h2_tmpl = https_template();
            }
#else
            (void) worker_id;
#endif
            for (;;) {
                size_t k = pieces;
                std::string cur_cdn;
                {
                    std::lock_guard<std::mutex> lock(mu);
                    for (size_t i = 0; i < pieces; ++i) {
                        if (state[i] == 0) {
                            k = i;
                            state[i] = 1;
                            cur_cdn = shared_cdn;
                            break;
                        }
                    }
                }
                if (k == pieces || stop_ != 0 || fatal || disk_full) {
                    return;
                }
                const uint64_t off = k * kPieceSize;
                const uint64_t len = std::min<uint64_t>(kPieceSize, d.bytes - off);
                char range[64];
                std::snprintf(range, sizeof(range), "bytes=%llu-%llu",
                              static_cast<unsigned long long>(off),
                              static_cast<unsigned long long>(off + len - 1));

                uint64_t got   = 0;
                size_t   wused = 0;
                auto flush_wbuf = [&]() -> bool {
                    if (wused == 0) {
                        return true;
                    }
                    const uint64_t write_off = off + got - wused;
                    if (!pwrite_all(fd, wbuf.data(), wused, write_off, disk_full)) {
                        return false;
                    }
                    wused = 0;
                    return true;
                };
                auto sink = [&](const char * p, size_t n) -> bool {
                    if (stop_ != 0 || disk_full || got + n > len) {
                        return false;
                    }
                    size_t pos = 0;
                    while (pos < n) {
                        const size_t space = kWriteBufBytes - wused;
                        const size_t take  = std::min(space, n - pos);
                        std::memcpy(wbuf.data() + wused, p + pos, take);
                        wused += take;
                        got   += take;
                        pos   += take;
                        received += take;
                        session_bytes += take;
                        if (wused == kWriteBufBytes && !flush_wbuf()) {
                            return false;
                        }
                    }
                    return true;
                };

                int status = -1;
                std::string err;
                if (use_fast) {
                    const FastResponse r = cli.request(cur_cdn, range, sink, 25);
                    status = r.status;
                    err    = r.error;
                } else {
#ifndef PS5LM_HOST_TEST
                    const FetchResult r = https_get(cur_cdn, range, sink, h2_tmpl, 4u << 20);
                    status = r.status;
                    err    = r.error;
#endif
                }
                const bool flushed = flush_wbuf();

                if (flushed && got == len && status == 206) {
                    std::lock_guard<std::mutex> lock(mu);
                    state[k] = 2;
                    bits[k]  = '1';
                    failures = 0;
                    continue;
                }

                // Revert piece accounting cleanly before retrying.
                if (got > 0) {
                    received -= got;
                    if (session_bytes >= got) {
                        session_bytes -= got;
                    } else {
                        session_bytes = 0;
                    }
                }
                cli.close();

                std::lock_guard<std::mutex> lock(mu);
                state[k] = 0;
                if (stop_ != 0 || disk_full) {
                    return;
                }
                char text[220];
                std::snprintf(text, sizeof(text), "%s%s%s",
                              status > 0 ? ("HTTP " + std::to_string(status)).c_str() : "",
                              status > 0 && !err.empty() ? ", " : "", err.c_str());
                last_error = text;
                const int f = ++failures;
                std::printf("ps5lm-app: download %s: piece %zu stopped after %llu/%llu bytes: %s\n",
                            d.file.c_str(), k, static_cast<unsigned long long>(got),
                            static_cast<unsigned long long>(len), text);

                if ((status >= 400 && status < 500 && status != 403 && status != 408 && status != 410 && status != 429) ||
                    status == 200 || f > 20) {
                    fatal = true;
                    return;
                }
                // Abort fast engine early if zero bytes landed after 3 failures so fallback triggers quickly.
                if (use_fast && session_bytes == 0 && f >= 3) {
                    fatal = true;
                    return;
                }
                const int wait = std::min(60, 2 << std::min(f, 5));
                ++waiting;
                mu.unlock();
                if (status == 403 || status == 410) {
                    std::string rerr;
                    std::string fresh;
                    if (use_fast) {
                        FastHttpClient rr;
                        fresh = rr.resolve_url(url, nullptr, &rerr, 20);
                    } else {
#ifndef PS5LM_HOST_TEST
                        fresh = https_resolve_redirect(url, nullptr, &rerr);
#endif
                    }
                    if (!fresh.empty()) {
                        std::lock_guard<std::mutex> relock(mu);
                        shared_cdn = std::move(fresh);
                    }
                }
                for (int s = 0; s < wait * 4 && stop_ == 0; ++s) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                }
                mu.lock();
                --waiting;
            }
        };

        std::vector<pthread_t> tids;
        tids.reserve(static_cast<size_t>(n_workers));
        for (int i = 0; i < n_workers; ++i) {
            pthread_t t{};
            if (spawn_worker([&worker_fn, i] { worker_fn(i); }, &t)) {
                tids.push_back(t);
            }
        }
        if (tids.empty()) {
            return false;
        }

        auto window_t       = std::chrono::steady_clock::now();
        auto last_save_t    = window_t;
        uint64_t window_b   = received;
        auto save_checkpoint = [&]() {
            std::vector<char> copy;
            {
                std::lock_guard<std::mutex> lock(mu);
                copy = bits;
            }
            fsync(fd);
            write_pieces_atomic(pc_path, copy);
        };

        for (;;) {
            bool running = false;
            {
                std::lock_guard<std::mutex> lock(mu);
                size_t prefix = 0;
                while (prefix < pieces && state[prefix] == 2) {
                    ++prefix;
                }
                d.resume = std::min(d.bytes, prefix * kPieceSize);
                uint64_t completed_bytes = 0;
                for (size_t i = 0; i < pieces; ++i) {
                    if (state[i] == 2) {
                        const uint64_t off = i * kPieceSize;
                        completed_bytes += std::min<uint64_t>(kPieceSize, d.bytes - off);
                    } else {
                        running = true;
                    }
                }
                running   = running && !fatal && !disk_full;
                d.done    = std::max<uint64_t>(completed_bytes, std::min<uint64_t>(d.bytes, received.load()));
                d.attempt = failures;
                if (waiting > 0 && waiting >= static_cast<int>(tids.size())) {
                    d.state = DownloadState::retrying;
                    d.note  = "Connection lost (" + last_error + "); retrying, attempt " + std::to_string(static_cast<int>(failures));
                } else {
                    d.state = DownloadState::running;
                    d.note.clear();
                }
            }
            const auto now = std::chrono::steady_clock::now();
            const double s = std::chrono::duration<double>(now - window_t).count();
            if (s >= 2.0) {
                const uint64_t cur_b = d.done;
                d.mbps = (cur_b > window_b) ? (static_cast<double>(cur_b - window_b) / 1e6 / s) : 0.0;
                window_t = now;
                window_b = cur_b;
            }
            if (!running || stop_ != 0) {
                break;
            }
            const bool checkpoint = std::chrono::duration<double>(now - last_save_t).count() >= 5.0;
            if (checkpoint) {
                save_checkpoint();
                last_save_t = now;
            }
            publish(checkpoint);
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }

        for (pthread_t t : tids) {
            pthread_join(t, nullptr);
        }
        save_checkpoint();

        if (disk_full) {
            d.state = DownloadState::failed;
            d.note  = "Failed: storage is full";
            return false;
        }
        if (stop_ != 0) {
            return false;
        }
        if (fatal) {
            if (use_fast && session_bytes == 0) {
                std::printf("ps5lm-app: download %s: fast-tls made 0 bytes progress; falling back to libSceHttp2\n",
                            d.file.c_str());
                return false;
            }
            d.state = DownloadState::failed;
            d.note  = "Failed: " + last_error + "  \xC2\xB7  Cross tries again";
            return false;
        }
        return true;
    };

    bool ok = run_engine(true);
#ifndef PS5LM_HOST_TEST
    if (!ok && stop_ == 0 && d.state != DownloadState::failed) {
        ok = run_engine(false);
    }
#endif

    fsync(fd);
    close(fd);
    d.mbps = 0;

    if (!ok || stop_ != 0) {
        if (stop_ == 1) {
            d.state = DownloadState::paused;
            d.note  = "Paused";
        } else if (stop_ == 2) {
            d.state = DownloadState::paused;
            d.note.clear();
        } else if (d.state != DownloadState::failed) {
            d.state = DownloadState::failed;
            d.note  = "Failed: could not download  \xC2\xB7  Cross tries again";
        }
        publish(true);
        return false;
    }

    // Whole: verify SHA-256 checksum if provided.
    d.note = "Checking the SHA-256";
    publish(false);
    sha256_t h;
    sha256_init(&h);
    if (FILE * in = std::fopen(part.c_str(), "rb")) {
        std::vector<unsigned char> buf(8u << 20);
        for (size_t n; (n = std::fread(buf.data(), 1, buf.size(), in)) > 0;) {
            sha256_update(&h, buf.data(), n);
        }
        std::fclose(in);
    }
    unsigned char digest[32];
    sha256_final(&h, digest);
    char hex[65];
    for (int i = 0; i < 32; ++i) {
        std::snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    }
    if (!d.sha256.empty() && d.sha256 != hex) {
        unlink(part.c_str());
        unlink(pc_path.c_str());
        d.resume = d.done = 0;
        d.state  = DownloadState::failed;
        d.note   = "Failed: checksum mismatch; Cross downloads it again";
    } else if (std::rename(part.c_str(), to.c_str()) != 0) {
        d.state = DownloadState::failed;
        d.note  = "Failed: could not rename the file";
    } else {
        unlink(pc_path.c_str());
        d.state = DownloadState::done;
        d.done  = d.bytes;
        d.note  = "Saved to " + to;
    }
    std::printf("ps5lm-app: download %s/%s: %s\n", d.repo.c_str(), d.file.c_str(), d.note.c_str());
    publish(true);
    return d.state == DownloadState::done;
}

}  // namespace ps5lm
