#pragma once

#include <glib.h>
#include <filesystem>

struct SessionOptions {
    bool resume = false;
    bool fullscreen = false;
};

inline std::filesystem::path snapshot_path(const std::filesystem::path& rom, bool manual) {
    const auto name = rom.parent_path().filename().string() + "-" + rom.filename().string();
    return std::filesystem::path(g_get_user_data_dir()) / "gamestation" / "saves" / "snes" /
        (name + (manual ? ".manual.state" : ".resume.state"));
}

inline std::filesystem::path resume_snapshot(const std::filesystem::path& rom) {
    std::error_code auto_error, manual_error;
    const auto automatic = snapshot_path(rom, false);
    const auto manual = snapshot_path(rom, true);
    const auto auto_time = std::filesystem::last_write_time(automatic, auto_error);
    const auto manual_time = std::filesystem::last_write_time(manual, manual_error);
    if (!manual_error && (auto_error || manual_time > auto_time)) return manual;
    if (!auto_error) return automatic;
    return {};
}
