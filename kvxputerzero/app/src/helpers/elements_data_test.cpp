// Self-check for the bundled periodic-table data: 118 elements, complete and
// unique Z 1..118, unique symbols, required fields present. Built as
// elements_data_test; ELEMENTS_JSON_PATH points at assets/files/elements.json.
#include "elements.h"

#include <cstdio>
#include <set>
#include <string>

#ifndef ELEMENTS_JSON_PATH
#error "ELEMENTS_JSON_PATH must be defined by the build"
#endif

static int fail(const std::string& msg) {
    std::fprintf(stderr, "elements_data_test FAIL: %s\n", msg.c_str());
    return 1;
}

int main() {
    std::string err;
    const tools::ElementsData d = tools::load_elements(ELEMENTS_JSON_PATH, err);
    if (!err.empty()) return fail("load: " + err);
    if (d.version.empty() || d.source.empty()) return fail("missing version/source header");
    if (d.items.size() != 118) return fail("expected 118 elements, got " + std::to_string(d.items.size()));

    std::set<int> zs;
    std::set<std::string> syms;
    for (const auto& e : d.items) {
        if (e.z < 1 || e.z > 118) return fail("z out of range: " + std::to_string(e.z));
        if (!zs.insert(e.z).second) return fail("duplicate z: " + std::to_string(e.z));
        if (e.symbol.empty()) return fail("empty symbol for z " + std::to_string(e.z));
        if (!syms.insert(e.symbol).second) return fail("duplicate symbol: " + e.symbol);
        if (e.name.empty()) return fail("empty name for " + e.symbol);
        if (!(e.mass > 0)) return fail("non-positive mass for " + e.symbol);
        if (e.category.empty()) return fail("empty category for " + e.symbol);
        if (e.period.empty()) return fail("empty period for " + e.symbol);
        if (e.block.empty()) return fail("empty block for " + e.symbol);
    }
    // Complete set 1..118.
    for (int z = 1; z <= 118; ++z)
        if (!zs.count(z)) return fail("missing z " + std::to_string(z));

    // Lookup + detail fields work and never leave a value blank.
    const tools::Element* fe = tools::element_by_z(d, 26);
    if (!fe || fe->symbol != "Fe") return fail("element_by_z(26) != Fe");
    for (const auto& kv : tools::element_fields(*fe))
        if (kv.second.empty()) return fail("blank detail value: " + kv.first);

    // Table CSV has a header plus one row per element.
    const std::string csv = tools::elements_table_csv(d);
    size_t lines = 0;
    for (char c : csv)
        if (c == '\n') ++lines;
    if (lines != 119) return fail("table csv line count " + std::to_string(lines) + " != 119");

    std::printf("elements_data_test ok\n");
    return 0;
}
