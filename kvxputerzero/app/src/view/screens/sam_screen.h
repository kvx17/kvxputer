#pragma once

#include "kvx_screen.h"

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <string>
#include <thread>

namespace screen {

// Text to SAM: type a phrase and the 1982 SAM speech synthesizer says it out loud.
// Ported from the Flipper Zero flipperzero-text2sam app. Enter speaks; Up/Down pick
// one of the classic SAM voices. Rendering and playback run on a worker thread so
// the keyboard stays live and Esc can cut a phrase short.
class SamScreen final : public KvxScreen {
public:
    SamScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~SamScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    const char* typing_hint() const override;
    bool handle_key(uint32_t key) override;

private:
    static void tick_cb(lv_timer_t* timer);

    void speak();
    void cycle_voice(int dir);
    void refresh_voice();
    void set_status(std::string message);
    void player_main();
    void load_saved_text();
    void save_text(const std::string& text);

    lv_obj_t* input_ta_{nullptr};
    lv_obj_t* voice_label_{nullptr};
    lv_obj_t* status_label_{nullptr};
    lv_timer_t* timer_{nullptr};
    std::size_t preset_{0};

    std::mutex mu_;
    std::condition_variable cv_;
    std::thread player_;
    std::string pending_text_;
    std::size_t pending_preset_{0};
    bool has_pending_{false};
    std::size_t generation_{0};
    bool stop_{false};
    std::string status_;
    bool status_dirty_{false};
};

} // namespace screen
