// Host unit test for bench.cpp and model_plan.cpp (plan_model_contexts):
//   clang++ -std=c++20 -O2 -Wall -Wextra -pthread -DPS5LM_HOST_TEST \
//     -I third_party/llama.cpp/vendor -I ps5/app \
//     ps5/app/model_plan.cpp ps5/app/bench.cpp ps5/app/bench_test.cpp \
//     -o build/bench_test
// SPDX-License-Identifier: GPL-3.0-or-later
#include "bench.hpp"
#include "model_plan.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

void test_plan_model_contexts() {
    // 1. Small dense model (fits all 6 tiers up to 128k).
    ps5lm::ModelInfo dense;
    dense.ok = true;
    dense.file_name = "gemma-4-E4B_q4_0-it.gguf";
    dense.arch = "gemma4";
    dense.file_bytes = static_cast<uint64_t>(4.8 * 1073741824.0);
    dense.resident_bytes = dense.file_bytes;
    dense.n_layer = 32;
    dense.n_head_kv = 4;
    dense.key_length = dense.value_length = 256;
    const auto d_tiers = ps5lm::plan_model_contexts(dense, 11.59);
    assert(d_tiers.size() == 6);
    assert(d_tiers[0].ctx == 4096 && d_tiers[5].ctx == 131072);
    for (size_t i = 1; i < d_tiers.size(); ++i) {
        assert(d_tiers[i].ctx > d_tiers[i - 1].ctx);
    }

    // 2. Model capped by n_ctx_train=16384 stops at 16k with no duplicates.
    dense.n_ctx_train = 16384;
    const auto capped = ps5lm::plan_model_contexts(dense, 11.59);
    assert(capped.size() == 3);
    assert(capped[0].ctx == 4096 && capped[1].ctx == 8192 && capped[2].ctx == 16384);

    // 3. Strata NVMe MoE model (Qwen4-35B-A3B UD-IQ2_XS).
    ps5lm::ModelInfo q4;
    q4.ok = true;
    q4.parsed_tensors = true;
    q4.file_name = "Qwen4-35B-A3B-UD-IQ2_XS-00001-of-00002.gguf";
    q4.arch = "qwen4exp";
    q4.n_layer = 40;
    q4.n_head_kv = 2;
    q4.key_length = q4.value_length = 256;
    q4.indexer_key_length = 128;
    q4.indexer_kpool = 4;
    q4.full_attn_every = 4;
    q4.n_expert = 256;
    q4.state_bytes = 63ULL << 20;
    q4.has_ple = true;
    q4.has_mtp = true;
    q4.resident_bytes = static_cast<uint64_t>(2.612 * 1073741824.0);
    q4.trunk_expert_bytes = static_cast<uint64_t>(9.484 * 1073741824.0);
    q4.file_bytes = q4.resident_bytes + q4.trunk_expert_bytes;
    const auto q4_tiers = ps5lm::plan_model_contexts(q4, 11.59);
    assert(q4_tiers.size() >= 4);
    assert(q4_tiers[0].ctx == 4096 && q4_tiers[0].strata_moe);
}

void test_prompts() {
    assert(ps5lm::bench_prompt_target_tokens(4096, false) == 512);
    assert(ps5lm::bench_prompt_target_tokens(8192, false) == 1024);
    assert(ps5lm::bench_prompt_target_tokens(16384, false) == 2048);
    assert(ps5lm::bench_prompt_target_tokens(32768, false) == 4096);
    assert(ps5lm::bench_prompt_target_tokens(65536, false) == 6144);
    assert(ps5lm::bench_prompt_target_tokens(131072, false) == 8192);
    assert(ps5lm::bench_prompt_target_tokens(32768, true) == 512);

    const std::string p1 = ps5lm::bench_prompt_for_ctx(8192, false);
    const std::string p2 = ps5lm::bench_prompt_for_ctx(8192, false);
    assert(p1 == p2);
    assert(p1.size() >= 3000 && p1.size() <= 4600);
    assert(p1.find("Section 1:") != std::string::npos);
    assert(p1.find("Section 2:") != std::string::npos);
    assert(p1.find("### Analysis") != std::string::npos);

    const std::string pq = ps5lm::bench_prompt_for_ctx(32768, true);
    assert(pq.size() >= 1500 && pq.size() <= 2400);
}

