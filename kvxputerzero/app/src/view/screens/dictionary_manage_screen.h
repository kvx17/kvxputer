#pragma once

#include "calc_help_modal.h"
#include "dictionary_packs.h"
#include "kvx_screen.h"

#include <string>
#include <vector>

namespace screen {

// Unified Manage Languages: downloaded + available, with search/cross toggles.
class DictionaryManageScreen final : public KvxScreen {
public:
    DictionaryManageScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~DictionaryManageScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Kind { Header, Installed, Available };

    struct Row {
        Kind kind{Kind::Header};
        std::string label;
        tools::dictionary_packs::InstalledPack installed;
        tools::dictionary_packs::PackInfo available;
    };

    void refresh_data();
    void rebuild();
    void move_selection(int delta);
    void activate();
    void open_row_menu();
    void start_download_selected();
    void poll_download();
    static void tick_cb(lv_timer_t* timer);

    lv_obj_t* list_{nullptr};
    lv_obj_t* status_{nullptr};
    lv_timer_t* tick_{nullptr};
    view::widgets::CalcHelpModal credit_;
    std::vector<Row> rows_;
    std::vector<tools::dictionary_packs::InstalledPack> installed_;
    std::vector<tools::dictionary_packs::PackInfo> available_;
    tools::dictionary_packs::DownloadState dl_;
    int selected_ = 0;
    int visible_ = 6;
};

} // namespace screen
