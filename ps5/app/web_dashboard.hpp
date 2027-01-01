// Remote Pulse web dashboard served on port 8082 so a PC or phone browser
// can mirror the exact PS5 TV dashboard and control screen sleep, headless
// boot, model loading, settings, and logs with zero PS5 GPU rendering load.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "bench.hpp"
#include "settings.hpp"
#include "stats.hpp"
#include "updater.hpp"

#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace ps5lm {

struct WebDisplayState {
    bool ui_available      = false;
    bool screen_sleeping   = false;
    bool auto_sleep_screen = false;
    bool headless          = false;
};

struct WebCommand {
    enum class Kind {
        none,
        screen_sleep,
        set_settings,
        load,
        unload,
        io_probe,
        clear_scratch,
        debug_report,
        rescan,
        restart,
        quit,
        check_update,
        install_update,
        press,
        screenshot,
        bench_dl,
        bench_start,
        bench_cancel,
        bench_clear,
    } kind = Kind::none;
    bool        bool_val = false;
    std::string text;
    std::string text2;
};

// Pure JSON builder (also exercised directly by host unit tests).
std::string build_state_json(const Live & live, const Settings & settings,
                             const WebDisplayState & disp,
                             const std::string & io_note,
                             const std::string & debug_note,
                             int web_port, int api_port,
                             const UpdateView & update = UpdateView{},
                             const BenchView & bench = BenchView{});

class WebDashboard {
  public:
    WebDashboard() = default;
    ~WebDashboard();

    WebDashboard(const WebDashboard &) = delete;
    WebDashboard & operator=(const WebDashboard &) = delete;

    void start(int port, int api_port,
               std::function<Live()> get_live,
               std::string app_log_path,
               std::string llama_log_path,
               const Settings & initial_settings,
               const WebDisplayState & initial_disp);
    void stop();

    void set_settings(const Settings & s);
    void set_display_state(const WebDisplayState & disp);
    void set_notes(const std::string & io_note, const std::string & debug_note);
    void set_update(const UpdateView & u);
    void set_bench(const BenchView & b);
    bool pop_command(WebCommand & out);
    int  bound_port() const { return bound_port_.load(); }

  private:
    struct WebClientCtx {
        WebDashboard * self;
        int            fd;
    };
    static void * client_entry(void * arg);
    void run();
    void handle_client(int fd);
    void push_command(WebCommand cmd);

    int                   port_     = 8082;
    int                   api_port_ = 8081;
    std::atomic<int>      bound_port_{ 0 };
    std::function<Live()> get_live_;
    std::string           app_log_path_;
    std::string           llama_log_path_;

    std::atomic<bool> running_{ false };
    std::atomic<int>  active_clients_{ 0 };
    std::thread       accept_thread_;
    int               listen_fd_ = -1;

    std::mutex             state_mu_;
    Settings               settings_;
    WebDisplayState        disp_;
    std::string            io_note_;
    std::string            debug_note_;
    UpdateView             update_;
    BenchView              bench_;

    std::mutex             cmd_mu_;
    std::deque<WebCommand> cmds_;
};

}  // namespace ps5lm