void test_persistence(const std::string & tmpdir) {
    const std::string job_path = tmpdir + "/bench-job.json";
    ps5lm::BenchJob j;
    j.active          = true;
    j.loading_started = true;
    j.quick_prompt    = false;
    j.run_id          = "run-1";
    j.model_path      = "/data/PS5LM/models/Test.gguf";
    j.model_label     = "Test";
    j.mode            = "all";
    j.tiers           = { 4096, 8192, 16384 };
    j.index           = 1;
    assert(ps5lm::save_bench_job(job_path, j));

    const ps5lm::BenchJob loaded = ps5lm::load_bench_job(job_path);
    assert(loaded.active && loaded.loading_started);
    assert(loaded.run_id == "run-1");
    assert(loaded.model_path == j.model_path);
    assert(loaded.tiers.size() == 3 && loaded.tiers[2] == 16384);
    assert(loaded.index == 1);

    ps5lm::clear_bench_job(job_path);
    assert(!ps5lm::load_bench_job(job_path).active);

    const std::string res_path = tmpdir + "/benchmarks.json";
    ps5lm::BenchResult r;
    r.id             = "b-1";
    r.timestamp      = "2027-01-01 12:00:00";
    r.model_label    = "Qwen4-35B-A3B";
    r.model_file     = "/data/PS5LM/models/Qwen4.gguf";
    r.status         = "ok";
    r.ctx            = 32768;
    r.kv_type        = "q8_0";
    r.strata_moe     = true;
    r.moe_cache_gib  = 6.5;
    r.moe_hit_rate   = 92.4;
    r.prompt_n       = 4096;
    r.prompt_tps     = 28.5;
    r.gen_tps        = 11.42;
    r.ttft_s         = 143.7;
    r.avg_watts      = 155.0;
    r.joules_per_tok = 13.57;
    r.peak_soc_c     = 51.0;
    assert(ps5lm::save_bench_results(res_path, { r }));
    const auto rload = ps5lm::load_bench_results(res_path);
    assert(rload.size() == 1);
    assert(rload[0].model_label == "Qwen4-35B-A3B");
    assert(std::fabs(rload[0].gen_tps - 11.42) < 0.001);
    assert(std::fabs(rload[0].moe_hit_rate - 92.4) < 0.05);

    const std::string table = ps5lm::format_benchmarks_table(rload);
    assert(table.find("Qwen4-35B-A3B") != std::string::npos);
    assert(table.find("32k q8_0") != std::string::npos);
    assert(table.find("11.42") != std::string::npos);
    unlink(res_path.c_str());
}

struct MockServer {
    int               listen_fd = -1;
    uint16_t          port      = 0;
    std::atomic<bool> stop{ false };
    std::atomic<bool> slow_mode{ false };
    std::atomic<int>  req_count{ 0 };
    std::thread       th;

    bool start() {
        listen_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd < 0) return false;
        int yes = 1;
        setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        sockaddr_in a = {};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (bind(listen_fd, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 || listen(listen_fd, 4) != 0) {
            return false;
        }
        socklen_t len = sizeof(a);
        if (getsockname(listen_fd, reinterpret_cast<sockaddr *>(&a), &len) != 0) return false;
        port = ntohs(a.sin_port);
        th = std::thread([this] { run(); });
        return true;
    }

    void finish() {
        stop = true;
        if (listen_fd >= 0) {
            shutdown(listen_fd, SHUT_RDWR);
            close(listen_fd);
            listen_fd = -1;
        }
        if (th.joinable()) th.join();
    }

    void run() {
        while (!stop) {
            const int cfd = accept(listen_fd, nullptr, nullptr);
            if (cfd < 0) break;
            char buf[8192];
            (void) recv(cfd, buf, sizeof(buf), 0);
            const int n = req_count.fetch_add(1);
            const char * hdr =
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: text/event-stream\r\n"
                "Cache-Control: no-cache\r\n"
                "Connection: close\r\n\r\n";
            (void) send(cfd, hdr, std::strlen(hdr), MSG_NOSIGNAL);

            if (slow_mode) {
                for (int i = 0; i < 40 && !stop; ++i) {
                    const char * ev = "data: {\"content\":\"tok\",\"stop\":false}\n\n";
                    if (send(cfd, ev, std::strlen(ev), MSG_NOSIGNAL) <= 0) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(150));
                }
            } else {
                const bool is_warm = (n % 2 == 0);
                const char * ev1 = "data: {\"content\":\"Hello\",\"stop\":false}\n\n";
                const char * ev2 = "data: {\"content\":\" world\",\"stop\":false}\n\n";
                const char * ev3 = is_warm
                    ? "data: {\"content\":\"\",\"stop\":true,\"timings\":{\"prompt_n\":12,\"predicted_n\":2,\"prompt_per_second\":100.0,\"predicted_per_second\":40.0}}\n\n"
                    : "data: {\"content\":\"\",\"stop\":true,\"timings\":{\"prompt_n\":512,\"predicted_n\":128,\"prompt_per_second\":64.5,\"predicted_per_second\":22.25,\"draft_n\":60,\"draft_n_accepted\":42}}\n\n";
                (void) send(cfd, ev1, std::strlen(ev1), MSG_NOSIGNAL);
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                (void) send(cfd, ev2, std::strlen(ev2), MSG_NOSIGNAL);
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                (void) send(cfd, ev3, std::strlen(ev3), MSG_NOSIGNAL);
            }
            close(cfd);
        }
    }
};

