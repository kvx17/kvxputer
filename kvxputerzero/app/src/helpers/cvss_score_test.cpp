// Assert-based self-check for CVSS v3.1 scoring. Reference scores from the official
// CVSS v3.1 specification examples. Run by CMake target cvss_score_test (exits 0).
#include "cvss_score.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>

static double score_of(const char* vec, std::string& sev) {
    std::string sel;
    tools::cvss::parse31(vec, sel);
    return tools::cvss::base31(sel, sev);
}

static bool eq(double a, double b) { return std::fabs(a - b) < 0.001; }

int main() {
    std::string sev;

    // Log4Shell: scope changed, all high -> 10.0 Critical.
    assert(eq(score_of("CVSS:3.1/AV:N/AC:L/PR:N/UI:N/S:C/C:H/I:H/A:H", sev), 10.0));
    assert(sev == "Critical");

    // Classic network RCE, confidentiality only -> 7.5 High.
    assert(eq(score_of("CVSS:3.1/AV:N/AC:L/PR:N/UI:N/S:U/C:H/I:N/A:N", sev), 7.5));
    assert(sev == "High");

    // Local priv-esc, all high -> 7.8 High.
    assert(eq(score_of("CVSS:3.1/AV:L/AC:L/PR:L/UI:N/S:U/C:H/I:H/A:H", sev), 7.8));
    assert(sev == "High");

    // No impact -> 0.0 None.
    assert(eq(score_of("CVSS:3.1/AV:N/AC:L/PR:N/UI:N/S:U/C:N/I:N/A:N", sev), 0.0));
    assert(sev == "None");

    // parse round-trips: a valid vector rebuilds to itself.
    std::string sel;
    assert(tools::cvss::parse31("CVSS:3.1/AV:N/AC:L/PR:N/UI:N/S:C/C:H/I:H/A:H", sel));
    assert(tools::cvss::vector31(sel) == "CVSS:3.1/AV:N/AC:L/PR:N/UI:N/S:C/C:H/I:H/A:H");

    // Missing metric -> parse reports false but still yields a usable default selection.
    assert(!tools::cvss::parse31("CVSS:3.1/AV:N", sel));
    assert(sel.size() == tools::cvss::metrics31().size());

    std::printf("cvss_score_test ok\n");
    return 0;
}
