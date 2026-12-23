// Values inside right-to-left text keep their order: LVGL's bidi with the marks
// scripts/i18n.py adds. Usage: bidi_test assets/i18n/ar.mo

#undef NDEBUG
#include "i18n.h"
#include "lvgl.h"
#include "src/misc/lv_bidi_private.h"

#include <cassert>
#include <cstdio>
#include <string>

// What the screen shows, left to right, without the invisible marks.
static std::string shown(const std::string& text) {
    std::string out(text.size() + 1, '\0');
    lv_bidi_process(text.c_str(), out.data(), LV_BASE_DIR_RTL);
    out.resize(text.size());
    for (const std::string mark : {"\u200E", "\u061C"}) {
        for (size_t at; (at = out.find(mark)) != std::string::npos;) out.erase(at, mark.size());
    }
    return out;
}

int main(int argc, char** argv) {
    assert(argc == 2);
    assert(!i18n::is_rtl() && i18n::load(argv[1]) && i18n::is_rtl());

    for (const char* value : {"-67 dBm", "12:30", "50%", "2026-12-22", "192.168.1.10/24", "AA:BB:CC:11:22:33",
                              "00:11:22:33:44:55", "3/5", "Cafe-Guest_5G", "#FF8800", "2.437 GHz"}) {
        assert(!i18n::has_rtl_letters(value)); // alone, view::set_label_text() draws it left to right
        // Inside a sentence the value sits left of the words before it, unchanged.
        const std::string line = shown(sfmt(tr("Saved to %s"), value));
        assert(line.rfind(value, 0) == 0 && line.size() > std::string(value).size());
    }
    assert(shown(sfmt(tr("Brightness %d%%"), 40)).rfind("40%", 0) == 0);

    // Separators stay between their neighbours: "type · 6 opens · Esc back" read from the right.
    const std::string hint = shown(tr("Type · 6 open · Esc back"));
    const size_t esc = hint.find("Esc"), first = hint.find("·"), six = hint.find('6'), second = hint.rfind("·");
    assert(esc < first && first < six && six < second);

    assert(i18n::has_rtl_letters("Wi-Fi مقهى") && !i18n::has_rtl_letters("Größe 时间 …"));

    assert(std::string(trn("%d core", "%d cores", 3)) != trn("%d core", "%d cores", 11));
    assert(i18n::load("") && !i18n::is_rtl());
    std::puts("bidi_test: ok");
}
