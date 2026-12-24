#include "eng_calc_screen.h"

#include "asset_manager.h"
#include "eng_calc_help.h"
#include "i18n.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>

namespace screen {
namespace {

constexpr int kLineScroll = ui::px(12);
constexpr int kFieldH = ui::kLarge ? 50 : ui::px(18); // large: finger-sized boxes

lv_obj_t* make_small_ta(lv_obj_t* parent, const view::KvxTokens& tok, const lv_font_t* font, int w) {
    auto* ta = lv_textarea_create(parent);
    lv_obj_set_size(ta, w, kFieldH);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, 96);
    lv_obj_set_style_pad_all(ta, ui::px(2), 0);
    lv_obj_set_style_radius(ta, ui::px(3), 0);
    lv_obj_set_style_border_width(ta, ui::px(1), 0);
    lv_obj_set_style_border_color(ta, tok.rule, 0);
    lv_obj_set_style_bg_color(ta, tok.surface, 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(ta, font ? font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(ta, tok.ink, 0);
    lv_obj_clear_flag(ta, LV_OBJ_FLAG_SCROLLABLE);
    return ta;
}

// Resistor band colour by name; fg is the readable text colour over it.
bool band_color(const std::string& name, lv_color_t& bg, lv_color_t& fg) {
    struct C {
        const char* n;
        uint32_t rgb;
        bool light;  // light background → dark text
    };
    static const C cs[] = {
        {"black", 0x000000, false}, {"brown", 0x8B4513, false},  {"red", 0xD32F2F, false},
        {"orange", 0xFF9800, true}, {"yellow", 0xFFEB3B, true},  {"green", 0x2E7D32, false},
        {"blue", 0x1565C0, false},  {"violet", 0x7B1FA2, false}, {"grey", 0x757575, false},
        {"white", 0xFFFFFF, true},  {"gold", 0xD4AF37, true},    {"silver", 0xBDBDBD, true},
    };
    for (const auto& c : cs) {
        if (name == c.n) {
            bg = lv_color_hex(c.rgb);
            fg = c.light ? lv_color_black() : lv_color_white();
            return true;
        }
    }
    return false;
}

// "a|b" from the library as "e.g.  a   or   b". The examples are input, so they stay as they are.
std::string example_text(tools::engcalc::Op op) {
    const std::string ex = tools::engcalc::input_example(op);
    const auto bar = ex.find('|');
    if (bar == std::string::npos) return sfmt(tr("e.g.  %s"), i18n::ltr(ex).c_str());
    return sfmt(tr("e.g.  %s   or   %s"), i18n::ltr(ex.substr(0, bar)).c_str(),
                i18n::ltr(ex.substr(bar + 1)).c_str());
}

} // namespace

EngCalcScreen::EngCalcScreen(viewmodel::BaseViewModel& view_model,
                             app::AssetManager& assets,
                             tools::engcalc::Op op)
    : KvxScreen(view_model, assets), op_(op) {
    persist_ = tools::calcpersist::load_op(op_);
    init();
}

EngCalcScreen::~EngCalcScreen() {
    // Leave bare F/X/Z/C back as D-pad arrows for the menus we return to.
    platform::set_text_entry(false);
}

void EngCalcScreen::build() {
    // Input model: text-entry mode is toggled *per field* in focus_field() — only
    // letter-needing fields (hex, paste) turn it on; numeric fields keep bare
    // F/X/Z/C as the D-pad so navigation needs no Fn chord. The destructor resets
    // it so the menus we return to keep F/X/Z/C as arrows.
    make_header(content(), tr(tools::engcalc::op_label(op_)));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    const lv_font_t* font10 = assets().load_standard_font(10);
    if (!font10) font10 = KVX_FONT(12);

    const auto& sch = tools::engcalc::schema_for(op_);
    std::string initial = persist_.last_line;
    if (initial.empty()) initial = view_model().work_input();
    tools::engcalc::parse_line_into(op_, initial, mode_index_, values_);
    // Seed the resistor picker with a familiar 4.7 kΩ 5% band so it isn't all-black.
    if (op_ == tools::engcalc::Op::Resistor && initial.empty()) {
        mode_index_ = 0;
        values_ = {"yellow", "violet", "red", "gold"};
    }

    int y = ui::px(20);
    if (sch.modes && sch.mode_count > 0) {
        // Segmented tabs show every mode at once; Left/Right switch them when the
        // tab row is focused (focus_ == -1). The box gets a subtle highlight then.
        mode_box_ = lv_obj_create(content());
        lv_obj_remove_style_all(mode_box_);
        lv_obj_set_pos(mode_box_, 0, y);
        lv_obj_set_size(mode_box_, view::kScreenWidth, ui::px(19));
        lv_obj_set_style_radius(mode_box_, ui::px(3), 0);
        lv_obj_clear_flag(mode_box_, LV_OBJ_FLAG_SCROLLABLE);
        std::vector<std::string> names;
        for (int i = 0; i < sch.mode_count; ++i) names.emplace_back(trc("calculator", sch.modes[i].label));
        mode_tabs_.build(mode_box_, 0, names, font10, tok);
        mode_tabs_.set_active(std::max(0, std::min(mode_index_, sch.mode_count - 1)), false);
        y += ui::px(21);
    }

    fields_row_ = lv_obj_create(content());
    lv_obj_remove_style_all(fields_row_);
    lv_obj_set_pos(fields_row_, ui::px(2), y);
    lv_obj_set_width(fields_row_, view::kScreenWidth - ui::px(4));
    lv_obj_set_height(fields_row_, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(fields_row_, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(fields_row_, ui::px(4), 0);
    lv_obj_set_style_pad_row(fields_row_, ui::px(2), 0);
    lv_obj_clear_flag(fields_row_, LV_OBJ_FLAG_SCROLLABLE);

    if (sch.kind == tools::engcalc::FormKind::Paste) {
        paste_ta_ = view::make_line_input(content(), tok, font, view::kScreenWidth - ui::px(8));
        view::set_placeholder(paste_ta_, tr("paste / type"));
        if (!values_.empty()) lv_textarea_set_text(paste_ta_, values_[0].c_str());
        lv_obj_align(paste_ta_, LV_ALIGN_TOP_MID, 0, y);
        fields_bottom_y_ = y + 20;
    } else {
        rebuild_fields();
    }

    const auto& sch_glyphs = tools::engcalc::schema_for(op_);
    const bool has_glyphs = sch_glyphs.glyphs && sch_glyphs.glyphs[0] != '\0';
    if (has_glyphs) {
        keys_.build(content(), tok, font10, fields_bottom_y_ + ui::px(2), view::kScreenWidth - ui::px(8), sch_glyphs.glyphs,
                    [this](char ch) { insert_char(ch); });
        keys_built_ = true;
    } else {
        keys_built_ = false;
    }

    // Result sits right under fields, or under the glyph strip when present.
    const int out_top = fields_bottom_y_ + (keys_built_ ? ui::px(22) : ui::px(4));
    output_box_ = lv_obj_create(content());
    lv_obj_remove_style_all(output_box_);
    lv_obj_set_size(output_box_, view::kScreenWidth - ui::px(8), std::max(ui::px(24), view::kContentHeight - out_top - ui::px(2)));
    lv_obj_align(output_box_, LV_ALIGN_TOP_LEFT, ui::px(4), out_top);
    lv_obj_add_flag(output_box_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(output_box_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(output_box_, LV_SCROLLBAR_MODE_AUTO);

    output_label_ = lv_label_create(output_box_);
    lv_obj_set_style_text_font(output_label_, font, 0);
    // Empty state: show a dim example of what to enter until the first run.
    if (view_model().work_output().empty()) {
        view::set_label_text(output_label_, example_text(op_).c_str());
        lv_obj_set_style_text_color(output_label_, tok.ink_dim, 0);
    } else {
        view::set_label_text(output_label_, view_model().work_output().c_str());
        lv_obj_set_style_text_color(output_label_, tok.ink, 0);
    }
    lv_label_set_long_mode(output_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(output_label_, view::kScreenWidth - ui::px(12));
    lv_obj_set_height(output_label_, LV_SIZE_CONTENT);

    scroll_hint_ = lv_label_create(content());
    lv_label_set_text(scroll_hint_, "");
    lv_obj_set_style_text_font(scroll_hint_, font10, 0);
    lv_obj_set_style_text_color(scroll_hint_, tok.ink_dim, 0);
    lv_obj_align(scroll_hint_, LV_ALIGN_BOTTOM_RIGHT, -ui::px(4), -ui::px(1));

    help_.build(root(), assets(), tok);
    favorites_.build(root(), assets(), tok);
    // Always land on the first value field so typing works immediately.
    focus_field(0);
    preview_result();  // show the seeded/restored value immediately (e.g. resistor)
    update_scroll_hint();
}

void EngCalcScreen::layout_below_fields() {
    if (keys_built_) keys_.set_y(fields_bottom_y_ + 2);
    const int out_top = fields_bottom_y_ + (keys_built_ ? ui::px(22) : ui::px(4));
    if (output_box_) {
        lv_obj_set_y(output_box_, out_top);
        lv_obj_set_height(output_box_, std::max(ui::px(24), view::kContentHeight - out_top - ui::px(2)));
    }
}

void EngCalcScreen::rebuild_fields() {
    const auto tok = tokens();
    const lv_font_t* font10 = assets().load_standard_font(ui::kLarge ? 13 : 10);
    if (!font10) font10 = KVX_FONT(12);
    const auto& sch = tools::engcalc::schema_for(op_);

    if (!fields_row_ || sch.kind == tools::engcalc::FormKind::Paste) {
        fields_bottom_y_ = paste_ta_ ? 40 : 20;
        return;
    }
    lv_obj_clean(fields_row_);
    field_tas_.clear();
    field_is_choice_.clear();

    int n = 0;
    const tools::engcalc::FieldDef* fields = tools::engcalc::active_fields(op_, mode_index_, n);
    if (sch.kind == tools::engcalc::FormKind::List) {
        if (static_cast<int>(values_.size()) < sch.list_min) {
            values_.resize(static_cast<size_t>(sch.list_min));
        }
        n = static_cast<int>(values_.size());
        fields = sch.fields;
    } else if (static_cast<int>(values_.size()) < n) {
        values_.resize(static_cast<size_t>(n));
    }

    const int cols = (n <= 2) ? std::max(1, n) : 2;
    const int cell_w = (view::kScreenWidth - ui::px(12)) / cols;
    const auto field_label = [&](int i) {
        const int f = sch.kind == tools::engcalc::FormKind::List ? 0 : i;
        return fields ? trc("calculator", fields[f].label) : "v";
    };
    int label_w = ui::px(38); // all boxes start after the longest label
    for (int i = 0; i < n; ++i) {
        lv_point_t size{};
        lv_text_get_size(&size, field_label(i), font10, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        label_w = std::clamp(static_cast<int>(size.x) + 3, label_w, ui::kLarge ? 170 : 72);
    }
    for (int i = 0; i < n; ++i) {
        auto* cell = lv_obj_create(fields_row_);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, cell_w - ui::px(2), kFieldH);
        lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);

        auto* lab = lv_label_create(cell);
        view::set_label_text(lab, field_label(i));
        lv_obj_set_style_text_font(lab, font10, 0);
        lv_obj_set_style_text_color(lab, tok.ink_dim, 0);
        lv_obj_align(lab, LV_ALIGN_LEFT_MID, 0, 0);

        const tools::engcalc::FieldDef* fd =
            fields ? &fields[sch.kind == tools::engcalc::FormKind::List ? 0 : i] : nullptr;
        const char* choices = fd ? fd->choices : nullptr;
        if (choices && choices[0]) {
            // Choice field: a cyclable chip (Left/Right), not a text box.
            int sel = tools::engcalc::choice_index_of(choices, values_[static_cast<size_t>(i)]);
            if (sel < 0) {
                sel = 0;
                values_[static_cast<size_t>(i)] = tools::engcalc::choice_value(choices, 0);
            }
            auto* chip = lv_obj_create(cell);
            lv_obj_remove_style_all(chip);
            lv_obj_set_size(chip, cell_w - ui::px(2) - label_w, kFieldH);
            lv_obj_align(chip, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_radius(chip, ui::px(3), 0);
            lv_obj_set_style_border_width(chip, ui::px(1), 0);
            lv_obj_set_style_border_color(chip, tok.rule, 0);
            lv_obj_set_style_bg_color(chip, tok.surface, 0);
            lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
            lv_obj_clear_flag(chip, LV_OBJ_FLAG_SCROLLABLE);
            auto* cl = lv_label_create(chip);
            lv_obj_set_style_text_font(cl, font10, 0);
            lv_obj_set_style_text_color(cl, tok.ink, 0);
            view::set_label_text(cl, trc("calculator", tools::engcalc::choice_label(choices, sel).c_str()));
            lv_obj_center(cl);
            field_is_choice_.push_back(true);
            field_tas_.push_back(chip);
            recolor_swatch(i);  // paint the chip with its band colour (resistor)
        } else {
            auto* ta = make_small_ta(cell, tok, font10, cell_w - 2 - label_w);
            lv_obj_align(ta, LV_ALIGN_RIGHT_MID, 0, 0);
            if (static_cast<size_t>(i) < values_.size()) {
                lv_textarea_set_text(ta, values_[static_cast<size_t>(i)].c_str());
            }
            field_is_choice_.push_back(false);
            field_tas_.push_back(ta);
        }
    }

    lv_obj_update_layout(fields_row_);
    const int row_h = std::max(kFieldH, static_cast<int>(lv_obj_get_height(fields_row_)));
    fields_bottom_y_ = static_cast<int>(lv_obj_get_y(fields_row_)) + row_h;
    layout_below_fields();
}

void EngCalcScreen::focus_field(int index) {
    focus_ = index;
    result_focus_ = false;
    keys_.set_focused(false);
    const auto tok = tokens();
    for (size_t i = 0; i < field_tas_.size(); ++i) {
        const bool on = static_cast<int>(i) == focus_;
        lv_obj_set_style_border_color(field_tas_[i], on ? tok.accent : tok.rule, 0);
        lv_obj_set_style_border_width(field_tas_[i], on ? ui::px(2) : ui::px(1), 0);
        lv_obj_set_style_bg_color(field_tas_[i], on ? tok.surface_sel : tok.surface, 0);
        recolor_swatch(static_cast<int>(i));  // keep colour chips painted (focus = border only)
    }
    if (paste_ta_) {
        const bool on = focus_ == 0;
        lv_obj_set_style_border_color(paste_ta_, on ? tok.accent : tok.rule, 0);
        lv_obj_set_style_border_width(paste_ta_, on ? ui::px(2) : ui::px(1), 0);
        lv_obj_set_style_bg_color(paste_ta_, on ? tok.surface_sel : tok.surface, 0);
    }
    if (mode_box_) {
        // Subtle fill (no border → no layout shift) marks the tab row as focused.
        lv_obj_set_style_bg_color(mode_box_, tok.surface_sel, 0);
        lv_obj_set_style_bg_opa(mode_box_, focus_ < 0 ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
    // Only letter-needing fields type bare letters; numeric fields keep F/X/Z/C
    // as the D-pad so navigation needs no Fn chord.
    platform::set_text_entry(field_wants_text(index));
}

bool EngCalcScreen::field_wants_text(int index) const {
    const auto& sch = tools::engcalc::schema_for(op_);
    if (sch.kind == tools::engcalc::FormKind::Paste) return true;  // free text / hashes
    if (index < 0) return false;                                   // mode tab row
    int n = 0;
    const tools::engcalc::FieldDef* fields = tools::engcalc::active_fields(op_, mode_index_, n);
    const tools::engcalc::FieldDef* fd =
        fields ? &fields[sch.kind == tools::engcalc::FormKind::List ? 0 : index] : nullptr;
    return fd && fd->alpha;
}

void EngCalcScreen::focus_keys() {
    // Focus the on-screen symbol bar for navigation, but keep the current field as
    // the insertion target (focus_ unchanged) so a chosen glyph lands there. Keep
    // F/X/Z/C as the D-pad (text-entry off) so the bar navigates without an Fn chord.
    result_focus_ = false;
    platform::set_text_entry(false);
    keys_.set_focused(true);
}

void EngCalcScreen::cycle_mode(int delta) {
    const auto& sch = tools::engcalc::schema_for(op_);
    if (!sch.modes || sch.mode_count <= 0) return;
    sync_values_from_ui();
    mode_index_ = (mode_index_ + delta + sch.mode_count) % sch.mode_count;
    mode_tabs_.set_active(mode_index_, true);
    const int n = sch.modes[mode_index_].field_count;
    values_.assign(static_cast<size_t>(n), "");
    rebuild_fields();
    focus_field(-1);  // stay on the tab row so Left/Right keeps switching modes
    preview_result();  // refresh the output for the new mode's fields
}

void EngCalcScreen::sync_values_from_ui() {
    const auto& sch = tools::engcalc::schema_for(op_);
    if (sch.kind == tools::engcalc::FormKind::Paste && paste_ta_) {
        const char* t = lv_textarea_get_text(paste_ta_);
        values_.assign(1, t ? t : "");
        return;
    }
    values_.resize(field_tas_.size());
    for (size_t i = 0; i < field_tas_.size(); ++i) {
        if (i < field_is_choice_.size() && field_is_choice_[i]) continue;  // chip value already in values_
        const char* t = lv_textarea_get_text(field_tas_[i]);
        values_[i] = t ? t : "";
    }
}

void EngCalcScreen::apply_line(const std::string& line) {
    tools::engcalc::parse_line_into(op_, line, mode_index_, values_);
    const auto& sch = tools::engcalc::schema_for(op_);
    if (sch.modes && sch.mode_count > 0)
        mode_tabs_.set_active(std::max(0, std::min(mode_index_, sch.mode_count - 1)), false);
    if (sch.kind == tools::engcalc::FormKind::Paste && paste_ta_) {
        lv_textarea_set_text(paste_ta_, values_.empty() ? "" : values_[0].c_str());
    } else {
        rebuild_fields();
    }
    focus_field(0);
}

lv_obj_t* EngCalcScreen::active_ta() const {
    if (paste_ta_ && focus_ == 0) return paste_ta_;
    if (focus_ >= 0 && focus_ < static_cast<int>(field_tas_.size())) {
        if (focus_ < static_cast<int>(field_is_choice_.size()) && field_is_choice_[focus_])
            return nullptr;  // a choice chip, not a text box
        return field_tas_[static_cast<size_t>(focus_)];
    }
    return nullptr;
}

bool EngCalcScreen::is_choice_field(int index) const {
    return index >= 0 && index < static_cast<int>(field_is_choice_.size()) &&
           field_is_choice_[static_cast<size_t>(index)];
}

void EngCalcScreen::cycle_choice(int index, int delta) {
    const auto& sch = tools::engcalc::schema_for(op_);
    int n = 0;
    const tools::engcalc::FieldDef* fields = tools::engcalc::active_fields(op_, mode_index_, n);
    const tools::engcalc::FieldDef* fd =
        fields ? &fields[sch.kind == tools::engcalc::FormKind::List ? 0 : index] : nullptr;
    if (!fd || !fd->choices) return;
    const int cnt = tools::engcalc::choice_count(fd->choices);
    if (cnt <= 0) return;
    int sel = tools::engcalc::choice_index_of(fd->choices, values_[static_cast<size_t>(index)]);
    if (sel < 0) sel = 0;
    sel = (sel + delta + cnt) % cnt;
    values_[static_cast<size_t>(index)] = tools::engcalc::choice_value(fd->choices, sel);
    if (index < static_cast<int>(field_tas_.size())) {
        lv_obj_t* lbl = lv_obj_get_child(field_tas_[static_cast<size_t>(index)], 0);
        if (lbl) view::set_label_text(lbl, trc("calculator", tools::engcalc::choice_label(fd->choices, sel).c_str()));
    }
    recolor_swatch(index);
    result_focus_ = false;
    preview_result();  // live update as the user cycles (e.g. resistor value)
}

void EngCalcScreen::recolor_swatch(int index) {
    const auto& sch = tools::engcalc::schema_for(op_);
    int n = 0;
    const tools::engcalc::FieldDef* fields = tools::engcalc::active_fields(op_, mode_index_, n);
    const tools::engcalc::FieldDef* fd =
        fields ? &fields[sch.kind == tools::engcalc::FormKind::List ? 0 : index] : nullptr;
    if (!fd || !fd->color_swatch) return;
    if (index >= static_cast<int>(field_tas_.size())) return;
    lv_obj_t* chip = field_tas_[static_cast<size_t>(index)];
    lv_color_t bg, fg;
    if (!band_color(values_[static_cast<size_t>(index)], bg, fg)) return;
    lv_obj_set_style_bg_color(chip, bg, 0);
    lv_obj_t* lbl = lv_obj_get_child(chip, 0);
    if (lbl) lv_obj_set_style_text_color(lbl, fg, 0);
}

void EngCalcScreen::preview_result() {
    if (!output_label_) return;
    sync_values_from_ui();
    const std::string input = tools::engcalc::build_line(op_, mode_index_, values_);
    bool blank = true;
    for (const auto& v : values_)
        if (!v.empty() && v != "-") {
            blank = false;
            break;
        }
    if (input.empty() || blank) return;
    bool ok = true;
    std::string out = tools::engcalc::run(op_, input, ok);
    if (!ok && out.empty()) return;
    view::set_label_text(output_label_, out.c_str());
    lv_obj_set_style_text_color(output_label_, tokens().ink, 0);
    view_model().set_work_output(out);
}

tools::engcalc::AutoFormat EngCalcScreen::active_format() const {
    if (focus_ < 0) return tools::engcalc::AutoFormat::None;
    const auto& sch = tools::engcalc::schema_for(op_);
    if (sch.kind == tools::engcalc::FormKind::Paste) return tools::engcalc::AutoFormat::None;
    int n = 0;
    const tools::engcalc::FieldDef* fields = tools::engcalc::active_fields(op_, mode_index_, n);
    if (sch.kind == tools::engcalc::FormKind::List) {
        return sch.fields && sch.field_count > 0 ? sch.fields[0].format : tools::engcalc::AutoFormat::None;
    }
    if (!fields || focus_ >= n) return tools::engcalc::AutoFormat::None;
    return fields[focus_].format;
}

void EngCalcScreen::reformat_active_field() {
    lv_obj_t* ta = active_ta();
    if (!ta) return;
    const auto fmt = active_format();
    if (fmt == tools::engcalc::AutoFormat::None) return;
    const char* text = lv_textarea_get_text(ta);
    std::string raw = text ? text : "";
    int caret = 0;
    const std::string formatted = tools::engcalc::apply_auto_format(fmt, raw, caret);
    if (formatted == raw) return;
    lv_textarea_set_text(ta, formatted.c_str());
    lv_textarea_set_cursor_pos(ta, static_cast<uint32_t>(caret));
}

void EngCalcScreen::insert_char(char ch) {
    result_focus_ = false;
    lv_obj_t* ta = active_ta();
    if (!ta) return;
    lv_textarea_add_char(ta, static_cast<uint32_t>(static_cast<unsigned char>(ch)));
    reformat_active_field();
}

bool EngCalcScreen::type_key(uint32_t key) {
    lv_obj_t* ta = active_ta();
    if (!ta) return false;
    if (key == LV_KEY_BACKSPACE || key == 8) {
        result_focus_ = false;
        const char* cur = lv_textarea_get_text(ta);
        if ((!cur || cur[0] == '\0') && try_remove_list_row()) return true;
        lv_textarea_delete_char(ta);
        reformat_active_field();
        return true;
    }
    if (key == LV_KEY_DEL || key == 127) {
        result_focus_ = false;
        lv_textarea_delete_char_forward(ta);
        reformat_active_field();
        return true;
    }
    if (!result_focus_ && !keys_.focused()) {
        if (key == LV_KEY_LEFT) {
            lv_textarea_cursor_left(ta);
            return true;
        }
        if (key == LV_KEY_RIGHT) {
            lv_textarea_cursor_right(ta);
            return true;
        }
    }
    if (key >= 32 && key <= 126) {
        result_focus_ = false;
        // Skip separators the formatter always inserts; keep '.' for short IP/geo octets.
        const auto fmt = active_format();
        if (fmt == tools::engcalc::AutoFormat::Mac && (key == ':' || key == '.')) return true;
        if (fmt == tools::engcalc::AutoFormat::IsoDate && key == '-') return true;
        if (fmt == tools::engcalc::AutoFormat::IsoTime && key == ':') return true;
        lv_textarea_add_char(ta, key);
        reformat_active_field();
        return true;
    }
    return false;
}

void EngCalcScreen::scroll_result(int delta_px) {
    if (!output_box_) return;
    result_focus_ = true;
    keys_.set_focused(false);
    const int32_t y = lv_obj_get_scroll_y(output_box_);
    lv_obj_scroll_to_y(output_box_, y + delta_px, LV_ANIM_OFF);
    update_scroll_hint();
}

void EngCalcScreen::update_scroll_hint() {
    if (!output_box_ || !scroll_hint_) return;
    const int32_t scroll_y = lv_obj_get_scroll_y(output_box_);
    const int32_t bottom = lv_obj_get_scroll_bottom(output_box_);
    if (bottom <= 2 && scroll_y <= 2) {
        lv_label_set_text(scroll_hint_, "");
        return;
    }
    if (bottom <= 2) lv_label_set_text(scroll_hint_, "^");
    else if (scroll_y <= 2) lv_label_set_text(scroll_hint_, "v");
    else lv_label_set_text(scroll_hint_, "^v");
}

void EngCalcScreen::run_now() {
    sync_values_from_ui();
    std::string input = tools::engcalc::build_line(op_, mode_index_, values_);
    bool all_blank = true;
    for (const auto& v : values_) {
        if (!v.empty() && v != "-") {
            all_blank = false;
            break;
        }
    }
    if (input.empty() || all_blank) {
        view::set_label_text(output_label_, tr("fill a field | Tab help"));
        lv_obj_set_style_text_color(output_label_, tokens().ink_dim, 0);
        result_focus_ = false;
        return;
    }
    view_model().set_work_input(input);
    bool ok = true;
    std::string out = tools::engcalc::run(op_, input, ok);
    if (!ok && out.empty()) out = "error"; // i18n-ignore: error
    view_model().set_work_output(out);
    view::set_label_text(output_label_, out.c_str());
    lv_obj_set_style_text_color(output_label_, tokens().ink, 0);  // clear empty-state dim
    lv_obj_set_width(output_label_, view::kScreenWidth - ui::px(12));
    lv_obj_set_height(output_label_, LV_SIZE_CONTENT);
    if (output_box_) lv_obj_scroll_to_y(output_box_, 0, LV_ANIM_OFF);
    result_focus_ = true;
    keys_.set_focused(false);
    update_scroll_hint();

    persist_.last_line = input;
    tools::calcpersist::save_op(op_, persist_);
}

void EngCalcScreen::open_help() {
    favorites_.hide();
    if (help_.visible()) {
        help_.hide();
        return;
    }
    help_.show(tr(tools::engcalc::op_label(op_)), tools::engcalc::help_text(op_));
}

void EngCalcScreen::open_favorites() {
    help_.hide();
    if (favorites_.visible()) {
        favorites_.hide();
        return;
    }
    std::string body;
    if (persist_.favorites.empty()) {
        body = tr("No favorites yet.\n"
                  "Run a calculation, then tap the list icon to save.\n"
                  "Tap again and press 1-8 to recall.");
    } else {
        body = std::string(view::device_key_hint(tr("Tap number to recall · Sym+S saves current"))) + "\n";
        for (size_t i = 0; i < persist_.favorites.size() && i < 8; ++i) {
            body += std::to_string(i + 1);
            body += ") ";
            body += persist_.favorites[i].name;
            body += "\n";
        }
    }
    favorites_.show(tr("Favorites"), body);
}

void EngCalcScreen::add_current_favorite() {
    sync_values_from_ui();
    const std::string line = tools::engcalc::build_line(op_, mode_index_, values_);
    tools::calcpersist::add_favorite(persist_, line);
    tools::calcpersist::save_op(op_, persist_);
    open_favorites();
}

bool EngCalcScreen::add_list_row() {
    const auto& sch = tools::engcalc::schema_for(op_);
    if (sch.kind != tools::engcalc::FormKind::List) return false;
    sync_values_from_ui();
    if (static_cast<int>(values_.size()) >= sch.list_max) return false;
    // Only grow once the current last row has something in it.
    if (!values_.empty() && values_.back().empty()) return false;
    values_.emplace_back();
    rebuild_fields();
    focus_field(static_cast<int>(values_.size()) - 1);
    return true;
}

bool EngCalcScreen::try_remove_list_row() {
    const auto& sch = tools::engcalc::schema_for(op_);
    if (sch.kind != tools::engcalc::FormKind::List) return false;
    sync_values_from_ui();
    // Remove only an empty trailing row, never below the minimum.
    if (focus_ < 0 || focus_ != static_cast<int>(values_.size()) - 1) return false;
    if (static_cast<int>(values_.size()) <= sch.list_min) return false;
    if (!values_.empty() && !values_.back().empty()) return false;
    values_.pop_back();
    rebuild_fields();
    focus_field(static_cast<int>(values_.size()) - 1);
    return true;
}

const char* EngCalcScreen::typing_hint() const {
    const auto& sch = tools::engcalc::schema_for(op_);
    if (sch.kind == tools::engcalc::FormKind::List)
        // i18n: max 264 px at 11
        return tr("Enter=run  Down=+row  Bksp=-row");
    if (sch.kind == tools::engcalc::FormKind::Paste)
        // i18n: max 264 px at 11
        return view::device_key_hint(tr("Enter=run  Sym=symbols  Tab=help"));
    if (sch.modes && sch.mode_count > 0)
        // i18n: max 264 px at 11
        return tr("Enter=run  arrows=fields/mode  Sym");
    // i18n: max 264 px at 11
    return view::device_key_hint(tr("Enter=run  arrows=move  Sym=symbols"));
}

std::array<view::widgets::ActionSlot, 5> EngCalcScreen::nav_actions() {
    return {};
}

std::array<view::widgets::HintIcon, 2> EngCalcScreen::hint_icons() {
    return {{
        {view::ICON_INFO, [this]() { open_help(); }},
        {view::ICON_PDA_TODO, [this]() { open_favorites(); }},
    }};
}

bool EngCalcScreen::handle_key(uint32_t key) {
    if (help_.visible()) return help_.handle_key(key);
    if (favorites_.visible()) {
        if (key == LV_KEY_ESC || key == platform::kKeyTab) {
            favorites_.hide();
            return true;
        }
        if (key >= '1' && key <= '8') {
            const size_t i = static_cast<size_t>(key - '1');
            if (i < persist_.favorites.size()) {
                apply_line(persist_.favorites[i].line);
                favorites_.hide();
                run_now();
            }
            return true;
        }
        if (key == 's' || key == 'S') {
            add_current_favorite();
            return true;
        }
        return favorites_.handle_key(key);
    }

    if (key == platform::kKeyTab) {
        open_help();
        return true;
    }

    // One Esc always leaves the calculator (help already handled above).
    if (key == LV_KEY_ESC) {
        keys_.set_focused(false);
        result_focus_ = false;
        view_model().go_back();
        return true;
    }

    const auto& sch = tools::engcalc::schema_for(op_);

    const int n = sch.kind == tools::engcalc::FormKind::Paste
                      ? 1
                      : static_cast<int>(field_tas_.size());
    const bool has_mode = sch.modes && sch.mode_count > 0;
    const bool has_keys = keys_built_;
    const bool out_scroll = output_box_ && lv_obj_get_scroll_bottom(output_box_) > 2;

    // Left/Right: cycle the mode (on the tab row) or a choice chip; otherwise it
    // falls through to the text cursor (type_key) or the symbol bar.
    if ((key == LV_KEY_LEFT || key == LV_KEY_RIGHT) && !keys_.focused() && !result_focus_) {
        if (has_mode && focus_ < 0) {
            cycle_mode(key == LV_KEY_RIGHT ? 1 : -1);
            return true;
        }
        if (is_choice_field(focus_)) {  // cyclable chip (e.g. base converter)
            cycle_choice(focus_, key == LV_KEY_RIGHT ? 1 : -1);
            return true;
        }
    }

    // Up/Down: one vertical chain — mode row, fields, symbol bar, result. Numeric
    // fields keep bare F/X/Z/C as the D-pad (text-entry is per-field), so this
    // needs no Fn chord there. List rows: Down past the last field adds a row;
    // Backspace on an empty trailing field removes it (see type_key).
    if (key == LV_KEY_UP || key == LV_KEY_DOWN) {
        if (result_focus_) {
            if (key == LV_KEY_UP && output_box_ && lv_obj_get_scroll_y(output_box_) <= 0) {
                if (has_keys) focus_keys();
                else focus_field(n > 0 ? n - 1 : -1);
            } else {
                scroll_result(key == LV_KEY_DOWN ? kLineScroll : -kLineScroll);
            }
            return true;
        }
        if (keys_.focused()) {
            if (key == LV_KEY_UP) {
                if (n > 0) focus_field(n - 1);
                else if (has_mode) focus_field(-1);
            } else if (out_scroll) {
                keys_.set_focused(false);
                scroll_result(kLineScroll);
            }
            return true;
        }
        if (key == LV_KEY_UP) {
            if (focus_ > 0) focus_field(focus_ - 1);
            else if (focus_ == 0 && has_mode) focus_field(-1);
        } else {  // DOWN
            if (focus_ < 0) {
                if (n > 0) focus_field(0);
            } else if (focus_ < n - 1) {
                focus_field(focus_ + 1);
            } else if (sch.kind == tools::engcalc::FormKind::List && add_list_row()) {
                // a new list row was appended and focused
            } else if (has_keys) {
                focus_keys();
            } else if (out_scroll) {
                scroll_result(kLineScroll);
            }
        }
        return true;
    }

    if (keys_.handle_key(key)) {
        result_focus_ = false;
        return true;
    }

    if (key == LV_KEY_ENTER) {
        run_now();
        return true;
    }

    if (type_key(key)) return true;
    return KvxScreen::handle_key(key);
}

} // namespace screen
