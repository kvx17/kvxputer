#include "options_list_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "favorites_actions.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "menu_icons.h"
#include "theme.h"
#include "ui_const.h"

namespace screen {

OptionsListScreen::OptionsListScreen(viewmodel::BaseViewModel& view_model,
                                     app::AssetManager& assets,
                                     std::string title,
                                     std::vector<MenuEntry> entries)
    : KvxScreen(view_model, assets), title_(std::move(title)), entries_(std::move(entries)) {
    cursor_key_ = cursor_key();
    // Confirmations ("Delete?", "Reboot?") always open on the first row.
    if (cursor_key_.empty() || title_.empty() || i18n::is_question(title_)) selected_ = 0;
    else selected_ = view_model.menu_cursor(cursor_key_);
    init();
    // Same gesture that opened this menu (Discovery → Recon, and every other list).
    if (platform::key_is_down()) {
        block_opening_key_ = true;
        platform::set_screen_key_release_listener(on_opening_key_up, this);
    }
}

OptionsListScreen::~OptionsListScreen() {
    platform::clear_screen_key_release_listener(on_opening_key_up, this);
    remember_selection();
}

std::string OptionsListScreen::cursor_key() {
    // Captured when the menu is built. The page may already have changed by the
    // time this screen is destroyed, so the key is stored and reused.
    const auto page = view_model().current_page();
    if (page == model::AppPage::ToolRun || page == model::AppPage::ToolPrompt) {
        return "tool:" + std::to_string(static_cast<int>(view_model().active_tool_id())) + ":" + title_;
    }
    return "page:" + std::to_string(static_cast<int>(page)) + ":" + title_;
}

void OptionsListScreen::remember_selection() {
    if (cursor_key_.empty() || title_.empty() || i18n::is_question(title_)) return;
    view_model().set_menu_cursor(cursor_key_, selected_);
}

void OptionsListScreen::build() {
    make_header(content(), title_.c_str());

    const auto tok = tokens();
    list_ = view::make_list(content(), 18);

    auto* font = assets().load_standard_font(14);
    auto* icon_font = assets().load_font("Phosphor-Fill.ttf", 14);
    auto* italic_font = assets().load_font("NotoSans-Italic.ttf", 13);
    const char* fallback = view::channel_icon(view_model().current_channel().id);
    for (size_t i = 0; i < entries_.size(); ++i) {
        const char* icon = entries_[i].icon ? entries_[i].icon : fallback;
        const bool has_detail = !entries_[i].detail.empty();
        auto* row = view::make_list_row(list_,
                                        entries_[i].label.c_str(),
                                        icon,
                                        font ? font : &lv_font_montserrat_14,
                                        icon_font,
                                        tok,
                                        entries_[i].swatch,
                                        has_detail ? entries_[i].detail.c_str() : nullptr,
                                        italic_font);
        if (!entries_[i].inline_icons.empty()) {
            view::append_row_inline_icons(row, entries_[i].inline_icons.data(),
                                          entries_[i].inline_icons.size(),
                                          font ? font : &lv_font_montserrat_14, icon_font, tok);
        }
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(row, reinterpret_cast<void*>(static_cast<uintptr_t>(i)));
        lv_obj_add_event_cb(row, on_row_clicked, LV_EVENT_CLICKED, this);
        rows_.push_back(row);
    }
    refresh();
}

void OptionsListScreen::on_opening_key_up(uint32_t, const char*, void* user_data) {
    auto* self = static_cast<OptionsListScreen*>(user_data);
    if (!self) return;
    self->block_opening_key_ = false;
    platform::clear_screen_key_release_listener(on_opening_key_up, self);
}

void OptionsListScreen::on_row_clicked(lv_event_t* event) {
    auto* self = static_cast<OptionsListScreen*>(lv_event_get_user_data(event));
    auto* row = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
    if (!self || !row) return;
    const auto index = static_cast<int>(reinterpret_cast<uintptr_t>(lv_obj_get_user_data(row)));
    if (index < 0 || index >= static_cast<int>(self->entries_.size())) return;
    self->selected_ = index;
    self->refresh();
    self->activate();
}

void OptionsListScreen::refresh() {
    if (entries_.empty()) return;
    if (selected_ < 0) selected_ = 0;
    if (selected_ >= static_cast<int>(entries_.size())) selected_ = static_cast<int>(entries_.size()) - 1;

    const auto tok = tokens();
    const lv_color_t active_ink =
        lv_color_hex(tok.light_bg ? view::color::light::kSuccess : view::color::dark::kSuccess);
    for (size_t i = 0; i < rows_.size(); ++i) {
        view::apply_row_state(rows_[i], static_cast<int>(i) == selected_, tok);
        if (i < entries_.size() && entries_[i].active) view::tint_row_text(rows_[i], active_ink);
    }
    if (!rows_.empty()) {
        lv_obj_scroll_to_view(rows_[static_cast<size_t>(selected_)], LV_ANIM_OFF);
    }
}

void OptionsListScreen::move_selection(int delta) {
    if (entries_.empty()) return;
    const int count = static_cast<int>(entries_.size());
    selected_ = (selected_ + delta + count) % count;
    refresh();
}

void OptionsListScreen::activate() {
    if (block_opening_key_) return;
    if (entries_.empty()) return;
    if (context_provider_) {
        auto actions = context_provider_(selected_);
        if (!actions.empty()) {
            open_context_menu(entries_[static_cast<size_t>(selected_)].label, std::move(actions));
            return;
        }
    }
    if (entries_[static_cast<size_t>(selected_)].action) {
        entries_[static_cast<size_t>(selected_)].action();
    }
}

bool OptionsListScreen::handle_key(uint32_t key) {
    if (entries_.empty()) return KvxScreen::handle_key(key);
    if (key == LV_KEY_DOWN) {
        move_selection(1);
        return true;
    }
    if (key == LV_KEY_UP) {
        move_selection(-1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n' || key == ' ') {
        activate();
        return true;
    }
    if ((key == LV_KEY_BACKSPACE || key == 8 || key == 127) && backspace_handler_) {
        backspace_handler_(selected_);
        return true;
    }
    if (key == platform::kKeyTab && !entries_.empty()) {
        if (tab_menu_) {
            auto acts = tab_menu_(selected_);
            if (!acts.empty()) {
                open_context_menu(entries_[static_cast<size_t>(selected_)].label, std::move(acts));
                return true;
            }
        }
        const auto& entry = entries_[static_cast<size_t>(selected_)];
        if (!entry.launch_id.empty()) {
            std::vector<view::widgets::ContextAction> acts;
            acts.push_back({tr("Open"), view::ICON_PLAY, entry.action});
            acts.push_back(view::favorite_context_action(view_model(), entry.launch_id));
            open_context_menu(entry.label, std::move(acts));
            return true;
        }
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> OptionsListScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move_selection(-1); }},
        {view::ICON_CHECK, [this]() { activate(); }},
        {view::ICON_CARET_DOWN, [this]() { move_selection(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen
