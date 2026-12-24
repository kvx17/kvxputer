#pragma once

#include "kvx_screen.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

class AiCodeProjectScreen final : public KvxScreen {
public:
    AiCodeProjectScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AiCodeProjectScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;
    const char* typing_hint() const override;

private:
    enum class Pane { Chat, Files };
    enum class Layout { Split, Runs };

    static void tick_cb(lv_timer_t* timer);
    void pump_chat();
    void refresh_focus_borders();
    void rebuild_files();
    void rebuild_runs();
    void move_file_sel(int delta);
    void set_layout(Layout l);
    void send_chat();
    void pump_chat_save_offer();
    void parent_dir();
    void open_editor();
    void new_file_prompt();
    void confirm_delete_file();
    void confirm_run_file();

    lv_obj_t* chat_pane_{nullptr};
    lv_obj_t* files_pane_{nullptr};
    lv_obj_t* chat_log_{nullptr};
    lv_obj_t* chat_in_{nullptr};
    lv_obj_t* chat_status_{nullptr};
    lv_obj_t* file_list_{nullptr};
    lv_obj_t* file_status_{nullptr};
    lv_obj_t* runs_list_{nullptr};
    lv_timer_t* timer_{nullptr};

    Layout layout_{Layout::Split};
    Pane focus_{Pane::Files};
    std::string browse_dir_;
    std::vector<std::string> files_;
    std::vector<lv_obj_t*> file_rows_;
    int file_sel_{0};

    std::mutex chat_mu_;
    std::string chat_pending_;
    std::string chat_status_text_;
    bool chat_dirty_{false};
    std::vector<std::string> chat_lines_;
    bool chat_busy_{false};
    bool chat_follow_{true};
    std::atomic<bool> cancel_{false};
    std::thread chat_worker_;

    std::string last_reply_;
    std::string chat_view_;
    bool naming_file_{false};
    lv_obj_t* file_name_in_{nullptr};

    bool save_offer_pending_{false};
    std::string save_offer_body_;
    std::string save_offer_lang_;
};

} // namespace screen