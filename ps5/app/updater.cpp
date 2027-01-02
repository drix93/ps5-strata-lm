// SPDX-License-Identifier: GPL-3.0-or-later
#include "updater.hpp"

#include "fast_http.hpp"
#ifndef PS5LM_HOST_TEST
#include "fetch.hpp"
#endif

#include <nlohmann/json.hpp>

extern "C" {
#include <sha256/sha256.h>
}

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

namespace ps5lm {

namespace {

constexpr uint32_t kFselfMagic = 0x1D3D154Fu;
#ifdef PS5LM_HOST_TEST
constexpr uint64_t kMinEbootBytes = 64;
#else
constexpr uint64_t kMinEbootBytes = 1024ull * 1024ull;
#endif
constexpr size_t kMaxMetaBytes = 512u * 1024u;

std::string to_lower_str(std::string s) {
    for (char & c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.erase(s.begin());
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    return s;
}

std::string hex_digest(const unsigned char digest[SHA256_DIGEST_SIZE]) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(SHA256_DIGEST_SIZE * 2, '0');
    for (int i = 0; i < SHA256_DIGEST_SIZE; ++i) {
        out[static_cast<size_t>(i * 2)]     = kHex[(digest[i] >> 4) & 0x0F];
        out[static_cast<size_t>(i * 2 + 1)] = kHex[digest[i] & 0x0F];
    }
    return out;
}

bool read_file_bytes(const std::string & path, std::string & out, size_t max_bytes = kMaxMetaBytes) {
    FILE * f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    out.clear();
    char buf[4096];
    while (out.size() < max_bytes) {
        const size_t want = std::min(sizeof(buf), max_bytes - out.size());
        const size_t got  = std::fread(buf, 1, want, f);
        if (got == 0) {
            break;
        }
        out.append(buf, got);
    }
    std::fclose(f);
    return !out.empty();
}

bool check_fself_header(const std::string & path, uint64_t & size_out) {
    struct stat st = {};
    if (stat(path.c_str(), &st) != 0 || st.st_size < static_cast<off_t>(kMinEbootBytes)) {
        return false;
    }
    FILE * f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    unsigned char hdr[4] = {};
    const size_t got = std::fread(hdr, 1, 4, f);
    std::fclose(f);
    if (got != 4) {
        return false;
    }
    const uint32_t magic = static_cast<uint32_t>(hdr[0]) |
                           (static_cast<uint32_t>(hdr[1]) << 8) |
                           (static_cast<uint32_t>(hdr[2]) << 16) |
                           (static_cast<uint32_t>(hdr[3]) << 24);
    size_out = static_cast<uint64_t>(st.st_size);
    return magic == kFselfMagic;
}

bool compute_file_sha256(const std::string & path, std::string & out_hex, uint64_t & out_size) {
    FILE * f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    sha256_t ctx;
    sha256_init(&ctx);
    std::vector<unsigned char> buf(256u * 1024u);
    uint64_t total = 0;
    for (;;) {
        const size_t got = std::fread(buf.data(), 1, buf.size(), f);
        if (got == 0) {
            break;
        }
        sha256_update(&ctx, buf.data(), got);
        total += got;
    }
    const bool err = std::ferror(f) != 0;
    std::fclose(f);
    if (err) {
        return false;
    }
    unsigned char digest[SHA256_DIGEST_SIZE] = {};
    sha256_final(&ctx, digest);
    out_hex  = hex_digest(digest);
    out_size = total;
    return true;
}

std::string resolve_install_dir(const UpdaterConfig & cfg) {
    if (!cfg.install_dir.empty()) {
        return cfg.install_dir;
    }
    const std::string lnk_path = "/user/app/" + cfg.title_id + "/mount.lnk";
    std::string lnk;
    if (read_file_bytes(lnk_path, lnk, 1024)) {
        lnk = trim(lnk);
        if (!lnk.empty() && lnk[0] == '/') {
            return lnk;
        }
    }
    return "/data/homebrew/" + cfg.title_id;
}

std::string resolve_user_param(const UpdaterConfig & cfg) {
    if (!cfg.user_param_path.empty()) {
        return cfg.user_param_path;
    }
    return "/user/app/" + cfg.title_id + "/sce_sys/param.json";
}

void ensure_parent_dir(const std::string & path) {
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0) {
        return;
    }
    const std::string dir = path.substr(0, slash);
    std::string cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if (dir[i] == '/' && cur.size() > 1) {
            mkdir(cur.c_str(), 0777);
        }
    }
    mkdir(dir.c_str(), 0777);
}

