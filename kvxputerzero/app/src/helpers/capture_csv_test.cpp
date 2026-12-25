#include "capture_fmt.h"
#include "csv_util.h"
#include "wifi_scan.h"

#include <cstdio>
#include <string>
#include <vector>

static int fail(const char* m) {
    std::printf("capture_csv_test: FAIL %s\n", m);
    return 1;
}

int main() {
    const std::string seen = tools::wigle_first_seen("2026-12-25", "12:34:56 UTC");
    if (seen != "2026-12-25 12:34:56") return fail("first seen");
    if (tools::gpx_time_utc("2026-12-25", "12:34:56 UTC") != "2026-12-25T12:34:56Z") return fail("gpx time");

    if (tools::fmt_coord(-34.603722) != "-34.6037220") return fail("lat 7dp");
    if (tools::fmt_coord(-100.123456) != "-100.1234560") return fail("lon 7dp");

    const std::string row =
        tools::wigle_csv_row("aa:bb:cc:dd:ee:ff", "Bar, Cafe", "WPA2", seen, 1, 2412, -62, -34.603722,
                             -100.123456, 12.3, 8.0f, "", "WIFI", "none");
    const auto cols = tools::split_csv_line(row);
    if (cols.size() < 9) return fail("cols");
    if (cols[1] != "Bar, Cafe") return fail("ssid comma");
    if (cols[3] != seen) return fail("when");
    if (cols[7] != "-34.6037220" || cols[8] != "-100.1234560") return fail("coords");
    if (cols[6] != "-62") return fail("rssi");

    const std::string quoted =
        tools::wigle_csv_row("aa:bb:cc:dd:ee:ff", "Say \"Hi\"", "Open", seen, 1, 2412, -40, 1.0, 2.0, 0, 5, "",
                             "WIFI", "");
    const auto qcols = tools::split_csv_line(quoted);
    if (qcols.size() < 2 || qcols[1] != "Say \"Hi\"") return fail("ssid quote");

    const std::int64_t a = tools::order_from_seen("2026-12-25 12:34:56", 1);
    const std::int64_t b = tools::order_from_seen("2026-12-25 12:34:57", 1);
    if (a <= 0 || b <= a) return fail("order iso");
    if (a > 4000000000000000000LL) return fail("order overflow");
    const std::int64_t old = tools::order_from_seen("12:34:56 UTC", 99);
    if (old <= 0) return fail("order time-only");

    if (tools::ble_company_id("4c00aabb") != "76") return fail("company id");

    const char* dump =
        "BSS aa:bb:cc:dd:ee:04(on wlan0)\n"
        "\tlast seen: 9000 ms ago\n"
        "\tsignal: -71.00 dBm\n"
        "\tSSID: cafe\n";
    std::vector<platform::WifiAp> aps(1);
    aps[0].bssid = "aa:bb:cc:dd:ee:04";
    aps[0].rssi = -50;
    platform::wifi_pmf_apply_iw_dump(aps, dump);
    if (aps[0].rssi != -71) return fail("iw rssi");
    if (aps[0].last_seen_ms != 9000) return fail("iw last seen");

    std::printf("capture_csv_test ok\n");
    return 0;
}
