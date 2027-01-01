// High-speed multi-connection HTTP/1.1 + TLS client built on POSIX sockets
// and mbedTLS 3.6.7 (on PS5) with keep-alive, DNS caching via
// sceNetResolverStartNtoa, hardware entropy via sceNetGetRandom, and
// chunked/range streaming.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace ps5lm {

struct FastUrl {
    std::string scheme;
    std::string host;
    std::string path;
    uint16_t    port  = 443;
    bool        valid = false;
};

FastUrl     parse_fast_url(const std::string & url);
std::string url_encode_path(const std::string & path);

struct FastResponse {
    int         status         = -1;
    int64_t     content_length = -1;
    int64_t     total_length   = -1;  // parsed from Content-Range: bytes a-b/TOTAL
    uint64_t    bytes          = 0;
    std::string location;
    std::string error;
};

class FastHttpClient {
  public:
    FastHttpClient();
    ~FastHttpClient();

    FastHttpClient(const FastHttpClient &) = delete;
    FastHttpClient & operator=(const FastHttpClient &) = delete;

    void close();

    // Single HTTP/1.1 GET request (reuses keep-alive TCP/TLS socket when same origin).
    FastResponse request(const std::string & url, const std::string & range_header,
                         const std::function<bool(const char *, size_t)> & sink,
                         int timeout_s = 25);

    // Follows up to 8 redirects using Range: bytes=0-0 and returns the final URL
    // (plus total file length when reported).
    std::string resolve_url(const std::string & url, int64_t * total_length = nullptr,
                            std::string * error = nullptr, int timeout_s = 20);

  private:
    struct Impl;
    Impl * impl_ = nullptr;
};

}  // namespace ps5lm
