#pragma once

#include "action_bar.h"
#include "base_viewmodel.h"
#include "context_menu.h"
#include "kvx_style.h"
#include "lvgl.h"
#include "titlebar.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace app {
class AssetManager;
}

namespace screen {

// Root with Cardputer Zero status TitleBar + content + compact ActionBar.
class KvxScreen {
public:
    KvxScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    virtual ~KvxScreen();

    KvxScreen(const KvxScreen&) = delete;
    KvxScreen& operator=(const KvxScreen&) = delete;

    void init();
    lv_obj_t* root() const;
    // True when this screen takes bare letters, including F/X/Z/C.
    bool accepts_text() const;

    // Open the shared floating context menu (a reusable "right-click" menu). Any
    // screen — or code holding a screen pointer — can call this from a click or
    // key handler. While it is open the global key router sends keys to it, not
    // to the screen. Actions run after the menu closes and may open another menu.
    void open_context_menu(const std::string& title, std::vector<view::widgets::ContextAction> actions);
    bool context_menu_open() const;
    // Show a brief floating message (auto-dismisses) without leaving the screen.
    void show_toast(const std::string& text, uint32_t duration_ms = 1600);
    // Called after ScreenManager replaces the previous screen. Start listeners here so
    // the prior screen's destructor can close its socket first.
    virtual void on_shown() {}

protected:
    virtual void build() = 0;
    // True when the layout may flip for right-to-left languages. Return true once a screen is
    // translated and uses view::align() / view::set_pad_start(); others stay left to right.
    virtual bool mirrors() const { return false; }

    viewmodel::BaseViewModel& view_model();
    app::AssetManager& assets();
    lv_obj_t* content() const;

    lv_obj_t* make_header(lv_obj_t* parent, const char* title);
    void bind_escape_back();

    // Keys 4-8. Empty slots stay visible but do nothing.
    virtual std::array<view::widgets::ActionSlot, 5> nav_actions();
    // Shown instead of the 4-8 icons when every slot is empty (text entry).
    virtual const char* typing_hint() const;
    // Click-only icons on the hint bar (no 4–8 capture). Default: none.
    virtual std::array<view::widgets::HintIcon, 2> hint_icons();
    // Rebuild the bottom ActionBar after nav_actions() change (e.g. picker → remote).
    void rebuild_action_bar();

    // Return true if handled. Esc is always handled by base unless overridden returns and calls go_back.
    virtual bool handle_key(uint32_t key);
    // Long-press of a key (fires in addition to the initial press). Default: ignore.
    virtual bool handle_long_key(uint32_t key);

    // Hide title + action bars and expand content to the full 320x170 viewport.
    void set_chrome_visible(bool visible);
    // Hide the key 4–8 bar and give that strip to the content. Title bar stays.
    void hide_action_bar();
    // Grey the key 4–8 bar out (dimmed, non-clickable) to show it is inactive on
    // a screen that uses the number keys for its own controls.
    void dim_action_bar();
    bool chrome_visible() const { return chrome_visible_; }

    lv_color_t pri_color() const;
    lv_color_t sec_color() const;
    lv_color_t bg_color() const;
    view::KvxTokens tokens() const;

private:
    static bool on_global_key(uint32_t key, const char* key_name, bool long_pressed, void* user_data);

    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    std::unique_ptr<view::widgets::TitleBar> title_bar_;
    std::unique_ptr<view::widgets::ActionBar> action_bar_;
    std::unique_ptr<view::widgets::ContextMenu> context_menu_;
    lv_obj_t* toast_{nullptr};
    lv_timer_t* toast_timer_{nullptr};
    static void toast_hide_cb(lv_timer_t* t);
    lv_obj_t* root_{nullptr};
    lv_obj_t* content_{nullptr};
    bool chrome_visible_{true};
};

} // namespace screen
