// Drone ID self-check: raw advert -> parsed services -> badge.
#include "../platform/ble_scan.cpp" // parse_payload_into() is file-local

#include "device_classify.h"
#include "oui_lib.h"

#include <cstdio>

namespace {

int g_failed = 0;

void expect(const char* what, const platform::DeviceTag& got, const std::string& tag) {
    if (got.tag == tag) return;
    std::fprintf(stderr, "FAIL: %s: got %s, want %s\n", what, got.tag.c_str(), tag.c_str());
    ++g_failed;
}

platform::DeviceTag ble(std::vector<uint8_t> payload, const char* mac = "02:00:00:00:00:01") {
    platform::BleDevice d;
    d.address = mac;
    d.adv_payload = std::move(payload);
    platform::parse_payload_into(d);
    return platform::classify_ble(d);
}

platform::DeviceTag wifi(const char* mac) {
    platform::WifiAp ap;
    ap.bssid = mac;
    return platform::classify_wifi(ap);
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 2) tools::oui::set_table_path(argv[1]);
    if (!tools::oui::ensure_loaded()) {
        std::fprintf(stderr, "FAIL: could not load oui_table.bin\n");
        return 1;
    }

    // Remote ID over BT4: service data FFFA, app code 0x0D, counter, 25-byte message.
    std::vector<uint8_t> odid = {0x1e, 0x16, 0xfa, 0xff, 0x0d, 0x01, 0x02};
    odid.resize(31, 0x41);
    expect("Remote ID advert", ble(odid), "DRONE");
    odid.resize(20);
    expect("truncated Remote ID advert", ble(odid), "BLE");

    expect("Apple phone", ble({0x05, 0xff, 0x4c, 0x00, 0x10, 0x00}), "APPLE");
    expect("empty advert", ble({}), "BLE");

    platform::BleDevice lookalike;
    lookalike.address = "02:00:00:00:00:01";
    lookalike.services = "12345678-fffa-4abc-8def-001122334455";
    expect("128-bit UUID containing fffa", platform::classify_ble(lookalike), "BLE");

    expect("DJI BLE", ble({}, "60:60:1F:00:00:01"), "DRONE?");
    expect("DJI Wi-Fi", wifi("60:60:1F:00:00:01"), "DRONE?");
    expect("Autel Wi-Fi", wifi("EC:5B:CD:E0:00:01"), "DRONE?");
    expect("DJI Osmo camera", wifi("20:1F:55:00:00:01"), "AP");
    expect("Autelan router", wifi("00:1F:64:00:00:01"), "AP");
    expect("Nautel", wifi("00:50:C2:59:70:01"), "AP");

    if (g_failed) return 1;
    std::printf("drone_classify_test: ok\n");
    return 0;
}
