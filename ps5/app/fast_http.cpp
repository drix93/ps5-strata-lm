// SPDX-License-Identifier: GPL-3.0-or-later
#include "fast_http.hpp"

#ifdef __PROSPERO__
#include "fetch.hpp"
#endif

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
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
#include <map>
#include <mutex>
#include <strings.h>
#include <vector>

#ifdef PS5LM_USE_MBEDTLS
#include "cacert_pem.hpp"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#endif

#ifdef __PROSPERO__
extern "C" {
int sceNetResolverCreate(const char * name, int memid, int flags);
int sceNetResolverDestroy(int rid);
int sceNetResolverStartNtoa(int rid, const char * hostname, in_addr_t * addr, int timeout, int retry, int flags);
int sceNetGetRandom(void * buf, size_t len);
void arc4random_buf(void * buf, size_t nbytes);
}

#ifdef PS5LM_USE_MBEDTLS
extern "C" int mbedtls_hardware_poll(void *, unsigned char * output, size_t len, size_t * olen) {
    if (!output || !olen) {
        return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    }
    if (len == 0) {
        *olen = 0;
        return 0;
    }
    (void) ps5lm::ps5_net_pool();
    if (sceNetGetRandom(output, len) != 0) {
        arc4random_buf(output, len);
    }
    *olen = len;
    return 0;
}
#endif
#endif

namespace ps5lm {

namespace {

#ifdef PS5LM_USE_MBEDTLS
constexpr time_t kMinValidEpoch = 1767225600;  // 2026-01-01T00:00:00Z
#endif
constexpr size_t kReadBufSize   = 65536;
constexpr size_t kMaxHeaderSize = 65536;

std::string to_lower_copy(std::string s) {
    for (char & c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trim_copy(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.pop_back();
    }
    return s;
}

std::string join_redirect_url(const std::string & base, const std::string & location) {
    if (location.rfind("http://", 0) == 0 || location.rfind("https://", 0) == 0) {
        return location;
    }
    const FastUrl u = parse_fast_url(base);
    if (!u.valid) {
        return location;
    }
    const bool def_port = (u.scheme == "https" && u.port == 443) || (u.scheme == "http" && u.port == 80);
    std::string origin = u.scheme + "://" + u.host + (def_port ? std::string() : (":" + std::to_string(u.port)));
    if (!location.empty() && location[0] == '/') {
        return origin + location;
    }
    const size_t slash = u.path.rfind('/');
    const std::string dir = (slash == std::string::npos) ? "/" : u.path.substr(0, slash + 1);
    return origin + dir + location;
}

struct DnsCacheEntry {
    in_addr_t                             addr = 0;
    std::chrono::steady_clock::time_point expires;
};

std::mutex                           g_dns_mu;
std::map<std::string, DnsCacheEntry> g_dns_cache;

bool resolve_ipv4(const std::string & host, in_addr_t & out, std::string & err) {
    struct in_addr numeric = {};
    if (inet_pton(AF_INET, host.c_str(), &numeric) == 1) {
        out = numeric.s_addr;
        return true;
    }

    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(g_dns_mu);
        auto it = g_dns_cache.find(host);
        if (it != g_dns_cache.end() && now < it->second.expires) {
            out = it->second.addr;
            return true;
        }
    }

    in_addr_t addr = 0;
#ifdef __PROSPERO__
    std::string pool_err;
    const int pool = ps5_net_pool(&pool_err);
    if (pool < 0) {
        err = pool_err.empty() ? "libSceNet pool unavailable" : pool_err;
        return false;
    }
    const int rid = sceNetResolverCreate("ps5lm-dns", pool, 0);
    if (rid < 0) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "sceNetResolverCreate 0x%x", rid);
        err = buf;
        return false;
    }
    const int rc = sceNetResolverStartNtoa(rid, host.c_str(), &addr, 0, 0, 0);
    sceNetResolverDestroy(rid);
    if (rc < 0) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "sceNetResolverStartNtoa(%s) 0x%x", host.c_str(), rc);
        err = buf;
        return false;
    }
#else
    struct addrinfo hints = {};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo * res = nullptr;
    const int rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (rc != 0 || !res) {
        err = "DNS failed for " + host + ": " + gai_strerror(rc);
        return false;
    }
    addr = reinterpret_cast<struct sockaddr_in *>(res->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(res);
#endif

    {
        std::lock_guard<std::mutex> lock(g_dns_mu);
        g_dns_cache[host] = { addr, now + std::chrono::seconds(300) };
    }
    out = addr;
    return true;
}

void invalidate_dns_cache(const std::string & host) {
    std::lock_guard<std::mutex> lock(g_dns_mu);
    g_dns_cache.erase(host);
}

#ifdef PS5LM_USE_MBEDTLS
struct SharedTrustStore {
    mbedtls_x509_crt ca;
    bool             ok  = false;
    int              err = 0;

    SharedTrustStore() {
        mbedtls_x509_crt_init(&ca);
        if (psa_crypto_init() != PSA_SUCCESS) {
            err = -1;
            return;
        }
        err = mbedtls_x509_crt_parse(&ca, kCaCertPem, kCaCertPemLen);
        ok  = (err >= 0);
    }
};

const SharedTrustStore & trust_store() {
    static SharedTrustStore store;
    return store;
}

std::string mbedtls_err_str(int code) {
    char buf[128] = {};
    mbedtls_strerror(code, buf, sizeof(buf));
    char out[192];
    std::snprintf(out, sizeof(out), "%s (-0x%04x)", buf, static_cast<unsigned>(-code));
    return out;
}

int bio_send(void * ctx, const unsigned char * buf, size_t len) {
    const int fd = *static_cast<const int *>(ctx);
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    const ssize_t n = send(fd, buf, len, flags);
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return static_cast<int>(n);
}

int bio_recv(void * ctx, unsigned char * buf, size_t len) {
    const int fd = *static_cast<const int *>(ctx);
    const ssize_t n = recv(fd, buf, len, 0);
    if (n < 0) {
        if (errno == EINTR) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return MBEDTLS_ERR_SSL_TIMEOUT;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    if (n == 0) {
        return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    }
    return static_cast<int>(n);
}
#endif

}  // namespace

FastUrl parse_fast_url(const std::string & url) {
    FastUrl u;
    const size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) {
        return u;
    }
    u.scheme = to_lower_copy(url.substr(0, scheme_end));
    if (u.scheme != "http" && u.scheme != "https") {
        return u;
    }
    u.port = (u.scheme == "https") ? 443 : 80;
    const size_t auth_start = scheme_end + 3;
    size_t auth_end = url.find('/', auth_start);
    const size_t q_pos = url.find('?', auth_start);
    if (q_pos != std::string::npos && (auth_end == std::string::npos || q_pos < auth_end)) {
        auth_end = q_pos;
    }
    const std::string authority = url.substr(auth_start, (auth_end == std::string::npos) ? std::string::npos : (auth_end - auth_start));
    if (authority.empty()) {
        return u;
    }
    const size_t colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(']') == std::string::npos) {
        u.host = authority.substr(0, colon);
        const long p = std::strtol(authority.c_str() + colon + 1, nullptr, 10);
        if (p <= 0 || p > 65535) {
            return u;
        }
        u.port = static_cast<uint16_t>(p);
    } else {
        u.host = authority;
    }
    if (u.host.empty()) {
        return u;
    }
    u.path  = (auth_end == std::string::npos) ? "/" : url.substr(auth_end);
    if (u.path.empty() || u.path[0] == '?') {
        u.path = "/" + u.path;
    }
    u.valid = true;
    return u;
}

std::string url_encode_path(const std::string & path) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(path.size() + 16);
    for (unsigned char c : path) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

struct FastHttpClient::Impl {
    int         fd = -1;
    std::string scheme;
    std::string host;
    uint16_t    port = 0;
    bool        tls_active = false;
    int         timeout_s = 25;

#ifdef PS5LM_USE_MBEDTLS
    bool                     tls_inited = false;
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_config       conf;
    mbedtls_ssl_context      ssl;

