// Lookup, English fallback, context, plurals, damaged files, clipping.
// Usage: i18n_test assets/i18n/de.mo assets/i18n/zh-Hans.mo assets/i18n/hi.mo assets/i18n/pl.mo assets/i18n/cs.mo

#undef NDEBUG
#include "i18n.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

int main(int argc, char** argv) {
    assert(argc == 6);
    const std::string de = argv[1];
    auto is = [](const char* got, const char* want) { return std::string(got) == want; };

    assert(is(tr("Brightness"), "Brightness"));
    assert(is(trn("%d core", "%d cores", 1), "%d core") && is(trn("%d core", "%d cores", 4), "%d cores"));

    assert(i18n::load(de));
    const char* kept = tr("Brightness");
    assert(is(kept, "Helligkeit"));
    assert(is(tr("no such text"), "no such text") && is(tr(""), ""));
    assert(!is(trc("column", "Hide"), tr("Hide")) && is(trc("nope", "Hide"), "Hide"));
    assert(is(trn("%d core", "%d cores", 1), "%d Kern") && is(trn("%d core", "%d cores", 4), "%d Kerne"));

    // Chinese has one plural form.
    assert(i18n::load(argv[2]) && is(tr("Brightness"), "亮度"));
    assert(is(trn("%d core", "%d cores", 1), "%d 核") && is(trn("%d core", "%d cores", 4), "%d 核"));

    // Hindi uses the first form for 0 too, and holds no plain Devanagari: LVGL cannot join it.
    assert(i18n::load(argv[3]));
    const char* first = trn("%d core", "%d cores", 1);
    assert(trn("%d core", "%d cores", 0) == first && trn("%d core", "%d cores", 2) != first);
    assert(std::string(tr("Brightness")).starts_with("\xF3\xB1")); // U+F1000 and up

    // Polish: 1 / 2-4 but not 12-14 / the rest.
    assert(i18n::load(argv[4]));
    assert(is(trn("%d core", "%d cores", 1), "%d rdzeń"));
    for (int n : {2, 4, 22, 104}) assert(is(trn("%d core", "%d cores", n), "%d rdzenie"));
    for (int n : {0, 5, 12, 14, 21, 112}) assert(is(trn("%d core", "%d cores", n), "%d rdzeni"));

    // Czech and Slovak: 1 / 2-4 / the rest, 22 included.
    assert(i18n::load(argv[5]));
    assert(is(trn("%d core", "%d cores", 1), "%d jádro") && is(trn("%d core", "%d cores", 4), "%d jádra"));
    for (int n : {0, 5, 22, 104}) assert(is(trn("%d core", "%d cores", n), "%d jader"));

    // Damaged or missing files fall back to English and never crash.
    std::ifstream in(de, std::ios::binary);
    const std::string good(std::istreambuf_iterator<char>(in), {});
    const std::string tmp = "/tmp/i18n_test_" + std::to_string(reinterpret_cast<uintptr_t>(&good)) + "_";
    int n = 0;
    auto rejects = [&](const std::string& bytes) {
        const std::string path = tmp + std::to_string(n++); // new name: catalogs are cached by path
        std::ofstream(path, std::ios::binary) << bytes;
        const bool ok = i18n::load(path);
        std::remove(path.c_str());
        return !ok && is(tr("Brightness"), "Brightness");
    };
    assert(rejects("") && rejects("junk") && rejects(good.substr(0, 40)) && rejects(good.substr(0, good.size() / 2)));
    std::string huge = good;
    huge[8] = huge[9] = huge[10] = huge[11] = '\xff'; // string count
    assert(rejects(huge));
    assert(!i18n::load("/nonexistent.mo") && is(tr("Brightness"), "Brightness"));

    assert(i18n::load(de) && i18n::load("") && is(tr("Brightness"), "Brightness"));
    assert(is(kept, "Helligkeit")); // still valid after switching away

    assert(i18n::clip("Größe", 3) == "Grö" && i18n::clip("Grö", 3) == "Grö" && i18n::clip("时间", 1) == "时");
    assert(i18n::is_question("Reboot?") && i18n::is_question("重启？") && i18n::is_question("حذف؟"));
    assert(!i18n::is_question("Reboot") && !i18n::is_question(""));
    assert(sfmt("%s", std::string(2000, 'x').c_str()).size() == 2000);
    std::puts("i18n_test: ok");
}
