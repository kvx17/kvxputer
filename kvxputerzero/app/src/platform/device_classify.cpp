#include "device_classify.h"

#include "i18n.h"
#include "oui_lib.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace platform {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool has(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }

std::string vendor_of(const std::string& mac) {
    if (mac.empty()) return {};
    tools::oui::ensure_loaded();
    const auto m = tools::oui::lookup(mac);
    return m.found ? m.vendor : std::string();
}

// First ';'-separated manufacturer entry whose little-endian company id matches
// `company4` (e.g. "4c00" = Apple). Entries are lowercase hex as ble_scan stores them.
std::string mfg_entry(const std::string& mfg_hex, const char* company4) {
    std::stringstream ss(mfg_hex);
    std::string entry;
    while (std::getline(ss, entry, ';')) {
        if (entry.rfind(company4, 0) == 0) return entry;
    }
    return {};
}

// Lowercase vendor of a drone maker. DJI's Osmo / Ronin blocks are camera gear.
bool drone_vendor(const std::string& ven) {
    if (has(ven, "osmo") || has(ven, "ronin")) return false;
    // "autel " keeps out Autelan / Autelis.
    for (const char* v : {"sz dji", "dji ", "parrot", "autel ", "skydio", "yuneec"}) {
        if (ven.rfind(v, 0) == 0) return true;
    }
    return false;
}

} // namespace

DeviceTag classify_wifi(const WifiAp& ap) {
    DeviceTag out;
    out.vendor = vendor_of(ap.bssid);
    const std::string ssid = lower(ap.ssid);
    const std::string ven = lower(out.vendor);

    if (drone_vendor(ven)) {
        out.tag = "DRONE?";
        out.label = N_("Possible drone / controller");
        out.confidence = 60;
        return out;
    }

    // Phone / personal hotspots.
    if (has(ssid, "iphone")) {
        out.tag = "PHONE";
        out.label = N_("iPhone hotspot");
        out.confidence = 75;
        return out;
    }
    if (has(ssid, "androidap") || has(ssid, "android ") || has(ssid, "galaxy") || has(ssid, "pixel") ||
        has(ssid, "'s phone")) {
        out.tag = "PHONE";
        out.label = N_("Phone hotspot");
        out.confidence = 65;
        return out;
    }
    // Printers / casts / media.
    if (ssid.rfind("direct-", 0) == 0 || has(ssid, "hp-print") || has(ssid, "epson") || has(ssid, "canon")) {
        out.tag = "PRINTER";
        out.label = N_("Printer / Wi-Fi Direct");
        out.confidence = 60;
        return out;
    }
    if (has(ssid, "chromecast") || has(ssid, "google home") || has(ssid, "roku") || has(ssid, "firetv") ||
        has(ssid, "[tv]") || has(ssid, "samsung tv")) {
        out.tag = "CAST";
        out.label = N_("TV / media caster");
        out.confidence = 60;
        return out;
    }
    if (has(ssid, "sonos")) {
        out.tag = "SPEAKER";
        out.label = N_("Sonos speaker");
        out.confidence = 70;
        return out;
    }
    // Vendor hints for infrastructure gear.
    if (has(ven, "ubiquiti") || has(ven, "netgear") || has(ven, "tp-link") || has(ven, "d-link") ||
        has(ven, "cisco") || has(ven, "aruba") || has(ven, "ruckus") || has(ven, "mikrotik") ||
        has(ven, "asustek") || has(ven, "asus") || has(ven, "zyxel") || has(ven, "linksys") ||
        has(ven, "huawei") || has(ven, "arris") || has(ven, "technicolor") || has(ven, "sagemcom")) {
        out.tag = "ROUTER";
        out.label = out.vendor.empty() ? N_("Router / AP") : (out.vendor + " router/AP");
        out.confidence = 70;
        return out;
    }
    out.tag = "AP";
    out.label = out.vendor.empty() ? N_("Wi-Fi access point") : (out.vendor + " AP");
    out.confidence = 40;
    return out;
}

