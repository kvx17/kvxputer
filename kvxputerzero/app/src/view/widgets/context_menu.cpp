#include "context_menu.h"

#include "asset_manager.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>

namespace view::widgets {

namespace {
constexpr int kPanelW = ui::kLarge ? 520 : ui::px(214);
constexpr int kRowGap = ui::px(3);
// Compact keeps its fixed 28px pitch; large uses the real row height so every row fits.
constexpr int kRowH = ui::kLarge ? view::kListRowH + kRowGap : ui::px(28);
constexpr int kTitleH = ui::px(20);
constexpr int kMaxPanelH = ui::kLarge ? view::kContentHeight - 40 : ui::px(150);
} // namespace

std::unordered_map<std::string, std::pair<int, int>> ContextMenu::s_cursor_by_title_;

ContextMenu::ContextMenu(lv_obj_t* parent, app::AssetManager& assets)
    : parent_(parent), assets_(assets) {}

void ContextMenu::open(const std::string& title, std::vector<ContextAction> actions,
                       const view::KvxTokens& tokens) {
    actions_ = std::move(actions);
    tokens_ = tokens;
    title_ = title;
    sel_ = 0;
    for (size_t i = 0; i < actions_.size(); ++i) {
        if (actions_[i].enabled) {
            sel_ = static_cast<int>(i);
            break;
        }
    }
    const int n = static_cast<int>(actions_.size());
    auto it = s_cursor_by_title_.find(title_);
    if (it != s_cursor_by_title_.end() && it->second.second == n) {
        const int remembered = it->second.first;
        if (remembered >= 0 && remembered < n && actions_[static_cast<size_t>(remembered)].enabled) {
            sel_ = remembered;
        }
    }

    if (!backdrop_) {
        backdrop_ = lv_obj_create(parent_);
        lv_obj_remove_style_all(backdrop_);
        lv_obj_set_style_base_dir(backdrop_, view::language_dir(), 0);
        lv_obj_set_size(backdrop_, view::kScreenWidth, view::kScreenHeight);
        lv_obj_set_pos(backdrop_, 0, 0);
        lv_obj_set_style_bg_color(backdrop_, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(backdrop_, LV_OPA_50, 0);
        lv_obj_add_flag(backdrop_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(backdrop_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(backdrop_, backdrop_clicked_cb, LV_EVENT_CLICKED, this);

        panel_ = lv_obj_create(backdrop_);
        lv_obj_remove_style_all(panel_);
        lv_obj_set_width(panel_, kPanelW);
        lv_obj_set_style_radius(panel_, ui::px(8), 0);
        lv_obj_set_style_border_width(panel_, ui::px(1), 0);
        lv_obj_set_style_pad_all(panel_, ui::px(6), 0);
        lv_obj_clear_flag(panel_, LV_OBJ_FLAG_SCROLLABLE);

        title_lbl_ = lv_label_create(panel_);
        lv_obj_align(title_lbl_, LV_ALIGN_TOP_LEFT, ui::px(2), 0);
        lv_label_set_long_mode(title_lbl_, LV_LABEL_LONG_DOT);
        lv_obj_set_width(title_lbl_, kPanelW - ui::px(16));

        list_ = lv_obj_create(panel_);
        lv_obj_remove_style_all(list_);
        lv_obj_set_width(list_, kPanelW - ui::px(12));
        lv_obj_align(list_, LV_ALIGN_TOP_LEFT, 0, kTitleH);
        lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list_, kRowGap, 0);
        lv_obj_set_scroll_dir(list_, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(list_, ui::kLarge ? LV_SCROLLBAR_MODE_AUTO : LV_SCROLLBAR_MODE_OFF);
    }

    open_ = true;
    lv_obj_clear_flag(backdrop_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(backdrop_);
    rebuild(tokens);
}

void ContextMenu::rebuild(const view::KvxTokens& tokens) {
    if (!panel_) return;
    lv_obj_set_style_bg_color(backdrop_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(backdrop_, LV_OPA_50, 0);
    lv_obj_set_style_bg_color(panel_, tokens.surface, 0);
    lv_obj_set_style_bg_opa(panel_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel_, tokens.accent, 0);

    auto* title_font = assets_.load_standard_font(12);
    auto* row_font = assets_.load_standard_font(14);
    auto* icon_font = assets_.load_font("Phosphor-Fill.ttf", 14);

    lv_label_set_text(title_lbl_, ui::kLarge ? title_.c_str() : "");
    lv_obj_set_style_text_font(title_lbl_, title_font ? title_font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(title_lbl_, tokens.ink_dim, 0);

    lv_obj_clean(list_);
    rows_.clear();

    const int n = static_cast<int>(actions_.size());
    const int list_h = std::min(n * kRowH + 4, kMaxPanelH - kTitleH - 12);
    lv_obj_set_height(list_, list_h);
    lv_obj_set_height(panel_, kTitleH + list_h + ui::px(12));
    lv_obj_center(panel_);

    for (const auto& a : actions_) {
        const char* icon = a.icon ? a.icon : view::ICON_INFO;
        const uint32_t swatch = a.destructive ? 0xFF4A4A : 0;
        auto* row = view::make_list_row(list_, a.label.c_str(), icon,
                                        row_font ? row_font : KVX_FONT(14), icon_font, tokens,
                                        swatch);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        if (ui::kLarge) lv_obj_set_width(row, lv_pct(100));
        lv_obj_set_user_data(row, reinterpret_cast<void*>(static_cast<uintptr_t>(rows_.size())));
        lv_obj_add_event_cb(row, row_clicked_cb, LV_EVENT_CLICKED, this);
        rows_.push_back(row);
    }

    if (sel_ >= n) sel_ = n - 1;
    if (sel_ < 0) sel_ = 0;
    paint_rows();
    if (!rows_.empty()) { // the remembered row can sit below the fold
        lv_obj_update_layout(list_);
        lv_obj_scroll_to_view(rows_[static_cast<size_t>(sel_)], LV_ANIM_OFF);
    }
}

void ContextMenu::paint_rows() {
    const lv_color_t active_ink =
        lv_color_hex(tokens_.light_bg ? view::color::light::kSuccess : view::color::dark::kSuccess);
    for (size_t i = 0; i < rows_.size(); ++i) {
        view::apply_row_state(rows_[i], static_cast<int>(i) == sel_, tokens_);
        if (i < actions_.size() && actions_[i].active) view::tint_row_text(rows_[i], active_ink);
    }
}

void ContextMenu::close() {
    if (open_) {
        s_cursor_by_title_[title_] = {sel_, static_cast<int>(actions_.size())};
    }
    open_ = false;
    if (backdrop_) lv_obj_add_flag(backdrop_, LV_OBJ_FLAG_HIDDEN);
}

void ContextMenu::move(int delta) {
    const int n = static_cast<int>(rows_.size());
    if (n <= 0) return;
    int next = sel_;
    // Skip disabled entries.
    for (int step = 0; step < n; ++step) {
        next = (next + delta + n) % n;
        if (actions_[static_cast<size_t>(next)].enabled) break;
    }
    sel_ = next;
    s_cursor_by_title_[title_] = {sel_, static_cast<int>(actions_.size())};
    paint_rows();
    lv_obj_scroll_to_view(rows_[static_cast<size_t>(sel_)], LV_ANIM_OFF);
}

void ContextMenu::activate() {
    if (sel_ < 0 || sel_ >= static_cast<int>(actions_.size())) return;
    const ContextAction& a = actions_[static_cast<size_t>(sel_)];
    if (!a.enabled) return;
    // Copy the callback and close first: the action may navigate away or open
    // another context menu (which reuses this instance).
    auto cb = a.on_select;
    close();
    if (cb) cb();
}

void ContextMenu::row_clicked_cb(lv_event_t* e) {
    auto* self = static_cast<ContextMenu*>(lv_event_get_user_data(e));
    auto* row = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    if (!self || !row || !self->open_) return;
    const int idx = static_cast<int>(reinterpret_cast<uintptr_t>(lv_obj_get_user_data(row)));
    if (idx < 0 || idx >= static_cast<int>(self->actions_.size())) return;
    self->sel_ = idx;
    self->activate();
}

void ContextMenu::backdrop_clicked_cb(lv_event_t* e) {
    auto* self = static_cast<ContextMenu*>(lv_event_get_user_data(e));
    // Only a click on the backdrop itself (not a bubbled row click) dismisses.
    if (!self || !self->open_) return;
    if (lv_event_get_target(e) != self->backdrop_) return;
    self->close();
}

bool ContextMenu::handle_key(uint32_t key) {
    if (!open_) return false;
    if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
        move(-1);
        return true;
    }
    if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x') || key == LV_KEY_NEXT ||
        key == platform::kKeyTab) {
        move(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n' || key == ' ') {
        activate();
        return true;
    }
    if (key == LV_KEY_ESC) {
        close();
        return true;
    }
    // Swallow everything else so the underlying screen stays inert while open.
    return true;
}

} // namespace view::widgets