std::string version_string(const SemVer & v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%d.%d.%d", v.major, v.minor, v.patch);
    return buf;
}

std::string join_redirect(const std::string & base, const std::string & location) {
    if (location.rfind("http://", 0) == 0 || location.rfind("https://", 0) == 0) {
        return location;
    }
    const FastUrl u = parse_fast_url(base);
    if (!u.valid) {
        return location;
    }
    const bool def_port = (u.scheme == "https" && u.port == 443) || (u.scheme == "http" && u.port == 80);
    const std::string origin = u.scheme + "://" + u.host + (def_port ? std::string() : (":" + std::to_string(u.port)));
    if (!location.empty() && location[0] == '/') {
        return origin + location;
    }
    const size_t slash = u.path.rfind('/');
    const std::string dir = (slash == std::string::npos) ? "/" : u.path.substr(0, slash + 1);
    return origin + dir + location;
}

void retry_sleep(int attempt) {
#ifdef PS5LM_HOST_TEST
    (void) attempt;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
#else
    std::this_thread::sleep_for(std::chrono::seconds(std::min(5, std::max(1, attempt))));
#endif
}

bool default_fetch(const UpdaterConfig & cfg, const std::string & url,
                   const std::function<bool(const char *, size_t)> & sink,
                   int64_t * content_length, std::string & err) {
    if (cfg.fetch_fn) {
        return cfg.fetch_fn(url, sink, content_length, err);
    }
    FastHttpClient cli;
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::string cur = url;
        FastResponse r;
        for (int hop = 0; hop < 8; ++hop) {
            r = cli.request(cur, "", sink, 25);
            if (r.status >= 300 && r.status < 400 && !r.location.empty()) {
                cur = join_redirect(cur, r.location);
                continue;
            }
            break;
        }
        if (content_length) {
            *content_length = r.total_length >= 0 ? r.total_length : r.content_length;
        }
        if (r.status >= 200 && r.status < 300 && r.error.empty()) {
            return true;
        }
        if (!r.error.empty()) {
            err = r.error;
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "HTTP %d", r.status);
            err = buf;
        }
        if (r.bytes > 0) {
            // Cannot safely rewind an arbitrary streaming sink once bytes were emitted.
            break;
        }
        if (attempt + 1 < 3) {
            cli.close();
            retry_sleep(attempt + 1);
        }
    }
#ifndef PS5LM_HOST_TEST
    const FetchResult r = https_get(url, "", sink);
    if (content_length) {
        *content_length = r.length;
    }
    if (r.status >= 200 && r.status < 300 && r.error.empty()) {
        return true;
    }
    if (!r.error.empty()) {
        err = r.error;
    } else {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "HTTP %d", r.status);
        err = buf;
    }
#endif
    return false;
}

bool fetch_to_string(const UpdaterConfig & cfg, const std::string & url, std::string & out, std::string & err) {
    if (cfg.fetch_fn) {
        out.clear();
        return cfg.fetch_fn(
            url,
            [&](const char * data, size_t n) {
                if (out.size() + n > kMaxMetaBytes) {
                    return false;
                }
                out.append(data, n);
                return true;
            },
            nullptr, err);
    }
    FastHttpClient cli;
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::string cur = url;
        FastResponse r;
        for (int hop = 0; hop < 8; ++hop) {
            out.clear();
            r = cli.request(
                cur, "",
                [&](const char * data, size_t n) {
                    if (out.size() + n > kMaxMetaBytes) {
                        return false;
                    }
                    out.append(data, n);
                    return true;
                },
                25);
            if (r.status >= 300 && r.status < 400 && !r.location.empty()) {
                cur = join_redirect(cur, r.location);
                continue;
            }
            break;
        }
        if (r.status >= 200 && r.status < 300 && r.error.empty()) {
            return true;
        }
        if (!r.error.empty()) {
            err = r.error;
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "HTTP %d", r.status);
            err = buf;
        }
        if (attempt + 1 < 3) {
            cli.close();
            retry_sleep(attempt + 1);
        }
    }
