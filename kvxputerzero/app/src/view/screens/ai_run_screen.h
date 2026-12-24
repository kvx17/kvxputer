#pragma once

#include "kvx_screen.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

class AiCodeRunScreen final : public KvxScreen {
public:
    AiCodeRunScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AiCodeRunScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    static void tick_cb(lv_timer_t* timer);
    void pump();
    void start_run();
    void refuse();

    lv_obj_t* preview_{nullptr};
    lv_obj_t* status_{nullptr};
    lv_obj_t* list_{nullptr};
    lv_timer_t* timer_{nullptr};
    std::string rel_;
    std::string script_text_;
    bool running_{false};
    bool finished_{false};
    std::atomic<bool> cancel_{false};
    std::thread worker_;
    std::mutex mu_;
    std::vector<std::string> lines_;
    std::vector<std::string> pending_;
    std::string status_text_;
    bool dirty_{false};
};

} // namespace screen