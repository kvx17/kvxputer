#pragma once

#include "action_bar.h"
#include "kvx_screen.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace screen {

struct MenuEntry {
    std::string label;
    std::function<void()> action;
    const char* icon = nullptr;
    uint32_t swatch = 0; // 0 = none
    std::string launch_id; // optional; enables default Tab favorite menu
    std::string detail;    // optional right-aligned italic suffix (e.g. an IR code)
    // Optional Phosphor glyphs drawn after the label (joined with "+"), e.g. BLE+WiFi.
    std::vector<const char*> inline_icons;
    bool active = false; // saved choice: label stays green
};

class OptionsListScreen final : public KvxScreen {
public:
    OptionsListScreen(viewmodel::BaseViewModel& view_model,
                      app::AssetManager& assets,
                      std::string title,
                      std::vector<MenuEntry> entries);
    ~OptionsListScreen() override;

    // Optional: when set, activating a row opens the shared context menu built
    // from these actions instead of running the row's own action.
    using ContextProvider = std::function<std::vector<view::widgets::ContextAction>(int index)>;
    void set_context_provider(ContextProvider fn) { context_provider_ = std::move(fn); }
    // Optional: Backspace on the selected row calls this (e.g. delete prompt).
    using IndexHandler = std::function<void(int index)>;
    void set_backspace_handler(IndexHandler fn) { backspace_handler_ = std::move(fn); }
    // Optional: Tab on the selected row opens the shared context menu from these
    // actions (Enter still runs the row's own action).
    void set_tab_menu(ContextProvider fn) { tab_menu_ = std::move(fn); }

protected:
    bool mirrors() const override { return true; }
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    static void on_row_clicked(lv_event_t* event);
    static void on_opening_key_up(uint32_t key, const char* key_name, void* user_data);
    void refresh();
    void move_selection(int delta);
    void activate();
    void remember_selection();
    std::string cursor_key();

    std::string title_;
    std::string cursor_key_;
    std::vector<MenuEntry> entries_;
    lv_obj_t* list_{nullptr};
    std::vector<lv_obj_t*> rows_;
    int selected_ = 0;
    // Select was still held when this menu was built. Ignore confirm until it is released
    // so the press that opened the menu cannot run the first row.
    bool block_opening_key_ = false;
    ContextProvider context_provider_;
    IndexHandler backspace_handler_;
    ContextProvider tab_menu_;
};

} // namespace screen
