// Host unit test for fast_http.cpp and parse_hf_tree_ggufs() in market.cpp:
//   clang++ -std=c++20 -O2 -Wall -Wextra -pthread -DPS5LM_HOST_TEST \
//     -I third_party/llama.cpp/vendor -I third_party/llama.cpp/vendor/hash -I ps5/app \
//     ps5/app/fast_http.cpp ps5/app/model_plan.cpp ps5/app/market.cpp ps5/app/fast_http_test.cpp sha256.o \
//     -o fast_http_test
// SPDX-License-Identifier: GPL-3.0-or-later
#include "fast_http.hpp"
#include "market.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

void test_url_helpers() {
    const auto u1 = ps5lm::parse_fast_url("https://huggingface.co/unsloth/Qwen4-35B-A3B-GGUF/resolve/main/file.gguf");
    assert(u1.valid && u1.scheme == "https" && u1.host == "huggingface.co" && u1.port == 443);
    assert(u1.path == "/unsloth/Qwen4-35B-A3B-GGUF/resolve/main/file.gguf");

    const auto u2 = ps5lm::parse_fast_url("http://127.0.0.1:18080/blob?x=1");
    assert(u2.valid && u2.scheme == "http" && u2.host == "127.0.0.1" && u2.port == 18080 && u2.path == "/blob?x=1");

    assert(!ps5lm::parse_fast_url("ftp://example.com/a").valid);
    assert(!ps5lm::parse_fast_url("not-a-url").valid);

    assert(ps5lm::url_encode_path("UD-IQ2_XS/my model+1.gguf") == "UD-IQ2_XS/my%20model%2B1.gguf");
}

void test_hf_tree_parser() {
    // Representative recursive HF tree fixture (mirrors unsloth/Qwen4-35B-A3B-GGUF).
    const std::string json = R"JSON([
      {"type":"directory","path":"UD-IQ2_XS"},
      {"type":"file","path":"mmproj-F16.gguf","size":900000000,"lfs":{"oid":"aaa","size":900000000}},
      {"type":"file","path":"MTP/mtp-Qwen4-35B-A3B-Q4_K.gguf","size":1500000000,"lfs":{"oid":"bbb","size":1500000000}},
      {"type":"file","path":"MTP/dflash-Qwen4-35B-A3B-Q4_K_M.gguf","size":220000000},
      {"type":"file","path":"UD-IQ2_XS/Qwen4-35B-A3B-UD-IQ2_XS-00002-of-00002.gguf","size":11520258240,"lfs":{"oid":"ccc","size":11520258240}},
      {"type":"file","path":"UD-IQ2_XS/Qwen4-35B-A3B-UD-IQ2_XS-00001-of-00002.gguf","size":12990000000,"lfs":{"oid":"ddd","size":12990000000}},
      {"type":"file","path":"BF16/Qwen4-35B-A3B-BF16-00001-of-00003.gguf","size":36000000000,"lfs":{"oid":"e1","size":36000000000}},
      {"type":"file","path":"BF16/Qwen4-35B-A3B-BF16-00002-of-00003.gguf","size":35000000000,"lfs":{"oid":"e2","size":35000000000}},
      {"type":"file","path":"BF16/Qwen4-35B-A3B-BF16-00003-of-00003.gguf","size":40000000000,"lfs":{"oid":"e3","size":40000000000}},
      {"type":"file","path":"UD-IQ1_S/Qwen4-35B-A3B-UD-IQ1_S.gguf","size":10370000000,"lfs":{"oid":"fff","size":10370000000}},
      {"type":"file","path":"README.md","size":12345}
    ])JSON";

    const auto files = ps5lm::parse_hf_tree_ggufs(json);
    assert(files.size() == 3);

    // Sorted ascending by total_bytes:
    // [0] UD-IQ1_S (single, ~9.66 GiB, pending header check fits=-1)
    assert(files[0].name == "UD-IQ1_S/Qwen4-35B-A3B-UD-IQ1_S.gguf");
    assert(files[0].extra_parts.empty());
    assert(files[0].total_bytes == 10370000000ULL);
    assert(files[0].fits == -1);

    // [1] UD-IQ2_XS (2-part split, ~22.8 GiB total, pending header check fits=-1)
    assert(files[1].name == "UD-IQ2_XS/Qwen4-35B-A3B-UD-IQ2_XS-00001-of-00002.gguf");
    assert(files[1].extra_parts.size() == 1);
    assert(files[1].extra_parts[0].name == "UD-IQ2_XS/Qwen4-35B-A3B-UD-IQ2_XS-00002-of-00002.gguf");
    assert(files[1].bytes == 12990000000ULL);
    assert(files[1].total_bytes == 12990000000ULL + 11520258240ULL);
    assert(files[1].fits == -1);

    // [2] BF16 (3-part split, >45 GiB, instantly marked Won't Fit fits=0)
    assert(files[2].name == "BF16/Qwen4-35B-A3B-BF16-00001-of-00003.gguf");
    assert(files[2].extra_parts.size() == 2);
    assert(files[2].total_bytes == 36000000000ULL + 35000000000ULL + 40000000000ULL);
    assert(files[2].fits == 0);
    assert(files[2].plan.find("Won't fit") != std::string::npos);
}

