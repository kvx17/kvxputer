#include "kvx_screen.h"

#include "asset_manager.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

namespace screen {

KvxScreen::KvxScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : view_model_(view_model), assets_(assets) {}

KvxScreen::~KvxScreen() {
    platform::clear_screen_key_listener(on_global_key, this);
    if (toast_timer_) {
        lv_timer_delete(toast_timer_);
        toast_timer_ = nullptr;
    }
    context_menu_.reset();
    action_bar_.reset();
    title_bar_.reset();
    if (root_ && lv_obj_is_valid(root_)) {
        lv_obj_delete(root_);
        root_ = nullptr;
        content_ = nullptr;
    }
}

void KvxScreen::init() {
    if (root_) return;

    // Drop any leftover keypad group from a prior WorkScreen/PromptScreen so
    // menu navigation keeps receiving keys through the global router.
    for (lv_indev_t* d = lv_indev_get_next(nullptr); d; d = lv_indev_get_next(d)) {
        if (lv_indev_get_type(d) == LV_INDEV_TYPE_KEYPAD) {
            lv_indev_set_group(d, nullptr);
        }
    }

    const auto tok = tokens();

    root_ = lv_obj_create(nullptr);
    lv_obj_remove_style_all(root_);
    lv_obj_set_size(root_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_base_dir(root_, mirrors() ? view::language_dir() : LV_BASE_DIR_LTR, 0);
    lv_obj_set_style_base_dir(lv_layer_top(), view::language_dir(), 0); // popups; a language switch rebuilds the screen
    lv_obj_clear_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(root_, tok.bg, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);

    title_bar_ = std::make_unique<view::widgets::TitleBar>(root_, view_model_, assets_);
    title_bar_->build();

    content_ = lv_obj_create(root_);
    lv_obj_remove_style_all(content_);
    lv_obj_set_size(content_, view::kScreenWidth, view::kContentHeight);
    lv_obj_align(content_, LV_ALIGN_TOP_MID, 0, view::kTitleBarHeight);
    lv_obj_clear_flag(content_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(content_, LV_OPA_TRANSP, 0);

    build();
    action_bar_ = std::make_unique<view::widgets::ActionBar>(root_,
                                                            assets_,
                                                            tok,
                                                            nav_actions(),
                                                            typing_hint(),
                                                            hint_icons());
    bind_escape_back();
}

std::array<view::widgets::ActionSlot, 5> KvxScreen::nav_actions() {
    return {};
}

const char* KvxScreen::typing_hint() const {
    return nullptr;
}

std::array<view::widgets::HintIcon, 2> KvxScreen::hint_icons() {
    return {};
}

void KvxScreen::rebuild_action_bar() {
    if (!root_) return;
    action_bar_.reset();
    action_bar_ = std::make_unique<view::widgets::ActionBar>(root_,
                                                            assets_,
                                                            tokens(),
                                                            nav_actions(),
                                                            typing_hint(),
                                                            hint_icons());
    if (!chrome_visible_ && action_bar_ && action_bar_->root()) {
        lv_obj_add_flag(action_bar_->root(), LV_OBJ_FLAG_HIDDEN);
    }
}

lv_obj_t* KvxScreen::root() const {
    return root_;
}

bool KvxScreen::accepts_text() const {
    return typing_hint() != nullptr;
}

void KvxScreen::open_context_menu(const std::string& title,
                                  std::vector<view::widgets::ContextAction> actions) {
    if (!root_) return;
    if (!context_menu_) {
        context_menu_ = std::make_unique<view::widgets::ContextMenu>(root_, assets_);
    }
    context_menu_->open(title, std::move(actions), tokens());
}

bool KvxScreen::context_menu_open() const {
    return context_menu_ && context_menu_->is_open();
}

void KvxScreen::toast_hide_cb(lv_timer_t* t) {
    auto* self = static_cast<KvxScreen*>(lv_timer_get_user_data(t));
    if (!self) return;
    self->toast_timer_ = nullptr;  // one-shot: LVGL deletes it after this
    if (self->toast_ && lv_obj_is_valid(self->toast_)) lv_obj_add_flag(self->toast_, LV_OBJ_FLAG_HIDDEN);
}

void KvxScreen::show_toast(const std::string& text, uint32_t duration_ms) {
    if (!root_) return;
    const auto tok = tokens();
    if (!toast_) {
        toast_ = lv_label_create(root_);
        lv_obj_set_style_bg_color(toast_, tok.surface, 0);
        lv_obj_set_style_bg_opa(toast_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(toast_, tok.accent, 0);
        lv_obj_set_style_border_width(toast_, ui::px(1), 0);
        lv_obj_set_style_radius(toast_, ui::px(6), 0);
        lv_obj_set_style_pad_hor(toast_, ui::px(10), 0);
        lv_obj_set_style_pad_ver(toast_, ui::px(6), 0);
        lv_obj_set_style_text_color(toast_, tok.ink, 0);
        if (auto* f = assets_.load_standard_font(12)) lv_obj_set_style_text_font(toast_, f, 0);
        lv_obj_set_style_max_width(toast_, view::kScreenWidth - ui::px(24), 0);
        lv_label_set_long_mode(toast_, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(toast_, view::kScreenWidth - ui::px(24));
        lv_obj_set_style_text_align(toast_, LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_set_style_base_dir(toast_, i18n::has_rtl_letters(text) ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    lv_label_set_text(toast_, text.c_str());
    lv_obj_align(toast_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(34));
    lv_obj_clear_flag(toast_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(toast_);
    if (toast_timer_) {
        lv_timer_delete(toast_timer_);
        toast_timer_ = nullptr;
    }
    const uint32_t ms = duration_ms == 0 ? 1600 : duration_ms;
    toast_timer_ = lv_timer_create(toast_hide_cb, ms, this);
    lv_timer_set_repeat_count(toast_timer_, 1);
}

viewmodel::BaseViewModel& KvxScreen::view_model() {
    return view_model_;
}

app::AssetManager& KvxScreen::assets() {
    return assets_;
}

lv_obj_t* KvxScreen::content() const {
    return content_;
}

lv_obj_t* KvxScreen::make_header(lv_obj_t* parent, const char* title) {
    const auto tok = tokens();

    auto* bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, view::kScreenWidth, ui::px(18));
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    view::style_bar(bar, tok);

    auto* underline = lv_obj_create(bar);
    lv_obj_remove_style_all(underline);
    lv_obj_set_size(underline, view::kScreenWidth, ui::px(2));
    lv_obj_align(underline, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(underline, tok.main, 0);
    lv_obj_set_style_bg_opa(underline, LV_OPA_COVER, 0);

    const lv_font_t* icon_font = assets_.load_font("Phosphor-Fill.ttf", 12);
    auto* caret = lv_label_create(bar);
    lv_label_set_text(caret, view::is_rtl(bar) ? view::ICON_CARET_RIGHT : view::ICON_CARET_LEFT);
    if (icon_font) {
        lv_obj_set_style_text_font(caret, icon_font, 0);
    }
    lv_obj_set_style_text_color(caret, tok.accent, 0);
    lv_obj_align(caret, LV_ALIGN_LEFT_MID, ui::px(4), -ui::px(1));

    auto* label = lv_label_create(bar);
    view::set_label_text(label, title ? title : "");
    lv_obj_set_style_text_color(label, tok.ink, 0);
    auto* font = assets_.load_standard_font(12);
    lv_obj_set_style_text_font(label, font ? font : KVX_FONT(14), 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, view::kScreenWidth - ui::px(18) - ui::px(40), // caret on the left, Esc badge on the right
                    lv_font_get_line_height(font ? font : KVX_FONT(14)));
    lv_obj_align(label, LV_ALIGN_LEFT_MID, ui::px(18), -ui::px(1));

    auto* esc = lv_label_create(bar);
    lv_label_set_text(esc, "Esc");
    auto* esc_font = assets_.load_standard_font(10);
    lv_obj_set_style_text_font(esc, esc_font ? esc_font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(esc, tok.ink_dim, 0);
    lv_obj_set_style_pad_hor(esc, ui::px(4), 0);
    lv_obj_set_style_pad_ver(esc, ui::px(1), 0);
    lv_obj_set_style_radius(esc, ui::px(3), 0);
    lv_obj_set_style_border_width(esc, ui::px(1), 0);
    lv_obj_set_style_border_color(esc, tok.rule, 0);
    lv_obj_set_style_border_opa(esc, LV_OPA_COVER, 0);
    view::align(esc, LV_ALIGN_RIGHT_MID, -ui::px(6), -ui::px(1));
    lv_obj_add_flag(esc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        esc,
        [](lv_event_t* e) {
            auto* self = static_cast<KvxScreen*>(lv_event_get_user_data(e));
            if (self) self->handle_key(LV_KEY_ESC);
        },
        LV_EVENT_CLICKED,
        this);
    return bar;
}

void KvxScreen::bind_escape_back() {
    platform::set_screen_key_listener(on_global_key, this);
}

bool KvxScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        view_model_.go_back();
        return true;
    }
    return false;
}

void KvxScreen::hide_action_bar() {
    if (action_bar_ && action_bar_->root()) {
        lv_obj_add_flag(action_bar_->root(), LV_OBJ_FLAG_HIDDEN);
    }
    if (!content_) return;
    lv_obj_set_size(content_, view::kScreenWidth, view::kScreenHeight - view::kTitleBarHeight);
    lv_obj_align(content_, LV_ALIGN_TOP_MID, 0, view::kTitleBarHeight);
}

void KvxScreen::dim_action_bar() {
    if (!action_bar_ || !action_bar_->root()) return;
    lv_obj_set_style_opa(action_bar_->root(), LV_OPA_40, 0);
    lv_obj_clear_flag(action_bar_->root(), LV_OBJ_FLAG_CLICKABLE);
}

void KvxScreen::set_chrome_visible(bool visible) {
    chrome_visible_ = visible;
    if (title_bar_ && title_bar_->root()) {
        if (visible) {
            lv_obj_clear_flag(title_bar_->root(), LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(title_bar_->root(), LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (action_bar_ && action_bar_->root()) {
        if (visible) {
            lv_obj_clear_flag(action_bar_->root(), LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(action_bar_->root(), LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (!content_) return;
    if (visible) {
        lv_obj_set_size(content_, view::kScreenWidth, view::kContentHeight);
        lv_obj_align(content_, LV_ALIGN_TOP_MID, 0, view::kTitleBarHeight);
    } else {
        lv_obj_set_size(content_, view::kScreenWidth, view::kScreenHeight);
        lv_obj_align(content_, LV_ALIGN_TOP_MID, 0, 0);
    }
}

bool KvxScreen::handle_long_key(uint32_t /*key*/) {
    return false;
}

bool KvxScreen::on_global_key(uint32_t key, const char* /*key_name*/, bool long_pressed, void* user_data) {
    auto* self = static_cast<KvxScreen*>(user_data);
    if (!self) return false;
    // The shared context menu, when open, captures all keys before the screen.
    if (self->context_menu_ && self->context_menu_->is_open()) {
        return self->context_menu_->handle_key(key);
    }
    if (long_pressed && self->handle_long_key(key)) return true;
    if (self->handle_key(key)) return true;
    // Tab is its own key so a screen can hold it. Everyone else still treats it as Next.
    if (key == platform::kKeyTab) return self->handle_key(LV_KEY_NEXT);
    return false;
}

lv_color_t KvxScreen::pri_color() const {
    return lv_color_hex(view_model_.pri_color());
}

lv_color_t KvxScreen::sec_color() const {
    return lv_color_hex(view_model_.sec_color());
}

lv_color_t KvxScreen::bg_color() const {
    return lv_color_hex(view_model_.bg_color());
}

view::KvxTokens KvxScreen::tokens() const {
    return view::make_tokens(view_model_.pri_color(), view_model_.sec_color(), view_model_.bg_color());
}

} // namespace screen
