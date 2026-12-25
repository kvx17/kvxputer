#include "wifi_scan.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using platform::WifiAp;
using platform::WifiPmf;

static int fail(const char* m) {
    std::printf("wifi_pmf_test: FAIL %s\n", m);
    return 1;
}

int main() {
    if (platform::wifi_pmf_from_rsn(nullptr, 0) != WifiPmf::Unknown) return fail("empty");
    if (platform::wifi_pmf_from_caps(0x0040) != WifiPmf::Required) return fail("mfpr only");
    if (std::strcmp(platform::wifi_pmf_label(WifiPmf::None), "none") != 0) return fail("label");

    // WPA2-PSK, capabilities 0x000c at the end of the IE. Neither MFP bit.
    const uint8_t wpa2[] = {0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04,
                            0x01, 0x00, 0x00, 0x0f, 0xac, 0x02, 0x0c, 0x00};
    if (platform::wifi_pmf_from_rsn(wpa2, sizeof(wpa2)) != WifiPmf::None) return fail("wpa2 none");

    // Same IE with MFPC (0x008c).
    uint8_t optional[sizeof(wpa2)];
    std::memcpy(optional, wpa2, sizeof(wpa2));
    optional[sizeof(wpa2) - 2] = 0x8c;
    if (platform::wifi_pmf_from_rsn(optional, sizeof(optional)) != WifiPmf::Optional) return fail("mfpc");

    // WPA3-SAE, MFPR+MFPC (0x00cc), then PMKID count and a group management cipher.
    // The last two bytes are the cipher OUI, not the capabilities.
    const uint8_t wpa3[] = {0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04,
                            0x01, 0x00, 0x00, 0x0f, 0xac, 0x08, 0xcc, 0x00, 0x00, 0x00, 0x00, 0x0f, 0xac, 0x06};
    if (platform::wifi_pmf_from_rsn(wpa3, sizeof(wpa3)) != WifiPmf::Required) return fail("wpa3 tail");

    // Capabilities field omitted: both bits unset.
    const uint8_t no_caps[] = {0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00, 0x0f,
                               0xac, 0x04, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x02};
    if (platform::wifi_pmf_from_rsn(no_caps, sizeof(no_caps)) != WifiPmf::None) return fail("no caps");

    const char* dump =
        "BSS aa:bb:cc:dd:ee:01(on wlan0)\n"
        "\tSSID: cafe\n"
        "BSS aa:bb:cc:dd:ee:02(on wlan0)\n"
        "\tRSN:\t * Version: 1\n"
        "\t\t * Group cipher: CCMP\n"
        "\t\t * Capabilities: 16-PTKSA-RC 1-GTKSA-RC (0x000c)\n"
        "BSS aa:bb:cc:dd:ee:03(on wlan0)\n"
        "\tRSN:\t * Version: 1\n"
        "\t\t * Capabilities: 1-PTKSA-RC 1-GTKSA-RC MFP-capable MFP-required (0x00cc)\n"
        "\t\t * Group mgmt cipher suite: AES-128-CMAC\n"
        "\tWPA:\t * Version: 1\n"
        "\t\t * Capabilities: (0x000c)\n"
        "BSS aa:bb:cc:dd:ee:04(on wlan0)\n"
        "\tRSN:\t * Version: 1\n"
        "\t\t * Capabilities: MFP-capable (0x008c)\n"
        "\tlast seen: 120 ms ago\n"
        "\tsignal: -62.00 dBm\n";

    std::vector<WifiAp> aps(5);
    aps[0].bssid = "AA:BB:CC:DD:EE:01";
    aps[1].bssid = "aa:bb:cc:dd:ee:02";
    aps[2].bssid = "AA:BB:CC:DD:EE:03";
    aps[3].bssid = "aa:bb:cc:dd:ee:04";
    aps[4].bssid = "aa:bb:cc:dd:ee:99";
    platform::wifi_pmf_apply_iw_dump(aps, dump);
    if (aps[0].pmf != WifiPmf::None) return fail("open");
    if (aps[1].pmf != WifiPmf::None) return fail("rsn clear");
    if (aps[2].pmf != WifiPmf::Required) return fail("wpa override");
    if (aps[3].pmf != WifiPmf::Optional) return fail("optional dump");
    if (aps[4].pmf != WifiPmf::Unknown) return fail("missing bss");
    if (aps[3].rssi != -62) return fail("signal dbm");
    if (aps[3].last_seen_ms != 120) return fail("last seen");

    std::printf("wifi_pmf_test ok\n");
    return 0;
}
