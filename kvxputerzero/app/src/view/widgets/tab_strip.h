#pragma once

#include "kvx_style.h"
#include "ui_profile.h"
#include "lvgl.h"

#include <vector>

namespace view::widgets {

// Bottom tab strip: fixed 40px cells, accent active label + underline.
// When the total width exceeds the screen, the strip scrolls so the active
// cell stays fully on screen. Eight cells fill 320px and do not scroll.
class TabStrip {
public:
    static constexpr int kCellW = ui::px(40);
    static constexpr int kStripH = ui::px(14);

    TabStrip(lv_obj_t* parent, const std::vector<const char*>& labels, const lv_font_t* font,
             const view::KvxTokens& tokens, int y);
    ~TabStrip();

    TabStrip(const TabStrip&) = delete;
    TabStrip& operator=(const TabStrip&) = delete;

    void set_active(int index, const view::KvxTokens& tokens);
    int active() const { return active_; }
    int count() const { return static_cast<int>(cells_.size()); }

private:
    lv_obj_t* scroll_{nullptr};
    lv_obj_t* underline_{nullptr};
    std::vector<lv_obj_t*> cells_;
    int cell_w_{kCellW};
    int active_{0};
};

} // namespace view::widgets