#ifndef PS5LM_HOST_TEST
    out.clear();
    const FetchResult r = https_get(url, "", [&](const char * data, size_t n) {
        if (out.size() + n > kMaxMetaBytes) {
            return false;
        }
        out.append(data, n);
        return true;
    });
    if (r.status >= 200 && r.status < 300 && r.error.empty()) {
        return true;
    }
    if (!r.error.empty()) {
        err = r.error;
    } else {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "HTTP %d", r.status);
        err = buf;
    }
#endif
    return false;
}

bool download_file_resumable(const std::string & src_url, uint64_t expected_size,
                             const std::string & rel_path,
                             const std::function<bool(const char *, size_t)> & sink,
                             const std::function<void(const std::string &)> & on_status,
                             std::string & err) {
    constexpr uint64_t kSegmentBytes = 4u * 1024u * 1024u;
    constexpr int      kMaxRetries   = 10;

    FastHttpClient cli;
    std::string    cdn_url;
    int64_t        resolved_len = -1;
    for (int i = 0; i < 3 && cdn_url.empty(); ++i) {
        cdn_url = cli.resolve_url(src_url, &resolved_len, &err, 25);
        if (cdn_url.empty() && i + 1 < 3) {
            cli.close();
            retry_sleep(i + 1);
        }
    }
    if (cdn_url.empty()) {
        cdn_url = src_url;
    }

    uint64_t target_size = (expected_size > 0)
        ? expected_size
        : (resolved_len > 0 ? static_cast<uint64_t>(resolved_len) : 0);

    uint64_t    written = 0;
    int         consecutive_errors = 0;
    std::string seg;
    seg.reserve(std::min<size_t>(static_cast<size_t>(kSegmentBytes), 4u * 1024u * 1024u));

    for (;;) {
        if (target_size > 0 && written >= target_size) {
            return true;
        }
        char range_hdr[80];
        if (target_size > 0) {
            const uint64_t end = std::min<uint64_t>(target_size - 1, written + kSegmentBytes - 1);
            std::snprintf(range_hdr, sizeof(range_hdr), "bytes=%llu-%llu",
                          static_cast<unsigned long long>(written),
                          static_cast<unsigned long long>(end));
        } else {
            std::snprintf(range_hdr, sizeof(range_hdr), "bytes=%llu-%llu",
                          static_cast<unsigned long long>(written),
                          static_cast<unsigned long long>(written + kSegmentBytes - 1));
        }

        seg.clear();
        const FastResponse r = cli.request(
            cdn_url, range_hdr,
            [&](const char * data, size_t n) {
                seg.append(data, n);
                return true;
            },
            30);

        if (r.status >= 300 && r.status < 400 && !r.location.empty()) {
            cdn_url = join_redirect(cdn_url, r.location);
            continue;
        }

        if (r.total_length > 0 && target_size == 0) {
            target_size = static_cast<uint64_t>(r.total_length);
        }

        if (r.status == 206) {
            if (!seg.empty()) {
                if (!sink(seg.data(), seg.size())) {
                    err = "write error";
                    return false;
                }
                written += seg.size();
                consecutive_errors = 0;
                if (target_size > 0 && written >= target_size) {
                    return true;
                }
                continue;
            }
            err = r.error.empty() ? "empty 206 response" : r.error;
        } else if (r.status == 200) {
            if (written == 0) {
                if (!seg.empty()) {
                    if (!sink(seg.data(), seg.size())) {
                        err = "write error";
                        return false;
                    }
                    written += seg.size();
                    consecutive_errors = 0;
                }
                if (r.error.empty() &&
                    (r.content_length < 0 || written >= static_cast<uint64_t>(r.content_length)) &&
                    (target_size == 0 || written >= target_size)) {
                    return true;
                }
            } else if (seg.size() > written) {
                const size_t tail = seg.size() - static_cast<size_t>(written);
                if (!sink(seg.data() + written, tail)) {
                    err = "write error";
                    return false;
                }
                written += tail;
                consecutive_errors = 0;
                if (r.error.empty() &&
                    (r.content_length < 0 || written >= static_cast<uint64_t>(r.content_length)) &&
                    (target_size == 0 || written >= target_size)) {
                    return true;
                }
            }
            if (!r.error.empty()) {
                err = r.error;
            } else if (target_size > 0 && written < target_size) {
                err = "truncated 200 response";
            } else {
                return true;
            }
        } else if (r.status == 416) {
            if (target_size > 0 && written >= target_size) {
                return true;
            }
            char buf[64];
            std::snprintf(buf, sizeof(buf), "HTTP 416 at offset %llu", static_cast<unsigned long long>(written));
            err = buf;
            return false;
        } else {
            if (!r.error.empty()) {
                err = r.error;
            } else {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "HTTP %d", r.status);
                err = buf;
            }
        }

        if (++consecutive_errors > kMaxRetries) {
            break;
        }
        if (on_status) {
            on_status("Downloading " + rel_path + " (retry " + std::to_string(consecutive_errors) + ")...");
        }
        cli.close();
        if (r.status == 403 || r.status == 410 || consecutive_errors >= 2) {
            std::string rerr;
            int64_t     new_len = -1;
            const std::string refreshed = cli.resolve_url(src_url, &new_len, &rerr, 25);
            if (!refreshed.empty()) {
                cdn_url = refreshed;
                if (new_len > 0 && target_size == 0) {
                    target_size = static_cast<uint64_t>(new_len);
                }
            }
        }
        retry_sleep(consecutive_errors);
    }

