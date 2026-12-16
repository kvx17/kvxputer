#pragma once

// Tiny WiFi remote for the Camera screen: a phone on the Cardputer's hotspot opens
// the served page and gets live preview + shutter / filter / record buttons. The
// HTTP worker only touches its own queue and snapshot; the Camera screen drains
// commands and publishes state/preview on the LVGL thread, so the session is never
// touched from two threads.

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform {

enum class CamRemoteCmd { Shutter, FilterNext, FilterPrev, RecordToggle };

struct CamRemoteState {
    std::string status;   // last capture / action message
    std::string filter;   // active filter name
    bool recording{false};
    int me_shots{0};      // multi-exposure shots (0 = off)
};

class CameraRemote {
public:
    CameraRemote() = default;
    ~CameraRemote();

    CameraRemote(const CameraRemote&) = delete;
    CameraRemote& operator=(const CameraRemote&) = delete;

    void start();
    void stop();
    bool running() const { return running_.load(); }
    std::string url() const;
    std::string error() const;

    // Called by the Camera screen (LVGL thread).
    bool pop_command(CamRemoteCmd& out);   // false when none pending
    void publish_state(const CamRemoteState& s);
    void publish_jpeg(const std::vector<uint8_t>& jpeg);

private:
    void run();
    void handle(int fd);

    mutable std::mutex mu_;
    std::deque<CamRemoteCmd> cmds_;
    CamRemoteState state_;
    std::vector<uint8_t> jpeg_;
    std::string url_;
    std::string error_;

    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_{false};
    std::thread thread_;
    bool started_{false};
};

} // namespace platform
