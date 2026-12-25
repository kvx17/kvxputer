#include "tab_strip.h"

#include "theme.h"

#include <algorithm>

namespace view::widgets {

TabStrip::TabStrip(lv_obj_t* parent, const std::vector<const char*>& labels, const lv_font_t* font,
                   const view::KvxTokens& tokens, int y) {
    scroll_ = lv_obj_create(parent);
    lv_obj_remove_style_all(scroll_);
    lv_obj_set_pos(scroll_, 0, y);
    lv_obj_set_size(scroll_, view::kScreenWidth, kStripH);
    lv_obj_set_scroll_dir(scroll_, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(scroll_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(scroll_, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(scroll_, LV_OBJ_FLAG_SCROLL_ELASTIC);

    const int n = static_cast<int>(labels.size());
    // Spread the tabs over the whole row when they fit (large profile); scroll otherwise.
    cell_w_ = (ui::kLarge && n > 0 && n * kCellW < view::kScreenWidth) ? view::kScreenWidth / n : kCellW;
    for (int i = 0; i < n; ++i) {
        auto* c = lv_label_create(scroll_);
        lv_obj_set_style_text_font(c, font ? font : KVX_FONT(12), 0);
        lv_obj_set_width(c, cell_w_);
        lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(c, i * cell_w_, 0);
        lv_label_set_text(c, labels[static_cast<size_t>(i)] ? labels[static_cast<size_t>(i)] : "");
        // Active title uses ink (white); accent stays on the underline / bottom bar.
        lv_obj_set_style_text_color(c, i == 0 ? tokens.ink : tokens.ink_dim, 0);
        cells_.push_back(c);
    }

    underline_ = lv_obj_create(scroll_);
    lv_obj_remove_style_all(underline_);
    lv_obj_set_size(underline_, cell_w_ - ui::px(10), ui::px(2));
    lv_obj_set_style_bg_color(underline_, tokens.accent, 0);
    lv_obj_set_style_bg_opa(underline_, LV_OPA_COVER, 0);
    lv_obj_set_pos(underline_, ui::px(5), kStripH - ui::px(2));
    active_ = 0;
}

TabStrip::~TabStrip() {
    // Parent owns scroll_; LVGL deletes children with it.
    scroll_ = nullptr;
    underline_ = nullptr;
    cells_.clear();
}

void TabStrip::set_active(int index, const view::KvxTokens& tokens) {
    const int n = static_cast<int>(cells_.size());
    if (n <= 0) return;
    active_ = ((index % n) + n) % n;
    for (int i = 0; i < n; ++i)
        lv_obj_set_style_text_color(cells_[static_cast<size_t>(i)],
                                    i == active_ ? tokens.ink : tokens.ink_dim, 0);
    if (underline_) lv_obj_set_x(underline_, active_ * cell_w_ + ui::px(5));
    if (active_ >= 0 && active_ < n && cells_[static_cast<size_t>(active_)])
        lv_obj_scroll_to_view(cells_[static_cast<size_t>(active_)], LV_ANIM_OFF);
}

} // namespace view::widgets
