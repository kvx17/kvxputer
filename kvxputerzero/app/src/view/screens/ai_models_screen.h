#pragma once

#include "ai_catalog.h"
#include "kvx_screen.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

class AiModelsScreen final : public KvxScreen {
public:
    AiModelsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AiModelsScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    static void tick_cb(lv_timer_t* timer);
    void rebuild_list();
    void move_selection(int delta);
    void activate();
    void open_row_menu();
    void start_download(const std::string& key);
    void do_select(const std::string& key);
    void do_delete(const std::string& key);
    void pump_status();

    lv_obj_t* list_{nullptr};
    lv_obj_t* status_{nullptr};
    lv_timer_t* timer_{nullptr};
    std::vector<lv_obj_t*> rows_;
    std::vector<tools::AiModelEntry> entries_;
    int selected_{0};

    std::mutex mu_;
    std::string status_text_;
    bool status_dirty_{false};
    std::atomic<bool> cancel_{false};
    bool downloading_{false};
    bool need_rebuild_{false};
    bool status_sticky_{false}; // keep download result until the next action
    std::thread worker_;
};

} // namespace screen
