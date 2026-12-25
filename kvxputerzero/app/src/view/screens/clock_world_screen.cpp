#include "clock_world_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "kvx_style.h"
#include "pda_lib.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace screen {
namespace {

std::string lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

ClockWorldScreen::ClockWorldScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

ClockWorldScreen::~ClockWorldScreen() {
    if (tick_) {
        lv_timer_delete(tick_);
        tick_ = nullptr;
    }
}

void ClockWorldScreen::build() {
    make_header(content(), tr("World time"));
    body_ = lv_obj_create(content());
    lv_obj_remove_style_all(body_);
    lv_obj_set_size(body_, view::kScreenWidth, view::kContentHeight - ui::px(18));
    lv_obj_align(body_, LV_ALIGN_TOP_MID, 0, ui::px(18));
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);

    rebuild_filter();
    tick_ = lv_timer_create(on_tick, 1000, this);
    redraw(true);
}

void ClockWorldScreen::on_tick(lv_timer_t* timer) {
    auto* self = static_cast<ClockWorldScreen*>(lv_timer_get_user_data(timer));
    if (self) self->redraw(false);
}

void ClockWorldScreen::rebuild_filter() {
    filtered_.clear();
    const std::string q = lower_copy(query_);
    const int n = tools::pda::city_count();
    for (int i = 0; i < n; ++i) {
        if (q.empty()) {
            filtered_.push_back(i);
            continue;
        }
        const std::string name = lower_copy(tools::pda::cities()[i].name);
        if (name.find(q) != std::string::npos) filtered_.push_back(i);
    }
    if (selected_ >= static_cast<int>(filtered_.size())) {
        selected_ = filtered_.empty() ? 0 : static_cast<int>(filtered_.size()) - 1;
    }
}

void ClockWorldScreen::move_sel(int delta) {
    if (filtered_.empty()) return;
    const int n = static_cast<int>(filtered_.size());
    selected_ = (selected_ + delta + n) % n;
    last_key_[0] = '\0';
    redraw(true);
}

void ClockWorldScreen::redraw(bool full) {
    const auto now = tools::pda::local_now();
    char key[48];
    std::snprintf(key, sizeof(key), "%02d%02d-%d-%zu-%s", now.tm_hour, now.tm_min, selected_,
                  filtered_.size(), query_.c_str());
    if (!full && std::strcmp(key, last_key_) == 0) return;
    std::strncpy(last_key_, key, sizeof(last_key_) - 1);
    last_key_[sizeof(last_key_) - 1] = '\0';

    lv_obj_clean(body_);
    const auto tok = tokens();
    auto* font = assets().load_standard_font(12);
    auto* font14 = assets().load_standard_font(14);
    const bool clock24 = view_model().model().clock24hr();

    auto* local = lv_label_create(body_);
    lv_obj_set_style_text_font(local, font14 ? font14 : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(local, tok.ink, 0);
    lv_label_set_text(local, sfmt(tr("Local  %s"), tools::pda::format_hm(now, clock24).c_str()).c_str());
    lv_obj_align(local, LV_ALIGN_TOP_LEFT, ui::px(4), 0);

    auto* search = lv_label_create(body_);
    lv_obj_set_style_text_font(search, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(search, tok.ink_dim, 0);
    if (query_.empty()) lv_label_set_text(search, tr("type to search"));
    else lv_label_set_text_fmt(search, "/%s", query_.c_str());
    view::align(search, LV_ALIGN_TOP_RIGHT, -ui::px(4), ui::px(2));

    // Large: taller rows, and leave the footer line free (it used to sit on the last row).
    const int row_h = ui::kLarge ? 44 : ui::px(16);
    const int max_rows = ui::kLarge ? (view::kContentHeight - ui::px(18) - ui::px(18) - 40) / row_h : 5;
    int start = selected_ - max_rows / 2;
    if (start < 0) start = 0;
    if (start > static_cast<int>(filtered_.size()) - max_rows)
        start = std::max(0, static_cast<int>(filtered_.size()) - max_rows);

    if (filtered_.empty()) {
        auto* empty = lv_label_create(body_);
        lv_obj_set_style_text_font(empty, font ? font : KVX_FONT(14), 0);
        lv_obj_set_style_text_color(empty, tok.ink_dim, 0);
        lv_label_set_text(empty, tr("no matching city"));
        lv_obj_align(empty, LV_ALIGN_CENTER, 0, ui::px(4));
    } else {
        for (int i = 0; i < max_rows && start + i < static_cast<int>(filtered_.size()); ++i) {
            const int idx = filtered_[static_cast<size_t>(start + i)];
            const auto& c = tools::pda::cities()[idx];
            const auto t = tools::pda::city_tm(c.utc_offset);
            std::string line = i18n::clip(c.name, 12) + "  " + tools::pda::format_hm(t, clock24) + "  " +
                               tools::pda::format_offset(c.utc_offset);

            auto* row = lv_obj_create(body_);
            lv_obj_remove_style_all(row);
            lv_obj_set_size(row, view::kScreenWidth - ui::px(8), row_h - (ui::kLarge ? 4 : 0));
            lv_obj_set_pos(row, ui::px(4), ui::px(18) + i * row_h);
            lv_obj_set_style_radius(row, ui::px(5), 0);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
            const bool hi = (start + i == selected_);
            lv_obj_set_style_bg_color(row, hi ? tok.surface_sel : tok.surface, 0);
            if (hi) {
                lv_obj_set_style_border_width(row, ui::px(1), 0);
                lv_obj_set_style_border_color(row, tok.accent, 0);
            } else {
                lv_obj_set_style_border_width(row, 0, 0);
            }
            auto* lab = lv_label_create(row);
            view::set_label_text(lab, line.c_str());
            lv_label_set_long_mode(lab, LV_LABEL_LONG_DOT);
            lv_obj_set_width(lab, view::kScreenWidth - ui::px(20));
            lv_obj_set_style_text_font(lab, font ? font : KVX_FONT(14), 0);
            lv_obj_set_style_text_color(lab, hi ? tok.ink : tok.ink_dim, 0);
            lv_obj_align(lab, LV_ALIGN_LEFT_MID, ui::px(4), 0);
        }
    }

    auto* foot = lv_label_create(body_);
    lv_obj_set_style_text_font(foot, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(foot, tok.ink_dim, 0);
    // i18n: max 316 px at 12
    lv_label_set_text(foot, tr("U/D scroll  type filter  Bksp clear"));
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -ui::px(1));
}

bool ClockWorldScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_UP) {
        move_sel(-1);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        move_sel(1);
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
        if (!query_.empty()) {
            query_.pop_back();
            rebuild_filter();
            last_key_[0] = '\0';
            redraw(true);
        }
        return true;
    }
    if (key >= 32 && key < 127) {
        const char ch = static_cast<char>(key);
        if (std::isalnum(static_cast<unsigned char>(ch)) || ch == ' ' || ch == '-' || ch == '\'') {
            if (query_.size() < 24) {
                query_.push_back(ch);
                selected_ = 0;
                rebuild_filter();
                last_key_[0] = '\0';
                redraw(true);
            }
            return true;
        }
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> ClockWorldScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move_sel(-1); }},
        {"", {}},
        {view::ICON_CARET_DOWN, [this]() { move_sel(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen
