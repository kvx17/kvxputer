#include "home_layout_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cstdio>

namespace screen {
namespace {

void style_row(lv_obj_t* obj, const view::KvxTokens& tok, bool focused) {
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, focused ? tok.surface_sel : tok.surface, 0);
    lv_obj_set_style_border_width(obj, focused ? ui::px(2) : 0, 0);
    lv_obj_set_style_border_color(obj, tok.accent, 0);
    lv_obj_set_style_radius(obj, ui::px(4), 0);
}

} // namespace

HomeLayoutScreen::HomeLayoutScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    auto& d = view_model.home_draft();
    if (!d.file_present) {
        d = model::HomeLayout::catalog_default();
        d.file_present = true;
    }
    init();
}

void HomeLayoutScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    auto* font = assets().load_standard_font(ui::kLarge ? 13 : 11);
    const lv_font_t* f = font ? font : KVX_FONT(12);
    // Large: 44px rows on a 48px pitch (finger-sized); compact keeps 16px rows on 18px.
    constexpr int kH = ui::kLarge ? 44 : ui::px(16);
    const auto line_y = [](int i) { return ui::kLarge ? 44 + i * 48 : ui::px(20 + 18 * i); };

    make_header(root, tr("Home layout"));

    auto make_line = [&](int y, const char* title, lv_obj_t** value_out) {
        auto* row = lv_obj_create(root);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), kH);
        lv_obj_set_pos(row, ui::px(4), y);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        auto* t = lv_label_create(row);
        lv_obj_set_style_text_font(t, f, 0);
        lv_obj_set_style_text_color(t, tok.ink, 0);
        lv_label_set_text(t, title);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, ui::px(4), 0);
        auto* v = lv_label_create(row);
        lv_obj_set_style_text_font(v, f, 0);
        lv_obj_set_style_text_color(v, tok.ink, 0);
        view::align(v, LV_ALIGN_RIGHT_MID, -ui::px(4), 0);
        *value_out = v;
        focus_objs_.push_back(row);
        return row;
    };

    make_line(line_y(0), tr("Columns"), &cols_lbl_);
    make_line(line_y(1), tr("Rows"), &rows_lbl_);
    make_line(line_y(2), tr("Density"), &dens_lbl_);
    make_line(line_y(3), tr("Boot page"), &boot_lbl_);

    table_btn_ = lv_obj_create(root);
    lv_obj_remove_style_all(table_btn_);
    lv_obj_set_size(table_btn_, view::kScreenWidth - ui::px(8), kH);
    lv_obj_set_pos(table_btn_, ui::px(4), line_y(4));
    auto* tl = lv_label_create(table_btn_);
    lv_obj_set_style_text_font(tl, f, 0);
    lv_obj_set_style_text_color(tl, tok.ink, 0);
    lv_label_set_text(tl, tr("Edit order / labels…"));
    lv_obj_align(tl, LV_ALIGN_LEFT_MID, ui::px(4), 0);
    focus_objs_.push_back(table_btn_);

    confirm_btn_ = lv_obj_create(root);
    lv_obj_remove_style_all(confirm_btn_);
    const int btn_w = ui::kLarge ? (view::kScreenWidth - ui::px(12)) / 2 : ui::px(150);
    lv_obj_set_size(confirm_btn_, btn_w, kH);
    lv_obj_set_pos(confirm_btn_, ui::px(4), line_y(5));
    auto* cl = lv_label_create(confirm_btn_);
    lv_obj_set_style_text_font(cl, f, 0);
    lv_obj_set_style_text_color(cl, tok.ink, 0);
    lv_label_set_text(cl, tr("Confirm"));
    lv_obj_center(cl);
    focus_objs_.push_back(confirm_btn_);

    reset_btn_ = lv_obj_create(root);
    lv_obj_remove_style_all(reset_btn_);
    lv_obj_set_size(reset_btn_, btn_w, kH);
    lv_obj_set_pos(reset_btn_, ui::kLarge ? ui::px(8) + btn_w : ui::px(166), line_y(5));
    auto* rl = lv_label_create(reset_btn_);
    lv_obj_set_style_text_font(rl, f, 0);
    lv_obj_set_style_text_color(rl, tok.ink, 0);
    lv_label_set_text(rl, tr("Reset layout"));
    lv_obj_center(rl);
    focus_objs_.push_back(reset_btn_);

    if (ui::kLarge) {
        // Touch / mouse: hover focuses a row; a tap on a value row steps it (left half -,
        // right half +); a tap on a button presses it. Runs after the event (it may redraw).
        for (size_t i = 0; i < focus_objs_.size(); ++i) {
            auto* o = focus_objs_[i];
            lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_user_data(o, reinterpret_cast<void*>(i));
            const auto cb = [](lv_event_t* e) {
                auto* self = static_cast<HomeLayoutScreen*>(lv_event_get_user_data(e));
                auto* obj = lv_event_get_current_target_obj(e);
                const int idx = static_cast<int>(reinterpret_cast<uintptr_t>(lv_obj_get_user_data(obj)));
                self->focus_ = static_cast<Focus>(idx);
                self->paint_focus();
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                lv_point_t p{};
                lv_indev_get_point(lv_indev_active(), &p);
                lv_area_t a{};
                lv_obj_get_coords(obj, &a);
                self->tap_step_ = idx < 4 ? (p.x < (a.x1 + a.x2) / 2 ? -1 : 1) : 0;
                lv_async_call(
                    [](void* s) {
                        auto* me = static_cast<HomeLayoutScreen*>(s);
                        if (me->tap_step_ != 0) me->nudge(me->tap_step_);
                        else me->activate();
                    },
                    self);
            };
            lv_obj_add_event_cb(o, cb, LV_EVENT_HOVER_OVER, this);
            lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, this);
        }
    }

    // Preview sits under steppers — but we only have 134px. Put a compact preview
    // between boot and table by shrinking: actually place preview at y=20 right side? 
    // Plan: under the steppers. With Confirm/Reset at bottom, preview overlays mid.
    // Use a small strip at y=20..90 on the right? Better: reduce stepper width and
    // put preview to the right of steppers.
    preview_ = lv_obj_create(root);
    lv_obj_remove_style_all(preview_);
    preview_w_ = ui::px(140);
    preview_h_ = ui::px(70);
    int preview_x = ui::px(176), preview_y = ui::px(20);
    if (ui::kLarge) {
        // Room to spare: a big preview under the buttons, in the home grid's own aspect.
        const int full_h = view::kContentHeight - model::HomeGridMetrics::kFooterH;
        preview_y = line_y(6) + 4;
        preview_h_ = view::kContentHeight - preview_y - ui::px(6);
        preview_w_ = std::min(view::kScreenWidth - ui::px(8), preview_h_ * view::kScreenWidth / full_h);
        preview_x = (view::kScreenWidth - preview_w_) / 2;
    }
    lv_obj_set_size(preview_, preview_w_, preview_h_);
    lv_obj_set_pos(preview_, preview_x, preview_y);
    lv_obj_set_style_bg_color(preview_, tok.bg, 0);
    lv_obj_set_style_bg_opa(preview_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(preview_, ui::px(1), 0);
    lv_obj_set_style_border_color(preview_, tok.rule, 0);
    lv_obj_clear_flag(preview_, LV_OBJ_FLAG_SCROLLABLE);

    // Move steppers to left half (compact: the preview sits beside them).
    for (size_t i = 0; i < 4 && i < focus_objs_.size() && !ui::kLarge; ++i) {
        lv_obj_set_width(focus_objs_[i], ui::px(168));
    }

    rebuild_preview();
    paint_focus();
}

void HomeLayoutScreen::rebuild_preview() {
    auto& d = view_model().home_draft();
    d.cols = std::clamp(d.cols, model::HomeGridMetrics::kMinCols, model::HomeGridMetrics::kMaxCols);
    d.rows = std::clamp(d.rows, model::HomeGridMetrics::kMinRows, model::HomeGridMetrics::kMaxRows);

    if (cols_lbl_) lv_label_set_text(cols_lbl_, std::to_string(d.cols).c_str());
    if (rows_lbl_) lv_label_set_text(rows_lbl_, std::to_string(d.rows).c_str());
    if (dens_lbl_) lv_label_set_text(dens_lbl_, tr(model::density_name(d.density)));
    if (boot_lbl_) lv_label_set_text(boot_lbl_, tr(model::boot_name(d.boot)));

    for (auto* c : preview_cells_) {
        if (c) lv_obj_delete(c);
    }
    preview_cells_.clear();
    if (!preview_) return;

    const auto tok = tokens();
    const int box_w = preview_w_;
    const int box_h = preview_h_;
    // Scale full home grid metrics (including margins) into preview box.
    const int full_w = view::kScreenWidth;
    const int full_h = view::kContentHeight - model::HomeGridMetrics::kFooterH;
    const float sx = static_cast<float>(box_w) / static_cast<float>(full_w);
    const float sy = static_cast<float>(box_h) / static_cast<float>(full_h);

    int cell_w = 0, cell_h = 0;
    model::HomeGridMetrics::cell_size(full_w, full_h, d.cols, d.rows, cell_w, cell_h);

    for (int slot = 0; slot < d.slots(); ++slot) {
        const int row = slot % d.rows;
        const int col = slot / d.rows;
        const int x = static_cast<int>(
            (model::HomeGridMetrics::kMarginX + col * (cell_w + model::HomeGridMetrics::kGap)) * sx);
        const int y = static_cast<int>(
            (model::HomeGridMetrics::kMarginTop + row * (cell_h + model::HomeGridMetrics::kGap)) * sy);
        const int w = std::max(1, static_cast<int>(cell_w * sx));
        const int h = std::max(1, static_cast<int>(cell_h * sy));
        auto* cell = lv_obj_create(preview_);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, w, h);
        lv_obj_set_pos(cell, x, y);
        lv_obj_set_style_bg_color(cell, tok.surface, 0);
        lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(cell, ui::px(1), 0);
        lv_obj_set_style_border_color(cell, tok.rule, 0);
        preview_cells_.push_back(cell);
    }
}

