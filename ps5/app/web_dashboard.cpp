// SPDX-License-Identifier: GPL-3.0-or-later
#include "web_dashboard.hpp"

#include "version.hpp"
#include "web_dashboard_html.hpp"

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace ps5lm {

namespace {

const char * server_state_name(ServerState s) {
    switch (s) {
        case ServerState::loading:    return "loading";
        case ServerState::ready:      return "ready";
        case ServerState::generating: return "generating";
        case ServerState::failed:     return "failed";
        default:                      return "no_model";
    }
}

std::vector<std::string> read_log_tail(const std::string & path, long max_bytes = 65536L) {
    std::vector<std::string> lines;
    FILE * f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return lines;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    if (size <= 0) {
        std::fclose(f);
        return lines;
    }
    const long from = std::max(0L, size - max_bytes);
    std::fseek(f, from, SEEK_SET);
    std::string text(static_cast<size_t>(size - from), '\0');
    const size_t got = std::fread(text.data(), 1, text.size(), f);
    std::fclose(f);
    text.resize(got);

    size_t start = 0;
    if (from > 0) {
        const size_t nl = text.find('\n');
        start = (nl == std::string::npos) ? 0 : nl + 1;
    }
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        size_t len = end - start;
        while (len > 0 && text[start + len - 1] == '\r') {
            --len;
        }
        lines.emplace_back(text, start, len);
        start = end + 1;
    }
    return lines;
}

std::string to_lower(std::string s) {
    for (char & c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

void send_all(int fd, const char * data, size_t len) {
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
            break;
        }
        sent += static_cast<size_t>(n);
    }
}

void send_http(int fd, int status, const char * reason, const char * content_type,
               const char * body, size_t body_len) {
    char hdr[512];
    const int hlen = std::snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        status, reason, content_type, body_len);
    if (hlen > 0) {
        send_all(fd, hdr, static_cast<size_t>(hlen));
    }
    if (body && body_len > 0) {
        send_all(fd, body, body_len);
    }
}

void send_json(int fd, int status, const char * reason, const std::string & body) {
    send_http(fd, status, reason, "application/json; charset=utf-8", body.data(), body.size());
}

std::string parse_query_param(const std::string & query, const std::string & key) {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) {
            amp = query.size();
        }
        const std::string pair = query.substr(pos, amp - pos);
        const size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) {
            return pair.substr(eq + 1);
        }
        pos = amp + 1;
    }
    return {};
}

}  // namespace

