// PS5LM's screen, three pages switched with L1/R1:
//   - Dashboard: a bento grid of live tiles in the language of
//     ps5-homebrew-ui's "Pulse Dashboard" design (its palette, grid, panels,
//     focus ring and spatial navigation). Cross on the Model tile opens the
//     model's details, Triangle the model library.
//   - Settings: a rail of categories and rows of toggles and steppers, after
//     the kit's "Control Room" design, in the Pulse palette.
//   - Logs: app.log and llama.log, scrollable.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "bench.hpp"
#include "market.hpp"
#include "settings.hpp"
#include "stats.hpp"
#include "updater.hpp"

#include "core/input.hpp"
#include "core/tween.hpp"
#include "gfx/backdrop_spec.hpp"
#include "gfx/draw_list.hpp"
#include "ui/feedback.hpp"
#include "ui/fonts.hpp"
#include "ui/motion.hpp"

#include <string>
#include <vector>

namespace ps5lm {

struct DashboardFrame {
    hui::gfx::BackdropSpec backdrop;
    hui::gfx::DrawList     scene;
    hui::gfx::DrawList     overlay;
    bool                   glass         = false;
    std::uint32_t          glass_texture = 0;
};

class Dashboard {
  public:
    static constexpr int kTiles = 8;
    static constexpr int kPages = 5;
    static constexpr int kLogsPage = 2;
    static constexpr int kMarketPage = 3;
    static constexpr int kDownloadsPage = 4;

    explicit Dashboard(const hui::ui::Fonts & fonts) : fonts_(fonts) { ring_.snap(ring_rect()); }

    void set_live(const Live & live) { live_ = live; }
    // Slow work in progress: a spinner and these lines over everything, and
    // no input until it is cleared (empty title).
    void set_busy(std::string title, std::string text = {}) {
        busy_title_ = std::move(title);
        busy_text_ = std::move(text);
    }
    bool busy() const { return !busy_title_.empty(); }
    // The last debug report, for its row in Settings: where it went, or why not.
    void set_debug_note(std::string note) { debug_note_ = std::move(note); }
    void set_io_probe_note(std::string note) { io_probe_note_ = std::move(note); }
    void set_update(UpdateView view) { update_ = std::move(view); }
    // The first start without /data: get full storage and come back, or go
    // on in the app's own space (`room`, from param.json). Over everything
    // until answered, with storage_hen or storage_app.
    void ask_storage(std::string title_id, std::string room, std::string firmware) {
        storage_title_ = std::move(title_id);
        storage_room_ = std::move(room);
        storage_firmware_ = std::move(firmware);
        storage_open_ = true;
    }
    void open_library();  // over the dashboard, cursor on the loaded model
    void open_bench(const std::string & model_path = {});
    void set_bench(BenchView view) { bench_ = std::move(view); }
    void set_settings(const Settings & s) {
        settings_ = s;
        if (!ports_draft_dirty_) {
            draft_api_port_ = s.api_port;
            draft_web_port_ = s.web_port;
        }
    }
    void discard_port_drafts() {
        draft_api_port_    = settings_.api_port;
        draft_web_port_    = settings_.web_port;
        ports_draft_dirty_ = false;
    }
    const Settings & settings() const { return settings_; }
    void set_logs(std::vector<std::string> app, std::vector<std::string> llama);
    void set_market(MarketView view) { market_ = std::move(view); }
    int  page() const { return page_; }
    void show_page(int page) {
        page_from_ = page_;
        page_ = page;
        page_age_ = 0;
        if (page == kMarketPage && !market_searched_) {
            market_searched_ = true;
            request_ = { Request::market_search, "" };  // the popular list, as arriving with R1 does
        }
    }
    void update(const hui::InputFrame & input, float dt, hui::ui::Feedback & feedback);
    void draw(DashboardFrame & frame) const;

    // What the user asked for, once: load or unload a model, or the settings
    // changed (read them with settings()).
    struct Request {
        enum Kind { none, load, unload, settings, clear_scratch, market_search, market_open, market_plan, market_download,
                    market_download_unload, download_pause, download_resume, download_remove, storage_hen,
                    storage_app, debug_report, io_probe, sleep_screen, toggle_headless, check_update, install_update,
                    restart_ports, bench_start, bench_cancel, bench_clear } kind = none;
        std::string path;   // a model, a market query, or the folder a download goes to (empty: the setting)
        int repo = -1, file = -1;  // a market file, or (repo) a download's index
        std::string extra;  // benchmark scope ("all", "quick", or exact ctx integer)
    };
    Request take_request() {
        Request r = request_;
        request_ = {};
        return r;
    }

