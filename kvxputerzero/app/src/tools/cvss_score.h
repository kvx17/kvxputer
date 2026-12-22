#pragma once

#include <string>
#include <vector>

// CVSS v3.1 base-score math and metric table. Pure (no UI), so the calculator screen
// and tests share one implementation.
// shortcut: v3.1 base only (matches the original pocket-cvss and the KEV data, which is
// all v3.0/v3.1). v4.0 scoring needs the MacroVector lookup tables; add when required.
namespace tools::cvss {

struct Option {
    char id;
    const char* label;
};
struct Metric {
    const char* id;    // vector abbreviation, e.g. "AV"
    const char* name;  // display name, e.g. "Attack Vector"
    std::vector<Option> opts;
};

// The 8 base metrics in vector order: AV, AC, PR, UI, S, C, I, A.
const std::vector<Metric>& metrics31();

// Default selection (first option of each metric) -> base score 0.0.
std::string default_sel31();

// Base score from a selection string (one option id per metric, in metrics31() order).
// Writes the severity band: None/Low/Medium/High/Critical.
double base31(const std::string& sel, std::string& severity);

// "CVSS:3.1/AV:x/AC:x/PR:x/UI:x/S:x/C:x/I:x/A:x" from a selection.
std::string vector31(const std::string& sel);

// Parse a vector string into a selection (metrics31() order). Returns false if any base
// metric is missing/invalid; sel is still filled (defaults for the missing metrics).
bool parse31(const std::string& vec, std::string& sel);

} // namespace tools::cvss
