// Host unit test for web_dashboard.cpp (build_state_json) and settings.cpp
// (apply_settings_json_patch):
//   clang++ -std=c++20 -O2 -Wall -Wextra -I third_party/llama.cpp/vendor -I ps5/app \
//     ps5/app/settings.cpp ps5/app/web_dashboard.cpp ps5/app/web_dashboard_test.cpp \
//     -o build/web_dashboard_test
// SPDX-License-Identifier: GPL-3.0-or-later
#include "web_dashboard.hpp"

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

int main() {
    ps5lm::Live live;
    live.state         = ps5lm::ServerState::generating;
    live.address       = "10.0.0.205:8081";
    live.model_label   = "Qwen4-35B-A3B-UD-IQ2_XS";
    live.model_arch    = "qwen4exp";
    live.preset        = "Qwen 4";
    live.model_gib     = 9.61;
    live.moe_cache_gib = 7.00;
    live.moe_cache_pct = 73.8;
    live.moe_hits      = 93634;
    live.moe_misses    = 6700;
    live.moe_hit_rate  = 93.3f;
    live.ctx           = 32768;
    live.kv_type       = "q8_0";
    live.kv_gib        = 0.46;
    live.gen_tps       = 11.84f;
    live.pool_gib      = 12.0;
    live.free_gib      = 0.4;
    live.drives.push_back({ "Internal storage", "/data/PS5LM/models", 328.0, 667.0 });
    live.temps.push_back({ "cpu", 46.0f });
    live.models.push_back({
        "/data/ps5-drive/models/Qwen4-35B-A3B-UD-IQ2_XS-00001-of-00002.gguf",
        "Qwen4-35B-A3B-UD-IQ2_XS-00001-of-00002",
        "qwen4exp",
        "Strata NVMe: 32k q8_0, 7.0 GiB cache (74% experts)",
        "Qwen 4",
        12.1,
        true,
        true,
        "Internal storage",
        { { 4096, "q8_0", true, 7.2, 76.0, true, "Strata NVMe: 4k q8_0" },
          { 32768, "q8_0", true, 7.0, 74.0, true, "Strata NVMe: 32k q8_0" } },
    });

    ps5lm::Settings s;
    s.auto_sleep_screen = true;
    s.headless          = false;

    ps5lm::WebDisplayState disp;
    disp.ui_available      = true;
    disp.screen_sleeping   = true;
    disp.auto_sleep_screen = true;
    disp.headless          = false;

    const std::string raw = ps5lm::build_state_json(live, s, disp, "OK 1118 MB/s", "Saved debug.txt", 8082, 8081);
    const auto j = nlohmann::json::parse(raw);
    assert(j["update"]["available"] == false);
    assert(j["update"]["state"] == "idle");

    ps5lm::UpdateView uv;
    uv.state           = ps5lm::UpdateState::available;
    uv.current_version = "0.10.4";
    uv.latest_version  = "0.10.5";
    uv.source          = "ps5-drive";
    uv.available       = true;
    uv.checked         = true;
    uv.status          = "v0.10.5 available (ps5-drive)";
    ps5lm::BenchView bv;
    bv.running      = true;
    bv.phase        = "generating";
    bv.model_label  = "Qwen4-35B-A3B-UD-IQ2_XS";
    bv.tier_index   = 1;
    bv.tier_count   = 4;
    bv.current_ctx  = 8192;
    bv.kv_type      = "q8_0";
    bv.tokens_done  = 44;
    bv.tokens_target = 128;
    bv.live_tps     = 11.2;
    const auto j2 = nlohmann::json::parse(ps5lm::build_state_json(live, s, disp, "OK", "dbg", 8082, 8081, uv, bv));
    assert(j2["update"]["available"] == true);
    assert(j2["update"]["state"] == "available");
    assert(j2["update"]["latest_version"] == "0.10.5");
    assert(j2["update"]["source"] == "ps5-drive");
    assert(j2["bench"]["running"] == true);
    assert(j2["bench"]["phase"] == "generating");
    assert(j2["bench"]["current_ctx"] == 8192);
    assert(j2["bench"]["tier_index"] == 1 && j2["bench"]["tier_count"] == 4);
    assert(j2["models"][0]["ctx_plans"].size() == 2);
    assert(j2["models"][0]["ctx_plans"][0]["ctx"] == 4096);
    assert(j2["models"][0]["ctx_plans"][1]["ctx"] == 32768);
    assert(j.is_object());
    assert(j["version"].is_string());
    assert(j["web_port"] == 8082);
    assert(j["api_port"] == 8081);
    assert(j["state"] == "generating");
    assert(j["display"]["ui_available"] == true);
    assert(j["display"]["screen_sleeping"] == true);
    assert(j["display"]["auto_sleep_screen"] == true);
    assert(j["display"]["headless"] == false);
    assert(std::fabs(j["model"]["moe_hit_rate"].get<double>() - 93.3) < 0.05);
    assert(j["model"]["moe_hits"] == 93634);
    assert(j["settings"]["auto_sleep_screen"] == true);
    assert(j["settings"]["headless"] == false);
    assert(j["settings"]["api_port"] == 8081);
    assert(j["settings"]["web_port"] == 8082);
    assert(j["models"].size() == 1);
    assert(j["models"][0]["current"] == true);

    // Valid patch updating headless and ctx_cap.
    bool headless_changed = false;
    bool planner_changed  = false;
    bool ports_changed    = false;
    assert(ps5lm::apply_settings_json_patch(
        s, R"({"headless":true,"ctx_cap":32768,"kv_type":"q4_0","auto_sleep_screen":false})",
        headless_changed, planner_changed, &ports_changed));
    assert(headless_changed == true);
    assert(planner_changed == true);
    assert(ports_changed == false);
    assert(s.headless == true);
    assert(s.ctx_cap == 32768);
    assert(s.kv_type == "q4_0");
    assert(s.auto_sleep_screen == false);

    // No-op patch leaves flags false.
    assert(ps5lm::apply_settings_json_patch(
        s, R"({"headless":true,"ctx_cap":32768,"kv_type":"q4_0"})",
        headless_changed, planner_changed, &ports_changed));
    assert(!headless_changed && !planner_changed && !ports_changed);

    // Valid port patch sets ports_changed.
    assert(ps5lm::apply_settings_json_patch(
        s, R"({"api_port":8085,"web_port":8086})",
        headless_changed, planner_changed, &ports_changed));
    assert(ports_changed == true);
    assert(s.api_port == 8085 && s.web_port == 8086);

    // No-op port patch leaves ports_changed false.
    assert(ps5lm::apply_settings_json_patch(
        s, R"({"api_port":8085,"web_port":8086})",
        headless_changed, planner_changed, &ports_changed));
    assert(!ports_changed);

    // Reject out-of-range and colliding ports without mutating s.
    assert(!ps5lm::apply_settings_json_patch(
        s, R"({"api_port":80})",
        headless_changed, planner_changed, &ports_changed));
    assert(s.api_port == 8085 && s.web_port == 8086);
    assert(!ps5lm::apply_settings_json_patch(
        s, R"({"web_port":70000})",
        headless_changed, planner_changed, &ports_changed));
    assert(s.api_port == 8085 && s.web_port == 8086);
    assert(!ps5lm::apply_settings_json_patch(
        s, R"({"api_port":8086})",
        headless_changed, planner_changed, &ports_changed));
    assert(s.api_port == 8085 && s.web_port == 8086);
    assert(!ps5lm::apply_settings_json_patch(
        s, R"({"api_port":9000,"web_port":9000})",
        headless_changed, planner_changed, &ports_changed));
    assert(s.api_port == 8085 && s.web_port == 8086);

    // Invalid kv_type rejected without mutation.
    assert(!ps5lm::apply_settings_json_patch(
        s, R"({"headless":false,"kv_type":"q2_0"})",
        headless_changed, planner_changed, &ports_changed));
    assert(s.headless == true);
    assert(s.kv_type == "q4_0");

    // Invalid ctx_cap rejected without mutation.
    assert(!ps5lm::apply_settings_json_patch(
        s, R"({"ctx_cap":12345})",
        headless_changed, planner_changed, &ports_changed));
    assert(s.ctx_cap == 32768);

    // Invalid JSON rejected.
    assert(!ps5lm::apply_settings_json_patch(s, "{bad", headless_changed, planner_changed, &ports_changed));

    // Loopback concurrency test: an idle speculative pre-connect socket must NOT block GET /api/state.
    {
        ps5lm::WebDashboard wd;
        wd.start(0, 8081, [&] { return live; }, "", "", s, disp);
        int port = 0;
        for (int i = 0; i < 100 && (port = wd.bound_port()) == 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(port > 0);

        auto connect_loopback = [port]() {
            const int fd = socket(AF_INET, SOCK_STREAM, 0);
            assert(fd >= 0);
            sockaddr_in a = {};
            a.sin_family = AF_INET;
            a.sin_port = htons(static_cast<uint16_t>(port));
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            assert(connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof(a)) == 0);
            return fd;
        };

        // Hold an idle socket that sends zero bytes (like Chrome speculative pre-connect).
        const int idle_fd = connect_loopback();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        const auto t0 = std::chrono::steady_clock::now();
        const int req_fd = connect_loopback();
        timeval tv = { 2, 0 };
        setsockopt(req_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        const char * http_req = "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        assert(send(req_fd, http_req, std::strlen(http_req), 0) == static_cast<ssize_t>(std::strlen(http_req)));
        std::string resp;
        char rbuf[4096];
        for (ssize_t n; (n = recv(req_fd, rbuf, sizeof(rbuf), 0)) > 0;) {
            resp.append(rbuf, static_cast<size_t>(n));
        }
        close(req_fd);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        assert(resp.find("HTTP/1.1 200 OK") == 0);
        assert(resp.find("\"version\"") != std::string::npos);
        assert(ms < 500.0);

        // /favicon.ico returns 204 No Content.
        const int fav_fd = connect_loopback();
        const char * fav_req = "GET /favicon.ico HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        assert(send(fav_fd, fav_req, std::strlen(fav_req), 0) == static_cast<ssize_t>(std::strlen(fav_req)));
        char fbuf[256] = {};
        const ssize_t fn = recv(fav_fd, fbuf, sizeof(fbuf) - 1, 0);
        close(fav_fd);
        assert(fn > 0 && std::string(fbuf, static_cast<size_t>(fn)).find("204 No Content") != std::string::npos);

        close(idle_fd);
        wd.stop();
    }

    std::puts("web_dashboard_test: ok");
    return 0;
}
