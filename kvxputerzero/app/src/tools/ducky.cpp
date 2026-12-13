#include "ducky.h"

#include "hid_lib.h"

#include <cctype>
#include <cstdlib>
#ifndef NDEBUG
#include <cassert>
#endif

namespace tools::ducky {
namespace {

using namespace tools::hid;

std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// A named key or modifier token -> (mods, usage). usage 0 means "modifier only".
struct NamedKey {
    const char* name;
    uint8_t mods;
    uint8_t usage;
};

const NamedKey kNamed[] = {
    {"CTRL", kModCtrl, 0},   {"CONTROL", kModCtrl, 0}, {"ALT", kModAlt, 0},
    {"SHIFT", kModShift, 0}, {"GUI", kModGui, 0},      {"WINDOWS", kModGui, 0},
    {"WIN", kModGui, 0},     {"COMMAND", kModGui, 0},  {"META", kModGui, 0},

    {"ENTER", 0, key::Enter},       {"RETURN", 0, key::Enter},
    {"TAB", 0, key::Tab},           {"SPACE", 0, key::Space},
    {"ESC", 0, key::Esc},           {"ESCAPE", 0, key::Esc},
    {"BACKSPACE", 0, key::Backspace}, {"DELETE", 0, key::Delete},
    {"INSERT", 0, key::Insert},     {"HOME", 0, key::Home},
    {"END", 0, key::End},           {"PAGEUP", 0, key::PageUp},
    {"PAGEDOWN", 0, key::PageDown}, {"CAPSLOCK", 0, key::CapsLock},
    {"NUMLOCK", 0, key::NumLock},   {"SCROLLLOCK", 0, key::ScrollLock},
    {"SCROLLOCK", 0, key::ScrollLock}, {"PRINTSCREEN", 0, key::PrintScreen},
    {"PAUSE", 0, key::Pause},       {"BREAK", 0, key::Pause},
    {"MENU", 0, key::Menu},         {"APP", 0, key::Menu},

    {"UP", 0, key::Up},       {"UPARROW", 0, key::Up},
    {"DOWN", 0, key::Down},   {"DOWNARROW", 0, key::Down},
    {"LEFT", 0, key::Left},   {"LEFTARROW", 0, key::Left},
    {"RIGHT", 0, key::Right}, {"RIGHTARROW", 0, key::Right},
};

// Resolve one token (already uppercased). F1..F12 and single characters are
// handled by the caller. Returns true and sets mods/usage when recognised.
bool named_key(const std::string& tok, uint8_t& mods, uint8_t& usage) {
    for (const auto& k : kNamed) {
        if (tok == k.name) {
            mods = k.mods;
            usage = k.usage;
            return true;
        }
    }
    if (tok.size() >= 2 && tok[0] == 'F') {
        const int n = std::atoi(tok.c_str() + 1);
        if (n >= 1 && n <= 12) {
            mods = 0;
            usage = key::function(n);
            return true;
        }
    }
    return false;
}

// Fold one key chord piece into mods/usage. `piece` keeps its original case so a
// single character gets its real shift state via ascii_stroke.
void fold_piece(const std::string& piece, uint8_t& mods, uint8_t& usage) {
    if (piece.empty()) return;
    uint8_t m = 0, u = 0;
    if (named_key(upper(piece), m, u)) {
        mods |= m;
        if (u) usage = u;
        return;
    }
    if (piece.size() == 1) {
        Stroke s;
        if (ascii_stroke(piece[0], s)) {
            mods |= s.mods;
            usage = s.usage;
        }
    }
    // Longer unknown tokens are dropped silently (caller flags empty chords).
}

// Parse a key-chord line ("GUI r", "CTRL ALT DELETE", "CTRL-ALT z") into a Tap.
Action parse_chord(const std::string& line) {
    Action a;
    a.kind = Action::Kind::Tap;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        size_t j = i;
        while (j < line.size() && !std::isspace(static_cast<unsigned char>(line[j]))) ++j;
        std::string tok = line.substr(i, j - i);
        i = j;
        // A token may itself be a '-'-joined combo (CTRL-ALT).
        size_t p = 0;
        while (p < tok.size()) {
            size_t q = tok.find('-', p);
            std::string piece = tok.substr(p, q == std::string::npos ? std::string::npos : q - p);
            fold_piece(piece, a.mods, a.usage);
            if (q == std::string::npos) break;
            p = q + 1;
        }
    }
    if (a.mods == 0 && a.usage == 0) {
        a.kind = Action::Kind::Unknown;
        a.text = line;
    }
    return a;
}

std::string rtrim_cr(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
    return s;
}

} // namespace

