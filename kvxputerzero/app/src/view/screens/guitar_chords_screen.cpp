#include "guitar_chords_screen.h"

#include "asset_manager.h"
#include "audio.h"
#include "instrument.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace screen {
namespace {

constexpr int kStrings = 6;

// Standard-tuning open string pitches (low-E .. high-e).
const int kOpenSemitone[6] = {4, 9, 2, 7, 11, 4};  // C=0
const int kOpenMidi[6] = {40, 45, 50, 55, 59, 64};

int tuning_midi(GuitarChordsScreen::Tuning t, int string) {
    switch (t) {
    case GuitarChordsScreen::Tuning::DropD: {
        static const int m[6] = {38, 45, 50, 55, 59, 64};
        return m[string];
    }
    case GuitarChordsScreen::Tuning::DADGAD: {
        static const int m[6] = {38, 45, 50, 55, 57, 62};
        return m[string];
    }
    case GuitarChordsScreen::Tuning::OpenG: {
        static const int m[6] = {38, 43, 50, 55, 59, 62};
        return m[string];
    }
    default: return kOpenMidi[string];
    }
}

const char* tuning_name(GuitarChordsScreen::Tuning t) {
    switch (t) {
    case GuitarChordsScreen::Tuning::DropD: return "Drop D";
    case GuitarChordsScreen::Tuning::DADGAD: return "DADGAD";
    case GuitarChordsScreen::Tuning::OpenG: return "Open G";
    default: return "Standard";
    }
}

float midi_to_freq(int midi) {
    return 440.0f * std::pow(2.0f, static_cast<float>(midi - 69) / 12.0f);
}

constexpr int kRate = 22050;

// Add one plucked string (sine with exponential decay) into a float mix buffer.
void add_note(std::vector<float>& buf, int start, float freq, float len_s, float amp) {
    const int n = static_cast<int>(len_s * kRate);
    for (int i = 0; i < n && start + i < static_cast<int>(buf.size()); ++i) {
        const float t = static_cast<float>(i) / kRate;
        const float env = std::exp(-t * 3.2f);
        buf[static_cast<size_t>(start + i)] +=
            amp * env * std::sin(2.0f * 3.14159265f * freq * t);
    }
}

std::vector<int16_t> to_pcm(const std::vector<float>& buf) {
    std::vector<int16_t> out(buf.size());
    for (size_t i = 0; i < buf.size(); ++i) {
        float v = buf[i] * 5200.0f;
        if (v > 32000.0f) v = 32000.0f;
        if (v < -32000.0f) v = -32000.0f;
        out[i] = static_cast<int16_t>(v);
    }
    return out;
}

// Render a strum: the given string frequencies, each starting slightly after the
// previous one, mixed into one buffer.
void render_strum(std::vector<float>& buf, int at, const std::vector<float>& freqs,
                  float len_s = 0.62f, float stagger_s = 0.03f) {
    for (size_t k = 0; k < freqs.size(); ++k)
        add_note(buf, at + static_cast<int>(static_cast<float>(k) * stagger_s * kRate), freqs[k],
                 len_s, 1.0f);
}

int strum_len_samples(size_t voices, float len_s = 0.62f, float stagger_s = 0.03f) {
    return static_cast<int>((stagger_s * static_cast<float>(voices ? voices - 1 : 0) + len_s) * kRate) + 1;
}

void play_buffer(const std::vector<float>& buf) {
    std::string err;
    platform::play_samples_async(to_pcm(buf), kRate, err);
}

lv_obj_t* make_rect(lv_obj_t* parent, int x, int y, int w, int h, lv_color_t color) {
    auto* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, color, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

// Diatonic triads of a major key: offset + quality index (maj=0, m=1, dim=9).
struct Diatonic {
    int offset;
    int quality;
    const char* roman;
};
const Diatonic kDiatonic[7] = {
    {0, 0, "I"},  {2, 1, "ii"}, {4, 1, "iii"}, {5, 0, "IV"},
    {7, 0, "V"},  {9, 1, "vi"}, {11, 9, "vii"},
};

}  // namespace

GuitarChordsScreen::GuitarChordsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

int GuitarChordsScreen::shape_root() const {
    return ((root_ - capo_) % 12 + 12) % 12;
}

void GuitarChordsScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    make_header(root, "Guitar Chords");

    name_font_ = assets().load_standard_font(26);
    label_font_ = assets().load_standard_font(13);
    small_font_ = assets().load_standard_font(11);
    mark_font_ = assets().load_standard_font(12);

    name_label_ = lv_label_create(root);
    if (name_font_) lv_obj_set_style_text_font(name_label_, name_font_, 0);
    lv_obj_set_style_text_color(name_label_, tok.ink, 0);
    lv_obj_set_pos(name_label_, 10, 20);

    quality_label_ = lv_label_create(root);
    if (label_font_) lv_obj_set_style_text_font(quality_label_, label_font_, 0);
    lv_obj_set_style_text_color(quality_label_, tok.accent, 0);
    lv_obj_set_pos(quality_label_, 12, 48);

    notes_label_ = lv_label_create(root);
    if (label_font_) lv_obj_set_style_text_font(notes_label_, label_font_, 0);
    lv_obj_set_style_text_color(notes_label_, tok.ink_dim, 0);
    lv_obj_set_pos(notes_label_, 12, 66);

    voicing_label_ = lv_label_create(root);
    if (small_font_) lv_obj_set_style_text_font(voicing_label_, small_font_, 0);
    lv_obj_set_style_text_color(voicing_label_, tok.ink_dim, 0);
    lv_obj_set_width(voicing_label_, 180);
    lv_label_set_long_mode(voicing_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(voicing_label_, 12, 86);

    prog_label_ = lv_label_create(root);
    if (small_font_) lv_obj_set_style_text_font(prog_label_, small_font_, 0);
    lv_obj_set_style_text_color(prog_label_, tok.main, 0);
    lv_obj_set_width(prog_label_, 180);
    lv_label_set_long_mode(prog_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(prog_label_, 12, 102);

    board_ = lv_obj_create(root);
    lv_obj_remove_style_all(board_);
    lv_obj_set_pos(board_, 0, 0);
    lv_obj_set_size(board_, view::kScreenWidth, view::kContentHeight);
    lv_obj_clear_flag(board_, LV_OBJ_FLAG_SCROLLABLE);

    view::widgets::make_hint_bar(
        root, "Z/C root  F/X type  Enter strum  Tab menu  H help", small_font_, tok);

    build_help();
    recompute();
}

void GuitarChordsScreen::recompute() {
    voicing_count_ = tools::guitar::voicings(shape_root(), quality_, voicings_, 4);
    if (voicing_ >= voicing_count_) voicing_ = 0;
    draw();
}

void GuitarChordsScreen::draw() {
    const auto tok = tokens();
    lv_obj_clean(board_);
    if (voicing_count_ <= 0) return;
    const tools::guitar::Shape& s = voicings_[voicing_];

    // ---- Text column ----
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s%s", tools::guitar::root_name(root_),
                  tools::guitar::quality_short(quality_));
    lv_label_set_text(name_label_, buf);
    lv_label_set_text(quality_label_, tools::guitar::quality_long(quality_));

    // Sounding notes (shape + capo).
    std::string notes;
    for (int i = 0; i < 6; ++i) {
        if (s.fret[i] < 0) continue;
        const int semi = kOpenSemitone[i] + s.fret[i] + capo_;
        if (!notes.empty()) notes += " ";
        notes += tools::guitar::root_name(((semi % 12) + 12) % 12);
    }
    lv_label_set_text(notes_label_, notes.c_str());

    // Voicing line also carries capo + tuning.
    std::snprintf(buf, sizeof(buf), "%s %d/%d", s.voicing, voicing_ + 1, voicing_count_);
    std::string vline = buf;
    if (capo_ > 0) vline += "  Capo " + std::to_string(capo_);
    if (tuning_ != Tuning::Standard) vline += std::string("  ") + tuning_name(tuning_);
    lv_label_set_text(voicing_label_, vline.c_str());

    // Progression strip.
    std::string strip;
    if (!prog_.empty()) {
        strip = "Prog: ";
        for (size_t i = 0; i < prog_.size(); ++i) {
            if (i) strip += " ";
            strip += tools::guitar::root_name(prog_[i].root);
            strip += tools::guitar::quality_short(prog_[i].quality);
        }
    }
    lv_label_set_text(prog_label_, strip.c_str());

    // Visibility: practice view shows only the big diagram + name.
    const bool hide = practice_;
    for (lv_obj_t* o : {quality_label_, notes_label_, voicing_label_, prog_label_}) {
        if (hide)
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    }

    // ---- Fretboard geometry ----
    const int sGap = practice_ ? 32 : 18;
    const int fGap = practice_ ? 24 : 15;
    const int dot = practice_ ? 18 : 12;
    const int top = practice_ ? 44 : 34;
    const int boardX = practice_ ? (view::kScreenWidth - (kStrings - 1) * sGap) / 2 : 196;
    auto string_x = [&](int i) {
        const int pos = left_handed_ ? (kStrings - 1 - i) : i;
        return boardX + pos * sGap;
    };
    const int fretsShown = 5;
    const int xlo = boardX;
    const int xhi = boardX + (kStrings - 1) * sGap;

    int minf = 99, maxf = 0;
    for (int i = 0; i < 6; ++i) {
        if (s.fret[i] > 0) {
            if (s.fret[i] < minf) minf = s.fret[i];
            if (s.fret[i] > maxf) maxf = s.fret[i];
        }
    }
    int start = 1;
    if (maxf > fretsShown) start = minf;
    const bool show_nut = (start == 1);
    const int bottom = top + fretsShown * fGap;

    for (int j = 0; j <= fretsShown; ++j) {
        const int y = top + j * fGap;
        const int h = (j == 0 && show_nut) ? 3 : 1;
        make_rect(board_, xlo, y, (xhi - xlo) + 1, h, tok.rule);
    }
    for (int i = 0; i < kStrings; ++i)
        make_rect(board_, string_x(i), top, 1, bottom - top, tok.rule);

    if (!show_nut) {
        auto* fl = lv_label_create(board_);
        if (small_font_) lv_obj_set_style_text_font(fl, small_font_, 0);
        lv_obj_set_style_text_color(fl, tok.ink_dim, 0);
        char fb[8];
        std::snprintf(fb, sizeof(fb), "%dfr", start);
        lv_label_set_text(fl, fb);
        lv_obj_set_pos(fl, xlo - 24, top + 1);
    }

    // Open / muted markers.
    for (int i = 0; i < kStrings; ++i) {
        const char* m = s.fret[i] == 0 ? "o" : (s.fret[i] < 0 ? "x" : nullptr);
        if (!m) continue;
        auto* lbl = lv_label_create(board_);
        if (mark_font_) lv_obj_set_style_text_font(lbl, mark_font_, 0);
        lv_obj_set_style_text_color(lbl, s.fret[i] < 0 ? tok.ink_dim : tok.ink, 0);
        lv_label_set_text(lbl, m);
        lv_obj_set_pos(lbl, string_x(i) - 3, top - 14);
    }

    // Barre bar.
    if (s.barre_fret > 0 && s.barre_hi > s.barre_lo) {
        const int row = s.barre_fret - start + 1;
        if (row >= 1 && row <= fretsShown) {
            int xa = string_x(s.barre_lo);
            int xb = string_x(s.barre_hi);
            if (xa > xb) std::swap(xa, xb);
            const int y = top + (row - 1) * fGap + (fGap - dot) / 2;
            auto* bar = make_rect(board_, xa - dot / 2, y, (xb - xa) + dot, dot, tok.accent);
            lv_obj_set_style_radius(bar, dot / 2, 0);
        }
    }

    // Finger dots.
    for (int i = 0; i < kStrings; ++i) {
        if (s.fret[i] <= 0) continue;
        const int row = s.fret[i] - start + 1;
        if (row < 1 || row > fretsShown) continue;
        const int x = string_x(i);
        const int y = top + (row - 1) * fGap + (fGap - dot) / 2;
        auto* d = make_rect(board_, x - dot / 2, y, dot, dot, tok.accent);
        lv_obj_set_style_radius(d, dot / 2, 0);
        if (show_fingers_ && s.finger[i] > 0) {
            auto* num = lv_label_create(d);
            if (mark_font_) lv_obj_set_style_text_font(num, mark_font_, 0);
            lv_obj_set_style_text_color(num, tok.bg, 0);
            char nb[4];
            std::snprintf(nb, sizeof(nb), "%d", s.finger[i]);
            lv_label_set_text(num, nb);
            lv_obj_center(num);
        }
    }
}

void GuitarChordsScreen::set_root(int delta) {
    root_ = (root_ + delta + 12) % 12;
    voicing_ = 0;
    recompute();
}

void GuitarChordsScreen::set_quality(int delta) {
    quality_ = (quality_ + delta + tools::guitar::quality_count()) % tools::guitar::quality_count();
    voicing_ = 0;
    recompute();
}

void GuitarChordsScreen::cycle_voicing() {
    if (voicing_count_ <= 1) return;
    voicing_ = (voicing_ + 1) % voicing_count_;
    draw();
}

void GuitarChordsScreen::load_chord(int root, int quality) {
    root_ = ((root % 12) + 12) % 12;
    quality_ = (quality % tools::guitar::quality_count() + tools::guitar::quality_count()) %
               tools::guitar::quality_count();
    voicing_ = 0;
    recompute();
}

void GuitarChordsScreen::strum() {
    if (voicing_count_ <= 0) return;
    const tools::guitar::Shape& s = voicings_[voicing_];
    std::vector<float> freqs;
    for (int i = 0; i < 6; ++i) {
        if (s.fret[i] < 0) continue;
        freqs.push_back(midi_to_freq(kOpenMidi[i] + s.fret[i] + capo_));
    }
    std::vector<float> buf(static_cast<size_t>(strum_len_samples(freqs.size())), 0.0f);
    render_strum(buf, 0, freqs);
    play_buffer(buf);
}

void GuitarChordsScreen::add_to_progression() {
    prog_.push_back({root_, quality_});
    draw();
    show_toast("Added to progression");
}

void GuitarChordsScreen::play_progression() {
    if (prog_.empty()) return;
    const float chord_s = 0.5f;  // spacing between chord starts
    const int step = static_cast<int>(chord_s * kRate);
    const int total = step * static_cast<int>(prog_.size()) + strum_len_samples(6);
    std::vector<float> buf(static_cast<size_t>(total), 0.0f);
    for (size_t c = 0; c < prog_.size(); ++c) {
        const ProgEntry& e = prog_[c];
        tools::guitar::Shape sh[1];
        const int sroot = ((e.root - capo_) % 12 + 12) % 12;
        tools::guitar::voicings(sroot, e.quality, sh, 1);
        std::vector<float> freqs;
        for (int i = 0; i < 6; ++i) {
            if (sh[0].fret[i] < 0) continue;
            freqs.push_back(midi_to_freq(kOpenMidi[i] + sh[0].fret[i] + capo_));
        }
        render_strum(buf, static_cast<int>(c) * step, freqs, 0.46f, 0.022f);
    }
    play_buffer(buf);
}

void GuitarChordsScreen::clear_progression() {
    prog_.clear();
    draw();
    show_toast("Progression cleared");
}

void GuitarChordsScreen::recall_slot(int index) {
    if (index < 0 || index >= static_cast<int>(prog_.size())) return;
    load_chord(prog_[static_cast<size_t>(index)].root, prog_[static_cast<size_t>(index)].quality);
    strum();
}

void GuitarChordsScreen::set_capo(int fret) {
    capo_ = fret < 0 ? 0 : (fret > 7 ? 7 : fret);
    voicing_ = 0;
    recompute();
}

void GuitarChordsScreen::set_tuning(Tuning t) {
    tuning_ = t;
    draw();
    play_open_strings();
}

void GuitarChordsScreen::play_open_strings() {
    const float step_s = 0.34f;  // each string rings a moment before the next
    const int step = static_cast<int>(step_s * kRate);
    const int total = step * 6 + static_cast<int>(0.5f * kRate);
    std::vector<float> buf(static_cast<size_t>(total), 0.0f);
    for (int i = 0; i < 6; ++i)
        add_note(buf, i * step, midi_to_freq(tuning_midi(tuning_, i)), 0.5f, 1.2f);
    play_buffer(buf);
}

void GuitarChordsScreen::open_capo_menu() {
    std::vector<view::widgets::ContextAction> items;
    for (int f = 0; f <= 7; ++f) {
        char lbl[24];
        std::snprintf(lbl, sizeof(lbl), f == 0 ? "No capo" : "Capo fret %d", f);
        items.push_back({lbl, nullptr, [this, f]() { set_capo(f); }, false, true});
    }
    open_context_menu("Capo", std::move(items));
}

void GuitarChordsScreen::open_key_menu() {
    std::vector<view::widgets::ContextAction> items;
    for (const Diatonic& d : kDiatonic) {
        const int r = (root_ + d.offset) % 12;
        char lbl[32];
        std::snprintf(lbl, sizeof(lbl), "%s   %s%s", d.roman, tools::guitar::root_name(r),
                      tools::guitar::quality_short(d.quality));
        const int rr = r, qq = d.quality;
        items.push_back({lbl, nullptr, [this, rr, qq]() { load_chord(rr, qq); }, false, true});
    }
    open_context_menu(std::string("Key of ") + tools::guitar::root_name(root_) + " major",
                      std::move(items));
}

void GuitarChordsScreen::open_tuning_menu() {
    const Tuning all[] = {Tuning::Standard, Tuning::DropD, Tuning::DADGAD, Tuning::OpenG};
    std::vector<view::widgets::ContextAction> items;
    for (Tuning t : all)
        items.push_back({tuning_name(t), nullptr, [this, t]() { set_tuning(t); }, false, true});
    open_context_menu("Tuning (plays strings)", std::move(items));
}

void GuitarChordsScreen::open_options_menu() {
    std::vector<view::widgets::ContextAction> items;
    items.push_back({"Strum chord", view::ICON_PLAY, [this]() { strum(); }, false, true});
    items.push_back(
        {"Add to progression", view::ICON_PLUS, [this]() { add_to_progression(); }, false, true});
    // Only offer progression playback/clear when there is one, so every row in
    // the menu is selectable (the menu skips disabled rows during navigation).
    if (!prog_.empty()) {
        items.push_back(
            {"Play progression", view::ICON_PLAY, [this]() { play_progression(); }, false, true});
        items.push_back(
            {"Clear progression", view::ICON_MINUS, [this]() { clear_progression(); }, true, true});
    }
    items.push_back({std::string("Capo: ") + (capo_ ? std::to_string(capo_) : "off"), nullptr,
                     [this]() { open_capo_menu(); }, false, true});
    items.push_back({"Key chords...", nullptr, [this]() { open_key_menu(); }, false, true});
    items.push_back({std::string("Tuning: ") + tuning_name(tuning_), nullptr,
                     [this]() { open_tuning_menu(); }, false, true});
    items.push_back({"Play open strings", view::ICON_SPEAKER, [this]() { play_open_strings(); },
                     false, true});
    items.push_back({std::string("Finger numbers: ") + (show_fingers_ ? "on" : "off"), nullptr,
                     [this]() { show_fingers_ = !show_fingers_; draw(); }, false, true});
    items.push_back({std::string("Practice view: ") + (practice_ ? "on" : "off"), nullptr,
                     [this]() { practice_ = !practice_; draw(); }, false, true});
    items.push_back({std::string("Left-handed: ") + (left_handed_ ? "on" : "off"), nullptr,
                     [this]() { left_handed_ = !left_handed_; draw(); }, false, true});
    items.push_back({"Help", view::ICON_INFO, [this]() { set_help(true); }, false, true});
    open_context_menu("Options", std::move(items));
}

bool GuitarChordsScreen::handle_key(uint32_t key) {
    if (help_open_) {
        if (help_list_ && (key == LV_KEY_DOWN || key == LV_KEY_RIGHT)) {
            lv_obj_scroll_by(help_list_, 0, -18, LV_ANIM_OFF);
            return true;
        }
        if (help_list_ && (key == LV_KEY_UP || key == LV_KEY_LEFT)) {
            lv_obj_scroll_by(help_list_, 0, 18, LV_ANIM_OFF);
            return true;
        }
        set_help(false);
        return true;
    }
    if (key >= '1' && key <= '9') {
        recall_slot(static_cast<int>(key - '1'));
        return true;
    }
    if (key == platform::kKeyTab) {
        open_options_menu();
        return true;
    }
    switch (key) {
    case LV_KEY_LEFT: set_root(-1); return true;
    case LV_KEY_RIGHT: set_root(1); return true;
    case LV_KEY_UP: set_quality(-1); return true;
    case LV_KEY_DOWN: set_quality(1); return true;
    case LV_KEY_ENTER: strum(); return true;
    case ' ': cycle_voicing(); return true;
    case 'h':
    case 'H': set_help(true); return true;
    default: break;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> GuitarChordsScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_ARROW_LEFT, [this]() { set_root(-1); }},
        {view::ICON_ARROW_RIGHT, [this]() { set_root(1); }},
        {view::ICON_PLAY, [this]() { strum(); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

void GuitarChordsScreen::build_help() {
    help_ = lv_obj_create(root());
    lv_obj_remove_style_all(help_);
    lv_obj_set_size(help_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(help_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(help_, LV_OPA_60, 0);
    lv_obj_add_flag(help_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(help_, LV_OBJ_FLAG_SCROLLABLE);

    const auto tok = tokens();
    auto* panel = lv_obj_create(help_);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, 300, 156);
    lv_obj_center(panel);
    lv_obj_set_style_radius(panel, 6, 0);
    lv_obj_set_style_bg_color(panel, tok.surface, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, tok.accent, 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_pad_all(panel, 8, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    auto* title_font = assets().load_standard_font(14);
    auto* row_font = assets().load_standard_font(11);
    auto* title = lv_label_create(panel);
    lv_label_set_text(title, "Guitar Chords");
    lv_obj_set_style_text_color(title, tok.ink, 0);
    if (title_font) lv_obj_set_style_text_font(title, title_font, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    auto* close = lv_label_create(panel);
    lv_label_set_text(close, "H close");
    lv_obj_set_style_text_color(close, tok.accent, 0);
    if (row_font) lv_obj_set_style_text_font(close, row_font, 0);
    lv_obj_align(close, LV_ALIGN_TOP_RIGHT, 0, 2);

    help_list_ = lv_obj_create(panel);
    lv_obj_remove_style_all(help_list_);
    lv_obj_set_size(help_list_, 284, 124);
    lv_obj_align(help_list_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(help_list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(help_list_, 1, 0);
    lv_obj_set_scroll_dir(help_list_, LV_DIR_VER);
    lv_obj_add_flag(help_list_, LV_OBJ_FLAG_SCROLLABLE);

    static constexpr const char* kRows[] = {
        "Shows how to play a guitar chord.",
        "",
        "Z / C      Root note (C .. B)",
        "F / X      Chord type",
        "Enter      Strum (hear the chord)",
        "Space      Next voicing (shape)",
        "Tab        Options menu",
        "1-9        Recall a progression slot",
        "H          This help",
        "",
        "Options menu (Tab):",
        "- Strum / add to progression",
        "- Play or clear the progression",
        "- Capo (shifts the shape)",
        "- Key chords: the chords in a key",
        "- Tuning: Standard / Drop D /",
        "  DADGAD / Open G (plays strings)",
        "- Finger numbers on/off",
        "- Practice view (big diagram)",
        "- Left-handed mirror",
        "",
        "Diagram: 6 lines = strings (low E",
        "left). Dots show the fret; the number",
        "is the finger. A bar = one finger",
        "across strings. o = open, x = mute.",
        "Chord shapes assume standard tuning.",
    };
    for (const char* text : kRows) {
        auto* row = lv_label_create(help_list_);
        lv_label_set_text(row, text);
        lv_obj_set_style_text_color(row, tok.ink, 0);
        if (row_font) lv_obj_set_style_text_font(row, row_font, 0);
        lv_obj_set_width(row, 276);
        lv_label_set_long_mode(row, LV_LABEL_LONG_WRAP);
    }
}

void GuitarChordsScreen::set_help(bool open) {
    help_open_ = open;
    if (!help_) return;
    if (open) {
        lv_obj_clear_flag(help_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(help_);
    } else {
        lv_obj_add_flag(help_, LV_OBJ_FLAG_HIDDEN);
    }
}

}  // namespace screen
