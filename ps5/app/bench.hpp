// In-app model benchmark engine for PS5LM Strata.
//
// Runs deterministic loopback SSE /completion probes (warmup + timed run)
// against llama-server while sampling Live telemetry (power, thermals, fan,
// and Strata MoE cache hit/miss deltas). Multi-context sweeps persist the
// active job in bench-job.json across LoadExec restarts without mutating
// settings.json, and completed results persist immediately to benchmarks.json
// and benchmarks.txt.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "stats.hpp"

#include <pthread.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace ps5lm {

struct BenchResult {
    std::string id;
    std::string timestamp;
    std::string run_id;
    std::string app_version;
    std::string model_file;
    std::string model_label;
    std::string model_arch;
    std::string preset;
    double      model_size_gib = 0.0;
    std::string status;  // "ok", "failed", "cancelled"
    std::string error;

    uint32_t    ctx           = 0;
    std::string kv_type;
    double      kv_gib        = 0.0;
    double      free_gib      = 0.0;
    double      moe_cache_gib = 0.0;
    double      moe_cache_pct = 0.0;
    bool        strata_moe    = false;
    bool        use_mtp       = false;
    bool        headless      = false;
    bool        quick_prompt  = false;

    int         prompt_target_tokens = 0;
    int         prompt_n             = 0;
    int         predicted_n          = 0;
    double      prompt_tps           = 0.0;
    double      gen_tps              = 0.0;
    double      ttft_s               = 0.0;
    double      total_s              = 0.0;

    int         draft_n          = 0;
    int         draft_n_accepted = 0;
    double      mtp_accept_pct   = -1.0;

    uint64_t    moe_hits     = 0;
    uint64_t    moe_misses   = 0;
    double      moe_hit_rate = -1.0;

    double      avg_watts      = 0.0;
    double      peak_watts     = 0.0;
    double      joules_per_tok = 0.0;
    double      peak_soc_c     = -1000.0;
    double      peak_cpu_c     = -1000.0;
    double      peak_fan_pct   = -1.0;
};

struct BenchJob {
    bool                  active          = false;
    bool                  loading_started = false;
    bool                  quick_prompt    = false;
    std::string           run_id;
    std::string           model_path;
    std::string           model_label;
    std::string           mode;  // "all", "quick", "single"
    std::vector<uint32_t> tiers;
    int                   index = 0;
};

struct BenchView {
    bool        running        = false;
    bool        cancelling     = false;
    bool        finished_event = false;
    bool        needs_restart  = false;
    std::string phase = "idle";  // idle, loading, warming, prefilling, generating, switching, done, failed, cancelled
    std::string model_file;
    std::string model_label;
    std::string kv_type;
    std::string status;
    std::string error;
    int         tier_index           = 0;
    int         tier_count           = 0;
    uint32_t    current_ctx          = 0;
    int         prompt_target_tokens = 0;
    int         tokens_done          = 0;
    int         tokens_target        = 128;
    double      live_tps             = 0.0;
    double      elapsed_s            = 0.0;
    std::vector<BenchResult> results;  // newest first, up to 200 entries
};

// Target prompt length in tokens for a given context tier.
int bench_prompt_target_tokens(uint32_t ctx, bool quick_prompt);

// Deterministic varied engineering passage sized to roughly target_tokens * 4 bytes.
std::string bench_prompt_for_ctx(uint32_t ctx, bool quick_prompt);

// Job persistence (survives LoadExec restarts without modifying settings.json).
BenchJob load_bench_job(const std::string & path);
bool     save_bench_job(const std::string & path, const BenchJob & job);
void     clear_bench_job(const std::string & path);

// Results persistence and human-readable summary table.
std::vector<BenchResult> load_bench_results(const std::string & path);
bool                     save_bench_results(const std::string & path, const std::vector<BenchResult> & results);
std::string              format_benchmarks_table(const std::vector<BenchResult> & results);
bool                     write_benchmarks_txt(const std::string & dir, const std::vector<BenchResult> & results);

// Timestamp helper ("YYYY-MM-DD HH:MM:SS" / compact id).
std::string bench_now_iso();
std::string bench_make_id(const std::string & prefix);

class BenchRunner {
  public:
    static constexpr int kDefaultPredictTokens = 128;
    static constexpr int kWarmupPredictTokens  = 16;
    static constexpr int kMaxResults           = 200;

    BenchRunner() = default;
    ~BenchRunner();

    BenchRunner(const BenchRunner &) = delete;
    BenchRunner & operator=(const BenchRunner &) = delete;

    void configure(std::string dir, uint16_t api_port, bool headless, std::function<Live()> get_live,
                   bool mirror_ps5_drive = true, int predict_tokens = kDefaultPredictTokens,
                   int warmup_tokens = kWarmupPredictTokens);

    void set_api_port(uint16_t api_port);
    void set_headless(bool headless);
    void set_loading_view(const BenchJob & job, uint32_t ctx, const std::string & kv_type);
    void set_switching_view(const BenchJob & job, uint32_t next_ctx);
    void set_idle_message(const std::string & phase, const std::string & status, const std::string & error = {});

    // Starts benchmarking the current tier (`job.tiers[job.index]`) on a worker thread.
    // Returns false if a benchmark thread is already running.
    bool start_tier(const BenchJob & job, const Live & live_snapshot,
                    double model_size_gib = 0.0, bool use_mtp = false);

    // Returns true once when the active tier thread has finished and joins it.
    bool poll_tier_finished(std::string & status_out);

    void cancel();
    void stop();

    void record_result(BenchResult res);
    void clear_results();
    BenchView snapshot() const;

  private:
    struct WorkerCtx {
        BenchRunner * self = nullptr;
        BenchJob      job;
        Live          live_snapshot;
        double        model_size_gib = 0.0;
        bool          use_mtp        = false;
    };

    static void * worker_entry(void * arg);
    void          run_tier(const BenchJob & job, const Live & live_snapshot, double model_size_gib, bool use_mtp);
    void          save_results_locked();

    bool run_completion(const std::string & prompt, int n_predict, int timeout_s, bool timed,
                        std::string & error_out,
                        int & prompt_n_out, int & pred_n_out,
                        double & prompt_tps_out, double & gen_tps_out,
                        double & ttft_s_out, double & wall_s_out,
                        int & draft_n_out, int & draft_acc_out,
                        double & avg_w_out, double & peak_w_out,
                        double & peak_soc_out, double & peak_cpu_out, double & peak_fan_out);

    void set_active_fd(int fd);
    void shutdown_active_fd();

    mutable std::mutex    mu_;
    std::string           dir_;
    std::string           results_path_;
    uint16_t              api_port_         = 8081;
    bool                  headless_         = false;
    bool                  mirror_ps5_drive_ = true;
    int                   predict_tokens_   = kDefaultPredictTokens;
    int                   warmup_tokens_    = kWarmupPredictTokens;
    std::function<Live()> get_live_;

    BenchView             view_;
    std::atomic<bool>     cancel_{ false };
    std::atomic<bool>     worker_done_{ false };
    std::string           worker_status_;

    pthread_t             thread_{};
    bool                  thread_joinable_ = false;

    std::mutex            fd_mu_;
    int                   active_fd_ = -1;
};

}  // namespace ps5lm
