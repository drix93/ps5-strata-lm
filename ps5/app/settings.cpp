// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <fstream>

namespace ps5lm {

namespace {

bool valid_kv_type(const std::string & v) {
    return v == "auto" || v == "f16" || v == "q8_0" || v == "q4_0";
}

bool valid_ctx_cap(uint32_t v) {
    constexpr std::array<uint32_t, 6> kAllowed = { 4096, 8192, 16384, 32768, 65536, 131072 };
    for (uint32_t c : kAllowed) {
        if (v == c) {
            return true;
        }
    }
    return false;
}

bool valid_port(int64_t p) {
    return p >= 1024 && p <= 65535;
}

}  // namespace

Settings load_settings(const char * path) {
    Settings      s;
    std::ifstream in(path);
    if (!in) {
        return s;
    }
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_object()) {
        return s;
    }
    s.auto_load     = j.value("auto_load", s.auto_load);
    s.default_model = j.value("default_model", s.default_model);
    s.ctx_cap       = j.value("ctx_cap", s.ctx_cap);
    s.kv_type       = j.value("kv_type", s.kv_type);
    s.sounds        = j.value("sounds", s.sounds);
    s.tools         = j.value("tools", s.tools);
    s.scratch_limit_gib = j.value("scratch_limit_gib", s.scratch_limit_gib);
    s.download_dir  = j.value("download_dir", s.download_dir);
    s.kernel_log    = j.value("kernel_log", s.kernel_log);
    s.debug_report_seen = j.value("debug_report_seen", s.debug_report_seen);
    s.auto_sleep_screen = j.value("auto_sleep_screen", s.auto_sleep_screen);
    s.headless      = j.value("headless", s.headless);
    if (j.contains("api_port") && (j["api_port"].is_number_integer() || j["api_port"].is_number_unsigned())) {
        const int64_t p = j["api_port"].get<int64_t>();
        s.api_port = valid_port(p) ? static_cast<uint16_t>(p) : uint16_t(8081);
    }
    if (j.contains("web_port") && (j["web_port"].is_number_integer() || j["web_port"].is_number_unsigned())) {
        const int64_t p = j["web_port"].get<int64_t>();
        s.web_port = valid_port(p) ? static_cast<uint16_t>(p) : uint16_t(8082);
    }
    if (s.api_port == s.web_port) {
        s.web_port = (s.api_port == 8082) ? uint16_t(8083) : uint16_t(8082);
    }
    return s;
}

bool save_settings(const char * path, const Settings & s) {
    const nlohmann::json j = {
        { "auto_load", s.auto_load }, { "default_model", s.default_model }, { "ctx_cap", s.ctx_cap },
        { "kv_type", s.kv_type },     { "sounds", s.sounds },       { "tools", s.tools },
        { "scratch_limit_gib", s.scratch_limit_gib }, { "download_dir", s.download_dir },
        { "kernel_log", s.kernel_log }, { "debug_report_seen", s.debug_report_seen },
        { "auto_sleep_screen", s.auto_sleep_screen }, { "headless", s.headless },
        { "api_port", s.api_port }, { "web_port", s.web_port },
    };
    std::ofstream out(path);
    out << j.dump(2) << "\n";
    return (bool) out;
}

bool apply_settings_json_patch(Settings & s, const std::string & patch_json,
                               bool & headless_changed, bool & planner_changed,
                               bool * ports_changed) {
    headless_changed = false;
    planner_changed  = false;
    if (ports_changed) {
        *ports_changed = false;
    }
    const nlohmann::json j = nlohmann::json::parse(patch_json, nullptr, false);
    if (!j.is_object()) {
        return false;
    }

    // Validate constrained fields before mutating s.
    if (j.contains("kv_type")) {
        if (!j["kv_type"].is_string() || !valid_kv_type(j["kv_type"].get<std::string>())) {
            return false;
        }
    }
    if (j.contains("ctx_cap")) {
        if (!j["ctx_cap"].is_number_unsigned() && !j["ctx_cap"].is_number_integer()) {
            return false;
        }
        const int64_t raw = j["ctx_cap"].get<int64_t>();
        if (raw < 0 || !valid_ctx_cap(static_cast<uint32_t>(raw))) {
            return false;
        }
    }
    if (j.contains("scratch_limit_gib")) {
        if (!j["scratch_limit_gib"].is_number_unsigned() && !j["scratch_limit_gib"].is_number_integer()) {
            return false;
        }
        const int64_t raw = j["scratch_limit_gib"].get<int64_t>();
        if (raw < 1 || raw > 100) {
            return false;
        }
    }
    uint16_t next_api_port = s.api_port;
    uint16_t next_web_port = s.web_port;
    if (j.contains("api_port")) {
        if (!j["api_port"].is_number_unsigned() && !j["api_port"].is_number_integer()) {
            return false;
        }
        const int64_t raw = j["api_port"].get<int64_t>();
        if (!valid_port(raw)) {
            return false;
        }
        next_api_port = static_cast<uint16_t>(raw);
    }
    if (j.contains("web_port")) {
        if (!j["web_port"].is_number_unsigned() && !j["web_port"].is_number_integer()) {
            return false;
        }
        const int64_t raw = j["web_port"].get<int64_t>();
        if (!valid_port(raw)) {
            return false;
        }
        next_web_port = static_cast<uint16_t>(raw);
    }
    if (next_api_port == next_web_port) {
        return false;
    }

    const Settings before = s;
    if (j.contains("auto_load") && j["auto_load"].is_boolean()) {
        s.auto_load = j["auto_load"].get<bool>();
    }
    if (j.contains("default_model") && j["default_model"].is_string()) {
        s.default_model = j["default_model"].get<std::string>();
    }
    if (j.contains("ctx_cap")) {
        s.ctx_cap = static_cast<uint32_t>(j["ctx_cap"].get<int64_t>());
    }
    if (j.contains("kv_type")) {
        s.kv_type = j["kv_type"].get<std::string>();
    }
    if (j.contains("sounds") && j["sounds"].is_boolean()) {
        s.sounds = j["sounds"].get<bool>();
    }
    if (j.contains("tools") && j["tools"].is_boolean()) {
        s.tools = j["tools"].get<bool>();
    }
    if (j.contains("scratch_limit_gib")) {
        s.scratch_limit_gib = static_cast<uint32_t>(j["scratch_limit_gib"].get<int64_t>());
    }
    if (j.contains("download_dir") && j["download_dir"].is_string()) {
        s.download_dir = j["download_dir"].get<std::string>();
    }
    if (j.contains("kernel_log") && j["kernel_log"].is_boolean()) {
        s.kernel_log = j["kernel_log"].get<bool>();
    }
    if (j.contains("auto_sleep_screen") && j["auto_sleep_screen"].is_boolean()) {
        s.auto_sleep_screen = j["auto_sleep_screen"].get<bool>();
    }
    if (j.contains("headless") && j["headless"].is_boolean()) {
        s.headless = j["headless"].get<bool>();
    }
    s.api_port = next_api_port;
    s.web_port = next_web_port;

    headless_changed = (s.headless != before.headless);
    planner_changed  = (s.ctx_cap != before.ctx_cap || s.kv_type != before.kv_type);
    if (ports_changed) {
        *ports_changed = (s.api_port != before.api_port || s.web_port != before.web_port);
    }
    return true;
}

}  // namespace ps5lm
