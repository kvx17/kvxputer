#include "pda_world_clock_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "device_status.h"
#include "kvx_style.h"
#include "pda_lib.h"
#include "date_text.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <cstring>

namespace screen {

PdaWorldClockScreen::PdaWorldClockScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    face_ = view_model.model().wc_face();
    city_ = view_model.model().wc_city();
    if (city_ < 0) city_ = 0;
    if (city_ >= tools::pda::city_count()) city_ = 0;
    init();
}

PdaWorldClockScreen::~PdaWorldClockScreen() {
    if (tick_) {
        lv_timer_delete(tick_);
        tick_ = nullptr;
    }
    view_model().model().set_wc_face(face_);
    view_model().model().set_wc_city(city_);
    view_model().persist_pda_config();
}

void PdaWorldClockScreen::build() {
    make_header(content(), tr("WorldClock"));
    body_ = lv_obj_create(content());
    lv_obj_remove_style_all(body_);
    lv_obj_set_size(body_, view::kScreenWidth, view::kContentHeight - ui::px(18));
    lv_obj_align(body_, LV_ALIGN_TOP_MID, 0, ui::px(18));
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);

    tick_ = lv_timer_create(on_tick, 1000, this);
    redraw(true);
}

void PdaWorldClockScreen::on_tick(lv_timer_t* timer) {
    auto* self = static_cast<PdaWorldClockScreen*>(lv_timer_get_user_data(timer));
    if (self) self->redraw(false);
}

void PdaWorldClockScreen::cycle_face(int delta) {
    face_ = (face_ + delta + 3) % 3;
    last_key_[0] = '\0';
    redraw(true);
}

void PdaWorldClockScreen::move_city(int delta) {
    const int n = tools::pda::city_count();
    city_ = (city_ + delta + n) % n;
    last_key_[0] = '\0';
    redraw(true);
}

void PdaWorldClockScreen::confirm_set_tz() {
    if (!confirm_tz_) {
        confirm_tz_ = true;
        last_key_[0] = '\0';
        redraw(true);
        return;
    }
    const auto& c = tools::pda::cities()[city_];
    view_model().model().set_tmz(c.utc_offset);
    view_model().persist_pda_config();
    confirm_tz_ = false;
    last_key_[0] = '\0';
    redraw(true);
}