void test_runner_sse_and_cancel(const std::string & tmpdir) {
    MockServer srv;
    assert(srv.start());

    std::atomic<uint64_t> hits{ 100 };
    std::atomic<uint64_t> misses{ 10 };
    auto get_live = [&] {
        ps5lm::Live lv;
        lv.soc_power_w = 120.0f;
        lv.soc_temp    = 52.0f;
        lv.cpu_temp    = 59.0f;
        lv.fan         = 0.22f;
        lv.free_gib    = 0.42;
        lv.moe_hits    = hits.load();
        lv.moe_misses  = misses.load();
        if (srv.req_count.load() >= 1) {
            hits.store(190);
            misses.store(20);
        }
        return lv;
    };

    ps5lm::BenchRunner runner;
    runner.configure(tmpdir, srv.port, false, get_live, false, 128, 16);

    ps5lm::BenchJob job;
    job.active      = true;
    job.run_id      = "r-mock";
    job.model_path  = "/tmp/mock.gguf";
    job.model_label = "MockModel";
    job.mode        = "single";
    job.tiers       = { 8192 };
    job.index       = 0;

    ps5lm::Live snap = get_live();
    snap.model_label   = "MockModel";
    snap.model_arch    = "qwen4exp";
    snap.ctx           = 8192;
    snap.kv_type       = "q8_0";
    snap.moe_cache_gib = 6.5;
    snap.moe_cache_pct = 68.0;

    assert(runner.start_tier(job, snap, 10.0, true));
    std::string status;
    for (int i = 0; i < 200 && !runner.poll_tier_finished(status); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    assert(status == "ok");
    const auto view = runner.snapshot();
    assert(!view.running);
    assert(view.results.size() == 1);
    const auto & r = view.results[0];
    assert(r.status == "ok");
    assert(r.ctx == 8192 && r.kv_type == "q8_0");
    assert(r.prompt_n == 512 && r.predicted_n == 128);
    assert(std::fabs(r.prompt_tps - 64.5) < 0.01);
    assert(std::fabs(r.gen_tps - 22.25) < 0.01);
    assert(r.draft_n == 60 && r.draft_n_accepted == 42);
    assert(std::fabs(r.mtp_accept_pct - 70.0) < 0.1);
    assert(std::fabs(r.avg_watts - 120.0) < 0.1);
    assert(r.joules_per_tok > 5.0 && r.joules_per_tok < 6.0);
    assert(std::fabs(r.peak_soc_c - 52.0) < 0.1);
    assert(r.moe_hits == 90 && r.moe_misses == 10);
    assert(std::fabs(r.moe_hit_rate - 90.0) < 0.1);

    // Cancel mid-stream test.
    srv.slow_mode = true;
    assert(runner.start_tier(job, snap, 10.0, true));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    runner.cancel();
    status.clear();
    for (int i = 0; i < 100 && !runner.poll_tier_finished(status); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    assert(status == "cancelled");
    assert(runner.snapshot().results.size() == 2);
    assert(runner.snapshot().results[0].status == "cancelled");

    runner.clear_results();
    assert(runner.snapshot().results.empty());
    srv.finish();
}

}  // namespace

int main() {
    char tmpl[] = "/tmp/ps5lm_bench_test_XXXXXX";
    char * dir = mkdtemp(tmpl);
    assert(dir != nullptr);
    const std::string tmpdir = dir;

    test_plan_model_contexts();
    test_prompts();
    test_persistence(tmpdir);
    test_runner_sse_and_cancel(tmpdir);

    std::puts("bench_test: ok");
    return 0;
}