std::string build_state_json(const Live & live, const Settings & settings,
                             const WebDisplayState & disp,
                             const std::string & io_note,
                             const std::string & debug_note,
                             int web_port, int api_port,
                             const UpdateView & update,
                             const BenchView & bench) {
    nlohmann::json drives = nlohmann::json::array();
    for (const auto & d : live.drives) {
        drives.push_back({
            { "name", d.name },
            { "models", d.models },
            { "free", d.free },
            { "total", d.total },
        });
    }

    nlohmann::json temps = nlohmann::json::array();
    for (const auto & t : live.temps) {
        temps.push_back({
            { "name", t.first },
            { "c", t.second },
        });
    }

    nlohmann::json models = nlohmann::json::array();
    for (const auto & m : live.models) {
        nlohmann::json cplans = nlohmann::json::array();
        for (const auto & cp : m.ctx_plans) {
            cplans.push_back({
                { "ctx", cp.ctx },
                { "kv_type", cp.kv_type },
                { "strata_moe", cp.strata_moe },
                { "moe_cache_gib", cp.moe_cache_gib },
                { "moe_cache_pct", cp.moe_cache_pct },
                { "use_mtp", cp.use_mtp },
                { "why", cp.why },
            });
        }
        models.push_back({
            { "file", m.file },
            { "label", m.label },
            { "arch", m.arch },
            { "plan", m.plan },
            { "preset", m.preset },
            { "size_gib", m.size_gib },
            { "fits", m.fits },
            { "current", m.current },
            { "drive", m.drive },
            { "ctx_plans", cplans },
        });
    }

    nlohmann::json bench_results = nlohmann::json::array();
    for (const auto & r : bench.results) {
        bench_results.push_back({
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
        });
    }

    const nlohmann::json j = {
        { "version", PS5LM_VERSION },
        { "web_port", web_port },
        { "api_port", api_port },
        { "state", server_state_name(live.state) },
        { "address", live.address },
        { "display", {
            { "ui_available", disp.ui_available },
            { "screen_sleeping", disp.screen_sleeping },
            { "auto_sleep_screen", disp.auto_sleep_screen },
            { "headless", disp.headless },
        } },
        { "model", {
            { "label", live.model_label },
            { "file", live.model_file },
            { "arch", live.model_arch },
            { "preset", live.preset },
            { "plan", live.plan },
            { "model_gib", live.model_gib },
            { "moe_cache_gib", live.moe_cache_gib },
            { "moe_cache_pct", live.moe_cache_pct },
            { "moe_hits", live.moe_hits },
            { "moe_misses", live.moe_misses },
            { "moe_hit_rate", live.moe_hit_rate },
            { "ctx", live.ctx },
            { "kv_type", live.kv_type },
            { "kv_gib", live.kv_gib },
            { "args", live.args },
        } },
        { "gen_tps", live.gen_tps },
        { "prompt_tps", live.prompt_tps },
        { "gpu_busy", live.gpu_busy },
        { "cpu_use", live.cpu_use },
        { "cpus", live.cpus },
        { "cpu_ghz", live.cpu_ghz },
        { "soc_temp", live.soc_temp },
        { "cpu_temp", live.cpu_temp },
        { "soc_power_w", live.soc_power_w },
        { "fan", live.fan },
        { "energy_wh", live.energy_wh },
        { "sensors_from_exporter", live.sensors_from_exporter },
        { "pool_gib", live.pool_gib },
        { "free_gib", live.free_gib },
        { "heap_gib", live.heap_gib },
        { "scratch_gib", live.scratch_gib },
        { "load_progress", live.load_progress },
        { "uptime_s", live.uptime_s },
        { "tokens", live.tokens },
        { "prompt_tokens", live.prompt_tokens },
        { "requests", live.requests },
        { "ctx_used", live.ctx_used },
        { "gen_history", live.gen_history },
        { "gpu_history", live.gpu_history },
        { "cpu_history", live.cpu_history },
        { "temp_history", live.temp_history },
        { "power_history", live.power_history },
        { "temps", temps },
        { "drives", drives },
        { "models", models },
        { "io_probe_note", io_note },
        { "debug_note", debug_note },
        { "bench", {
            { "running", bench.running },
            { "cancelling", bench.cancelling },
            { "phase", bench.phase },
            { "model_file", bench.model_file },
            { "model_label", bench.model_label },
            { "kv_type", bench.kv_type },
            { "status", bench.status },
            { "error", bench.error },
            { "tier_index", bench.tier_index },
            { "tier_count", bench.tier_count },
            { "current_ctx", bench.current_ctx },
            { "prompt_target_tokens", bench.prompt_target_tokens },
            { "tokens_done", bench.tokens_done },
            { "tokens_target", bench.tokens_target },
            { "live_tps", bench.live_tps },
            { "elapsed_s", bench.elapsed_s },
            { "results", bench_results },
        } },
        { "update", {
            { "state", update_state_name(update.state) },
            { "current_version", update.current_version.empty() ? std::string(PS5LM_VERSION) : update.current_version },
            { "latest_version", update.latest_version },
            { "source", update.source },
            { "tag", update.tag },
            { "notes", update.notes },
            { "status", update.status },
            { "error", update.error },
            { "progress", update.progress },
            { "available", update.available },
            { "checked", update.checked },
        } },
        { "settings", {
            { "auto_load", settings.auto_load },
            { "default_model", settings.default_model },
            { "ctx_cap", settings.ctx_cap },
            { "kv_type", settings.kv_type },
            { "sounds", settings.sounds },
            { "tools", settings.tools },
            { "scratch_limit_gib", settings.scratch_limit_gib },
            { "download_dir", settings.download_dir },
            { "kernel_log", settings.kernel_log },
            { "auto_sleep_screen", settings.auto_sleep_screen },
            { "headless", settings.headless },
            { "api_port", settings.api_port },
            { "web_port", settings.web_port },
        } },
    };
    return j.dump();
}

WebDashboard::~WebDashboard() {
    stop();
}

