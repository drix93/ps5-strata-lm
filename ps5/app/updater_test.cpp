// Host unit test for updater.cpp:
//   clang -O2 -I third_party/llama.cpp/vendor/hash -c third_party/llama.cpp/vendor/hash/sha256/sha256.c -o build/sha256.o
//   clang++ -std=c++20 -O2 -Wall -Wextra -pthread -DPS5LM_HOST_TEST \
//     -I third_party/llama.cpp/vendor -I third_party/llama.cpp/vendor/hash -I ps5/app \
//     ps5/app/fast_http.cpp ps5/app/updater.cpp ps5/app/updater_test.cpp build/sha256.o -o build/updater_test
// SPDX-License-Identifier: GPL-3.0-or-later
#include "updater.hpp"

#include <nlohmann/json.hpp>

extern "C" {
#include <sha256/sha256.h>
}

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace {

std::string sha256_of(const std::string & data) {
    unsigned char digest[SHA256_DIGEST_SIZE] = {};
    sha256_hash(digest, reinterpret_cast<const unsigned char *>(data.data()), data.size());
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(SHA256_DIGEST_SIZE * 2, '0');
    for (int i = 0; i < SHA256_DIGEST_SIZE; ++i) {
        out[static_cast<size_t>(i * 2)]     = kHex[(digest[i] >> 4) & 0x0F];
        out[static_cast<size_t>(i * 2 + 1)] = kHex[digest[i] & 0x0F];
    }
    return out;
}

std::string make_fake_fself(char fill, size_t len = 128) {
    std::string s(len, fill);
    s[0] = 0x4F;
    s[1] = 0x15;
    s[2] = 0x3D;
    s[3] = 0x1D;
    return s;
}

void write_file(const std::filesystem::path & p, const std::string & data) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string read_file(const std::filesystem::path & p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
    namespace fs = std::filesystem;

    // 1. SemVer & contentVersion parsing tests.
    {
        auto a = ps5lm::parse_semver("0.10.4");
        auto b = ps5lm::parse_semver("v0.10.5-ci");
        auto c = ps5lm::parse_semver("1.2.3");
        auto cv1 = ps5lm::parse_content_version("01.010.004");
        auto cv2 = ps5lm::parse_content_version("02.000.001");
        assert(a.valid && a.major == 0 && a.minor == 10 && a.patch == 4);
        assert(b.valid && b.major == 0 && b.minor == 10 && b.patch == 5);
        assert(c.valid && c.major == 1 && c.minor == 2 && c.patch == 3);
        assert(cv1.valid && cv1.major == 0 && cv1.minor == 10 && cv1.patch == 4);
        assert(cv2.valid && cv2.major == 1 && cv2.minor == 0 && cv2.patch == 1);
        assert(ps5lm::semver_newer(b, a));
        assert(!ps5lm::semver_newer(a, b));
        assert(!ps5lm::semver_newer(a, cv1));
        assert(ps5lm::semver_newer(cv2, c) == false);
        assert(ps5lm::semver_newer(c, cv2));
    }

    const fs::path tmp = fs::temp_directory_path() / "ps5lm_updater_test";
    fs::remove_all(tmp);

    // 2. Local ps5-drive detection + atomic install_now().
    {
        const fs::path staged  = tmp / "staged";
        const fs::path install = tmp / "install";
        const fs::path user_p  = tmp / "user" / "sce_sys" / "param.json";
        const std::string old_eboot = make_fake_fself('O');
        const std::string new_eboot = make_fake_fself('N');
        const std::string new_param = R"({"titleId":"PPSA99582","contentVersion":"01.010.005"})";

        write_file(install / "eboot.bin", old_eboot);
        write_file(install / "sce_sys" / "param.json", R"({"titleId":"PPSA99582","contentVersion":"01.010.004"})");
        write_file(staged / "eboot.bin", new_eboot);
        write_file(staged / "sce_sys" / "param.json", new_param);

        ps5lm::Updater up;
        ps5lm::UpdaterConfig cfg;
        cfg.current_version = "0.10.4";
        cfg.staged_dir      = staged.string();
        cfg.install_dir     = install.string();
        cfg.user_param_path = user_p.string();
        up.configure(cfg);

        auto v1 = up.check_now(true);
        assert(v1.available && v1.state == ps5lm::UpdateState::available);
        assert(v1.latest_version == "0.10.5" && v1.source == "ps5-drive");

        auto v2 = up.install_now();
        assert(v2.state == ps5lm::UpdateState::ready_restart);
        assert(read_file(install / "eboot.bin") == new_eboot);
        assert(read_file(install / "sce_sys" / "param.json") == new_param);
        assert(read_file(user_p) == new_param);
    }

    // 3. GitHub mock detection + download + SHA-256 verify + atomic install.
    {
        const fs::path install = tmp / "gh_install";
        const std::string orig_eboot = make_fake_fself('A');
        const std::string new_eboot  = make_fake_fself('B');
        const std::string new_param  = R"({"titleId":"PPSA99582","contentVersion":"01.010.006"})";
        write_file(install / "eboot.bin", orig_eboot);
        write_file(install / "sce_sys" / "param.json", R"({"titleId":"PPSA99582","contentVersion":"01.010.004"})");

        const nlohmann::json manifest = {
            { "version", "0.10.6" },
            { "notes", "Test release" },
            { "files", nlohmann::json::array({
                { { "path", "eboot.bin" }, { "asset", "eboot.bin" }, { "size", new_eboot.size() }, { "sha256", sha256_of(new_eboot) } },
                { { "path", "sce_sys/param.json" }, { "asset", "param.json" }, { "size", new_param.size() }, { "sha256", sha256_of(new_param) } },
            }) },
        };
        const nlohmann::json releases = nlohmann::json::array({
            {
                { "tag_name", "v0.10.6-ci" },
                { "assets", nlohmann::json::array({
                    { { "name", "update-manifest.json" }, { "browser_download_url", "mock://manifest" } },
                    { { "name", "eboot.bin" }, { "browser_download_url", "mock://eboot" } },
                    { { "name", "param.json" }, { "browser_download_url", "mock://param" } },
                }) },
            },
        });

        ps5lm::Updater up;
        ps5lm::UpdaterConfig cfg;
        cfg.current_version = "0.10.4";
        cfg.staged_dir      = (tmp / "nonexistent").string();
        cfg.install_dir     = install.string();
        cfg.user_param_path = (tmp / "gh_user_param.json").string();
        cfg.fetch_fn = [&](const std::string & url,
                           const std::function<bool(const char *, size_t)> & sink,
                           int64_t * len, std::string & err) {
            std::string body;
            if (url == cfg.releases_api_url) body = releases.dump();
            else if (url == "mock://manifest") body = manifest.dump();
            else if (url == "mock://eboot") body = new_eboot;
            else if (url == "mock://param") body = new_param;
            else { err = "not found"; return false; }
            if (len) *len = static_cast<int64_t>(body.size());
            return sink(body.data(), body.size());
        };
        up.configure(cfg);

        auto v1 = up.check_now(false);
        assert(v1.available && v1.source == "github" && v1.latest_version == "0.10.6");
        auto v2 = up.install_now();
        assert(v2.state == ps5lm::UpdateState::ready_restart);
        assert(read_file(install / "eboot.bin") == new_eboot);
        assert(read_file(install / "sce_sys" / "param.json") == new_param);
    }

    // 4. Reject corrupt SHA-256 and invalid fSELF magic without touching original eboot.bin.
    for (int mode = 0; mode < 2; ++mode) {
        const fs::path install = tmp / (mode == 0 ? "bad_sha" : "bad_magic");
        const std::string orig = make_fake_fself('K');
        const std::string bad_eboot = (mode == 0) ? make_fake_fself('X') : std::string(128, 'Z');
        const std::string expected_sha = (mode == 0) ? std::string(64, '0') : sha256_of(bad_eboot);
        write_file(install / "eboot.bin", orig);

        const nlohmann::json manifest = {
            { "version", "0.10.7" },
            { "files", nlohmann::json::array({
                { { "path", "eboot.bin" }, { "asset", "eboot.bin" }, { "size", bad_eboot.size() }, { "sha256", expected_sha } },
            }) },
        };
        const nlohmann::json releases = nlohmann::json::array({
            {
                { "tag_name", "v0.10.7-ci" },
                { "assets", nlohmann::json::array({
                    { { "name", "update-manifest.json" }, { "browser_download_url", "mock://manifest" } },
                    { { "name", "eboot.bin" }, { "browser_download_url", "mock://eboot" } },
                }) },
            },
        });

        ps5lm::Updater up;
        ps5lm::UpdaterConfig cfg;
        cfg.current_version = "0.10.4";
        cfg.staged_dir      = (tmp / "missing").string();
        cfg.install_dir     = install.string();
        cfg.fetch_fn = [&](const std::string & url,
                           const std::function<bool(const char *, size_t)> & sink,
                           int64_t *, std::string &) {
            const std::string body = (url == cfg.releases_api_url) ? releases.dump()
                                   : (url == "mock://manifest") ? manifest.dump()
                                                                : bad_eboot;
            return sink(body.data(), body.size());
        };
        up.configure(cfg);
        assert(up.check_now(false).available);
        auto res = up.install_now();
        assert(res.state == ps5lm::UpdateState::failed);
        assert(read_file(install / "eboot.bin") == orig);
    }

    // 5. Real FastHttpClient resumable Range download surviving mid-stream TCP drops + 302 redirect.
    {
        const fs::path install = tmp / "resume_install";
        const std::string orig_eboot = make_fake_fself('O', 96 * 1024);
        std::string new_eboot = make_fake_fself('R', 96 * 1024);
        for (size_t i = 4; i < new_eboot.size(); ++i) {
            new_eboot[i] = static_cast<char>('A' + (i % 26));
        }
        write_file(install / "eboot.bin", orig_eboot);

        const int lfd = socket(AF_INET, SOCK_STREAM, 0);
        assert(lfd >= 0);
        int yes = 1;
        setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        sockaddr_in sa = {};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sa.sin_port = 0;
        assert(bind(lfd, reinterpret_cast<sockaddr *>(&sa), sizeof(sa)) == 0);
        assert(listen(lfd, 8) == 0);
        socklen_t slen = sizeof(sa);
        assert(getsockname(lfd, reinterpret_cast<sockaddr *>(&sa), &slen) == 0);
        const int port = ntohs(sa.sin_port);
        const std::string base = "http://127.0.0.1:" + std::to_string(port);

        const nlohmann::json manifest = {
            { "version", "0.10.11" },
            { "notes", "Resume test" },
            { "files", nlohmann::json::array({
                { { "path", "eboot.bin" }, { "asset", "eboot.bin" }, { "size", new_eboot.size() }, { "sha256", sha256_of(new_eboot) } },
            }) },
        };
        const nlohmann::json releases = nlohmann::json::array({
            {
                { "tag_name", "v0.10.11-ci" },
                { "assets", nlohmann::json::array({
                    { { "name", "update-manifest.json" }, { "browser_download_url", base + "/manifest" } },
                    { { "name", "eboot.bin" }, { "browser_download_url", base + "/eboot-redir" } },
                }) },
            },
        });
        const std::string rel_body = releases.dump();
        const std::string man_body = manifest.dump();

        std::atomic<bool> stop{ false };
        std::atomic<int>  cdn_hits{ 0 };
        std::thread srv([&] {
            while (!stop.load()) {
                sockaddr_in ca = {};
                socklen_t clen = sizeof(ca);
                const int cfd = accept(lfd, reinterpret_cast<sockaddr *>(&ca), &clen);
                if (cfd < 0) {
                    break;
                }
                char reqbuf[4096];
                const ssize_t n = recv(cfd, reqbuf, sizeof(reqbuf) - 1, 0);
                if (n <= 0) {
                    close(cfd);
                    continue;
                }
                reqbuf[n] = '\0';
                const std::string req(reqbuf, static_cast<size_t>(n));
                auto send_all = [&](const std::string & s) {
                    size_t off = 0;
                    while (off < s.size()) {
                        const ssize_t w = send(cfd, s.data() + off, s.size() - off, 0);
                        if (w <= 0) break;
                        off += static_cast<size_t>(w);
                    }
                };
                if (req.rfind("GET /releases ", 0) == 0) {
                    send_all("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(rel_body.size()) +
                             "\r\nConnection: close\r\n\r\n" + rel_body);
                } else if (req.rfind("GET /manifest ", 0) == 0) {
                    send_all("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(man_body.size()) +
                             "\r\nConnection: close\r\n\r\n" + man_body);
                } else if (req.rfind("GET /eboot-redir ", 0) == 0) {
                    send_all("HTTP/1.1 302 Found\r\nLocation: " + base + "/eboot-cdn\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                } else if (req.rfind("GET /eboot-cdn ", 0) == 0) {
                    size_t start = 0, end = new_eboot.size() - 1;
                    const size_t rpos = req.find("Range: bytes=");
                    if (rpos != std::string::npos) {
                        const char * p = req.c_str() + rpos + 13;
                        start = static_cast<size_t>(std::strtoul(p, nullptr, 10));
                        const char * dash = std::strchr(p, '-');
                        if (dash && dash[1] != '\r' && dash[1] != '\n') {
                            end = static_cast<size_t>(std::strtoul(dash + 1, nullptr, 10));
                        }
                    }
                    end = std::min(end, new_eboot.size() - 1);
                    const size_t full_len = (end >= start) ? (end - start + 1) : 0;
                    std::string hdr = "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " +
                                      std::to_string(start) + "-" + std::to_string(end) + "/" +
                                      std::to_string(new_eboot.size()) + "\r\nContent-Length: " +
                                      std::to_string(full_len) + "\r\nConnection: close\r\n\r\n";
                    if (start == 0 && end == 0) {
                        // resolve_url() probe
                        send_all(hdr + new_eboot.substr(0, 1));
                    } else {
                        const int hit = cdn_hits.fetch_add(1);
                        if (hit < 2 && full_len > 20 * 1024) {
                            // Deliberately truncate mid-stream after 20 KiB on first two transfers.
                            send_all(hdr + new_eboot.substr(start, 20 * 1024));
                        } else {
                            send_all(hdr + new_eboot.substr(start, full_len));
                        }
                    }
                } else {
                    send_all("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                }
                close(cfd);
            }
        });

        ps5lm::Updater up;
        ps5lm::UpdaterConfig cfg;
        cfg.current_version  = "0.10.10";
        cfg.staged_dir       = (tmp / "missing_resume").string();
        cfg.install_dir      = install.string();
        cfg.releases_api_url = base + "/releases";
        // fetch_fn left null to exercise real FastHttpClient + resumable Range retry!
        up.configure(cfg);

        auto v1 = up.check_now(false);
        assert(v1.available && v1.source == "github" && v1.latest_version == "0.10.11");
        auto v2 = up.install_now();
        stop.store(true);
        shutdown(lfd, SHUT_RDWR);
        close(lfd);
        srv.join();

        assert(v2.state == ps5lm::UpdateState::ready_restart);
        assert(cdn_hits.load() >= 3);
        assert(read_file(install / "eboot.bin") == new_eboot);
    }

    fs::remove_all(tmp);
    std::puts("updater_test: ok");
    return 0;
}
