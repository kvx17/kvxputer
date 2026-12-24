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

    // The parts of a hint keep their order too when both sides of the gap are numbers.
    const std::string step = shown(sfmt(tr("step %d    1=100  2=500  3=1000  H half  R reset"), 50));
    assert(step.find("3=1000") < step.find("2=500") && step.find("2=500") < step.find("1=100") && step.find("1=100") < step.find("50 "));

    // A value that ends with a bracket keeps it, and the space after it.
    assert(shown(sfmt(tr("Photo folder:  %s"), tr("Default (Pictures)"))).rfind("(Pictures) ", 0) == 0);
    assert(shown(sfmt(tr("ME x%d  %s %d%%"), 2, tr("circle (inv)"), 50)).rfind("50% (", 0) == 0);

    // Arabic marks around a dash keep two Latin parts in reading order (drive rows of USB Mass Storage).
    assert(shown(i18n::ltr("ISO: a.iso") + "\u061C  —  \u061C" + i18n::ltr("700 MB")) == "700 MB  —  ISO: a.iso");

    // An Arabic value keeps the space next to a number.
    assert(shown(sfmt(trc("date", "%s %d"), "مايو", 2026)).rfind("2026 ", 0) == 0);
    assert(shown(i18n::ltr("2026-12-22 07:30") + " مقهى").rfind("2026-12-22 07:30") != std::string::npos);

    assert(i18n::has_rtl_letters("Wi-Fi مقهى") && !i18n::has_rtl_letters("Größe 时间 …"));

    assert(std::string(trn("%d core", "%d cores", 3)) != trn("%d core", "%d cores", 11));
    assert(i18n::load("") && !i18n::is_rtl());
    std::puts("bidi_test: ok");
}