DeviceTag classify_ble(const BleDevice& dev) {
    DeviceTag out;
    out.vendor = vendor_of(dev.address);
    const std::string name = lower(dev.name);
    const std::string mfg = lower(dev.mfg_hex);
    const std::string svc = upper(dev.services);
    const std::string ven = lower(out.vendor);

    auto done = [&](const char* tag, const std::string& label, int conf) {
        out.tag = tag;
        out.label = label;
        out.confidence = conf;
        return out;
    };

    // Remote ID (ASTM F3411 / OpenDroneID): full UUID, so a 128-bit UUID that merely contains FFFA can't match.
    if (has(svc, "0000FFFA-0000-1000-8000-00805F9B34FB")) return done("DRONE", N_("Drone (Remote ID)"), 95);
    if (drone_vendor(ven)) return done("DRONE?", N_("Possible drone / controller"), 60);

    // Flipper Zero advertises its name as "Flipper <name>".
    if (name.rfind("flipper", 0) == 0) return done("FLIPPER", "Flipper Zero", 95);

    // Apple manufacturer data (company 0x004C -> little-endian "4c00").
    const std::string apple = mfg_entry(mfg, "4c00");
    if (!apple.empty()) {
        const std::string type = apple.size() >= 6 ? apple.substr(4, 2) : "";
        if (type == "12") return done("AIRTAG", "Apple Find My / AirTag", 85);
        if (type == "07") return done("AIRPODS", "AirPods / Beats", 80);
        if (type == "02") return done("IBEACON", "iBeacon", 80);
        if (type == "10" || type == "0f" || type == "09" || type == "0c" || type == "05")
            return done("APPLE", N_("Apple device (iPhone/iPad/Mac)"), 70);
        return done("APPLE", "Apple device", 55);
    }

    // Samsung (company 0x0075) + SmartTag service UUIDs (0xFD5A/0xFD59/0xFD5B).
    if (has(svc, "FD5A") || has(svc, "FD59") || has(svc, "FD5B"))
        return done("SMARTTAG", "Samsung SmartTag", 80);
    if (!mfg_entry(mfg, "7500").empty()) return done("SAMSUNG", "Samsung device", 55);

    // Trackers / beacons by service UUID.
    if (has(svc, "FEED")) return done("TILE", N_("Tile tracker"), 85);
    if (has(svc, "FE2C") || has(svc, "FCF1")) return done("GOOGLE", "Google Fast Pair device", 70);
    if (has(svc, "FEAA")) return done("BEACON", N_("Eddystone beacon"), 75);
    if (has(svc, "FD6F")) return done("EXPOSURE", N_("Contact-tracing beacon"), 70);

    // Microsoft Swift Pair (company 0x0006).
    if (!mfg_entry(mfg, "0600").empty()) return done("PC", "Windows / Microsoft device", 60);

    // Appearance category (top bits of the 16-bit appearance value).
    if (!dev.appearance.empty()) {
        const int app = std::atoi(dev.appearance.c_str());
        switch (app >> 6) {
        case 1: return done("PHONE", N_("Phone"), 60);
        case 2: return done("PC", N_("Computer"), 55);
        case 3: return done("WATCH", N_("Watch"), 60);
        default: break;
        }
    }

    // Fall back to the OUI vendor of the BLE address.
    if (has(ven, "apple")) return done("APPLE", "Apple device", 50);
    if (has(ven, "samsung")) return done("SAMSUNG", "Samsung device", 50);
    if (has(ven, "google")) return done("GOOGLE", "Google device", 50);
    if (has(ven, "microsoft")) return done("PC", "Microsoft device", 50);
    if (has(ven, "garmin") || has(ven, "fitbit") || has(ven, "polar") || has(ven, "whoop"))
        return done("WATCH", out.vendor + " wearable", 60);
    if (has(ven, "bose") || has(ven, "sony") || has(ven, "jbl") || has(ven, "sennheiser") ||
        has(ven, "harman"))
        return done("AUDIO", out.vendor + " audio", 55);
    if (has(ven, "amazon")) return done("SPEAKER", "Amazon Echo", 55);
    if (has(ven, "espressif")) return done("DIY", N_("ESP32 / DIY board"), 50);

    out.tag = "BLE";
    out.label = out.vendor.empty() ? "BLE device" : (out.vendor + " device");
    out.confidence = out.vendor.empty() ? 10 : 30;
    return out;
}

} // namespace platform
