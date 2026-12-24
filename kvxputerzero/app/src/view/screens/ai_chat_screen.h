#pragma once

#include "kvx_screen.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

class AiChatScreen final : public KvxScreen {
public:
    AiChatScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AiChatScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    const char* typing_hint() const override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Focus { Transcript, Input };

    static void tick_cb(lv_timer_t* timer);
    void append_pending();
    void send();
    void clear_thread();
    void set_focus(Focus f);
    void apply_layout();
    void toggle_fullscreen();
    void scroll_focused(int dy);
    void warm_server();

    lv_obj_t* transcript_{nullptr};
    lv_obj_t* transcript_lbl_{nullptr};
    lv_obj_t* input_{nullptr};
    lv_obj_t* status_{nullptr};
    lv_timer_t* timer_{nullptr};
    std::string transcript_body_;

    Focus focus_{Focus::Input};
    bool fullscreen_{false};
    bool follow_tail_{true};

    std::mutex mu_;
    std::vector<std::string> lines_;
    std::string pending_delta_;
    std::string status_text_;
    bool dirty_{false};
    bool busy_{false};
    std::atomic<bool> cancel_{false};
    std::thread worker_;
};

} // namespace screen