  private:
    hui::gfx::Rect ring_rect() const;
    void draw_tile(hui::gfx::DrawList & list, int tile) const;
    void draw_content(hui::gfx::DrawList & list, int tile, const hui::gfx::Rect & r, float t) const;
    void draw_header(hui::gfx::DrawList & list) const;
    void draw_library(hui::gfx::DrawList & list, std::uint32_t glass) const;
    void draw_hints(DashboardFrame & frame) const;
    void draw_tabs(hui::gfx::DrawList & list) const;
    void draw_details(hui::gfx::DrawList & list, std::uint32_t glass) const;
    void draw_ip_overlay(hui::gfx::DrawList & list, std::uint32_t glass) const;
    void draw_bench(hui::gfx::DrawList & list, std::uint32_t glass) const;
    void update_bench(const hui::InputFrame & input, hui::ui::Feedback & feedback);
    void draw_usage_details(hui::gfx::DrawList & list, const hui::gfx::Rect & panel) const;
    void draw_power_details(hui::gfx::DrawList & list, const hui::gfx::Rect & panel) const;
    void draw_settings(hui::gfx::DrawList & list) const;
    void draw_logs(hui::gfx::DrawList & list) const;
    void update_dashboard(const hui::InputFrame & input, hui::ui::Feedback & feedback);
    void update_settings(const hui::InputFrame & input, hui::ui::Feedback & feedback);
    void update_logs(const hui::InputFrame & input, hui::ui::Feedback & feedback);
    void update_market(const hui::InputFrame & input, hui::ui::Feedback & feedback);
    void start_download(hui::ui::Feedback & feedback);
    void update_downloads(const hui::InputFrame & input, hui::ui::Feedback & feedback);
    void draw_downloads(hui::gfx::DrawList & list) const;
    void draw_market(hui::gfx::DrawList & list) const;
    const std::vector<std::string> & log_view() const { return log_llama_ ? llama_view_ : app_view_; }
    void refilter_logs();

    const hui::ui::Fonts & fonts_;
    Live        live_;
    Request     request_;

    float age_   = 0;  // seconds since start: the entrance
    float clock_ = 0;  // idle motion
    std::string busy_title_, busy_text_;
    void draw_busy(hui::gfx::DrawList & list) const;
    bool  storage_open_ = false;
    int   storage_choice_ = 0;     // 0 the HEN, 1 the app's own space
    std::string storage_title_, storage_room_, storage_firmware_;
    std::string debug_note_ = "Logs, settings and the console's state in one file";
    std::string io_probe_note_ = "Press Cross to run";
    void draw_storage(hui::gfx::DrawList & list) const;
    bool  debug_confirm_ = false;  // the popup before the first debug report
    bool  klog_confirm_ = false;   // the popup before Kernel log in reports goes on
    bool  headless_confirm_ = false; // the popup before restarting into headless boot
    bool  update_confirm_ = false; // the popup before applying an in-place update
    UpdateView update_;
    void draw_notice(hui::gfx::DrawList & list, const char * title, const char * head, const char * body,
                     const char * tip, const char * yes, const char * no) const;
    void update_storage(const hui::InputFrame & input, hui::ui::Feedback & feedback);
    int   focus_ = 0;
    int   came_from_ = -1;
    hui::Direction came_by_ = hui::Direction::none;
    hui::ui::SpringRect   ring_;
    hui::tween::Spring    lift_[kTiles];
    hui::ui::Pulse        refusal_;
    float refusal_x_ = 0, refusal_y_ = 0;

    bool  library_open_ = false;
    int   library_cursor_ = 0;
    hui::tween::Spring library_;   // 0 closed, 1 open
    hui::tween::Spring cursor_y_;  // the highlight's slot
    int slot(int row) const;       // a model row's line in the list, after the section headers

    bool details_open_ = false;
    int  detail_tile_ = 0;         // which tile the open details belong to
    hui::tween::Spring details_;   // 0 closed, 1 open

    bool               ip_open_ = false;
    hui::tween::Spring ip_panel_;   // 0 closed, 1 open

    BenchView          bench_;
    bool               bench_open_ = false;
    hui::tween::Spring bench_panel_;
    int                bench_row_ = 0;         // 0 model, 1 context scope, 2 start button
    int                bench_model_idx_ = 0;   // index into fitting models
    int                bench_scope_idx_ = 0;   // 0 all fitting, 1 quick, 2+ specific ctx tier
    int                bench_scroll_ = 0;      // saved results scroll offset
    bool               bench_clear_confirm_ = false;
    std::string        bench_prefill_model_;

    int   page_ = 0;
    int   page_from_ = 0;
    float page_age_ = 10;          // seconds since the page changed

    Settings settings_;
    uint16_t draft_api_port_    = 8081;
    uint16_t draft_web_port_    = 8082;
    bool     ports_draft_dirty_ = false;
    int   setting_category_ = 0;
    int   setting_row_ = 0;
    bool  in_rows_ = false;        // the focus is on the rows, not the rail
    hui::ui::SpringRect setting_focus_;

    std::vector<std::string> app_log_, llama_log_;    // as read
    std::vector<std::string> app_view_, llama_view_;  // after the filter
    bool  log_llama_ = false;
    bool  log_errors_ = false;
    int   log_scroll_ = 0;         // lines up from the newest

    MarketView market_;
    int   market_chip_ = 0;        // which search the chips select
    int   market_repo_ = 0;        // cursor in the repositories
    int   market_file_ = 0;        // cursor in the open repository's files
    bool  market_files_ = false;   // the cursor is in the files
    bool  market_searched_ = false;
    bool  market_confirm_ = false;  // asking whether to unload the model first
    bool  market_space_ = false;    // telling that the download does not fit where it would go
    float market_preview_timer_ = 0.0f;  // debounce before auto-opening highlighted repo
    int   market_preview_repo_ = -1;     // last repo index we queued a preview open for
    std::string market_dir_;        // where this download goes instead of the setting, or empty
    int   dl_cursor_ = 0;           // the Downloads page's row
    int   dl_confirm_ = -1;         // the row Square was pressed on once (a second press deletes)
    mutable char size_text_[64] = {};
};

}  // namespace ps5lm
