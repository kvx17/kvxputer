#include "counter_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "instrument.h"
#include "theme.h"
#include "ui_const.h"
#include "user_paths.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace screen {

CounterScreen::CounterScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    load();
    init();
}

CounterScreen::~CounterScreen() {
    save();
}

void CounterScreen::load() {
    counts_.fill(0);
    players_ = 1;
    std::ifstream in(tools::config_file("counter.txt"));
    if (!in) return;
    std::string first;
    if (!std::getline(in, first)) return;
    std::istringstream fs(first);
    int p = 0;
    if ((fs >> p) && p >= 1 && p <= kMaxPlayers) {
        players_ = p;
        std::string second;
        if (std::getline(in, second)) {
            std::istringstream cs(second);
            for (int i = 0; i < kMaxPlayers; ++i) cs >> counts_[static_cast<size_t>(i)];
        }
    } else {
        // Legacy single-value file: one player with that count.
        std::istringstream ls(first);
        long c = 0;
        if (ls >> c) counts_[0] = c;
        players_ = 1;
    }
    if (sel_ >= players_) sel_ = players_ - 1;
}

void CounterScreen::save() {
    std::ofstream out(tools::config_file("counter.txt"), std::ios::trunc);
    if (!out) return;
    out << players_ << "\n";
    for (int i = 0; i < kMaxPlayers; ++i) out << counts_[static_cast<size_t>(i)] << (i + 1 < kMaxPlayers ? " " : "\n");
}

void CounterScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    make_header(root, tr("Counter"));

    label_font_ = assets().load_standard_font(12);
    num_big_ = assets().load_standard_font(46);
    num_med_ = assets().load_standard_font(34);
    num_small_ = assets().load_standard_font(24);

    // Leave a gap below the counters so the hint bar / controls stay clear.
    grid_ = lv_obj_create(root);
    lv_obj_remove_style_all(grid_);
    lv_obj_set_pos(grid_, 0, ui::px(22));
    lv_obj_set_size(grid_, view::kScreenWidth, view::kContentHeight - ui::px(22) - ui::px(20));
    lv_obj_clear_flag(grid_, LV_OBJ_FLAG_SCROLLABLE);

    hint_ = view::widgets::make_hint_bar(
        // i18n: max 316 px at 12
        root,
        ui::kLarge ? view::device_key_hint(tr("Tap pick/+1  Up +1  Down -1  Z/C players  R reset"))
                   : tr("1-8 pick  Up/Enter +1  Down -1  Z/C players  R reset"),
        label_font_, tok);

    rebuild_cells();
}

void CounterScreen::on_shown() {
    // The number keys drive player selection, so the key 4-8 bar does nothing here.
    dim_action_bar();
}

void CounterScreen::rebuild_cells() {
    const auto tok = tokens();
    lv_obj_clean(grid_);
    for (auto& c : cells_) c = Cell{};

    const int rows = players_ > 4 ? 2 : 1;
    const int cols = (players_ + rows - 1) / rows;  // ceil
    const int area_w = view::kScreenWidth;
    // Match the grid height (header + hint reserve) so row 2 never covers the hint.
    const int area_h = view::kContentHeight - ui::px(22) - ui::px(20);
    const int cell_w = area_w / cols;
    const int cell_h = area_h / rows;
    const lv_font_t* num_font = players_ == 1 ? num_big_ : (rows == 1 ? num_med_ : num_small_);

    for (int p = 0; p < players_; ++p) {
        const int row = p < cols ? 0 : 1;
        const int in_row = row == 0 ? p : p - cols;
        const int row_count = row == 0 ? std::min(cols, players_) : players_ - cols;
        const int start_x = (area_w - row_count * cell_w) / 2;  // centre each row
        const int x = start_x + in_row * cell_w;
        const int y = row * cell_h;

        auto* box = lv_obj_create(grid_);
        lv_obj_remove_style_all(box);
        lv_obj_set_pos(box, x + ui::px(3), y + ui::px(3));
        lv_obj_set_size(box, cell_w - ui::px(6), cell_h - ui::px(6));
        lv_obj_set_style_radius(box, ui::px(6), 0);
        lv_obj_set_style_bg_color(box, tok.surface, 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(box, ui::px(1), 0);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        if (ui::kLarge) { // touch: tap picks a player, tap the picked one again for +1
            lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_user_data(box, reinterpret_cast<void*>(static_cast<intptr_t>(p)));
            lv_obj_add_event_cb(
                box,
                [](lv_event_t* e) {
                    auto* self = static_cast<CounterScreen*>(lv_event_get_user_data(e));
                    const int idx = static_cast<int>(reinterpret_cast<intptr_t>(
                        lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_current_target(e)))));
                    if (idx == self->sel_) self->add(1);
                    else self->select(idx);
                },
                LV_EVENT_CLICKED, this);
        }

        auto* name = lv_label_create(box);
        if (label_font_) lv_obj_set_style_text_font(name, label_font_, 0);
        lv_obj_align(name, LV_ALIGN_TOP_MID, 0, ui::px(2));

        auto* value = lv_label_create(box);
        if (num_font) lv_obj_set_style_text_font(value, num_font, 0);
        lv_obj_align(value, LV_ALIGN_CENTER, 0, players_ == 1 ? 0 : ui::px(6));

        cells_[static_cast<size_t>(p)] = {box, name, value};
    }
    refresh();
}

