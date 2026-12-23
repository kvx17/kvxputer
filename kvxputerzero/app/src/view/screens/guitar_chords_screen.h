#pragma once

#include "guitar_chords_lib.h"
#include "kvx_screen.h"

#include <vector>

namespace screen {

// Guitar Chords (kvxputer zero only). Pick a root note and chord quality and see
// a fretboard diagram with finger positions, barre, open/muted strings and the
// chord's notes. Extras (via Tab menu): strum/audio, a chord-progression
// builder, capo/transpose, a key (diatonic) helper, a playable tuner with
// alternate tunings, left-handed mirror, finger-number toggle and a large
// practice view. Zero keymap: Z/C root, F/X quality, Enter strum, Space voicing,
// Tab options, H help, digits recall a progression slot.
class GuitarChordsScreen final : public KvxScreen {
public:
    GuitarChordsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

    enum class Tuning { Standard, DropD, DADGAD, OpenG };

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    struct ProgEntry {
        int root;
        int quality;
    };

    void recompute();  // reload voicings for the current shape root / quality
    void draw();       // redraw everything
    void set_root(int delta);
    void set_quality(int delta);
    void cycle_voicing();
    void load_chord(int root, int quality);

    // Extras.
    void strum();                 // play the current chord
    void add_to_progression();
    void play_progression();
    void clear_progression();
    void recall_slot(int index);  // digit keys
    void set_capo(int fret);
    void set_tuning(Tuning t);
    void play_open_strings();     // tuner preview
    void open_options_menu();     // Tab
    void open_capo_menu();
    void open_key_menu();         // diatonic chords in the current key
    void open_tuning_menu();

    // Shape root after applying the capo (what you actually fret).
    int shape_root() const;

    void build_help();
    void set_help(bool open);

    int root_{0};      // sounding root (what the chord is named)
    int quality_{0};
    int voicing_{0};
    tools::guitar::Shape voicings_[4];
    int voicing_count_{0};

    int capo_{0};
    bool left_handed_{false};
    bool show_fingers_{true};
    bool practice_{false};
    Tuning tuning_{Tuning::Standard};

    std::vector<ProgEntry> prog_;

    lv_obj_t* name_label_{nullptr};
    lv_obj_t* quality_label_{nullptr};
    lv_obj_t* notes_label_{nullptr};
    lv_obj_t* voicing_label_{nullptr};
    lv_obj_t* prog_label_{nullptr};
    lv_obj_t* board_{nullptr};

    const lv_font_t* name_font_{nullptr};
    const lv_font_t* label_font_{nullptr};
    const lv_font_t* small_font_{nullptr};
    const lv_font_t* mark_font_{nullptr};

    bool help_open_{false};
    lv_obj_t* help_{nullptr};
    lv_obj_t* help_list_{nullptr};
};

}  // namespace screen
