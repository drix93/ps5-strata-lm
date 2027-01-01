// The model market: search Hugging Face for GGUF models, show which files
// fit this console, and download one into the models folder. Network work
// runs on its own thread; the screen reads a snapshot.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ps5lm {

struct MarketFilePart {
    std::string name;    // repo-relative path ("UD-IQ2_XS/...-00002-of-00002.gguf")
    std::string sha256;
    uint64_t    bytes = 0;
};

struct MarketFile {
    std::string name;            // repo-relative path of primary/first shard
    std::string sha256;          // from the repository's LFS pointer
    uint64_t    bytes       = 0; // primary shard size
    uint64_t    total_bytes = 0; // sum of primary + extra_parts (for disk space & UI)
    std::vector<MarketFilePart> extra_parts;  // sibling shards (-00002-of-N .. -0000N-of-N)
    std::string plan;            // the planner's line, once its header was read
    int         fits       = -1; // 1 fits, 0 won't fit, -1 pending, -2 unknown/error
    bool        strata_moe = false;
    bool        checking   = false;  // its header is being read
};

struct MarketRepo {
    std::string id;              // "unsloth/Qwen3.8-27B-GGUF"
    uint64_t    downloads = 0;
    std::vector<MarketFile> files;  // filled when the repository is opened
};

// One file to download, by name.
struct MarketJob {
    std::string repo, file, sha256, dir;
    uint64_t    bytes = 0;
};

enum class DownloadState : uint8_t { queued, running, retrying, paused, failed, done };

// A queued file. The queue is kept in /data/PS5LM/downloads.json, and the
// partial file (name.gguf.part) plus bitmap (name.gguf.pieces) stay on disk,
// so a download carries on after a dropped connection, a pause or a restart.
struct Download : MarketJob {
    DownloadState state = DownloadState::queued;
    uint64_t    done    = 0;     // bytes fetched
    uint64_t    resume  = 0;     // contiguous bytes done from the start of the file
    double      mbps    = 0;     // over the last seconds, while it runs
    int         attempt = 0;     // retries since the last progress
    std::string note;            // "Saved to …", the error, or why it waits
};

struct MarketView {
    std::string query;
    bool        busy = false;    // a search or listing is running
    std::string status;          // the last error or note, for the screen
    std::vector<MarketRepo> repos;
    int         open = -1;       // the repository whose files are listed
    std::vector<Download> downloads;  // the queue, oldest first
    int         saved = 0;       // downloads finished since the app started
    std::string note;            // the last download refused or finished, for the Get models page
};

// Pure helper: parses Hugging Face /api/models/<id>/tree/main?recursive=true
// JSON, groups split shards, filters mmproj and helper files (when main models
// exist), sorts ascending by total_bytes, and marks >45 GiB as won't fit.
std::vector<MarketFile> parse_hf_tree_ggufs(const std::string & json_body);

class Market {
  public:
    Market() = default;
    ~Market();

    // budget_gib: GPU memory free before any model, for the fit column.
    void start(double budget_gib);
    void set_plan_limits(uint32_t ctx_cap, const std::string & kv_type);
    MarketView snapshot();

    void search(const std::string & query);
    void open_repo(int index);
    void plan_file(int repo, int file);  // reads its header (range request)
    bool job(int repo, int file, const std::string & dir, MarketJob * out);
    bool jobs(int repo, int file, const std::string & dir, std::vector<MarketJob> * out,
              uint64_t * total_bytes = nullptr);

    // The queue. `free_gib`: room on the drive it goes to, or -1 when unknown
    // (the check is skipped). False, with the reason in the view's note, when
    // it does not fit or is queued already.
    bool enqueue(const MarketJob & job, double free_gib);
    bool enqueue_all(const std::vector<MarketJob> & jobs, double free_gib);
    void pause(int index);    // stops it, keeping the partial file
    void resume(int index);   // a paused or failed one goes back in the queue
    void remove(int index);   // cancels it and deletes the partial file; a finished one only leaves the list
    void load_queue();        // at start: what was queued or running carries on

  private:
    void submit_browse(std::function<void(uint64_t gen)> job);
    void ensure_browse_thread();
    void do_open_repo(int index, const std::string & id, uint64_t gen);
    void start_plan_worker();
    void worker();            // the download thread: the queue in order, one at a time
    bool fetch(Download & d); // one download to the end, retrying; false when stopped
    void save_queue();        // under mutex_

    std::mutex mutex_;
    MarketView view_;
    double     budget_gib_ = 0;
    uint32_t   ctx_cap_    = 65536;
    std::string kv_type_   = "auto";

    // Serialized browse queue (never drops open_repo while search is running).
    std::mutex                       browse_mu_;
    std::condition_variable          browse_cv_;
    std::thread                      browse_thread_;
    bool                             browse_started_  = false;
    bool                             browse_shutdown_ = false;
    std::function<void(uint64_t)>    pending_browse_;
    uint64_t                         browse_gen_      = 0;
    std::atomic<bool>                browsing_{ false };

    struct PlanJob {
        std::string repo;
        std::string file;
        uint64_t    bytes       = 0;
        uint64_t    total_bytes = 0;
    };
    std::vector<PlanJob> plans_;           // fit checks asked for, newest last
    std::atomic<bool>    planning_{ false };  // their thread runs
    std::atomic<bool>    working_{ false };   // the worker thread runs
    std::atomic<bool>    dl_active_{ false }; // a download is actively transferring
    std::atomic<int>     stop_{ 0 };          // 1 pause, 2 cancel the running download
};

}  // namespace ps5lm
