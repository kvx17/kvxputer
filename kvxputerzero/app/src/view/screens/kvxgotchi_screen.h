#pragma once

#include "kvx_screen.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>

namespace screen {

// Pwnagotchi-style face + stats screen for the passive WPA harvester. Runs
// hcxdumptool on the monitor adapter, parses its status for handshake/PMKID hits,
// and shows a big ASCII face (the device font has no emoji) whose mood follows the
// capture, plus a bottom stats bar (uptime, PWND, PMKID, iface).
class KvxgotchiScreen final : public KvxScreen {
public:
    KvxgotchiScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string iface);
    ~KvxgotchiScreen() override;

    void on_shown() override;
    void tick();  // UI-thread timer: refresh face + stats from shared counters

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    void start_worker();
    void stop_worker();

    std::string iface_;
    lv_obj_t* speech_{nullptr};
    lv_obj_t* face_{nullptr};
    lv_obj_t* stats_{nullptr};
    lv_timer_t* timer_{nullptr};
    int blink_{0};
    std::chrono::steady_clock::time_point start_;  // UI thread only

    std::atomic<bool> cancel_{false};
    std::thread worker_;
    std::mutex mu_;
    int handshakes_{0};                            // guarded by mu_
    int pmkids_{0};                                // guarded by mu_
    std::chrono::steady_clock::time_point last_event_{};  // guarded by mu_; default = none
};

} // namespace screen
