#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tools {

// One periodic-table element. Display-oriented: numeric fields that may be
// absent in the data are kept as their raw text ("" = unknown), so the detail
// view can show "unknown" instead of a fabricated 0. mass stays numeric for the
// (future) molar-mass calculator.
struct Element {
    int z{0};
    int xpos{0}; // standard periodic-table column 1..18
    int ypos{0}; // row 1..10 (f-block on 9/10, row 8 is the gap)
    double mass{0};
    bool mass_is_most_stable{false};
    bool radioactive{false};
    std::string symbol, name, category, group, period, block, phase;
    std::string config, config_noble, shells;
    std::string electronegativity, ionization, melt_k, boil_k, density;
    std::string appearance, discovered_by, summary;
};

struct ElementsData {
    std::string version;
    std::string source;
    std::vector<Element> items; // sorted by z
};

// Load and parse the bundled elements.json. On error returns an empty items list
// and sets err; callers show that instead of crashing.
ElementsData load_elements(const std::string& path, std::string& err);

const Element* element_by_z(const ElementsData& d, int z);

// Compact CSV (Z,Symbol,Name,Mass,Category,Phase) for the generic sheet view.
std::string elements_table_csv(const ElementsData& d);

// Key/value rows for the detail card, in display order. Absent values -> "unknown".
std::vector<std::pair<std::string, std::string>> element_fields(const Element& e);

// Semantic cell color (0xRRGGBB) for a category, and the legend for the help screen.
// These are data colors, not theme chrome, so the categories stay distinguishable.
uint32_t element_color(const std::string& category);
std::string category_name(const std::string& category); // as in the legend
std::vector<std::pair<std::string, uint32_t>> category_legend();

} // namespace tools