    bool init_tls(std::string & err) {
        if (tls_inited) {
            return true;
        }
        const SharedTrustStore & store = trust_store();
        if (!store.ok) {
            err = "CA trust store init failed: " + std::to_string(store.err);
            return false;
        }
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);
        mbedtls_ssl_config_init(&conf);
        mbedtls_ssl_init(&ssl);

        const char * pers = "ps5lm-fast-http";
        int rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                       reinterpret_cast<const unsigned char *>(pers), std::strlen(pers));
        if (rc != 0) {
            err = "ctr_drbg_seed: " + mbedtls_err_str(rc);
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&entropy);
            return false;
        }
        rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
        if (rc != 0) {
            err = "ssl_config_defaults: " + mbedtls_err_str(rc);
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&entropy);
            return false;
        }
        mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&conf, const_cast<mbedtls_x509_crt *>(&store.ca), nullptr);
        mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
        rc = mbedtls_ssl_setup(&ssl, &conf);
        if (rc != 0) {
            err = "ssl_setup: " + mbedtls_err_str(rc);
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&entropy);
            return false;
        }
        tls_inited = true;
        return true;
    }

    ~Impl() {
        close_conn();
        if (tls_inited) {
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&entropy);
            tls_inited = false;
        }
    }
#else
    ~Impl() {
        close_conn();
    }
#endif

    void close_conn() {
#ifdef PS5LM_USE_MBEDTLS
        if (tls_active) {
            mbedtls_ssl_close_notify(&ssl);
            mbedtls_ssl_session_reset(&ssl);
            tls_active = false;
        }
#endif
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
        scheme.clear();
        host.clear();
        port = 0;
    }

    bool connect_origin(const FastUrl & u, int to_s, std::string & err) {
        if (fd >= 0 && scheme == u.scheme && host == u.host && port == u.port) {
            if (timeout_s != to_s) {
                timeval tv = { to_s, 0 };
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                timeout_s = to_s;
            }
            return true;
        }
        close_conn();

#ifndef PS5LM_USE_MBEDTLS
        if (u.scheme == "https") {
            err = "mbedTLS disabled in this build";
            return false;
        }
#endif

        in_addr_t addr = 0;
        if (!resolve_ipv4(u.host, addr, err)) {
            return false;
        }

        const int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) {
            err = std::string("socket: ") + std::strerror(errno);
            return false;
        }
        timeval tv = { to_s, 0 };
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int rcvbuf = 256 * 1024;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
#ifdef SO_NOSIGPIPE
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

        sockaddr_in sa = {};
#ifdef __FreeBSD__
        sa.sin_len = sizeof(sa);
#endif
        sa.sin_family      = AF_INET;
        sa.sin_port        = htons(u.port);
        sa.sin_addr.s_addr = addr;

        if (::connect(s, reinterpret_cast<sockaddr *>(&sa), sizeof(sa)) != 0) {
            err = std::string("connect: ") + std::strerror(errno);
            ::close(s);
            invalidate_dns_cache(u.host);
            return false;
        }

        fd        = s;
        scheme    = u.scheme;
        host      = u.host;
        port      = u.port;
        timeout_s = to_s;

#ifdef PS5LM_USE_MBEDTLS
        if (u.scheme == "https") {
            if (!init_tls(err)) {
                close_conn();
                return false;
            }
            mbedtls_ssl_session_reset(&ssl);
            if (int rc = mbedtls_ssl_set_hostname(&ssl, u.host.c_str()); rc != 0) {
                err = "ssl_set_hostname: " + mbedtls_err_str(rc);
                close_conn();
                return false;
            }
            mbedtls_ssl_set_bio(&ssl, &fd, bio_send, bio_recv, nullptr);
            int rc;
            while ((rc = mbedtls_ssl_handshake(&ssl)) != 0) {
                if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
                    if (rc == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && std::time(nullptr) < kMinValidEpoch) {
                        err = "TLS cert verify failed: console date/time is wrong";
                    } else {
                        err = "TLS handshake: " + mbedtls_err_str(rc);
                    }
                    close_conn();
                    return false;
                }
            }
            tls_active = true;
        }
