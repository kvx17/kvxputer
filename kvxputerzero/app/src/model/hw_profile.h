/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

// Which channels and tools the target device can run (platform/device_traits.h).
// Hidden entries disappear from home, search, favorites and the CLI; the rest
// keep their own runtime "no device" states (USB GPS, UART modules, cameras).

#include "../platform/device_traits.h"
#include "tool_registry.h"

#include <cstring>

namespace model {

inline bool channel_available(const char* channel_id) {
    if (!channel_id) return false;
    const auto& d = platform::kDevice;
    auto is = [&](const char* id) { return std::strcmp(channel_id, id) == 0; };
    // SPI/I2C Cap radios and readers.
    if (is("rf") || is("nrf24") || is("fm") || is("rfid") || is("nfc")) return d.has_caps_bus;
    if (is("infrared")) return d.has_ir;
    if (is("level")) return d.has_imu;
    // lora keeps Meshtastic (USB serial), usb keeps BadUSB Hunter (host side).
    return true;
}

inline bool tool_available(const ToolDesc& tool) {
    if (!channel_available(tool.channel_id)) return false;
    const auto& d = platform::kDevice;
    auto in = [&](const char* id) { return std::strcmp(tool.channel_id, id) == 0; };
    if (in("usb")) return d.has_usb_gadget || tool.id == ToolId::BadUsbHunter;
    if (in("lora")) return d.has_caps_bus || tool.id == ToolId::LoraMeshHint;
    switch (tool.id) {
        case ToolId::CapProbe:
        case ToolId::PahubScan:
        case ToolId::UnitScrollStatus:
        case ToolId::GpsWdMaster: // ESP-NOW slaves need an ESP module on the Grove/Cap port
            return d.has_caps_bus;
        case ToolId::IButtonRead:
        case ToolId::IButtonHint:
            return d.has_1wire;
        default:
            return true;
    }
}

inline std::vector<const ToolDesc*> available_tools_for_channel(const char* channel_id) {
    std::vector<const ToolDesc*> out;
    for (const auto* tool : tools_for_channel(channel_id)) {
        if (tool_available(*tool)) out.push_back(tool);
    }
    return out;
}

// One entry per tool key, taken from the first channel where the tool is available
// (e.g. kvxkeyboard HID stays reachable under BLE when the USB channel is hidden).
inline std::vector<const ToolDesc*> available_unique_tools() {
    std::vector<const ToolDesc*> out;
    for (size_t i = 0; i < kToolCount; ++i) {
        if (!tool_available(kTools[i])) continue;
        bool seen = false;
        for (const auto* t : out) {
            if (std::strcmp(t->key, kTools[i].key) == 0) {
                seen = true;
                break;
            }
        }
        if (!seen) out.push_back(&kTools[i]);
    }
    return out;
}

} // namespace model