void PdaWorldClockScreen::draw_cities(bool /*full*/) {
    lv_obj_clean(body_);
    const auto tok = tokens();
    auto* font = assets().load_standard_font(12);
    auto* font14 = assets().load_standard_font(14);
    const bool clock24 = view_model().model().clock24hr();
    const auto now = tools::pda::local_now();
    const auto& selected = tools::pda::cities()[city_];

    auto* local = lv_label_create(body_);
    lv_obj_set_style_text_font(local, font14 ? font14 : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(local, tok.ink, 0);
    std::string local_text = sfmt(tr("Local  %s"), tools::pda::format_hm(now, clock24).c_str());
    if (!tools::pda::clock_looks_set()) local_text += std::string("  ") + tr("(unset)");
    lv_label_set_text(local, local_text.c_str());
    lv_obj_align(local, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(2));

    auto* tz = lv_label_create(body_);
    lv_obj_set_style_text_font(tz, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(tz, tok.ink_dim, 0);
    view::set_label_text(tz, sfmt("TZ UTC%+.1f%s", view_model().model().tmz(), // i18n-ignore: codes
                                  view_model().model().dst() ? " DST" : "").c_str()); // i18n-ignore: codes
    lv_obj_align(tz, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(18));

    if (confirm_tz_) {
        auto* ask = lv_label_create(body_);
        lv_obj_set_style_text_font(ask, font14 ? font14 : KVX_FONT(14), 0);
        lv_obj_set_style_text_color(ask, tok.accent, 0);
        lv_label_set_text(ask, sfmt(tr("Set TZ from %s? Enter=Yes Esc=No"), selected.name).c_str());
        lv_obj_set_width(ask, view::kScreenWidth - ui::px(8));
        lv_obj_set_style_text_align(ask, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(ask, LV_ALIGN_CENTER, 0, ui::px(10));
        return;
    }

    if (ui::kLarge) {
        draw_city_cards(clock24);
        return;
    }
    // Leave room for the footer hint under the city list (content ~116px tall).
    // Rows of px(16) from y = px(34) down to the footer; the Cardputer fits 4.
    const int max_rows = ui::kLarge ? (view::kContentHeight - ui::px(18) - ui::px(34) - ui::px(16)) / ui::px(16) : 4;
    int start = city_;
    if (start > tools::pda::city_count() - max_rows) start = tools::pda::city_count() - max_rows;
    if (start < 0) start = 0;
    if (city_ < start) start = city_;
    if (city_ >= start + max_rows) start = city_ - max_rows + 1;

    for (int i = 0; i < max_rows && start + i < tools::pda::city_count(); ++i) {
        const int idx = start + i;
        const auto& c = tools::pda::cities()[idx];
        const auto t = tools::pda::city_tm(c.utc_offset);
        std::string line = i18n::clip(c.name, 10) + " " + tools::pda::format_hm(t, clock24) + " " +
                           tools::pda::format_offset(c.utc_offset);

        auto* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), ui::px(16));
        lv_obj_set_pos(row, ui::px(4), ui::px(34) + i * ui::px(16));
        lv_obj_set_style_radius(row, ui::px(5), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
        const bool hi = (idx == city_);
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

    auto* foot = lv_label_create(body_);
    lv_obj_set_style_text_font(foot, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(foot, tok.ink_dim, 0);
    // i18n: max 316 px at 12
    lv_label_set_text(foot, tr("OK set TZ  Z/C face  Y 12/24"));
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -ui::px(1));
}

// Large UI: two columns of city cards (full name, big time, weekday and UTC offset).
void PdaWorldClockScreen::draw_city_cards(bool clock24) {
    const auto tok = tokens();
    auto* font = assets().load_standard_font(12);
    auto* name_font = assets().load_standard_font(12);
    auto* sub_font = assets().load_standard_font(10);
    auto* time_font = assets().load_standard_font(18);
    constexpr int kTop = 76, kCardH = 72, kGap = 6, kCols = 2;
    const int col_w = (view::kScreenWidth - 8 - kGap) / kCols;
    const int rows = (view::kContentHeight - ui::px(18) - kTop - 34) / (kCardH + kGap);
    const int per_page = rows * kCols;
    const int count = tools::pda::city_count();
    const int start = (city_ / per_page) * per_page;

    for (int i = 0; i < per_page && start + i < count; ++i) {
        const int idx = start + i;
        const auto& c = tools::pda::cities()[idx];
        const auto t = tools::pda::city_tm(c.utc_offset);
        const bool hi = idx == city_;
        // Column-major: Up/Down walk down the first column, then the second.
        const int col = i / rows, r = i % rows;

        auto* card = lv_obj_create(body_);
        lv_obj_remove_style_all(card);
        lv_obj_set_size(card, col_w, kCardH);
        lv_obj_set_pos(card, 4 + col * (col_w + kGap), kTop + r * (kCardH + kGap));
        lv_obj_set_style_radius(card, ui::px(5), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(card, hi ? tok.surface_sel : tok.surface, 0);
        lv_obj_set_style_border_color(card, tok.accent, 0);
        lv_obj_set_style_border_width(card, hi ? ui::px(1) : 0, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(card, reinterpret_cast<void*>(static_cast<intptr_t>(idx)));
        lv_obj_add_event_cb(
            card,
            [](lv_event_t* e) {
                auto* self = static_cast<PdaWorldClockScreen*>(lv_event_get_user_data(e));
                const auto idx = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
                // A tap selects; a tap on the selected city asks to use its time zone.
                // Redraw after the event: it deletes this card.
                self->tapped_city_ = static_cast<int>(idx);
                lv_async_call(
                    [](void* p) {
                        auto* s = static_cast<PdaWorldClockScreen*>(p);
                        if (s->tapped_city_ == s->city_) s->confirm_set_tz();
                        else s->move_city(s->tapped_city_ - s->city_);
                    },
                    self);
            },
            LV_EVENT_CLICKED, this);

        auto* name = lv_label_create(card);
        lv_obj_set_style_text_font(name, name_font ? name_font : KVX_FONT(14), 0);
        lv_obj_set_style_text_color(name, hi ? tok.ink : tok.ink_dim, 0);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_set_width(name, col_w - 130);
        view::set_label_text(name, c.name);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, 10, 6);

        auto* sub = lv_label_create(card);
        lv_obj_set_style_text_font(sub, sub_font ? sub_font : KVX_FONT(12), 0);
        lv_obj_set_style_text_color(sub, hi ? tok.ink : tok.ink_dim, 0);
        view::set_label_text(sub, (view::weekday_name(t.tm_wday) + "  " + tools::pda::format_offset(c.utc_offset)).c_str());
        lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, 10, -6);

        auto* tm = lv_label_create(card);
        lv_obj_set_style_text_font(tm, time_font ? time_font : KVX_FONT(14), 0);
        lv_obj_set_style_text_color(tm, tok.ink, 0); // the accent border marks the selection
        view::set_label_text(tm, tools::pda::format_hm(t, clock24).c_str());
        lv_obj_align(tm, LV_ALIGN_RIGHT_MID, -10, 0);
    }

    auto* foot = lv_label_create(body_);
    lv_obj_set_style_text_font(foot, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(foot, tok.ink_dim, 0);
    lv_label_set_text(foot, sfmt(tr("Enter set TZ  Left/Right face  Y 12/24   %d/%d"), city_ + 1, count).c_str());
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -ui::px(1));
}

void PdaWorldClockScreen::draw_charge() {
    lv_obj_clean(body_);
    const auto tok = tokens();
    auto* font = assets().load_standard_font(12);
    auto* font28 = assets().load_standard_font(28);
    const bool clock24 = view_model().model().clock24hr();
    const auto& c = tools::pda::cities()[city_];
    const auto t = tools::pda::city_tm(c.utc_offset);

    char date_buf[24];
    std::snprintf(date_buf, sizeof(date_buf), "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);

    auto status = platform::read_device_status();
    int bat = status.battery_percent;
    if (!status.battery_present || bat < 0) bat = 50;
    if (bat < 1) bat = 1;
    if (bat > 100) bat = 100;

    auto* date = lv_label_create(body_);
    lv_obj_set_style_text_font(date, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(date, tok.ink_dim, 0);
    view::set_label_text(date, date_buf);
    lv_obj_align(date, LV_ALIGN_TOP_MID, 0, ui::px(2));

    auto* time_l = lv_label_create(body_);
    lv_obj_set_style_text_font(time_l, font28 ? font28 : KVX_FONT(28), 0);
    lv_obj_set_style_text_color(time_l, tok.ink, 0);
    view::set_label_text(time_l, tools::pda::format_hms(t, clock24).c_str());
    lv_obj_align(time_l, LV_ALIGN_TOP_LEFT, ui::px(8), ui::px(18));

    auto* pct = lv_label_create(body_);
    lv_obj_set_style_text_font(pct, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(pct, tok.accent, 0);
    view::set_label_text(pct, (std::to_string(bat) + "%").c_str());
    view::align(pct, LV_ALIGN_TOP_RIGHT, -ui::px(6), ui::px(22));

    const int year = t.tm_year + 1900;
    const int month = t.tm_mon + 1;
    const int first = tools::pda::day_of_week(year, month, 1);
    const int dim = tools::pda::days_in_month(year, month);
    constexpr int cal_y = ui::px(52);
    constexpr int cw = 40;
    constexpr int ch = 10;
    auto* f10 = assets().load_standard_font(10);
    for (int d = 1; d <= dim; ++d) {
        const int idx = first + d - 1;
        const int r = idx / 7;
        const int col = idx % 7;
        auto* lab = lv_label_create(body_);
        lv_label_set_text_fmt(lab, "%d", d);
        lv_obj_set_style_text_font(lab, f10 ? f10 : KVX_FONT(14), 0);
        const bool today = (d == t.tm_mday);
        lv_obj_set_style_text_color(lab, today ? tok.accent : tok.ink_dim, 0);
        lv_obj_set_pos(lab, ui::px(8) + col * (cw / 2), cal_y + r * ch);
    }

    auto* bar_bg = lv_obj_create(body_);
    lv_obj_remove_style_all(bar_bg);
    lv_obj_set_size(bar_bg, view::kScreenWidth - ui::px(16), ui::px(10));
    lv_obj_align(bar_bg, LV_ALIGN_BOTTOM_MID, 0, -ui::px(4));
    lv_obj_set_style_radius(bar_bg, ui::px(3), 0);
    lv_obj_set_style_border_width(bar_bg, ui::px(1), 0);
    lv_obj_set_style_border_color(bar_bg, tok.rule, 0);
    lv_obj_set_style_bg_color(bar_bg, tok.surface, 0);
    lv_obj_set_style_bg_opa(bar_bg, LV_OPA_COVER, 0);

    auto* bar_fill = lv_obj_create(bar_bg);
    lv_obj_remove_style_all(bar_fill);
    const int fill_w = (view::kScreenWidth - ui::px(20)) * bat / 100;
    lv_obj_set_size(bar_fill, fill_w > 0 ? fill_w : ui::px(1), ui::px(6));
    lv_obj_set_pos(bar_fill, ui::px(2), ui::px(2));
    lv_obj_set_style_bg_color(bar_fill, tok.accent, 0);
    lv_obj_set_style_bg_opa(bar_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(bar_fill, ui::px(2), 0);

    auto* foot = lv_label_create(body_);
    lv_obj_set_style_text_font(foot, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(foot, tok.ink_dim, 0);
    lv_label_set_text(foot, sfmt(tr("%s  [] face"), c.name).c_str());
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -ui::px(16));
}

void PdaWorldClockScreen::draw_digital() {
    lv_obj_clean(body_);
    const auto tok = tokens();
    auto* font28 = assets().load_standard_font(28);
    auto* font = assets().load_standard_font(12);
    const bool clock24 = view_model().model().clock24hr();
    const auto& c = tools::pda::cities()[city_];
    const auto t = tools::pda::city_tm(c.utc_offset);

    auto* border = lv_obj_create(body_);
    lv_obj_remove_style_all(border);
    lv_obj_set_size(border, view::kScreenWidth - ui::px(16), view::kContentHeight - ui::px(40));
    lv_obj_align(border, LV_ALIGN_TOP_MID, 0, ui::px(4));
    lv_obj_set_style_radius(border, ui::px(8), 0);
    lv_obj_set_style_border_width(border, ui::px(1), 0);
    lv_obj_set_style_border_color(border, tok.rule, 0);
    lv_obj_set_style_bg_color(border, tok.surface, 0);
    lv_obj_set_style_bg_opa(border, LV_OPA_COVER, 0);

    auto* time_l = lv_label_create(body_);
    lv_obj_set_style_text_font(time_l, font28 ? font28 : KVX_FONT(28), 0);
    lv_obj_set_style_text_color(time_l, tok.ink, 0);
    view::set_label_text(time_l, tools::pda::format_hms(t, clock24).c_str());
    lv_obj_align(time_l, LV_ALIGN_CENTER, 0, -ui::px(4));

    auto* foot = lv_label_create(body_);
    lv_obj_set_style_text_font(foot, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(foot, tok.ink_dim, 0);
    lv_label_set_text(foot, sfmt(tr("%s  [] face"), c.name).c_str());
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
}

void PdaWorldClockScreen::redraw(bool full) {
    const auto now = tools::pda::local_now();
    char key[48];
    std::snprintf(key, sizeof(key), "%d-%d-%02d%02d%02d-%d", face_, city_, now.tm_hour, now.tm_min,
                  (face_ == 0) ? 0 : now.tm_sec, full ? 1 : 0);
    if (!full && std::strcmp(key, last_key_) == 0) return;
    std::strncpy(last_key_, key, sizeof(last_key_) - 1);

    if (face_ == 0) draw_cities(full);
    else if (face_ == 1) draw_charge();
    else draw_digital();
}

bool PdaWorldClockScreen::handle_key(uint32_t key) {
    if (confirm_tz_) {
        if (key == LV_KEY_ENTER || key == ' ' || key == '\n' || key == 'y' || key == 'Y') {
            confirm_set_tz();
            return true;
        }
        if (key == LV_KEY_ESC || key == 'n' || key == 'N') {
            confirm_tz_ = false;
            last_key_[0] = '\0';
            redraw(true);
            return true;
        }
        return true;
    }
    // Faces: Z/C. Cities: F/X. 12/24: Y (Sym+Y is =).
    if (key == LV_KEY_LEFT || key == LV_KEY_PREV || key == '[') {
        cycle_face(-1);
        return true;
    }
    if (key == LV_KEY_RIGHT || key == LV_KEY_NEXT || key == ']') {
        cycle_face(1);
        return true;
    }
    if (key == LV_KEY_UP || key == 'w' || key == 'W') {
        move_city(-1);
        return true;
    }
    if (key == LV_KEY_DOWN || key == 's' || key == 'S') {
        move_city(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == ' ') {
        confirm_set_tz();
        return true;
    }
    if (key == 'y' || key == 'Y' || key == 'h' || key == 'H') {
        view_model().model().set_clock24hr(!view_model().model().clock24hr());
        view_model().persist_pda_config();
        last_key_[0] = '\0';
        redraw(true);
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> PdaWorldClockScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move_city(-1); }},
        {view::ICON_CHECK, [this]() { confirm_set_tz(); }},
        {view::ICON_CARET_DOWN, [this]() { move_city(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen
