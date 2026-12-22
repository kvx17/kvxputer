#pragma once

#include "eng_calc_lib.h"

#include <string>
#include <vector>

namespace tools::engcalc {

enum class FormKind {
    Labeled = 0,
    Paste,
    List,
};

// Auto-insert separators while typing so Sym is not required for common values.
enum class AutoFormat {
    None = 0,
    Mac,     // AA:BB:CC:DD:EE:FF (or AA:BB:CC for OUI)
    Ipv4,    // a.b.c.d — '.' after 3 digits, or earlier if user taps '.'
    GeoDec,  // lat/lon: insert '.' after the integer part
    IsoDate, // YYYY-MM-DD
    IsoTime, // HH:MM:SS
};

struct FieldDef {
    const char* key;
    const char* label;
    AutoFormat format{AutoFormat::None};
    // Optional fixed choices: a cyclable chip instead of a text box. Format is
    // "value:Label|value:Label|..." (":" and label optional; value is what goes
    // into the calc line). nullptr = a normal free-text field.
    const char* choices{nullptr};
    // true when the field needs letter keys (hex digits, text). Such fields turn
    // on text-entry mode so bare F/X/Z/C type; numeric fields leave them as the
    // D-pad so navigation needs no Fn chord.
    bool alpha{false};
    // true when the (choice) chip is painted with the colour named by its value —
    // used by the resistor colour-band picker.
    bool color_swatch{false};
};

// Choice-field helpers (no-ops / empty when choices is null).
int choice_count(const char* choices);
std::string choice_value(const char* choices, int index);  // what the calc line gets
std::string choice_label(const char* choices, int index);  // what the chip shows
int choice_index_of(const char* choices, const std::string& value);  // -1 if absent

struct ModeDef {
    const char* token; // "" = no leading token
    const char* label;
    const FieldDef* fields;
    int field_count;
};

struct OpSchema {
    FormKind kind;
    const char* glyphs;
    const ModeDef* modes;
    int mode_count;
    // For Paste / single-mode Labeled without ModeDef array:
    const FieldDef* fields;
    int field_count;
    int list_min;
    int list_max;
};

const OpSchema& schema_for(Op op);

// Active field defs for the current mode (nullptr / 0 if paste/list without labels).
const FieldDef* active_fields(Op op, int mode_index, int& count);

// Split a saved/canonical line into mode index + field values for the form.
void parse_line_into(Op op, const std::string& line, int& mode_index, std::vector<std::string>& values);

// Build the engcalc::run() input line from mode + values.
std::string build_line(Op op, int mode_index, const std::vector<std::string>& values);

// Reformat a field value after a keystroke. Returns the new text and caret index.
std::string apply_auto_format(AutoFormat fmt, const std::string& raw, int& caret);

} // namespace tools::engcalc
