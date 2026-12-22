#pragma once

#include "elements.h"
#include "kvx_screen.h"

#include <array>
#include <functional>
#include <vector>

namespace screen {

// The classic periodic-table grid: colored cells laid out by their standard
// (xpos,ypos), arrow-navigable, Enter opens the element's detail card. Color
// encodes the category; a help overlay (H) lists the legend.
class ElementsTableScreen final : public KvxScreen {
public:
    ElementsTableScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                        const tools::ElementsData& data);

    void set_on_select(std::function<void(int z)> fn) { on_select_ = std::move(fn); }
    void set_on_list(std::function<void()> fn) { on_list_ = std::move(fn); }

protected:
    void build() override;
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    bool handle_long_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    void refresh_selection();
    void move(int dx, int dy);
    void open_current();
    void toggle_help();
    void open_table_menu();

    const tools::ElementsData& data_;
    std::function<void(int)> on_select_;
    std::function<void()> on_list_;

    const lv_font_t* sym_font_{nullptr};
    const lv_font_t* info_font_{nullptr};

    std::vector<lv_obj_t*> cells_;  // parallel to data_.items
    int grid_[11][19];              // [ypos][xpos] -> item index, or -1
    int cur_{0};                    // index into data_.items
    bool armed_{false};             // false until the first key seen (drops a leaked open-Enter)
    lv_obj_t* info_{nullptr};
    lv_obj_t* help_{nullptr};
};

} // namespace screen