void WebDashboard::start(int port, int api_port,
                         std::function<Live()> get_live,
                         std::string app_log_path,
                         std::string llama_log_path,
                         const Settings & initial_settings,
                         const WebDisplayState & initial_disp) {
    if (running_.exchange(true)) {
        return;
    }
    port_           = port;
    api_port_       = api_port;
    bound_port_.store(0);
    get_live_       = std::move(get_live);
    app_log_path_   = std::move(app_log_path);
    llama_log_path_ = std::move(llama_log_path);
    {
        std::lock_guard<std::mutex> lock(state_mu_);
        settings_ = initial_settings;
        disp_     = initial_disp;
    }
    accept_thread_ = std::thread([this] { run(); });
}

void WebDashboard::stop() {
    running_ = false;
    if (listen_fd_ >= 0) {
        const int fd = listen_fd_;
        listen_fd_ = -1;
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
    for (int i = 0; i < 50 && active_clients_.load() > 0; ++i) {
        usleep(10000);
    }
    bound_port_.store(0);
}

void WebDashboard::set_settings(const Settings & s) {
    std::lock_guard<std::mutex> lock(state_mu_);
    settings_ = s;
}

void WebDashboard::set_display_state(const WebDisplayState & disp) {
    std::lock_guard<std::mutex> lock(state_mu_);
    disp_ = disp;
}

void WebDashboard::set_notes(const std::string & io_note, const std::string & debug_note) {
    std::lock_guard<std::mutex> lock(state_mu_);
    io_note_    = io_note;
    debug_note_ = debug_note;
}

void WebDashboard::set_update(const UpdateView & u) {
    std::lock_guard<std::mutex> lock(state_mu_);
    update_ = u;
}

void WebDashboard::set_bench(const BenchView & b) {
    std::lock_guard<std::mutex> lock(state_mu_);
    bench_ = b;
}

void WebDashboard::push_command(WebCommand cmd) {
    std::lock_guard<std::mutex> lock(cmd_mu_);
    cmds_.push_back(std::move(cmd));
}

bool WebDashboard::pop_command(WebCommand & out) {
    std::lock_guard<std::mutex> lock(cmd_mu_);
    if (cmds_.empty()) {
        return false;
    }
    out = std::move(cmds_.front());
    cmds_.pop_front();
    return true;
}

void * WebDashboard::client_entry(void * arg) {
    WebClientCtx * ctx = static_cast<WebClientCtx *>(arg);
    WebDashboard * self = ctx->self;
    const int cfd = ctx->fd;
    delete ctx;

    self->handle_client(cfd);
    close(cfd);
    self->active_clients_.fetch_sub(1);
    return nullptr;
}

void WebDashboard::run() {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        std::printf("ps5lm-app: web dashboard socket() failed: %s\n", std::strerror(errno));
        running_ = false;
        return;
    }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr = {};
#ifdef __FreeBSD__
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(static_cast<uint16_t>(port_));
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(fd, 16) != 0) {
        std::printf("ps5lm-app: web dashboard bind/listen on port %d failed: %s\n", port_, std::strerror(errno));
        close(fd);
        running_ = false;
        return;
    }

    sockaddr_in bound = {};
    socklen_t   blen  = sizeof(bound);
    if (getsockname(fd, reinterpret_cast<sockaddr *>(&bound), &blen) == 0) {
        bound_port_.store(static_cast<int>(ntohs(bound.sin_port)));
    } else {
        bound_port_.store(port_);
    }

    listen_fd_ = fd;
    std::printf("ps5lm-app: web dashboard listening on http://0.0.0.0:%d\n", bound_port_.load());

    constexpr int kMaxClients = 16;
    while (running_) {
        sockaddr_in cli = {};
        socklen_t   len = sizeof(cli);
        const int cfd = accept(fd, reinterpret_cast<sockaddr *>(&cli), &len);
        if (cfd < 0) {
            if (!running_) {
                break;
            }
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNABORTED) {
                continue;
            }
            usleep(100000);
            continue;
        }
        timeval rtv = { 3, 0 };
        timeval stv = { 5, 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
#ifdef SO_NOSIGPIPE
        int one = 1;
        setsockopt(cfd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
        if (active_clients_.load() >= kMaxClients) {
            static constexpr char kBusy[] = R"({"ok":false,"error":"too many concurrent connections"})";
            send_json(cfd, 503, "Service Unavailable", kBusy);
            close(cfd);
            continue;
        }
        WebClientCtx * ctx = new WebClientCtx{ this, cfd };
        active_clients_.fetch_add(1);
        pthread_t tid{};
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 128u * 1024u);
        if (pthread_create(&tid, &attr, &WebDashboard::client_entry, ctx) != 0) {
            delete ctx;
            active_clients_.fetch_sub(1);
            handle_client(cfd);
            close(cfd);
        }
        pthread_attr_destroy(&attr);
    }

    if (listen_fd_ == fd) {
        listen_fd_ = -1;
        close(fd);
    }
}

