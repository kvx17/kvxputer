#pragma once

#include "i18n.h"

#include <ctime>
#include <string>

// Dates for the screen, with the names and the order of the current language.
// Stored dates stay YYYY-MM-DD (tools::pda::format_date).
namespace view {

inline std::string nth_word(const std::string& words, int n) {
    size_t start = 0;
    while (n-- > 0 && start != std::string::npos) start = words.find(' ', start + 1);
    if (start == std::string::npos) return "";
    if (start > 0) ++start;
    return words.substr(start, words.find(' ', start) - start);
}

inline std::string weekday_name(int wday) {
    // i18n: 7 words, Sunday first
    return nth_word(tr("Sun Mon Tue Wed Thu Fri Sat"), wday);
}

// Column title of a calendar.
inline std::string weekday_letter(int wday) {
    // i18n: 7 words, Sunday first, one or two letters each
    return nth_word(tr("S M T W T F S"), wday);
}

// "Sun 5 Jan 2026"
inline std::string date_text(const std::tm& t) {
    // i18n: 12 words
    const std::string month = nth_word(tr("Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec"), t.tm_mon);
    // i18n: weekday, day, month, year. Another order: %4$d %3$s %2$d %1$s
    return sfmt(trc("date", "%s %d %s %d"), weekday_name(t.tm_wday).c_str(), t.tm_mday, month.c_str(),
                t.tm_year + 1900);
}

// "January 2026"
inline std::string month_text(int year, int month) {
    // i18n: 12 words
    const std::string name = nth_word(
        tr("January February March April May June July August September October November December"), month - 1);
    // i18n: month, year
    return sfmt(trc("date", "%s %d"), name.c_str(), year);
}

} // namespace view