#endif
        return true;
    }

    bool write_all(const char * data, size_t len, std::string & err) {
        size_t sent = 0;
        while (sent < len) {
#ifdef PS5LM_USE_MBEDTLS
            if (tls_active) {
                const int n = mbedtls_ssl_write(&ssl, reinterpret_cast<const unsigned char *>(data + sent), len - sent);
                if (n > 0) {
                    sent += static_cast<size_t>(n);
                    continue;
                }
                if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                    continue;
                }
                err = "TLS write: " + mbedtls_err_str(n);
                return false;
            }
#endif
#ifdef MSG_NOSIGNAL
            const int flags = MSG_NOSIGNAL;
#else
            const int flags = 0;
#endif
            const ssize_t n = send(fd, data + sent, len - sent, flags);
            if (n > 0) {
                sent += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) {
                continue;
            }
            err = std::string("send: ") + std::strerror(errno);
            return false;
        }
        return true;
    }

    // Returns >0 bytes read, 0 on clean EOF, <0 on error (err populated).
    ssize_t read_some(char * buf, size_t len, std::string & err) {
#ifdef PS5LM_USE_MBEDTLS
        if (tls_active) {
            for (;;) {
                const int n = mbedtls_ssl_read(&ssl, reinterpret_cast<unsigned char *>(buf), len);
                if (n > 0) {
                    return n;
                }
                if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                    return 0;
                }
                if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                    continue;
                }
                err = "TLS read: " + mbedtls_err_str(n);
                return -1;
            }
        }
#endif
        for (;;) {
            const ssize_t n = recv(fd, buf, len, 0);
            if (n >= 0) {
                return n;
            }
            if (errno == EINTR) {
                continue;
            }
            err = std::string("recv: ") + std::strerror(errno);
            return -1;
        }
    }
};

FastHttpClient::FastHttpClient() : impl_(new Impl()) {}

FastHttpClient::~FastHttpClient() {
    delete impl_;
}

void FastHttpClient::close() {
    if (impl_) {
        impl_->close_conn();
    }
}

