// Dual-source in-app updater for PS5LM Strata: checks both the local Mesh
// Drive staging folder (/data/ps5-drive/<titleId>) and GitHub Releases
// (drix93/ps5-strata-lm update-manifest.json), verifies fSELF magic and
// SHA-256, and swaps eboot.bin + sce_sys/param.json atomically in-place.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace ps5lm {

enum class UpdateState : uint8_t {
    idle,
    checking,
    available,
    downloading,
    verifying,
    applying,
    ready_restart,
    failed,
};

struct SemVer {
    int  major = 0;
    int  minor = 0;
    int  patch = 0;
    bool valid = false;
};

SemVer parse_semver(const std::string & s);
SemVer parse_content_version(const std::string & cv);
bool   semver_newer(const SemVer & cand, const SemVer & cur);
inline const char * update_state_name(UpdateState s) {
    switch (s) {
        case UpdateState::idle:          return "idle";
        case UpdateState::checking:      return "checking";
        case UpdateState::available:     return "available";
        case UpdateState::downloading:   return "downloading";
        case UpdateState::verifying:     return "verifying";
        case UpdateState::applying:      return "applying";
        case UpdateState::ready_restart: return "ready_restart";
        case UpdateState::failed:        return "failed";
        default:                         return "idle";
    }
}

struct UpdateView {
    UpdateState state = UpdateState::idle;
    std::string current_version;
    std::string latest_version;
    std::string source;   // "ps5-drive", "github", or ""
    std::string tag;
    std::string notes;
    std::string status;
    std::string error;
    float       progress  = 0.0f;
    bool        available = false;
    bool        checked   = false;
};

struct UpdaterConfig {
    std::string current_version;
    std::string title_id         = "PPSA99582";
    std::string staged_dir       = "/data/ps5-drive/PPSA99582";
    std::string install_dir;      // empty -> resolve from /user/app/<titleId>/mount.lnk
    std::string user_param_path;  // empty -> /user/app/<titleId>/sce_sys/param.json
    std::string releases_api_url = "https://api.github.com/repos/drix93/ps5-strata-lm/releases?per_page=8";

    using FetchFn = std::function<bool(const std::string & url,
                                       const std::function<bool(const char *, size_t)> & sink,
                                       int64_t * content_length,
                                       std::string & err)>;
    FetchFn fetch_fn;
};

class Updater {
  public:
    Updater() = default;

    void configure(UpdaterConfig cfg);
    void check_async(bool local_only = false);
    void install_async();

    UpdateView snapshot() const;

    // Synchronous entry points (used directly by host unit tests).
    UpdateView check_now(bool local_only = false);
    UpdateView install_now();

  private:
    struct PendingFile {
        std::string rel_path;      // e.g. "eboot.bin" or "sce_sys/param.json"
        std::string src_url;       // remote URL (github) or empty (local)
        std::string src_local;     // local path (ps5-drive) or empty (remote)
        uint64_t    expected_size = 0;
        std::string expected_sha256; // lowercase hex (optional for local)
        bool        is_eboot      = false;
    };

    struct Candidate {
        bool                     valid = false;
        SemVer                   ver;
        std::string              version_str;
        std::string              source;
        std::string              tag;
        std::string              notes;
        std::vector<PendingFile> files;
    };

    Candidate check_local_locked(const UpdaterConfig & cfg);
    Candidate check_github_locked(const UpdaterConfig & cfg, std::string & err_out);
    void set_status(UpdateState st, const std::string & status, const std::string & err = {}, float progress = -1.0f);

    mutable std::mutex mu_;
    UpdaterConfig      cfg_;
    UpdateView         view_;
    Candidate          cand_;
    std::atomic<bool>  busy_{ false };
};

}  // namespace ps5lm
