#pragma once

#include "kvx_style.h"
#include "lvgl.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace app {
class AssetManager;
}

namespace view::widgets {

// One entry in a context menu. `on_select` runs after the menu closes.
struct ContextAction {
    std::string label;
    const char* icon = nullptr;          // optional Phosphor glyph
    std::function<void()> on_select;     // may navigate / open another menu
    bool destructive = false;            // tinted to warn (delete / cut / clear)
    bool enabled = true;                 // greyed + non-activatable when false
    bool active = false;                 // saved choice: label stays green
};

// A floating "right-click" style menu usable by any screen. Built once on a
// parent (normally the screen root), then opened on demand with a title and a
// set of actions. The host screen routes keys to handle_key() while is_open();
// a click on the dimmed backdrop, Esc, or Backspace closes it.
class ContextMenu {
public:
    ContextMenu(lv_obj_t* parent, app::AssetManager& assets);

    void open(const std::string& title, std::vector<ContextAction> actions, const view::KvxTokens& tokens);
    void close();
    bool is_open() const { return open_; }

    // Returns true if the key was consumed (always true while open).
    bool handle_key(uint32_t key);

private:
    void rebuild(const view::KvxTokens& tokens);
    void paint_rows();
    void move(int delta);
    void activate();
    static void row_clicked_cb(lv_event_t* e);
    static void backdrop_clicked_cb(lv_event_t* e);

    lv_obj_t* parent_{nullptr};
    app::AssetManager& assets_;
    lv_obj_t* backdrop_{nullptr};
    lv_obj_t* panel_{nullptr};
    lv_obj_t* title_lbl_{nullptr};
    lv_obj_t* list_{nullptr};
    std::vector<lv_obj_t*> rows_;
    std::vector<ContextAction> actions_;
    view::KvxTokens tokens_{};
    int sel_{0};
    bool open_{false};
    std::string title_;
    // Session memory: last highlighted row per title (reset when action count changes).
    static std::unordered_map<std::string, std::pair<int, int>> s_cursor_by_title_;
};

} // namespace view::widgets
