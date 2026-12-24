#include "cvss_score.h"

#include "i18n.h"

#include <algorithm>
#include <cmath>

namespace tools::cvss {
namespace {

const std::vector<Metric> kMetrics = {
    {"AV", "Attack Vector", {{'N', NC_("CVSS", "Network")}, {'A', NC_("CVSS", "Adjacent")}, {'L', NC_("CVSS", "Local")}, {'P', NC_("CVSS", "Physical")}}},
    {"AC", "Attack Complexity", {{'L', NC_("CVSS", "Low")}, {'H', NC_("CVSS", "High")}}},
    {"PR", "Privileges Req.", {{'N', NC_("CVSS", "None")}, {'L', NC_("CVSS", "Low")}, {'H', NC_("CVSS", "High")}}},
    {"UI", "User Interaction", {{'N', NC_("CVSS", "None")}, {'R', NC_("CVSS", "Required")}}},
    {"S", "Scope", {{'U', NC_("CVSS", "Unchanged")}, {'C', NC_("CVSS", "Changed")}}},
    {"C", "Confidentiality", {{'N', NC_("CVSS", "None")}, {'L', NC_("CVSS", "Low")}, {'H', NC_("CVSS", "High")}}},
    {"I", "Integrity", {{'N', NC_("CVSS", "None")}, {'L', NC_("CVSS", "Low")}, {'H', NC_("CVSS", "High")}}},
    {"A", "Availability", {{'N', NC_("CVSS", "None")}, {'L', NC_("CVSS", "Low")}, {'H', NC_("CVSS", "High")}}},
};

double cia(char v) { return v == 'H' ? 0.56 : v == 'L' ? 0.22 : 0.0; }

// Official CVSS v3.1 Roundup: ceil to one decimal with exact integer arithmetic.
double roundup(double x) {
    long long i = std::llround(x * 100000.0);
    if (i % 10000 == 0) return i / 100000.0;
    return (std::floor(i / 10000.0) + 1.0) / 10.0;
}

} // namespace

const std::vector<Metric>& metrics31() { return kMetrics; }

std::string default_sel31() {
    std::string sel;
    for (const auto& m : kMetrics) sel += m.opts.front().id;
    return sel;
}

double base31(const std::string& sel, std::string& severity) {
    severity = "None";
    if (sel.size() < kMetrics.size()) return 0.0;
    const char AV = sel[0], AC = sel[1], PR = sel[2], UI = sel[3], S = sel[4], C = sel[5], I = sel[6],
               A = sel[7];
    const bool changed = S == 'C';
    const double av = AV == 'N' ? 0.85 : AV == 'A' ? 0.62 : AV == 'L' ? 0.55 : 0.20;
    const double ac = AC == 'L' ? 0.77 : 0.44;
    const double pr = PR == 'N' ? 0.85 : PR == 'L' ? (changed ? 0.68 : 0.62) : (changed ? 0.50 : 0.27);
    const double ui = UI == 'N' ? 0.85 : 0.62;

    const double iss = 1.0 - (1 - cia(C)) * (1 - cia(I)) * (1 - cia(A));
    const double impact =
        changed ? 7.52 * (iss - 0.029) - 3.25 * std::pow(iss - 0.02, 15.0) : 6.42 * iss;
    const double expl = 8.22 * av * ac * pr * ui;

    double base = 0.0;
    if (impact > 0.0) {
        const double s = changed ? 1.08 * (impact + expl) : (impact + expl);
        base = roundup(std::min(s, 10.0));
    }
    severity = base == 0.0 ? "None" : base < 4.0 ? "Low" : base < 7.0 ? "Medium" : base < 9.0 ? "High"
                                                                                              : "Critical";
    return base;
}

std::string vector31(const std::string& sel) {
    std::string out = "CVSS:3.1";
    for (size_t i = 0; i < kMetrics.size(); ++i) {
        out += '/';
        out += kMetrics[i].id;
        out += ':';
        out += (i < sel.size()) ? sel[i] : kMetrics[i].opts.front().id;
    }
    return out;
}

bool parse31(const std::string& vec, std::string& sel) {
    sel = default_sel31();
    bool all = true;
    for (size_t i = 0; i < kMetrics.size(); ++i) {
        const Metric& m = kMetrics[i];
        // Match "/<ID>:" or a leading "<ID>:" so "S" does not match inside "CVSS" or "AS".
        const std::string key = std::string("/") + m.id + ":";
        size_t p = vec.find(key);
        size_t at = std::string::npos;
        if (p != std::string::npos) at = p + key.size();
        else if (vec.rfind(std::string(m.id) + ":", 0) == 0) at = std::string(m.id).size() + 1;
        if (at == std::string::npos || at >= vec.size()) { all = false; continue; }
        const char v = vec[at];
        if (std::any_of(m.opts.begin(), m.opts.end(), [v](const Option& o) { return o.id == v; }))
            sel[i] = v;
        else
            all = false;
    }
    return all;
}

} // namespace tools::cvss