void send_all(int fd, const char * data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        const ssize_t n = send(fd, data + sent, len - sent, 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

void send_all(int fd, const std::string & s) {
    send_all(fd, s.data(), s.size());
}

void test_loopback_http_keepalive_redirect_and_ranges() {
    std::string payload(512 * 1024, '\0');
    for (size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<char>((i * 131 + 17) & 0xFF);
    }

    const int lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);
    int yes = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(lfd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);
    assert(listen(lfd, 16) == 0);
    socklen_t alen = sizeof(addr);
    assert(getsockname(lfd, reinterpret_cast<sockaddr *>(&addr), &alen) == 0);
    const int port = ntohs(addr.sin_port);

    std::atomic<bool> stop{ false };
    std::atomic<int> req_count{ 0 };
    std::thread server([&] {
        while (!stop) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(lfd, &rfds);
            timeval tv = { 0, 50000 };
            if (select(lfd + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue;
            const int cfd = accept(lfd, nullptr, nullptr);
            if (cfd < 0) continue;
            std::thread([cfd, &payload, &req_count] {
                std::string buf;
                char tmp[4096];
                for (;;) {
                    size_t end = buf.find("\r\n\r\n");
                    while (end == std::string::npos) {
                        const ssize_t n = recv(cfd, tmp, sizeof(tmp), 0);
                        if (n <= 0) { close(cfd); return; }
                        buf.append(tmp, static_cast<size_t>(n));
                        end = buf.find("\r\n\r\n");
                    }
                    const std::string hdr = buf.substr(0, end);
                    buf.erase(0, end + 4);
                    ++req_count;

                    if (hdr.find("GET /redir ") == 0) {
                        const std::string resp =
                            "HTTP/1.1 302 Found\r\n"
                            "Location: /data.bin\r\n"
                            "Content-Length: 0\r\n"
                            "Connection: keep-alive\r\n\r\n";
                        send_all(cfd, resp);
                    } else if (hdr.find("GET /chunked ") == 0) {
                        const std::string resp =
                            "HTTP/1.1 200 OK\r\n"
                            "Transfer-Encoding: chunked\r\n"
                            "Connection: keep-alive\r\n\r\n"
                            "5\r\nhello\r\n"
                            "6\r\n world\r\n"
                            "0\r\n\r\n";
                        send_all(cfd, resp);
                    } else if (hdr.find("GET /data.bin ") == 0) {
                        size_t rpos = hdr.find("Range: bytes=");
                        size_t start = 0, last = payload.size() - 1;
                        bool partial = false;
                        if (rpos != std::string::npos) {
                            partial = true;
                            const char * p = hdr.c_str() + rpos + 13;
                            start = static_cast<size_t>(std::strtoull(p, nullptr, 10));
                            const char * dash = std::strchr(p, '-');
                            if (dash && *(dash + 1) >= '0' && *(dash + 1) <= '9') {
                                last = static_cast<size_t>(std::strtoull(dash + 1, nullptr, 10));
                            }
                            if (last >= payload.size()) last = payload.size() - 1;
                        }
                        const size_t len = (last >= start) ? (last - start + 1) : 0;
                        char rhdr[256];
                        if (partial) {
                            std::snprintf(rhdr, sizeof(rhdr),
                                "HTTP/1.1 206 Partial Content\r\n"
                                "Content-Range: bytes %zu-%zu/%zu\r\n"
                                "Content-Length: %zu\r\n"
                                "Connection: keep-alive\r\n\r\n",
                                start, last, payload.size(), len);
                        } else {
                            std::snprintf(rhdr, sizeof(rhdr),
                                "HTTP/1.1 200 OK\r\n"
                                "Content-Length: %zu\r\n"
                                "Connection: keep-alive\r\n\r\n",
                                len);
                        }
                        send_all(cfd, rhdr);
                        if (len > 0) send_all(cfd, payload.data() + start, len);
                    } else {
                        send_all(cfd, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                        close(cfd);
                        return;
                    }
                }
            }).detach();
        }
        close(lfd);
    });

    const std::string base = "http://127.0.0.1:" + std::to_string(port);

    // 1) Redirect resolution + total_length from Content-Range.
    ps5lm::FastHttpClient cli;
    int64_t total_len = -1;
    std::string err;
    const std::string final_url = cli.resolve_url(base + "/redir", &total_len, &err, 5);
    assert(final_url == base + "/data.bin");
    assert(total_len == static_cast<int64_t>(payload.size()));

    // 2) Chunked decoding over keep-alive connection.
    std::string chunked_body;
    const auto cr = cli.request(base + "/chunked", "", [&](const char * p, size_t n) {
        chunked_body.append(p, n);
        return true;
    }, 5);
    assert(cr.status == 200 && chunked_body == "hello world");

    // 3) Parallel multi-range download reconstructing payload byte-for-byte.
    std::string assembled(payload.size(), '\0');
    const size_t piece = 64 * 1024;
    const size_t n_pieces = payload.size() / piece;
    std::vector<std::thread> workers;
    for (size_t i = 0; i < n_pieces; ++i) {
        workers.emplace_back([&, i] {
            ps5lm::FastHttpClient wcli;
            const size_t off = i * piece;
            char range[64];
            std::snprintf(range, sizeof(range), "bytes=%zu-%zu", off, off + piece - 1);
            size_t got = 0;
            const auto r = wcli.request(final_url, range, [&](const char * p, size_t n) {
                std::memcpy(assembled.data() + off + got, p, n);
                got += n;
                return true;
            }, 5);
            assert(r.status == 206 && got == piece);
        });
    }
    for (auto & t : workers) {
        t.join();
    }
    assert(assembled == payload);

    stop = true;
    server.join();
    assert(req_count >= static_cast<int>(n_pieces + 2));
}

}  // namespace

int main() {
    test_url_helpers();
    test_hf_tree_parser();
    test_loopback_http_keepalive_redirect_and_ranges();
    std::puts("fast_http_test: ok");
    return 0;
}
