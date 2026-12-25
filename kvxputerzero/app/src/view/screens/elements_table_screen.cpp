#include "elements_table_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "theme.h"
#include "ui_const.h"

#include <string>

namespace screen {
namespace {
constexpr int kCols = 18;
constexpr int kRows = 10;           // ypos 1..10 (row 8 is the gap)
constexpr int kCellW = ui::px(17);
constexpr int kInfoH = ui::px(13);
const int kRowH = (view::kContentHeight - kInfoH) / kRows;  // 12
const int kX0 = (view::kScreenWidth - kCellW * kCols) / 2;  // 7
} // namespace

ElementsTableScreen::ElementsTableScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                                         const tools::ElementsData& data)
    : KvxScreen(view_model, assets), data_(data) {
    for (auto& row : grid_)
        for (int& c : row) c = -1;
    init();
}

void ElementsTableScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    sym_font_ = assets().load_standard_font(10);
    if (!sym_font_) sym_font_ = KVX_FONT(12);
    info_font_ = assets().load_standard_font(10);
    if (!info_font_) info_font_ = KVX_FONT(12);

    cells_.assign(data_.items.size(), nullptr);
    for (size_t i = 0; i < data_.items.size(); ++i) {
        const tools::Element& e = data_.items[i];
        if (e.xpos < 1 || e.xpos > kCols || e.ypos < 1 || e.ypos > kRows) continue;
        grid_[e.ypos][e.xpos] = static_cast<int>(i);

        lv_obj_t* box = lv_obj_create(root);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, kCellW - ui::px(1), kRowH - ui::px(1));
        lv_obj_set_pos(box, kX0 + (e.xpos - 1) * kCellW, (e.ypos - 1) * kRowH);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(box, lv_color_hex(tools::element_color(e.category)), 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(box, ui::px(1), 0);

        lv_obj_t* lbl = lv_label_create(box);
        lv_label_set_text(lbl, e.symbol.c_str());
        lv_obj_set_style_text_font(lbl, sym_font_, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xF5F5F5), 0);
        lv_obj_center(lbl);

        cells_[i] = box;
    }

    info_ = lv_label_create(root);
    lv_obj_set_style_text_font(info_, info_font_, 0);
    lv_obj_set_style_text_color(info_, tok.ink, 0);
    lv_label_set_long_mode(info_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(info_, view::kScreenWidth - ui::px(8));
    lv_obj_set_pos(info_, ui::px(4), view::kContentHeight - kInfoH);

    refresh_selection();
}

void ElementsTableScreen::on_shown() { armed_ = false; }

void ElementsTableScreen::refresh_selection() {
    const auto tok = tokens();
    for (lv_obj_t* box : cells_) {
        if (box) lv_obj_set_style_border_width(box, 0, 0);
    }
    if (cur_ >= 0 && cur_ < static_cast<int>(cells_.size()) && cells_[cur_]) {
        lv_obj_t* box = cells_[cur_];
        lv_obj_set_style_border_color(box, tok.accent, 0);
        lv_obj_set_style_border_width(box, ui::px(2), 0);
        lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
        lv_obj_move_foreground(box);
    }
    if (info_ && cur_ >= 0 && cur_ < static_cast<int>(data_.items.size())) {
        const tools::Element& e = data_.items[cur_];
        const std::string cat = tools::category_name(e.category);
        std::string s = std::to_string(e.z) + "  " + e.symbol + "  " + e.name + " \xC2\xB7 " + cat;
        lv_label_set_text(info_, s.c_str());
    }
}

void ElementsTableScreen::move(int dx, int dy) {
    if (data_.items.empty()) return;
    int x = data_.items[cur_].xpos;
    int y = data_.items[cur_].ypos;
    for (int nx = x + dx, ny = y + dy; nx >= 1 && nx <= kCols && ny >= 1 && ny <= kRows;
         nx += dx, ny += dy) {
        if (grid_[ny][nx] >= 0) {
            cur_ = grid_[ny][nx];
            refresh_selection();
            return;
        }
    }
}

void ElementsTableScreen::open_current() {
    if (on_select_ && cur_ >= 0 && cur_ < static_cast<int>(data_.items.size()))
        on_select_(data_.items[cur_].z);
}

