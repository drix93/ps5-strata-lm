// What the user can change on the Settings page, kept in
// /data/PS5LM/settings.json. Unknown or missing keys keep their defaults, so
// an old file still loads after a new setting is added.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>

namespace ps5lm {

struct Settings {
    bool        auto_load = false;  // load default_model at launch
    std::string default_model;      // a path from the library, or empty
    uint32_t    ctx_cap   = 65536;  // the planner's longest context
    std::string kv_type   = "auto"; // "auto", "f16", "q8_0" or "q4_0"
    bool        sounds    = true;
    bool        tools     = true;   // file tools in the browser chat, inside the scratch folder
    uint32_t    scratch_limit_gib = 2;  // warn when the scratch folder grows past this
    std::string download_dir = "/data/PS5LM/models";  // where the market saves models
    bool        kernel_log = false; // debug reports add the kernel log from klogsrv, when it runs
    bool        debug_report_seen = false;  // the first debug report's popup was confirmed
    bool        auto_sleep_screen = false;  // blank TV automatically while generating
    bool        headless = false;   // skip TV OpenGL display on boot to reclaim ~420 MiB GDDR6
    uint16_t    api_port = 8081;    // llama-server HTTP API & web chat port
    uint16_t    web_port = 8082;    // Remote Pulse web dashboard port

    bool operator==(const Settings &) const = default;
};

Settings load_settings(const char * path);
bool     save_settings(const char * path, const Settings & s);
bool     apply_settings_json_patch(Settings & s, const std::string & patch_json,
                                   bool & headless_changed, bool & planner_changed,
                                   bool * ports_changed = nullptr);

}  // namespace ps5lm
