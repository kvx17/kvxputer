#pragma once

#include "radio_browser.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform {

enum class RadioPlayState {
    Stopped,
    Connecting,
    Playing,
    Paused,
    Error,
};

struct RadioPlayerStatus {
    RadioPlayState state{RadioPlayState::Stopped};
    RadioStation station;
    std::string icy_title;
    std::string error;
    int playlist_index{-1};
    int playlist_count{0};
};

// Process-wide internet-radio session (mpv IPC). Survives screen rebuilds.
class RadioPlayer {
public:
    static RadioPlayer& instance();

    RadioPlayer(const RadioPlayer&) = delete;
    RadioPlayer& operator=(const RadioPlayer&) = delete;

    bool mpv_available() const;

    // Replace the current playlist and start index. Calls /json/url then loads mpv.
    void play_list(std::vector<RadioStation> list, int index);
    void play_station(const RadioStation& station);
    // Remember a station without starting audio (resume-last seed).
    void seed_stopped(const RadioStation& station);

    void pause();
    void resume();
    void toggle_pause();
    void stop();
    void next();
    void previous();

    RadioPlayerStatus status() const;
    bool is_active() const; // Connecting / Playing / Paused

    // Called from the LVGL timer on the UI thread (~1 Hz).
    void poll();

    // Sleep timer: stop after `minutes` (0 = off). Checked in poll().
    void set_sleep_minutes(int minutes);
    int sleep_minutes() const;
    int sleep_remaining_sec() const;

    using Listener = std::function<void()>;
    void set_listener(Listener fn);

private:
    RadioPlayer() = default;
    ~RadioPlayer();

    bool ensure_mpv();
    void kill_mpv();
    bool ipc_send(const std::string& json);
    std::string ipc_request(const std::string& json);
    void start_index(int index);
    void start_index_async(int index);
    void mark_error(const std::string& msg);
    void notify();

    mutable std::mutex mu_;
    pid_t mpv_pid_{-1};
    std::string ipc_path_;
    int ipc_fd_{-1};
    std::vector<RadioStation> playlist_;
    int index_{-1};
    RadioPlayState state_{RadioPlayState::Stopped};
    std::string icy_title_;
    std::string error_;
    std::string current_url_;
    int retries_left_{0};
    int sleep_minutes_{0};
    int64_t sleep_deadline_{0};
    Listener listener_;
    std::thread worker_;
    std::atomic<int> play_gen_{0};
};

const char* radio_play_state_text(RadioPlayState s);

} // namespace platform
