#pragma once

#include "dictionary_packs.h"
#include "kvx_screen.h"

#include <string>
#include <vector>

namespace screen {

class DictionaryLanguagesScreen final : public KvxScreen {
public:
    DictionaryLanguagesScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~DictionaryLanguagesScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    void refresh_index();
    void rebuild();
    void move_selection(int delta);
    void activate();
    void open_row_menu();
    void start_or_resume();
    void on_tick();
    static void tick_cb(lv_timer_t* timer);

    lv_obj_t* input_{nullptr};
    lv_obj_t* list_{nullptr};
    lv_obj_t* status_{nullptr};
    lv_timer_t* tick_{nullptr};
    std::string query_;
    std::vector<tools::dictionary_packs::PackInfo> all_;
    std::vector<tools::dictionary_packs::PackInfo> shown_;
    int selected_ = 0;
    int visible_ = 5;
    tools::dictionary_packs::DownloadState dl_;
    std::string status_text_;
};

} // namespace screen