void CounterScreen::refresh() {
    const auto tok = tokens();
    for (int p = 0; p < players_; ++p) {
        const Cell& c = cells_[static_cast<size_t>(p)];
        if (!c.box) continue;
        // With a single counter there is nothing to pick, so don't show it as selected.
        const bool active = players_ > 1 && p == sel_;
        lv_obj_set_style_border_color(c.box, active ? tok.accent : tok.rule, 0);
        lv_obj_set_style_border_width(c.box, active ? ui::px(2) : ui::px(1), 0);
        lv_obj_set_style_bg_color(c.box, active ? tok.surface_sel : tok.surface, 0);
        if (c.name) {
            lv_label_set_text(c.name, sfmt(tr("P%d"), p + 1).c_str());
            lv_obj_set_style_text_color(c.name, active ? tok.accent : tok.ink_dim, 0);
        }
        if (c.value) {
            view::set_label_text(c.value, std::to_string(counts_[static_cast<size_t>(p)]).c_str());
            lv_obj_set_style_text_color(c.value, tok.ink, 0);
        }
    }
}

void CounterScreen::add(int delta) {
    counts_[static_cast<size_t>(sel_)] += delta;
    last_delta_ = delta;
    refresh();
    save();
}

void CounterScreen::set_players(int n) {
    n = std::max(1, std::min(kMaxPlayers, n));
    if (n == players_) return;
    players_ = n;
    if (sel_ >= players_) sel_ = players_ - 1;
    rebuild_cells();
    save();
}

void CounterScreen::select(int idx) {
    if (idx < 0 || idx >= players_) return;
    sel_ = idx;
    refresh();
}

void CounterScreen::reset_all() {
    counts_.fill(0);
    last_delta_ = 0;
    refresh();
    save();
}

bool CounterScreen::handle_key(uint32_t key) {
    // Digits 1-8 select the active player.
    if (key >= '1' && key <= '8') {
        select(static_cast<int>(key - '1'));
        return true;
    }
    switch (key) {
    case LV_KEY_RIGHT:
        set_players(players_ + 1);
        return true;
    case LV_KEY_LEFT:
        set_players(players_ - 1);
        return true;
    case LV_KEY_UP:
    case LV_KEY_ENTER:
    case ' ':
    case '+':
        add(1);
        return true;
    case LV_KEY_DOWN:
    case '-':
        add(-1);
        return true;
    case 'r':
    case 'R':
    case LV_KEY_DEL:
        open_context_menu(tr("Reset all counters?"),
                          {{tr("Reset all"), view::ICON_MINUS, [this]() { reset_all(); }, true},
                           {tr("Cancel"), view::ICON_ARROW_BACK, []() {}}});
        return true;
    default:
        break;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> CounterScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_MINUS, [this]() { add(-1); }},
        {view::ICON_CHECK, [this]() { add(1); }},
        {view::ICON_PLUS, [this]() { add(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen
