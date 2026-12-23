#pragma once

#include "kvx_screen.h"
#include "passgen_lib.h"

#include <string>
#include <vector>

namespace screen {

// Password generator. One horizontal row of option/action chips at the top, the
// generated passwords below (that area scrolls only when several are made), so
// everything fits one 320x170 screen. Zero keymap: Z/C = left/right (move across
// chips), F/X = up/down (adjust the selected chip), Enter toggles/activates,
// tap a password to copy it, G regenerate, S save, H help.
class PassgenScreen final : public KvxScreen {
public:
    PassgenScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    // The chips, left to right.
    enum Chip {
        CLength = 0,
        CCount,
        CUpper,
        CLower,
        CDigits,
        CSymbols,
        CAvoid,
        CGenerate,
        CSave,
        CChipCount,
    };

    void rebuild_chips();    // recreate the chip row from opt_
    void rebuild_passwords();  // recreate the password rows
    void update_status();    // entropy / strength line
    void move(int delta);    // move the chip cursor
    void adjust(int dir);    // F/X on the selected chip (+/- or toggle)
    void activate();         // Enter / tap on the selected chip
    void regenerate();
    void save();
    void copy_password(int pw_index);

    void build_help();
    void set_help(bool open);

    static void on_chip_event(lv_event_t* e);
    static void on_password_event(lv_event_t* e);

    tools::passgen::Options opt_;
    std::vector<std::string> passwords_;

    lv_obj_t* chip_row_{nullptr};
    lv_obj_t* pw_area_{nullptr};
    lv_obj_t* status_{nullptr};
    std::vector<lv_obj_t*> chips_;
    int sel_{0};
    const lv_font_t* font_{nullptr};
    const lv_font_t* icon_font_{nullptr};
    const lv_font_t* mono_font_{nullptr};

    bool help_open_{false};
    lv_obj_t* help_{nullptr};
    lv_obj_t* help_list_{nullptr};
};

} // namespace screen