std::vector<Action> parse(const std::string& text) {
    std::vector<Action> out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        std::string line = rtrim_cr(text.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
        start = (nl == std::string::npos) ? text.size() + 1 : nl + 1;

        // Leading whitespace only matters for the command word.
        size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos) continue; // blank line
        std::string body = line.substr(b);

        size_t sp = body.find(' ');
        std::string cmd = upper(sp == std::string::npos ? body : body.substr(0, sp));
        std::string arg = sp == std::string::npos ? std::string() : body.substr(sp + 1);

        if (cmd == "REM" || cmd == "//") {
            out.push_back({Action::Kind::Comment, arg, 0, 0, 0});
        } else if (cmd == "STRING") {
            out.push_back({Action::Kind::String, arg, 0, 0, 0});
        } else if (cmd == "STRINGLN") {
            out.push_back({Action::Kind::StringLn, arg, 0, 0, 0});
        } else if (cmd == "DELAY") {
            out.push_back({Action::Kind::Delay, {}, 0, 0, std::atoi(arg.c_str())});
        } else if (cmd == "DEFAULTDELAY" || cmd == "DEFAULT_DELAY") {
            out.push_back({Action::Kind::DefaultDelay, {}, 0, 0, std::atoi(arg.c_str())});
        } else if (cmd == "STRING_DELAY" || cmd == "STRINGDELAY" || cmd == "DEFAULT_STRING_DELAY" ||
                   cmd == "DEFAULTSTRINGDELAY") {
            out.push_back({Action::Kind::StringDelay, {}, 0, 0, std::atoi(arg.c_str())});
        } else if (cmd == "WAIT_FOR_BUTTON_PRESS") {
            out.push_back({Action::Kind::Pause, {}, 0, 0, 0});
        } else if (cmd == "REPEAT") {
            int n = std::atoi(arg.c_str());
            if (n < 1) n = 1;
            if (!out.empty()) {
                const Action prev = out.back();
                for (int k = 0; k < n; ++k) out.push_back(prev);
            }
        } else {
            out.push_back(parse_chord(body));
        }
    }
    return out;
}

#ifndef NDEBUG
void self_check() {
    const auto a = parse("REM hi\nSTRING abc\nGUI r\nCTRL ALT DELETE\nDELAY 500\nENTER\nREPEAT 2\n");
    // Comment, String, Tap(GUI,r), Tap(CTRL|ALT,DEL), Delay(500), Tap(Enter), + 2 REPEATs of Enter.
    assert(a.size() == 8);
    assert(a[0].kind == Action::Kind::Comment);
    assert(a[1].kind == Action::Kind::String && a[1].text == "abc");
    assert(a[2].kind == Action::Kind::Tap && a[2].mods == tools::hid::kModGui &&
           a[2].usage == tools::hid::base_usage('r'));
    assert(a[3].kind == Action::Kind::Tap &&
           a[3].mods == (tools::hid::kModCtrl | tools::hid::kModAlt) &&
           a[3].usage == tools::hid::key::Delete);
    assert(a[4].kind == Action::Kind::Delay && a[4].value == 500);
    assert(a[5].kind == Action::Kind::Tap && a[5].usage == tools::hid::key::Enter);
    assert(a[6].kind == Action::Kind::Tap && a[6].usage == tools::hid::key::Enter);
    assert(a[7].kind == Action::Kind::Tap && a[7].usage == tools::hid::key::Enter);
}
#endif

} // namespace tools::ducky