void HomeLayoutScreen::paint_focus() {
    const auto tok = tokens();
    for (size_t i = 0; i < focus_objs_.size(); ++i) {
        style_row(focus_objs_[i], tok, static_cast<int>(i) == static_cast<int>(focus_));
    }
}

void HomeLayoutScreen::nudge(int delta) {
    auto& d = view_model().home_draft();
    switch (focus_) {
    case Focus::Cols:
        d.cols = std::clamp(d.cols + delta, model::HomeGridMetrics::kMinCols,
                            model::HomeGridMetrics::kMaxCols);
        break;
    case Focus::Rows:
        d.rows = std::clamp(d.rows + delta, model::HomeGridMetrics::kMinRows,
                            model::HomeGridMetrics::kMaxRows);
        break;
    case Focus::Density: {
        int v = static_cast<int>(d.density) + delta;
        if (v < 0) v = 3;
        if (v > 3) v = 0;
        d.density = static_cast<model::HomeDensity>(v);
        break;
    }
    case Focus::Boot:
        d.boot = (d.boot == model::HomeBoot::Last) ? model::HomeBoot::Favorites
                                                   : model::HomeBoot::Last;
        break;
    default:
        break;
    }
    rebuild_preview();
}

void HomeLayoutScreen::activate() {
    switch (focus_) {
    case Focus::Table:
        view_model().open_home_layout_table();
        break;
    case Focus::Confirm:
        confirm();
        break;
    case Focus::Reset:
        reset_layout();
        break;
    case Focus::Cols:
    case Focus::Rows:
    case Focus::Density:
    case Focus::Boot:
        nudge(1);
        break;
    default:
        break;
    }
}

void HomeLayoutScreen::confirm() {
    auto& d = view_model().home_draft();
    d.normalize();
    d.file_present = true;
    view_model().home_layout() = d;
    view_model().commit_home_layout();
    show_toast(model::HomeLayout::layout_path_display());
    view_model().go_home();
}

void HomeLayoutScreen::reset_layout() {
    view_model().reset_home_layout();
}

bool HomeLayoutScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
        int f = static_cast<int>(focus_) - 1;
        if (f < 0) f = static_cast<int>(Focus::Count) - 1;
        focus_ = static_cast<Focus>(f);
        paint_focus();
        return true;
    }
    if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
        int f = static_cast<int>(focus_) + 1;
        if (f >= static_cast<int>(Focus::Count)) f = 0;
        focus_ = static_cast<Focus>(f);
        paint_focus();
        return true;
    }
    if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
        nudge(-1);
        return true;
    }
    if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
        nudge(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n' || key == ' ') {
        activate();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> HomeLayoutScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { handle_key(LV_KEY_UP); }},
        {view::ICON_CHECK, [this]() { activate(); }},
        {view::ICON_CARET_DOWN, [this]() { handle_key(LV_KEY_DOWN); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen
