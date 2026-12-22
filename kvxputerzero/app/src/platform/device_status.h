/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>

namespace platform {

struct DeviceStatus {
    bool wifi_present{false};
    bool wifi_connected{false};
    int32_t wifi_strength_percent{-1};
    bool ethernet_present{false};
    bool ethernet_connected{false};
    bool battery_present{false};
    bool battery_charging{false};
    int32_t battery_percent{-1};

    // Cap on GPIO header (circuitry icon). Grove accessory (plugs icon).
    bool cap_present{false};
    bool grove_present{false};

    // System meters (0–100). -1 = unavailable.
    int32_t cpu_percent{-1};
    int32_t mem_percent{-1};
    int32_t disk_percent{-1};
};

DeviceStatus read_device_status();

} // namespace platform