void ElementsTableScreen::toggle_help() {
    if (help_) {
        lv_obj_delete(help_);
        help_ = nullptr;
        return;
    }
    const auto tok = tokens();
    help_ = lv_obj_create(content());
    lv_obj_remove_style_all(help_);
    lv_obj_set_size(help_, view::kScreenWidth, view::kContentHeight);
    lv_obj_set_pos(help_, 0, 0);
    lv_obj_set_style_bg_color(help_, tok.surface, 0);
    lv_obj_set_style_bg_opa(help_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(help_, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* title = lv_label_create(help_);
    lv_obj_set_style_base_dir(title, view::language_dir(), 0);
    lv_label_set_text(title, tr("Color legend · category"));
    lv_obj_set_style_text_font(title, info_font_, 0);
    lv_obj_set_style_text_color(title, tok.ink, 0);
    lv_obj_set_pos(title, ui::px(6), ui::px(2));

    int y = ui::px(16);
    for (const auto& item : tools::category_legend()) {
        lv_obj_t* sw = lv_obj_create(help_);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, ui::px(12), ui::px(9));
        lv_obj_set_pos(sw, ui::px(8), y + ui::px(1));
        lv_obj_set_style_bg_color(sw, lv_color_hex(item.second), 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(sw, ui::px(1), 0);

        lv_obj_t* name = lv_label_create(help_);
        lv_label_set_text(name, item.first.c_str());
        lv_obj_set_style_text_font(name, info_font_, 0);
        lv_obj_set_style_text_color(name, tok.ink, 0);
        lv_obj_set_pos(name, ui::px(26), y);
        y += ui::px(11);
    }
    lv_obj_move_foreground(help_);
}

void ElementsTableScreen::open_table_menu() {
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Color legend"), view::ICON_INFO, [this]() { toggle_help(); }});
    acts.push_back({tr("Open"), view::ICON_CHECK, [this]() { open_current(); }});
    if (on_list_) acts.push_back({tr("List view"), view::ICON_MENU_DICT, [this]() { on_list_(); }});
    open_context_menu(tr("Elements"), std::move(acts));
}

bool ElementsTableScreen::handle_key(uint32_t key) {
    if (help_) {  // any key closes the legend
        toggle_help();
        return true;
    }
    // The menu's Enter leaks in as this screen's first key and would open H; drop that one.
    if (!armed_) {
        armed_ = true;
        if (key == LV_KEY_ENTER || key == '\r') return true;
    }
    switch (key) {
    case LV_KEY_UP: case 'f': case 'F': move(0, -1); return true;
    case LV_KEY_DOWN: case 'x': case 'X': move(0, 1); return true;
    case LV_KEY_LEFT: case 'z': case 'Z': move(-1, 0); return true;
    case LV_KEY_RIGHT: case 'c': case 'C': move(1, 0); return true;
    case LV_KEY_ENTER: case '\r': open_current(); return true;
    case 'h': case 'H': case '?': toggle_help(); return true;
    case 'l': case 'L': if (on_list_) on_list_(); return true;
    default: return false;  // Esc / 5 / 8 fall through to the action bar
    }
}

bool ElementsTableScreen::handle_long_key(uint32_t key) {
    // Hold an arrow to keep moving.
    switch (key) {
    case LV_KEY_UP: case 'f': case 'F': move(0, -1); return true;
    case LV_KEY_DOWN: case 'x': case 'X': move(0, 1); return true;
    case LV_KEY_LEFT: case 'z': case 'Z': move(-1, 0); return true;
    case LV_KEY_RIGHT: case 'c': case 'C': move(1, 0); return true;
    default: return false;
    }
}

std::array<view::widgets::ActionSlot, 5> ElementsTableScreen::nav_actions() {
    using Slot = view::widgets::ActionSlot; // i18n: labels max 44 px at 10
    // 4 back · 5 menu · 6 open · 7 help · 8 list
    return {Slot{view::ICON_ARROW_BACK, [this] { view_model().go_back(); }, trc("action bar", "Back")},
            Slot{view::ICON_CH_TOOLS, [this] { open_table_menu(); }, trc("action bar", "Menu")},
            Slot{view::ICON_CHECK, [this] { open_current(); }, trc("action bar", "Open")},
            Slot{view::ICON_INFO, [this] { toggle_help(); }, trc("action bar", "Help")},
            Slot{view::ICON_MENU_DICT, [this] { if (on_list_) on_list_(); }, trc("action bar", "List")}};
}

} // namespace screen