#ifndef PS5LM_HOST_TEST
    if (written == 0) {
        const FetchResult fr = https_get(src_url, "", sink);
        if (fr.status >= 200 && fr.status < 300 && fr.error.empty()) {
            return true;
        }
        if (!fr.error.empty()) {
            err = fr.error;
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "HTTP %d", fr.status);
            err = buf;
        }
    }
#endif
    return false;
}

bool copy_file_raw(const std::string & src, const std::string & dst) {
    FILE * in = std::fopen(src.c_str(), "rb");
    if (!in) {
        return false;
    }
    ensure_parent_dir(dst);
    const std::string tmp = dst + ".new";
    FILE * out = std::fopen(tmp.c_str(), "wb");
    if (!out) {
        std::fclose(in);
        return false;
    }
    std::vector<char> buf(64u * 1024u);
    bool ok = true;
    for (;;) {
        const size_t got = std::fread(buf.data(), 1, buf.size(), in);
        if (got == 0) {
            break;
        }
        if (std::fwrite(buf.data(), 1, got, out) != got) {
            ok = false;
            break;
        }
    }
    ok = ok && !std::ferror(in) && std::fflush(out) == 0 && fsync(fileno(out)) == 0;
    std::fclose(in);
    std::fclose(out);
    if (!ok) {
        std::remove(tmp.c_str());
        return false;
    }
    if (std::rename(tmp.c_str(), dst.c_str()) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

}  // namespace

SemVer parse_semver(const std::string & raw) {
    SemVer v;
    size_t i = 0;
    while (i < raw.size() && std::isspace(static_cast<unsigned char>(raw[i]))) {
        ++i;
    }
    if (i < raw.size() && (raw[i] == 'v' || raw[i] == 'V')) {
        ++i;
    }
    auto read_num = [&](int & out) {
        if (i >= raw.size() || !std::isdigit(static_cast<unsigned char>(raw[i]))) {
            return false;
        }
        int val = 0;
        while (i < raw.size() && std::isdigit(static_cast<unsigned char>(raw[i]))) {
            val = val * 10 + (raw[i] - '0');
            ++i;
        }
        out = val;
        return true;
    };
    if (!read_num(v.major)) return {};
    if (i >= raw.size() || raw[i++] != '.') return {};
    if (!read_num(v.minor)) return {};
    if (i >= raw.size() || raw[i++] != '.') return {};
    if (!read_num(v.patch)) return {};
    v.valid = true;
    return v;
}

SemVer parse_content_version(const std::string & cv) {
    const SemVer raw = parse_semver(cv);
    if (!raw.valid || raw.major < 1) {
        return {};
    }
    return { raw.major - 1, raw.minor, raw.patch, true };
}

bool semver_newer(const SemVer & cand, const SemVer & cur) {
    if (!cand.valid || !cur.valid) {
        return false;
    }
    if (cand.major != cur.major) return cand.major > cur.major;
    if (cand.minor != cur.minor) return cand.minor > cur.minor;
    return cand.patch > cur.patch;
}

void Updater::configure(UpdaterConfig cfg) {
    std::lock_guard<std::mutex> lock(mu_);
    cfg_                  = std::move(cfg);
    view_.current_version = cfg_.current_version;
}

UpdateView Updater::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return view_;
}

