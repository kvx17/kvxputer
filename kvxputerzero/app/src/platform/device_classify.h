// Best-effort device-type identification for Recon / wardriving.
// Guesses what a scanned radio belongs to (router, phone, AirTag, Flipper, Tile,
// SmartTag, headphones, …) from the MAC vendor (OUI), BLE manufacturer data,
// advertised service UUIDs, appearance and name. Heuristic, never authoritative;
// every result carries a rough confidence so the UI can show how sure it is.

#pragma once

#include "ble_scan.h"
#include "wifi_scan.h"

#include <string>

namespace platform {

struct DeviceTag {
    std::string tag;       // short UPPERCASE badge for a table cell (e.g. "AIRTAG")
    std::string label;     // human description (e.g. "Apple Find My / AirTag")
    std::string vendor;    // OUI vendor name when known
    int confidence{0};     // 0..100, rough
};

// "DRONE" = broadcasts Remote ID; "DRONE?" = only the maker (OUI) suggests a drone.
inline bool is_drone(const DeviceTag& t) { return t.tag.rfind("DRONE", 0) == 0; }

// Classify a Wi-Fi access point (router / hotspot / printer / cast / …).
DeviceTag classify_wifi(const WifiAp& ap);

// Classify a BLE device from its advert (mfg data, service UUIDs, name, OUI).
DeviceTag classify_ble(const BleDevice& dev);

} // namespace platform
