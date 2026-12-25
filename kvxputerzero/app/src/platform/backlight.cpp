#include "backlight.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#ifndef APP_BACKLIGHT_ROOT
#define APP_BACKLIGHT_ROOT "/sys/class/backlight"
#endif

namespace platform {
namespace {

bool find_backlight_dir(std::filesystem::path& out) {
    const std::filesystem::path root(APP_BACKLIGHT_ROOT);
    std::error_code ec;
    if (!std::filesystem::exists(root, ec) || ec) {
        return false;
    }

    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (ec) {
            return false;
        }
        if (!entry.is_directory(ec)) {
            continue;
        }
        const auto brightness = entry.path() / "brightness";
        const auto max_brightness = entry.path() / "max_brightness";
        if (std::filesystem::exists(brightness, ec) && !ec &&
            std::filesystem::exists(max_brightness, ec) && !ec) {
            out = entry.path();
            return true;
        }
    }
    return false;
}

bool read_int_file(const std::filesystem::path& path, int32_t& value) {
    std::ifstream file(path);
    if (!file) {
        return false;
    }
    int32_t parsed = 0;
    if (!(file >> parsed)) {
        return false;
    }
    value = parsed;
    return true;
}

bool write_int_file(const std::filesystem::path& path, int32_t value) {
    std::ofstream file(path);
    if (!file) {
        return false;
    }
    file << value;
    return static_cast<bool>(file);
}

using clock = std::chrono::steady_clock;

enum class IdlePhase { On, Dim, Off };

// Matches the Cardputer dimmer: dim at the chosen idle time, blank 5s later.
constexpr int kOffAfterDimSeconds = 5;

IdlePhase phase = IdlePhase::On;
bool suspended = false;
int32_t awake_percent = -1;
clock::time_point last_activity = clock::now();

void remember_awake() {
    int32_t cur = 0;
    if (read_brightness_percent(cur) && cur > 0) awake_percent = cur;
}

bool restore_awake() {
    if (awake_percent <= 0) remember_awake();
    if (awake_percent <= 0) return false;
    if (!write_brightness_percent(awake_percent)) return false;
    phase = IdlePhase::On;
    return true;
}

} // namespace

bool read_brightness_percent(int32_t& percent) {
#if USE_DESKTOP
    (void)percent;
    return false;
#else
    std::filesystem::path dir;
    if (!find_backlight_dir(dir)) {
        return false;
    }
    int32_t cur = 0;
    int32_t max_v = 0;
    if (!read_int_file(dir / "brightness", cur) || !read_int_file(dir / "max_brightness", max_v)) {
        return false;
    }
    if (max_v <= 0) {
        return false;
    }
    percent = std::clamp(static_cast<int32_t>((cur * 100 + max_v / 2) / max_v), 0, 100);
    return true;
#endif
}

int32_t brightness_max_level() {
#if USE_DESKTOP
    return 0;
#else
    std::filesystem::path dir;
    int32_t max_v = 0;
    if (!find_backlight_dir(dir) || !read_int_file(dir / "max_brightness", max_v)) return 0;
    return max_v;
#endif
}

bool write_brightness_percent(int32_t percent) {
#if USE_DESKTOP
    (void)percent;
    return false;
#else
    percent = std::clamp(percent, 0, 100);
    std::filesystem::path dir;
    if (!find_backlight_dir(dir)) {
        return false;
    }
    int32_t max_v = 0;
    if (!read_int_file(dir / "max_brightness", max_v) || max_v <= 0) {
        return false;
    }
    int32_t raw = (percent * max_v + 50) / 100;
    // On/off backlights (max_brightness 1, e.g. the HackberryPi CM5 DPI panel) must not
    // round a dim level down to off.
    if (percent > 0) raw = std::max<int32_t>(raw, 1);
    return write_int_file(dir / "brightness", std::clamp(raw, 0, max_v));
#endif
}

bool user_brightness_percent(int32_t& percent) {
#if KVX_DESKTOP_BUILD
    return read_brightness_percent(percent);
#else
    if (phase != IdlePhase::On && awake_percent > 0) {
        percent = awake_percent;
        return true;
    }
    return read_brightness_percent(percent);
#endif
}

void note_user_activity() {
    last_activity = clock::now();
#if KVX_DESKTOP_BUILD
    return;
#else
    if (suspended) return;
    if (phase != IdlePhase::On) restore_awake();
#endif
}

void set_idle_blank_suspended(bool hold) {
    suspended = hold;
    if (!hold) {
        phase = IdlePhase::On;
        last_activity = clock::now();
    }
}

void tick_idle_display(int dim_seconds) {
#if KVX_DESKTOP_BUILD
    (void)dim_seconds;
    return;
#else
    const auto now = clock::now();
    // A demanding task can block the ~5 ms main loop for seconds at a time. That stall is not
    // the user sitting idle, so don't let it count toward the dim timer — otherwise the screen
    // dims mid-task, before the configured idle time has really elapsed.
    static clock::time_point last_tick = now;
    const auto gap = now - last_tick;
    last_tick = now;
    if (gap > std::chrono::seconds(1)) last_activity += gap;

    if (suspended) return;
    if (dim_seconds <= 0) {
        if (phase != IdlePhase::On) restore_awake();
        last_activity = now;
        return;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - last_activity).count();
    if (phase == IdlePhase::On && elapsed >= dim_seconds) {
        remember_awake();
        if (awake_percent <= 0) return;
        const int32_t dim = std::max<int32_t>(1, awake_percent / 3);
        if (!write_brightness_percent(dim)) return;
        phase = IdlePhase::Dim;
    }
    if (phase != IdlePhase::Off && elapsed >= dim_seconds + kOffAfterDimSeconds) {
        if (awake_percent <= 0) remember_awake();
        if (!write_brightness_percent(0)) return;
        phase = IdlePhase::Off;
    }
#endif
}

void restore_idle_display() {
#if KVX_DESKTOP_BUILD
    return;
#else
    if (suspended || phase == IdlePhase::On) return;
    restore_awake();
#endif
}

} // namespace platform
