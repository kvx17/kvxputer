#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform {

struct BleDevice {
    std::string name;
    std::string address;
    std::string addr_type;
    int rssi{-127};
    std::string services;
    // Continuous hex, company id little-endian + payload; multiple entries joined with ';'.
    // Same layout as Cardputer ScannerAdvSnap.mfg (bytes → hex here).
    std::string mfg_hex;
    std::string tx_power;
    std::string appearance;
    std::string adv_type;     // ADV_IND / SCAN_RSP / … when the HCI report is seen
    std::string service_data; // AD 0x16 / 0x21 payloads as hex, ';'-separated
    // Raw AD structures from the advert (NimBLE getPayload() equivalent). Used to
    // match Flipper UUID16 lists the same way wall_of_flipper.cpp does.
    std::vector<uint8_t> adv_payload;
    std::vector<uint8_t> scan_rsp; // SCAN_RSP payload when it differs from adv
};

// LE scan via BlueZ discovery + HCI advert sniff (raw AD). Desktop without BlueZ
// returns a clear error. True with an empty list means nothing is nearby.
bool ble_scan_once(std::vector<BleDevice>& devices, std::string& error, int seconds = 5,
                   bool* cancel = nullptr);

bool ble_power_off(std::string& error);
bool ble_power_on(std::string& error);
// True when bluetoothctl show reports Powered: yes.
bool ble_power_is_on();
// True when at least one BlueZ device reports Connected.
bool ble_any_device_connected();

struct BleStatusResult {
    bool ok{false};
    std::string error;
    std::vector<std::string> lines;
};

// Scan briefly, find devices matching name substring and/or service UUID substring (case-insensitive),
// try connect, report name/address/rssi and connect result. Does not write GATT characteristics.
BleStatusResult ble_status_probe(const char* name_substr, const char* service_uuid_substr,
                                 int scan_seconds = 5, bool* cancel = nullptr);

} // namespace platform