void Updater::set_status(UpdateState st, const std::string & status, const std::string & err, float progress) {
    std::lock_guard<std::mutex> lock(mu_);
    view_.state  = st;
    view_.status = status;
    view_.error  = err;
    if (progress >= 0.0f) {
        view_.progress = std::clamp(progress, 0.0f, 1.0f);
    }
}

Updater::Candidate Updater::check_local_locked(const UpdaterConfig & cfg) {
    Candidate c;
    if (cfg.staged_dir.empty()) {
        return c;
    }
    const std::string param_path = cfg.staged_dir + "/sce_sys/param.json";
    const std::string eboot_path = cfg.staged_dir + "/eboot.bin";
    std::string param_raw;
    if (!read_file_bytes(param_path, param_raw, 65536)) {
        return c;
    }
    const nlohmann::json j = nlohmann::json::parse(param_raw, nullptr, false);
    if (!j.is_object() || !j.contains("contentVersion") || !j["contentVersion"].is_string()) {
        return c;
    }
    const SemVer ver = parse_content_version(j["contentVersion"].get<std::string>());
    if (!ver.valid) {
        return c;
    }
    uint64_t eboot_size = 0;
    if (!check_fself_header(eboot_path, eboot_size)) {
        return c;
    }
    struct stat pst = {};
    if (stat(param_path.c_str(), &pst) != 0) {
        return c;
    }
    c.valid       = true;
    c.ver         = ver;
    c.version_str = version_string(ver);
    c.source      = "ps5-drive";
    c.tag         = "v" + c.version_str;
    c.notes       = "Staged locally in " + cfg.staged_dir;
    c.files       = {
        { "eboot.bin", "", eboot_path, eboot_size, "", true },
        { "sce_sys/param.json", "", param_path, static_cast<uint64_t>(pst.st_size), "", false },
    };
    return c;
}