void WebDashboard::handle_client(int fd) {
    constexpr size_t kMaxReq = 32768;
    std::string req;
    req.reserve(2048);
    char buf[4096];

    size_t hdr_end = std::string::npos;
    size_t content_len = 0;
    while (req.size() < kMaxReq) {
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            break;
        }
        req.append(buf, static_cast<size_t>(n));
        if (hdr_end == std::string::npos) {
            hdr_end = req.find("\r\n\r\n");
            if (hdr_end != std::string::npos) {
                const std::string low_hdr = to_lower(req.substr(0, hdr_end));
                const size_t cl_pos = low_hdr.find("content-length:");
                if (cl_pos != std::string::npos) {
                    content_len = static_cast<size_t>(
                        std::max<long>(0, std::strtol(low_hdr.c_str() + cl_pos + 15, nullptr, 10)));
                    if (content_len > kMaxReq) {
                        send_json(fd, 413, "Payload Too Large", R"({"ok":false,"error":"payload too large"})");
                        return;
                    }
                }
            }
        }
        if (hdr_end != std::string::npos && req.size() >= hdr_end + 4 + content_len) {
            break;
        }
    }

    if (hdr_end == std::string::npos) {
        return;
    }
    const size_t line_end = req.find("\r\n");
    if (line_end == std::string::npos) {
        return;
    }
    const std::string req_line = req.substr(0, line_end);
    const size_t sp1 = req_line.find(' ');
    const size_t sp2 = (sp1 == std::string::npos) ? std::string::npos : req_line.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) {
        send_json(fd, 400, "Bad Request", R"({"ok":false,"error":"bad request line"})");
        return;
    }
    const std::string method = req_line.substr(0, sp1);
    const std::string target = req_line.substr(sp1 + 1, sp2 - sp1 - 1);
    const size_t qm = target.find('?');
    const std::string path  = (qm == std::string::npos) ? target : target.substr(0, qm);
    const std::string query = (qm == std::string::npos) ? std::string() : target.substr(qm + 1);
    const std::string body  = req.substr(hdr_end + 4, std::min(content_len, req.size() - (hdr_end + 4)));

    if (method == "OPTIONS") {
        send_http(fd, 204, "No Content", "text/plain", "", 0);
        return;
    }

    if (method == "GET" && path == "/favicon.ico") {
        send_http(fd, 204, "No Content", "image/x-icon", "", 0);
        return;
    }

    if (method == "GET" && (path == "/" || path == "/index.html")) {
        send_http(fd, 200, "OK", "text/html; charset=utf-8",
                  kWebDashboardHtml, sizeof(kWebDashboardHtml) - 1);
        return;
    }

    if (method == "GET" && path == "/api/state") {
        Live live = get_live_ ? get_live_() : Live{};
        Settings s;
        WebDisplayState d;
        std::string io_note, dbg_note;
        UpdateView upd;
        BenchView bv;
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            s        = settings_;
            d        = disp_;
            io_note  = io_note_;
            dbg_note = debug_note_;
            upd      = update_;
            bv       = bench_;
        }
        send_json(fd, 200, "OK", build_state_json(live, s, d, io_note, dbg_note, port_, api_port_, upd, bv));
        return;
    }

    if (method == "GET" && path == "/api/logs") {
        const std::string which = parse_query_param(query, "file");
        const bool is_app = (which == "app");
        const std::string & log_path = is_app ? app_log_path_ : llama_log_path_;
        const nlohmann::json j = {
            { "file", is_app ? "app" : "llama" },
            { "lines", read_log_tail(log_path) },
        };
        send_json(fd, 200, "OK", j.dump());
        return;
    }

    if (method == "GET" && path == "/api/screen.bmp") {
        const size_t slash = app_log_path_.find_last_of('/');
        const std::string bmp_path = (slash == std::string::npos ? std::string(".") : app_log_path_.substr(0, slash)) + "/screen.bmp";
        FILE * f = std::fopen(bmp_path.c_str(), "rb");
        if (!f) {
            send_json(fd, 404, "Not Found", R"({"ok":false,"error":"no screenshot yet"})");
            return;
        }
        std::fseek(f, 0, SEEK_END);
        const long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (sz <= 0 || sz > 16L * 1024L * 1024L) {
            std::fclose(f);
            send_json(fd, 500, "Internal Server Error", R"({"ok":false,"error":"invalid screenshot size"})");
            return;
        }
        std::string bmp(static_cast<size_t>(sz), '\0');
        const size_t got = std::fread(bmp.data(), 1, bmp.size(), f);
        std::fclose(f);
        bmp.resize(got);
        send_http(fd, 200, "OK", "image/bmp", bmp.data(), bmp.size());
        return;
    }

    if (method == "POST" && path == "/api/action") {
        const nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
        if (!j.is_object() || !j.contains("action") || !j["action"].is_string()) {
            send_json(fd, 400, "Bad Request", R"({"ok":false,"error":"missing action"})");
            return;
        }
        const std::string action = j["action"].get<std::string>();
        WebCommand cmd;
        if (action == "screen_sleep") {
            cmd.kind = WebCommand::Kind::screen_sleep;
            cmd.bool_val = j.value("value", true);
        } else if (action == "set_settings") {
            if (!j.contains("settings") || !j["settings"].is_object()) {
                send_json(fd, 400, "Bad Request", R"({"ok":false,"error":"missing settings object"})");
                return;
            }
            cmd.kind = WebCommand::Kind::set_settings;
            cmd.text = j["settings"].dump();
        } else if (action == "load") {
            if (!j.contains("file") || !j["file"].is_string() || j["file"].get<std::string>().empty()) {
                send_json(fd, 400, "Bad Request", R"({"ok":false,"error":"missing file"})");
                return;
            }
            cmd.kind = WebCommand::Kind::load;
            cmd.text = j["file"].get<std::string>();
        } else if (action == "unload") {
            cmd.kind = WebCommand::Kind::unload;
        } else if (action == "io_probe") {
            cmd.kind = WebCommand::Kind::io_probe;
        } else if (action == "clear_scratch") {
            cmd.kind = WebCommand::Kind::clear_scratch;
        } else if (action == "debug_report") {
            cmd.kind = WebCommand::Kind::debug_report;
        } else if (action == "rescan") {
            cmd.kind = WebCommand::Kind::rescan;
        } else if (action == "restart") {
            cmd.kind = WebCommand::Kind::restart;
        } else if (action == "quit") {
            cmd.kind = WebCommand::Kind::quit;
        } else if (action == "check_update") {
            cmd.kind = WebCommand::Kind::check_update;
        } else if (action == "install_update") {
            cmd.kind = WebCommand::Kind::install_update;
        } else if (action == "press") {
            if (!j.contains("key") || !j["key"].is_string() || j["key"].get<std::string>().empty()) {
                send_json(fd, 400, "Bad Request", R"({"ok":false,"error":"missing key"})");
                return;
            }
            cmd.kind = WebCommand::Kind::press;
            cmd.text = j["key"].get<std::string>();
        } else if (action == "screenshot") {
            cmd.kind = WebCommand::Kind::screenshot;
        } else if (action == "bench_dl") {
            cmd.kind = WebCommand::Kind::bench_dl;
            cmd.text = j.value("url", std::string());
        } else if (action == "bench_start") {
            if (!j.contains("file") || !j["file"].is_string() || j["file"].get<std::string>().empty()) {
                send_json(fd, 400, "Bad Request", R"({"ok":false,"error":"missing file"})");
                return;
            }
            cmd.kind  = WebCommand::Kind::bench_start;
            cmd.text  = j["file"].get<std::string>();
            cmd.text2 = j.value("scope", std::string("all"));
        } else if (action == "bench_cancel") {
            cmd.kind = WebCommand::Kind::bench_cancel;
        } else if (action == "bench_clear") {
            cmd.kind = WebCommand::Kind::bench_clear;
        } else {
            send_json(fd, 400, "Bad Request", R"({"ok":false,"error":"unknown action"})");
            return;
        }
        push_command(std::move(cmd));
        const nlohmann::json resp = { { "ok", true }, { "action", action } };
        send_json(fd, 200, "OK", resp.dump());
        return;
    }

    send_json(fd, 404, "Not Found", R"({"ok":false,"error":"not found"})");
}

}  // namespace ps5lm