FastResponse FastHttpClient::request(const std::string & url, const std::string & range_header,
                                     const std::function<bool(const char *, size_t)> & sink,
                                     int timeout_s) {
    FastResponse resp;
    const FastUrl u = parse_fast_url(url);
    if (!u.valid) {
        resp.error = "invalid URL: " + url;
        return resp;
    }

    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool reused = (impl_->fd >= 0 && impl_->scheme == u.scheme && impl_->host == u.host && impl_->port == u.port);
        if (!impl_->connect_origin(u, timeout_s, resp.error)) {
            return resp;
        }

        const bool def_port = (u.scheme == "https" && u.port == 443) || (u.scheme == "http" && u.port == 80);
        const std::string host_hdr = def_port ? u.host : (u.host + ":" + std::to_string(u.port));
        std::string req;
        req.reserve(256 + u.path.size());
        req += "GET " + u.path + " HTTP/1.1\r\n";
        req += "Host: " + host_hdr + "\r\n";
        req += "User-Agent: PS5LM-Strata/1.0\r\n";
        if (!range_header.empty()) {
            req += "Range: " + range_header + "\r\n";
        }
        req += "Connection: keep-alive\r\n\r\n";

        resp.error.clear();
        if (!impl_->write_all(req.data(), req.size(), resp.error)) {
            impl_->close_conn();
            if (reused && attempt == 0) {
                continue;
            }
            return resp;
        }

        std::string raw;
        raw.reserve(4096);
        std::vector<char> buf(kReadBufSize);
        size_t hdr_end = std::string::npos;
        while (hdr_end == std::string::npos && raw.size() < kMaxHeaderSize) {
            const ssize_t n = impl_->read_some(buf.data(), std::min<size_t>(buf.size(), 8192), resp.error);
            if (n <= 0) {
                impl_->close_conn();
                if (reused && attempt == 0 && raw.empty()) {
                    raw.clear();
                    break;
                }
                if (n == 0) {
                    resp.error = "connection closed before headers";
                }
                return resp;
            }
            raw.append(buf.data(), static_cast<size_t>(n));
            hdr_end = raw.find("\r\n\r\n");
        }
        if (hdr_end == std::string::npos) {
            if (reused && attempt == 0 && raw.empty()) {
                continue;
            }
            impl_->close_conn();
            if (resp.error.empty()) {
                resp.error = "response headers too large";
            }
            return resp;
        }

        // Parse status line & headers.
        const size_t first_eol = raw.find("\r\n");
        if (first_eol == std::string::npos) {
            impl_->close_conn();
            resp.error = "malformed HTTP status line";
            return resp;
        }
        const std::string status_line = raw.substr(0, first_eol);
        const size_t sp = status_line.find(' ');
        if (sp == std::string::npos) {
            impl_->close_conn();
            resp.error = "malformed HTTP status line";
            return resp;
        }
        resp.status = static_cast<int>(std::strtol(status_line.c_str() + sp + 1, nullptr, 10));

        bool chunked    = false;
        bool keep_alive = true;
        if (status_line.rfind("HTTP/1.0", 0) == 0) {
            keep_alive = false;
        }

        size_t pos = first_eol + 2;
        while (pos < hdr_end) {
            size_t eol = raw.find("\r\n", pos);
            if (eol == std::string::npos || eol > hdr_end) {
                eol = hdr_end;
            }
            const size_t colon = raw.find(':', pos);
            if (colon != std::string::npos && colon < eol) {
                const std::string key = to_lower_copy(trim_copy(raw.substr(pos, colon - pos)));
                const std::string val = trim_copy(raw.substr(colon + 1, eol - colon - 1));
                if (key == "content-length") {
                    resp.content_length = std::strtoll(val.c_str(), nullptr, 10);
                } else if (key == "content-range") {
                    const size_t slash = val.rfind('/');
                    if (slash != std::string::npos && slash + 1 < val.size() && val[slash + 1] != '*') {
                        resp.total_length = std::strtoll(val.c_str() + slash + 1, nullptr, 10);
                    }
                } else if (key == "location") {
                    resp.location = val;
                } else if (key == "connection") {
                    const std::string low_v = to_lower_copy(val);
                    if (low_v.find("close") != std::string::npos) {
                        keep_alive = false;
                    } else if (low_v.find("keep-alive") != std::string::npos) {
                        keep_alive = true;
                    }
                } else if (key == "transfer-encoding") {
                    if (to_lower_copy(val).find("chunked") != std::string::npos) {
                        chunked = true;
                    }
                }
            }
            pos = eol + 2;
        }
        if (resp.status == 200 && resp.content_length >= 0 && resp.total_length < 0) {
            resp.total_length = resp.content_length;
        }

        const bool no_body = (resp.status == 204 || resp.status == 304 || (resp.status >= 100 && resp.status < 200));
        std::string extra  = raw.substr(hdr_end + 4);
        bool aborted_sink  = false;

        auto emit = [&](const char * data, size_t n) -> bool {
            if (n == 0) {
                return true;
            }
            resp.bytes += n;
            if (sink && !sink(data, n)) {
                aborted_sink = true;
                return false;
            }
            return true;
        };

        if (no_body || resp.content_length == 0) {
            // Nothing to read.
        } else if (chunked) {
            std::string pending = std::move(extra);
            size_t off = 0;
            auto ensure = [&](size_t need) -> bool {
                while (pending.size() - off < need) {
                    if (off > 0 && (off >= pending.size() || off > 65536)) {
                        pending.erase(0, off);
                        off = 0;
                    }
                    const ssize_t n = impl_->read_some(buf.data(), buf.size(), resp.error);
                    if (n <= 0) {
                        return false;
                    }
                    pending.append(buf.data(), static_cast<size_t>(n));
                }
                return true;
            };
            for (;;) {
                size_t crlf = pending.find("\r\n", off);
                while (crlf == std::string::npos) {
                    if (off > 0) {
                        pending.erase(0, off);
                        off = 0;
                    }
                    const ssize_t n = impl_->read_some(buf.data(), buf.size(), resp.error);
                    if (n <= 0) {
                        if (resp.error.empty()) resp.error = "truncated chunk size";
                        keep_alive = false;
                        break;
                    }
                    pending.append(buf.data(), static_cast<size_t>(n));
                    crlf = pending.find("\r\n", off);
                }
                if (crlf == std::string::npos) {
                    break;
                }
                const std::string sz_line = pending.substr(off, crlf - off);
                off = crlf + 2;
                const unsigned long chunk_sz = std::strtoul(sz_line.c_str(), nullptr, 16);
                if (chunk_sz == 0) {
                    // Consume trailing CRLF (or trailers up to empty line).
                    if (ensure(2) && pending[off] == '\r' && pending[off + 1] == '\n') {
                        off += 2;
                    } else {
                        keep_alive = false;
                    }
                    break;
                }
                size_t left = chunk_sz;
                while (left > 0) {
                    if (off == pending.size()) {
                        pending.clear();
                        off = 0;
                        const ssize_t n = impl_->read_some(buf.data(), std::min<size_t>(buf.size(), left), resp.error);
                        if (n <= 0) {
                            if (resp.error.empty()) resp.error = "truncated chunk body";
                            keep_alive = false;
                            break;
                        }
                        if (!emit(buf.data(), static_cast<size_t>(n))) {
                            break;
                        }
                        left -= static_cast<size_t>(n);
                    } else {
                        const size_t take = std::min(left, pending.size() - off);
                        if (!emit(pending.data() + off, take)) {
                            break;
                        }
                        off += take;
                        left -= take;
                    }
                }
                if (aborted_sink || left > 0) {
                    break;
                }
                if (!ensure(2) || pending[off] != '\r' || pending[off + 1] != '\n') {
                    keep_alive = false;
                    break;
                }
                off += 2;
            }
        } else if (resp.content_length > 0) {
            uint64_t left = static_cast<uint64_t>(resp.content_length);
            if (!extra.empty()) {
                const size_t take = static_cast<size_t>(std::min<uint64_t>(left, extra.size()));
                if (!emit(extra.data(), take)) {
                    impl_->close_conn();
                    return resp;
                }
                left -= take;
            }
            while (left > 0) {
                const size_t want = static_cast<size_t>(std::min<uint64_t>(buf.size(), left));
                const ssize_t n = impl_->read_some(buf.data(), want, resp.error);
                if (n <= 0) {
                    if (resp.error.empty()) {
                        resp.error = "connection closed early";
                    }
                    keep_alive = false;
                    break;
                }
                if (!emit(buf.data(), static_cast<size_t>(n))) {
                    break;
                }
                left -= static_cast<uint64_t>(n);
            }
        } else {
            keep_alive = false;
            if (!extra.empty() && !emit(extra.data(), extra.size())) {
                impl_->close_conn();
                return resp;
            }
            while (!aborted_sink) {
                const ssize_t n = impl_->read_some(buf.data(), buf.size(), resp.error);
                if (n <= 0) {
                    break;
                }
                if (!emit(buf.data(), static_cast<size_t>(n))) {
                    break;
                }
            }
        }

        if (aborted_sink || !keep_alive) {
            impl_->close_conn();
        }
        return resp;
    }
    return resp;
}

std::string FastHttpClient::resolve_url(const std::string & url_in, int64_t * total_length,
                                        std::string * error, int timeout_s) {
    if (total_length) {
        *total_length = -1;
    }
    std::string url = url_in;
    for (int hop = 0; hop < 8; ++hop) {
        bool drained_byte = false;
        const FastResponse r = request(
            url, "bytes=0-0",
            [&](const char *, size_t n) {
                if (n > 0) {
                    drained_byte = true;
                }
                return false;  // stop right after first byte (handles servers ignoring Range)
            },
            timeout_s);
        if (r.status >= 300 && r.status < 400) {
            if (r.location.empty()) {
                if (error) *error = "redirect without Location";
                return {};
            }
            url = join_redirect_url(url, r.location);
            continue;
        }
        if (r.status == 200 || r.status == 206) {
            if (total_length) {
                *total_length = r.total_length >= 0 ? r.total_length : r.content_length;
            }
            (void) drained_byte;
            return url;
        }
        if (error) {
            if (!r.error.empty()) {
                *error = r.error;
            } else {
                *error = "HTTP " + std::to_string(r.status);
            }
        }
        return {};
    }
    if (error) *error = "too many redirects";
    return {};
}

}  // namespace ps5lm
