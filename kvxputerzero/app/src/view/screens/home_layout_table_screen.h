#pragma once

#include "action_bar.h"
#include "ui_profile.h"
#include "home_layout.h"
#include "kvx_screen.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

class HomeLayoutTableScreen final : public KvxScreen {
public:
    HomeLayoutTableScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

protected:
    bool mirrors() const override { return true; }
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Section { Channels, ExtraFavorites };

    struct RowRef {
        Section section = Section::Channels;
        int index = 0; // channel order index, or extra-favorite index
    };

    void refresh_table();
    void move_selection(int delta);
    void activate_row();
    void open_row_menu();
    void confirm();
    bool editing() const { return editing_; }
    void begin_edit_label();
    void end_edit_label(bool apply);

    static constexpr int kHeaderY = ui::px(20);
    static constexpr int kListTop = ui::px(36);
    static constexpr int kRowH = ui::px(16);

    lv_obj_t* header_ = nullptr;
    lv_obj_t* list_ = nullptr;
    lv_obj_t* edit_field_ = nullptr;
    std::vector<lv_obj_t*> rows_;
    std::vector<RowRef> refs_;
    int selected_ = 0;
    int visible_ = 0;
    bool editing_ = false;
    std::string edit_buf_;
};

} // namespace screen