Updater::Candidate Updater::check_github_locked(const UpdaterConfig & cfg, std::string & err_out) {
    Candidate best;
    if (cfg.releases_api_url.empty()) {
        return best;
    }
    std::string body;
    if (!fetch_to_string(cfg, cfg.releases_api_url, body, err_out)) {
        return best;
    }
    const nlohmann::json arr = nlohmann::json::parse(body, nullptr, false);
    if (!arr.is_array()) {
        err_out = "invalid GitHub releases JSON";
        return best;
    }

    for (const auto & rel : arr) {
        if (!rel.is_object() || !rel.contains("tag_name") || !rel["tag_name"].is_string() ||
            !rel.contains("assets") || !rel["assets"].is_array()) {
            continue;
        }
        const std::string tag = rel["tag_name"].get<std::string>();
        const SemVer ver = parse_semver(tag);
        if (!ver.valid || (best.valid && !semver_newer(ver, best.ver))) {
            continue;
        }
        std::string manifest_url;
        for (const auto & a : rel["assets"]) {
            if (!a.is_object() || !a.contains("name") || !a.contains("browser_download_url")) {
                continue;
            }
            if (a["name"].get<std::string>() == "update-manifest.json") {
                manifest_url = a["browser_download_url"].get<std::string>();
                break;
            }
        }
        if (manifest_url.empty()) {
            continue;
        }
        std::string mraw;
        std::string merr;
        if (!fetch_to_string(cfg, manifest_url, mraw, merr)) {
            err_out = merr;
            continue;
        }
        const nlohmann::json m = nlohmann::json::parse(mraw, nullptr, false);
        if (!m.is_object() || !m.contains("files") || !m["files"].is_array()) {
            continue;
        }
        std::vector<PendingFile> files;
        bool complete = true;
        for (const auto & fe : m["files"]) {
            if (!fe.is_object() || !fe.contains("path") || !fe.contains("asset") || !fe.contains("sha256")) {
                complete = false;
                break;
            }
            const std::string rel_path = fe["path"].get<std::string>();
            const std::string asset_nm = fe["asset"].get<std::string>();
            std::string dl_url;
            for (const auto & a : rel["assets"]) {
                if (a.is_object() && a.contains("name") && a.contains("browser_download_url") &&
                    a["name"].get<std::string>() == asset_nm) {
                    dl_url = a["browser_download_url"].get<std::string>();
                    break;
                }
            }
            if (dl_url.empty()) {
                complete = false;
                break;
            }
            PendingFile pf;
            pf.rel_path        = rel_path;
            pf.src_url         = dl_url;
            pf.expected_size   = fe.value("size", static_cast<uint64_t>(0));
            pf.expected_sha256 = to_lower_str(fe["sha256"].get<std::string>());
            pf.is_eboot        = (rel_path == "eboot.bin");
            files.push_back(std::move(pf));
        }
        if (!complete || files.empty()) {
            continue;
        }
        const SemVer mver = m.contains("version") && m["version"].is_string()
            ? parse_semver(m["version"].get<std::string>())
            : ver;
        const SemVer use_ver = mver.valid ? mver : ver;
        if (!best.valid || semver_newer(use_ver, best.ver)) {
            best.valid       = true;
            best.ver         = use_ver;
            best.version_str = version_string(use_ver);
            best.source      = "github";
            best.tag         = tag;
            best.notes       = m.value("notes", rel.value("name", std::string()));
            best.files       = std::move(files);
        }
    }
    return best;
}

UpdateView Updater::check_now(bool local_only) {
    UpdaterConfig cfg;
    Candidate     prev_cand;
    bool          prev_avail = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        cfg                   = cfg_;
        prev_cand             = cand_;
        prev_avail            = view_.available;
        view_.current_version = cfg_.current_version;
        if (!local_only) {
            view_.state  = UpdateState::checking;
            view_.status = "Checking ps5-drive and GitHub Releases...";
            view_.error.clear();
        }
    }

    const SemVer cur = parse_semver(cfg.current_version);
    const Candidate local = check_local_locked(cfg);
    Candidate remote;
    std::string gh_err;
    if (!local_only) {
        remote = check_github_locked(cfg, gh_err);
    }

    Candidate winner;
    if (local.valid && remote.valid) {
        // Prefer local staged copy on a version tie (instant offline update).
        winner = semver_newer(remote.ver, local.ver) ? remote : local;
    } else if (local.valid) {
        winner = local;
    } else if (remote.valid) {
        winner = remote;
    }

    std::lock_guard<std::mutex> lock(mu_);
    // When running a periodic local-only poll, do not erase an already-discovered
    // GitHub update that is strictly newer than what is staged locally.
    if (local_only && prev_avail && prev_cand.valid && prev_cand.source == "github") {
        if (!winner.valid || semver_newer(prev_cand.ver, winner.ver)) {
            return view_;
        }
    }

    if (!local_only) {
        view_.checked = true;
    }
    if (winner.valid && semver_newer(winner.ver, cur)) {
        cand_                = winner;
        view_.state          = UpdateState::available;
        view_.available      = true;
        view_.checked        = true;
        view_.latest_version = winner.version_str;
        view_.source         = winner.source;
        view_.tag            = winner.tag;
        view_.notes          = winner.notes;
        view_.error.clear();
        view_.progress       = 0.0f;
        view_.status         = "v" + winner.version_str + " available (" + winner.source + ")";
    } else if (!local_only) {
        cand_                = {};
        view_.available      = false;
        view_.latest_version = winner.valid ? winner.version_str : cfg.current_version;
        view_.source.clear();
        view_.tag.clear();
        view_.notes.clear();
        view_.progress       = 0.0f;
        if (!gh_err.empty() && !local.valid) {
            view_.state  = UpdateState::idle;
            view_.error  = gh_err;
            view_.status = "Up to date locally (GitHub unreachable)";
        } else {
            view_.state  = UpdateState::idle;
            view_.error.clear();
            view_.status = "Up to date (v" + cfg.current_version + ")";
        }
    }
    return view_;
}

