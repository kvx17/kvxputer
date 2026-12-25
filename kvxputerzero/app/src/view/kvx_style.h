#pragma once

#include "lvgl.h"
#include "ui_profile.h"

#include <cstddef>
#include <cstdint>

namespace view {

struct KvxTokens {
    lv_color_t main;
    lv_color_t accent;
    lv_color_t bg;
    lv_color_t ink;
    lv_color_t ink_dim;
    lv_color_t bar;
    lv_color_t surface;
    lv_color_t surface_sel;
    lv_color_t rule;
    lv_color_t icon_idle;
    lv_color_t icon_sel;
    bool light_bg = false;
};

enum class TileKind {
    Normal = 0,
    ComingSoon,
    UseStock,
};

struct TileState {
    bool selected = false;
    TileKind kind = TileKind::Normal;
};

KvxTokens make_tokens(uint32_t main_rgb, uint32_t accent_rgb, uint32_t bg_rgb);

// Right-to-left support. LVGL mirrors positions itself; these cover what it does not.
lv_base_dir_t language_dir();
bool is_rtl(const lv_obj_t* obj);
// lv_obj_align() for right-aligned objects: LVGL flips the side but not a negative offset.
void align(lv_obj_t* obj, lv_align_t align, int32_t x, int32_t y);
// Padding on the side where text starts.
void set_pad_start(lv_obj_t* obj, int32_t pad);
// Text field hint. LVGL joins Arabic letters in labels but not here.
void set_placeholder(lv_obj_t* textarea, const char* text);
// Label text in reading order. Values and names ("12:30", "50%") keep their own order. The text stays on the side
// where its parent starts, so screens that are never mirrored can use it too.
// Key hints written for the Cardputer keypad, adapted to the device keyboard. The large
// profile (HackberryPi) maps Fn to Alt and has no Sym layer (punctuation is typed
// directly), so "Fn+" becomes "Alt+", "Sym+S" becomes ":" and "Sym=…" parts are dropped.
// The compact profile returns the text unchanged. The pointer stays valid.
const char* device_key_hint(const char* text); // also names this device in Zero help text

void set_label_text(lv_obj_t* label, const char* text);
// Width of the longest word: a label column at least this wide never breaks inside a word.
int widest_word(const char* text, const lv_font_t* font);
// Left/Right (and Z/C) as seen on screen when `obj` is mirrored.
uint32_t mirror_key(const lv_obj_t* obj, uint32_t key);

void style_bar(lv_obj_t* obj, const KvxTokens& tokens);
void style_tile(lv_obj_t* obj, int radius);

void apply_tile_state(lv_obj_t* tile,
                      lv_obj_t* icon,
                      lv_obj_t* label,
                      lv_obj_t* badge,
                      const TileState& state,
                      const KvxTokens& tokens);

lv_obj_t* make_list(lv_obj_t* parent, int top);

// Height of a make_list_row row: finger-sized on the large (CM5) UI.
constexpr int kListRowH = ui::kLarge ? 60 : ui::px(22);

// Large UI: a dim second line under a make_list_row row's text (the row grows to fit it).
void add_row_subtitle(lv_obj_t* row, const char* text, const lv_font_t* font, const KvxTokens& tokens);

lv_obj_t* make_list_row(lv_obj_t* list,
                        const char* text,
                        const char* icon,
                        const lv_font_t* font,
                        const lv_font_t* icon_font,
                        const KvxTokens& tokens,
                        uint32_t swatch_rgb = 0,
                        // Optional trailing "detail" (e.g. an IR code). When set, it is
                        // drawn right-aligned in detail_font (typically italic) and the
                        // main text is given the accent colour and left out of the
                        // selection recolour, so the two parts read distinctly.
                        const char* detail = nullptr,
                        const lv_font_t* detail_font = nullptr);

void apply_row_state(lv_obj_t* row, bool selected, const KvxTokens& tokens);
// Large UI: hover/tap on a screen's own list row acts as Up/Down/Enter (as make_list_row rows).
// Mark the selected row with LV_STATE_CHECKED; siblings without this (headers) are skipped.
void add_row_pointer(lv_obj_t* row);
// Recolor the row label and icon. Call after apply_row_state; selection does not clear it.
void tint_row_text(lv_obj_t* row, lv_color_t color);

// Append Phosphor glyphs after a make_list_row label, joined by "+" (body font).
void append_row_inline_icons(lv_obj_t* row,
                             const char* const* icons,
                             size_t count,
                             const lv_font_t* font,
                             const lv_font_t* icon_font,
                             const KvxTokens& tokens);

// Log lines: no per-line surface; selected line gets surface_sel fill, no border.
void apply_log_row_state(lv_obj_t* row, bool selected, const KvxTokens& tokens);
lv_obj_t* make_log_row(lv_obj_t* list, const lv_font_t* font, const KvxTokens& tokens);

// Shared content-type chrome (Document / Info). Border means selectable — these never border.
lv_obj_t* make_panel(lv_obj_t* parent, int top, const KvxTokens& tokens);
lv_obj_t* make_doc_body(lv_obj_t* panel, const lv_font_t* font, const KvxTokens& tokens);
lv_obj_t* make_kv_row(lv_obj_t* parent,
                      const char* label,
                      const char* value,
                      const lv_font_t* font,
                      const KvxTokens& tokens);
enum class StatusPillKind { Idle, Ok, Missing, Error, Busy };
lv_obj_t* make_status_pill(lv_obj_t* parent,
                           const char* text,
                           StatusPillKind kind,
                           const lv_font_t* font,
                           const KvxTokens& tokens);
void set_status_pill(lv_obj_t* pill, const char* text, StatusPillKind kind, const KvxTokens& tokens);

// Single-row text field. The default textarea theme pads with DPI-scaled
// values and lv_textarea_set_one_line() then sizes to that content, which
// fills the 170px panel and clips the glyphs. This keeps one visible row.
lv_obj_t* make_line_input(lv_obj_t* parent,
                          const KvxTokens& tokens,
                          const lv_font_t* font,
                          int width);

} // namespace view
