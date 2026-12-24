#pragma once

#include "linux_input.h"

#include "kvx_screen.h"

namespace screen {

class ShortcutCaptureScreen final : public KvxScreen {
public:
    ShortcutCaptureScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

protected:
    bool mirrors() const override { return true; }
    void build() override;
    // Every key is data here: W/A/S/D must not turn into arrows.
    void on_shown() override { platform::set_text_entry(true); }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    void set_status(const char* text);

    lv_obj_t* status_{nullptr};
};

} // namespace screen