UpdateView Updater::install_now() {
    UpdaterConfig cfg;
    Candidate     cand;
    {
        std::lock_guard<std::mutex> lock(mu_);
        cfg  = cfg_;
        cand = cand_;
        if (!view_.available || !cand_.valid || cand_.files.empty()) {
            view_.state  = UpdateState::failed;
            view_.error  = "no update available";
            view_.status = "No update staged";
            return view_;
        }
    }

    const std::string install_dir = resolve_install_dir(cfg);
    const std::string user_param  = resolve_user_param(cfg);

    // Probe write access before downloading anything.
    const std::string probe = install_dir + "/.update-probe";
    FILE * pf = std::fopen(probe.c_str(), "wb");
    if (!pf) {
        set_status(UpdateState::failed, "Install folder is not writable",
                   install_dir + ": " + std::strerror(errno), 0.0f);
        return snapshot();
    }
    std::fclose(pf);
    std::remove(probe.c_str());

    uint64_t total_expected = 0;
    for (const auto & f : cand.files) {
        total_expected += f.expected_size;
    }

    std::vector<std::pair<std::string, std::string>> staged_pairs;  // (tmp, dst)
    auto cleanup_tmps = [&] {
        for (const auto & pr : staged_pairs) {
            std::remove(pr.first.c_str());
        }
    };

    uint64_t done_global = 0;
    for (const auto & f : cand.files) {
        const std::string dst = install_dir + "/" + f.rel_path;
        const std::string tmp = dst + ".new";
        ensure_parent_dir(dst);
        staged_pairs.emplace_back(tmp, dst);

        std::string expected_sha = f.expected_sha256;
        if (!f.src_local.empty()) {
            set_status(UpdateState::verifying, "Hashing staged " + f.rel_path + "...", "",
                       total_expected ? static_cast<float>(done_global) / static_cast<float>(total_expected) : 0.1f);
            uint64_t src_sz = 0;
            if (!compute_file_sha256(f.src_local, expected_sha, src_sz)) {
                cleanup_tmps();
                set_status(UpdateState::failed, "Failed reading staged file", f.src_local, 0.0f);
                return snapshot();
            }
        }

        set_status(UpdateState::downloading,
                   (f.src_local.empty() ? "Downloading " : "Copying ") + f.rel_path + "...", "",
                   total_expected ? static_cast<float>(done_global) / static_cast<float>(total_expected) : 0.1f);

        FILE * out = std::fopen(tmp.c_str(), "wb");
        if (!out) {
            cleanup_tmps();
            set_status(UpdateState::failed, "Failed creating temp file", tmp + ": " + std::strerror(errno), 0.0f);
            return snapshot();
        }

        sha256_t sha;
        sha256_init(&sha);
        uint64_t written = 0;
        bool write_ok = true;

        auto sink = [&](const char * data, size_t n) -> bool {
            if (std::fwrite(data, 1, n, out) != n) {
                write_ok = false;
                return false;
            }
            sha256_update(&sha, reinterpret_cast<const unsigned char *>(data), n);
            written     += n;
            done_global += n;
            if (total_expected > 0) {
                set_status(UpdateState::downloading,
                           (f.src_local.empty() ? "Downloading " : "Copying ") + f.rel_path + "...", "",
                           static_cast<float>(std::min<uint64_t>(done_global, total_expected)) /
                               static_cast<float>(total_expected) * 0.9f);
            }
            return true;
        };

        std::string ferr;
        bool fetch_ok = false;
        if (!f.src_local.empty()) {
            FILE * in = std::fopen(f.src_local.c_str(), "rb");
            if (!in) {
                ferr = std::strerror(errno);
            } else {
                std::vector<char> buf(256u * 1024u);
                fetch_ok = true;
                for (;;) {
                    const size_t got = std::fread(buf.data(), 1, buf.size(), in);
                    if (got == 0) {
                        break;
                    }
                    if (!sink(buf.data(), got)) {
                        fetch_ok = false;
                        break;
                    }
                }
                if (std::ferror(in)) {
                    fetch_ok = false;
                    ferr = "read error";
                }
                std::fclose(in);
            }
        } else if (cfg.fetch_fn) {
            fetch_ok = default_fetch(cfg, f.src_url, sink, nullptr, ferr);
        } else {
            fetch_ok = download_file_resumable(
                f.src_url, f.expected_size, f.rel_path, sink,
                [&](const std::string & msg) {
                    const float p = total_expected > 0
                        ? static_cast<float>(std::min<uint64_t>(done_global, total_expected)) /
                              static_cast<float>(total_expected) * 0.9f
                        : 0.1f;
                    set_status(UpdateState::downloading, msg, "", p);
                },
                ferr);
        }

        const bool flush_ok = write_ok && std::fflush(out) == 0 && fsync(fileno(out)) == 0;
        std::fclose(out);
        if (!fetch_ok || !flush_ok) {
            cleanup_tmps();
            set_status(UpdateState::failed, "Update transfer failed",
                       ferr.empty() ? std::string("write/fsync error") : ferr, 0.0f);
            return snapshot();
        }

        set_status(UpdateState::verifying, "Verifying " + f.rel_path + "...", "", 0.92f);

        unsigned char digest[SHA256_DIGEST_SIZE] = {};
        sha256_final(&sha, digest);
        const std::string actual_sha = hex_digest(digest);
        if (!expected_sha.empty() && actual_sha != expected_sha) {
            cleanup_tmps();
            set_status(UpdateState::failed, "SHA-256 mismatch on " + f.rel_path,
                       "expected " + expected_sha.substr(0, 12) + " got " + actual_sha.substr(0, 12), 0.0f);
            return snapshot();
        }

        if (f.is_eboot) {
            uint64_t check_sz = 0;
            if (!check_fself_header(tmp, check_sz)) {
                cleanup_tmps();
                set_status(UpdateState::failed, "Invalid fSELF header on eboot.bin",
                           "bad magic or truncated binary", 0.0f);
                return snapshot();
            }
        }
    }

    set_status(UpdateState::applying, "Applying update in-place...", "", 0.96f);
    for (const auto & pr : staged_pairs) {
        if (std::rename(pr.first.c_str(), pr.second.c_str()) != 0) {
            const int err = errno;
            cleanup_tmps();
            set_status(UpdateState::failed, "Atomic rename failed",
                       pr.second + ": " + std::strerror(err), 0.0f);
            return snapshot();
        }
    }

    // Best-effort sync of /user/app/<titleId>/sce_sys/param.json (non-fatal if read-only).
    const std::string installed_param = install_dir + "/sce_sys/param.json";
    if (!user_param.empty() && user_param != installed_param) {
        (void) copy_file_raw(installed_param, user_param);
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        view_.state     = UpdateState::ready_restart;
        view_.progress  = 1.0f;
        view_.error.clear();
        view_.status    = "Updated to v" + cand.version_str + " — restarting...";
    }
    return snapshot();
}

void Updater::check_async(bool local_only) {
    if (busy_.exchange(true)) {
        return;
    }
    std::thread([this, local_only] {
        check_now(local_only);
        busy_.store(false);
    }).detach();
}

void Updater::install_async() {
    if (busy_.exchange(true)) {
        return;
    }
    std::thread([this] {
        install_now();
        busy_.store(false);
    }).detach();
}

}  // namespace ps5lm
