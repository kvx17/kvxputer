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
    // resume: continue the session paused while the captured-nets list was open
    // (same capture dir + uptime) instead of starting a fresh one.
    KvxgotchiScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string iface,
                    std::string hcx_path, bool resume = false);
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
    // Confirm before ending the capture session (home=true leaves to the home grid).
    void confirm_exit(bool home);

    std::string iface_;
    std::string hcx_path_;                         // absolute hcxdumptool binary
    bool resume_{false};                           // reuse the paused session on build
    int last_toast_captures_{0};                   // UI thread only; last count we announced
    lv_obj_t* top_{nullptr};    // pwnagotchi-style top stat bar (APS / UP)
    lv_obj_t* name_{nullptr};   // unit name, top-right ("kvxgotchi>")
    lv_obj_t* speech_{nullptr}; // status phrase under the face
    lv_obj_t* face_{nullptr};
    lv_obj_t* stats_{nullptr};  // bottom-left: PWND count
    lv_obj_t* mode_{nullptr};   // bottom-right: mode ("AUTO")
    lv_timer_t* timer_{nullptr};
    int blink_{0};
    std::chrono::steady_clock::time_point start_;  // UI thread only

    // The (root) hcxdumptool writes EAPOL frames here; the UI thread polls the file
    // for the 0x888e ethertype, so the capture counter never depends on hcxdumptool's
    // version-specific status text (which the 6.3 rewrite changed).
    // The (root) hcxdumptool writes into this per-session dir (one file per capture
    // attempt); the UI thread sums 0x888e frames across them, so the counter survives
    // capture restarts and never depends on hcxdumptool's version-specific status text.
    std::string session_dir_;                            // UI thread only
    int captures_{0};                                    // UI thread only; EAPOL frames seen
    int aps_{0};                                         // UI thread only; unique BSSIDs this session
    int poll_div_{0};                                    // UI thread only; throttles file polling
    std::chrono::steady_clock::time_point last_event_{}; // UI thread only; last new capture

    std::atomic<bool> cancel_{false};
    std::thread worker_;
    std::mutex mu_;
    bool stopped_{false};      // guarded by mu_; worker gave up (persistent failure)
    bool retrying_{false};     // guarded by mu_; between capture attempts (backoff)
    int restarts_{0};          // guarded by mu_; capture restarts this session
    std::string last_line_;    // guarded by mu_; last hcxdumptool line (diagnostic)
};

} // namespace screen
