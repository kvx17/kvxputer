#pragma once

// UI translation. The key is the English text, so a missing translation shows English.
//   tr("Open")                      translate now
//   trc("column", "Hide")           same English word, different meaning
//   trn("%d core", "%d cores", n)   plural; format the result with sfmt()
//   N_("Open")                      only mark (static tables, lower layers); tr() it when drawing
//   NC_("weather", "Clear")         same for trc()
// Never keep a tr() result in a static: it would stay in the old language after a switch.
// Workflow and checks: scripts/i18n.py

#include <cstddef>
#include <string>

#define N_(text) text
#define NC_(context, text) text

const char* tr(const char* text) __attribute__((format_arg(1)));
const char* trc(const char* context, const char* text) __attribute__((format_arg(2)));
const char* trn(const char* one, const char* many, unsigned long n)
    __attribute__((format_arg(1), format_arg(2)));

std::string sfmt(const char* format, ...) __attribute__((format(printf, 1, 2)));

namespace i18n {

struct Language {
    const char* code;
    const char* name; // in the language itself
    bool rtl = false; // written right to left
};

// English first, so it is always the top row of Config > Language.
inline constexpr Language kLanguages[] = {
    {"en", "English"},
    {"fr", "Français"},
    {"es", "Español"},
    {"de", "Deutsch"},
    {"pl", "Polski"},
    {"it", "Italiano"},
    {"pt", "Português"},
    {"nl", "Nederlands"},
    {"cs", "Čeština"},
    {"sk", "Slovenčina"},
    {"zh-Hans", "简体中文"},
    {"ja", "日本語"},
    {"ar", "العربية", true},
    {"hi", "\U000F4F02\U000F4F00\U000F4F01"}, // हिन्दी as ready-made glyphs, see SHAPED in scripts/i18n.py
};

bool is_supported(const std::string& code);

// Load a compiled catalog (.mo) and use it from now on. An empty path means English.
// A missing or damaged file also gives English and returns false. UI thread only;
// tr() may run on any thread.
bool load(const std::string& mo_path);

// True while a right-to-left catalog is loaded.
bool is_rtl();

// True when the text has Arabic or Persian letters.
bool has_rtl_letters(const std::string& text);

// A date, time or number to join into other text: keeps its order when that text is right to left.
std::string ltr(const std::string& text);

// a + separator + b, kept in that order in Arabic even when both parts are Latin.
std::string join(const std::string& a, const char* separator, const std::string& b);

// First `max_chars` characters, never splitting a UTF-8 sequence.
std::string clip(const std::string& text, size_t max_chars);

// True when the text ends with a question mark in any supported script.
bool is_question(const std::string& text);

} // namespace i18n
