#include "passgen_screen.h"

#include "asset_manager.h"
#include "clipboard.h"
#include "kvx_style.h"
#include "theme.h"
#include "ui_const.h"

#include <array>
#include <cstdio>
#include <string>

namespace screen {
namespace {
constexpr uint32_t kOnSwatch = 0x3DDC84;  // green dot when a class is enabled
}

PassgenScreen::PassgenScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

void PassgenScreen::build() {
    make_header(content(), "Passgen");
    const auto tok = tokens();
    font_ = assets().load_standard_font(13);
    if (!font_) font_ = &lv_font_montserrat_14;
    icon_font_ = assets().load_font("Phosphor-Fill.ttf", 13);
    mono_font_ = assets().load_font("NotoSans-Italic.ttf", 13);

    status_ = lv_label_create(content());
    if (auto* sf = assets().load_standard_font(11)) lv_obj_set_style_text_font(status_, sf, 0);
    lv_obj_set_style_text_color(status_, tok.ink_dim, 0);
    lv_label_set_long_mode(status_, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(status_, view::kScreenWidth - 8);
    lv_obj_set_pos(status_, 4, 19);

    // Fixed single row of chips: scrolls horizontally if they overflow.
    chip_row_ = lv_obj_create(content());
    lv_obj_remove_style_all(chip_row_);
    lv_obj_set_pos(chip_row_, 4, 32);
    lv_obj_set_size(chip_row_, view::kScreenWidth - 8, 30);
    lv_obj_set_flex_flow(chip_row_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chip_row_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(chip_row_, 4, 0);
    lv_obj_set_scroll_dir(chip_row_, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(chip_row_, LV_SCROLLBAR_MODE_OFF);

    // Passwords: scrolls vertically only when there is more than one.
    pw_area_ = lv_obj_create(content());
    lv_obj_remove_style_all(pw_area_);
    lv_obj_set_pos(pw_area_, 4, 66);
    lv_obj_set_size(pw_area_, view::kScreenWidth - 8, view::kContentHeight - 68);
    lv_obj_set_flex_flow(pw_area_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(pw_area_, 3, 0);
    lv_obj_set_scroll_dir(pw_area_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(pw_area_, LV_SCROLLBAR_MODE_AUTO);

    build_help();
    regenerate();  // builds chips + passwords
}

void PassgenScreen::update_status() {
    if (!status_) return;
    const double bits = tools::passgen::entropy_bits(opt_);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "~%d bits  %s", static_cast<int>(bits + 0.5),
                  tools::passgen::strength_label(bits));
    lv_label_set_text(status_, buf);
}

void PassgenScreen::on_chip_event(lv_event_t* e) {
    auto* self = static_cast<PassgenScreen*>(lv_event_get_user_data(e));
    auto* obj = static_cast<lv_obj_t*>(lv_event_get_target(e));
    if (!self || !obj) return;
    self->sel_ = static_cast<int>(lv_obj_get_index(obj));
    self->activate();
}

void PassgenScreen::on_password_event(lv_event_t* e) {
    auto* self = static_cast<PassgenScreen*>(lv_event_get_user_data(e));
    auto* obj = static_cast<lv_obj_t*>(lv_event_get_target(e));
    if (!self || !obj) return;
    self->copy_password(static_cast<int>(lv_obj_get_index(obj)));
}

void PassgenScreen::rebuild_chips() {
    const auto tok = tokens();
    lv_obj_clean(chip_row_);
    chips_.clear();

    const std::string len = "Len " + std::to_string(opt_.length);
    const std::string cnt = "x" + std::to_string(opt_.count);
    struct Def {
        std::string text;
        bool toggle;
        bool on;
    };
    const Def defs[CChipCount] = {
        {len, false, false},
        {cnt, false, false},
        {"A-Z", true, opt_.upper},
        {"a-z", true, opt_.lower},
        {"0-9", true, opt_.digits},
        {"!#$", true, opt_.symbols},
        {"~0O", true, opt_.avoid_ambiguous},
        {"Gen", false, false},
        {"Save", false, false},
    };

    for (int i = 0; i < CChipCount; ++i) {
        const Def& d = defs[i];
        const bool selected = i == sel_;
        const bool action = (i == CGenerate || i == CSave);
        auto* chip = lv_obj_create(chip_row_);
        lv_obj_remove_style_all(chip);
        lv_obj_set_height(chip, 24);
        lv_obj_set_width(chip, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(chip, 8, 0);
        lv_obj_set_style_radius(chip, 12, 0);
        lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(chip, (d.toggle && d.on) ? tok.accent : tok.surface, 0);
        lv_obj_set_style_border_width(chip, selected ? 2 : 1, 0);
        lv_obj_set_style_border_color(chip, selected ? tok.accent : tok.rule, 0);
        lv_obj_clear_flag(chip, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(chip, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(chip, &PassgenScreen::on_chip_event, LV_EVENT_CLICKED, this);

        auto* lbl = lv_label_create(chip);
        lv_label_set_text(lbl, d.text.c_str());
        if (font_) lv_obj_set_style_text_font(lbl, font_, 0);
        lv_color_t fg = (d.toggle && d.on) ? tok.bg : (action ? tok.accent : tok.ink);
        lv_obj_set_style_text_color(lbl, fg, 0);
        lv_obj_center(lbl);

        chips_.push_back(chip);
    }
    if (sel_ >= CChipCount) sel_ = CChipCount - 1;
    if (sel_ < 0) sel_ = 0;
    lv_obj_scroll_to_view(chips_[static_cast<size_t>(sel_)], LV_ANIM_OFF);
    update_status();
}

void PassgenScreen::rebuild_passwords() {
    const auto tok = tokens();
    lv_obj_clean(pw_area_);

    for (size_t i = 0; i < passwords_.size(); ++i) {
        auto* row = lv_obj_create(pw_area_);
        lv_obj_remove_style_all(row);
        lv_obj_set_width(row, lv_pct(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(row, 5, 0);
        lv_obj_set_style_radius(row, 5, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(row, tok.surface, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, tok.rule, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, &PassgenScreen::on_password_event, LV_EVENT_CLICKED, this);

        auto* lbl = lv_label_create(row);
        lv_label_set_text(lbl, passwords_[i].c_str());
        if (mono_font_) lv_obj_set_style_text_font(lbl, mono_font_, 0);
        lv_obj_set_style_text_color(lbl, tok.ink, 0);
        lv_obj_set_width(lbl, lv_pct(100));
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    }
    lv_obj_scroll_to_y(pw_area_, 0, LV_ANIM_OFF);
}

void PassgenScreen::move(int delta) {
    const auto tok = tokens();
    sel_ = (sel_ + delta + CChipCount) % CChipCount;
    for (int i = 0; i < static_cast<int>(chips_.size()); ++i) {
        const bool selected = i == sel_;
        lv_obj_set_style_border_width(chips_[static_cast<size_t>(i)], selected ? 2 : 1, 0);
        lv_obj_set_style_border_color(chips_[static_cast<size_t>(i)],
                                      selected ? tok.accent : tok.rule, 0);
    }
    lv_obj_scroll_to_view(chips_[static_cast<size_t>(sel_)], LV_ANIM_OFF);
}

void PassgenScreen::adjust(int dir) {
    switch (sel_) {
    case CLength:
        opt_.length += dir;
        if (opt_.length < 4) opt_.length = 4;
        if (opt_.length > 64) opt_.length = 64;
        regenerate();
        return;
    case CCount:
        opt_.count += dir;
        if (opt_.count < 1) opt_.count = 1;
        if (opt_.count > 20) opt_.count = 20;
        regenerate();
        return;
    case CUpper: opt_.upper = !opt_.upper; regenerate(); return;
    case CLower: opt_.lower = !opt_.lower; regenerate(); return;
    case CDigits: opt_.digits = !opt_.digits; regenerate(); return;
    case CSymbols: opt_.symbols = !opt_.symbols; regenerate(); return;
    case CAvoid: opt_.avoid_ambiguous = !opt_.avoid_ambiguous; regenerate(); return;
    default:
        return;
    }
}

void PassgenScreen::activate() {
    switch (sel_) {
    case CLength:
    case CCount:
    case CGenerate:
        regenerate();
        return;
    case CUpper:
    case CLower:
    case CDigits:
    case CSymbols:
    case CAvoid:
        adjust(1);  // toggle
        return;
    case CSave:
        save();
        return;
    default:
        return;
    }
}

void PassgenScreen::regenerate() {
    // Keep at least one class enabled so there is always an alphabet.
    if (!opt_.upper && !opt_.lower && !opt_.digits && !opt_.symbols) opt_.lower = true;
    passwords_ = tools::passgen::generate(opt_);
    rebuild_chips();
    rebuild_passwords();
}

void PassgenScreen::save() {
    if (passwords_.empty()) {
        show_toast("Nothing to save");
        return;
    }
    std::string path, error;
    if (tools::passgen::append_to_file(passwords_, path, error)) {
        show_toast("Saved to passwords.txt");
    } else {
        show_toast(error.empty() ? "Save failed" : error);
    }
}

void PassgenScreen::copy_password(int pw_index) {
    if (pw_index < 0 || pw_index >= static_cast<int>(passwords_.size())) return;
    tools::clipboard_set(passwords_[static_cast<size_t>(pw_index)]);
    show_toast("Copied password " + std::to_string(pw_index + 1));
}

void PassgenScreen::build_help() {
    help_ = lv_obj_create(root());
    lv_obj_remove_style_all(help_);
    lv_obj_set_size(help_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(help_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(help_, LV_OPA_60, 0);
    lv_obj_add_flag(help_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(help_, LV_OBJ_FLAG_SCROLLABLE);

    const auto tok = tokens();
    auto* panel = lv_obj_create(help_);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, 300, 156);
    lv_obj_center(panel);
    lv_obj_set_style_radius(panel, 6, 0);
    lv_obj_set_style_bg_color(panel, tok.surface, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, tok.accent, 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_pad_all(panel, 8, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    auto* title_font = assets().load_standard_font(14);
    auto* row_font = assets().load_standard_font(11);
    auto* title = lv_label_create(panel);
    lv_label_set_text(title, "Password Generator");
    lv_obj_set_style_text_color(title, tok.ink, 0);
    if (title_font) lv_obj_set_style_text_font(title, title_font, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    auto* close = lv_label_create(panel);
    lv_label_set_text(close, "H close");
    lv_obj_set_style_text_color(close, tok.accent, 0);
    if (row_font) lv_obj_set_style_text_font(close, row_font, 0);
    lv_obj_align(close, LV_ALIGN_TOP_RIGHT, 0, 2);

    help_list_ = lv_obj_create(panel);
    lv_obj_remove_style_all(help_list_);
    lv_obj_set_size(help_list_, 284, 124);
    lv_obj_align(help_list_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(help_list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(help_list_, 1, 0);
    lv_obj_set_scroll_dir(help_list_, LV_DIR_VER);
    lv_obj_add_flag(help_list_, LV_OBJ_FLAG_SCROLLABLE);

    static constexpr const char* kRows[] = {
        "Makes random passwords on-device.",
        "They never leave unless you save.",
        "",
        "Z / C      Move across the chips",
        "F / X      Change the selected chip",
        "Enter      Toggle / generate",
        "Tap a password to copy it",
        "G          Generate fresh set",
        "S          Save all to passwords.txt",
        "H          This help",
        "",
        "Chips:",
        "Len      characters per password",
        "xN       how many to make (1-20)",
        "A-Z a-z  include upper / lower letters",
        "0-9      include digits",
        "!#$      include symbols",
        "~0O      drop look-alikes 0 O 1 l I |",
        "",
        "More classes + length = stronger.",
        "The bits line estimates strength.",
        "Saved file is private (chmod 600).",
    };
    for (const char* text : kRows) {
        auto* row = lv_label_create(help_list_);
        lv_label_set_text(row, text);
        lv_obj_set_style_text_color(row, tok.ink, 0);
        if (row_font) lv_obj_set_style_text_font(row, row_font, 0);
        lv_obj_set_width(row, 276);
        lv_label_set_long_mode(row, LV_LABEL_LONG_WRAP);
    }
}

void PassgenScreen::set_help(bool open) {
    help_open_ = open;
    if (!help_) return;
    if (open) {
        lv_obj_clear_flag(help_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(help_);
    } else {
        lv_obj_add_flag(help_, LV_OBJ_FLAG_HIDDEN);
    }
}

bool PassgenScreen::handle_key(uint32_t key) {
    if (help_open_) {
        if (help_list_ && (key == LV_KEY_DOWN || key == LV_KEY_RIGHT)) {
            lv_obj_scroll_by(help_list_, 0, -18, LV_ANIM_OFF);
            return true;
        }
        if (help_list_ && (key == LV_KEY_UP || key == LV_KEY_LEFT)) {
            lv_obj_scroll_by(help_list_, 0, 18, LV_ANIM_OFF);
            return true;
        }
        set_help(false);
        return true;
    }
    if (key == 'h' || key == 'H') {
        set_help(true);
        return true;
    }
    if (key == LV_KEY_UP) {
        move(-1);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        move(1);
        return true;
    }
    if (key == LV_KEY_LEFT) {
        adjust(-1);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        adjust(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n' || key == ' ') {
        activate();
        return true;
    }
    if (key == 'g' || key == 'G') {
        regenerate();
        return true;
    }
    if (key == 's' || key == 'S') {
        save();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> PassgenScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move(-1); }},
        {view::ICON_CHECK, [this]() { activate(); }},
        {view::ICON_CARET_DOWN, [this]() { move(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen
