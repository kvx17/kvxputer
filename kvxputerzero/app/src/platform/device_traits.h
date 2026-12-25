/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

// Hardware the target device has, selected at build time (CMake KVX_DEVICE).
// Core code asks these traits instead of testing the device macro, so adding a
// device means adding one table here.

#ifndef KVX_DEVICE_HACKBERRY_CM5
#define KVX_DEVICE_HACKBERRY_CM5 0
#endif

namespace platform {

enum class BatterySource {
    PowerSupplySysfs, // /sys/class/power_supply (bq27220 on the Cardputer Zero)
    Max17048I2c,      // MAX17048 fuel gauge read over /dev/i2c-* (HackberryPi CM5)
};

struct DeviceTraits {
    const char* name;            // shown in About / logs
    const char* short_name;      // used in user-facing strings ("runs on the ...")
    bool has_caps_bus;           // SPI/I2C Cap modules + Grove port (CC1101, NRF24, SX1262, ...)
    bool has_cap_power_rails;    // sysfs-led switched rails for Caps / GPS
    bool has_ir;                 // onboard IR TX/RX (LIRC)
    bool has_imu;                // onboard IMU (Level, motion)
    bool has_1wire;              // iButton 1-Wire pin
    bool has_usb_gadget;         // USB device-mode port (HID / mass storage / floppy)
    bool has_status_leds;        // sysfs LEDs driven by the app
    bool has_hw_keypad_evdev;    // keys come from an evdev keypad, not the SDL host window
    bool has_touch;              // touchscreen
    bool audio_via_pulse;        // play through PipeWire/Pulse (pacat), not raw ALSA
    bool has_gpu_mem_power_mode; // AI "Power mode" trades gpu_mem for model RAM (512 MB boards)
    BatterySource battery_source;
    int llama_threads;           // llama-server -t (0 = all cores)
    int llama_ctx;               // llama-server -c
};

#if KVX_DEVICE_HACKBERRY_CM5
inline constexpr DeviceTraits kDevice{
    .name = "HackberryPi CM5",
    .short_name = "Hackberry",
    .has_caps_bus = false,
    .has_cap_power_rails = false,
    .has_ir = false,
    .has_imu = false,
    .has_1wire = false,
    .has_usb_gadget = false,
    .has_status_leds = false,
    .has_hw_keypad_evdev = false,
    .has_touch = true,
    .audio_via_pulse = true, // PipeWire; the speakers are a Bluetooth sink
    .has_gpu_mem_power_mode = false,
    .battery_source = BatterySource::Max17048I2c,
    .llama_threads = 0,
    .llama_ctx = 4096,
};
#else
inline constexpr DeviceTraits kDevice{
    .name = "Cardputer Zero",
    .short_name = "Cardputer",
    .has_caps_bus = true,
    .has_cap_power_rails = true,
    .has_ir = true,
    .has_imu = true,
    .has_1wire = true,
    .has_usb_gadget = true,
    .has_status_leds = true,
    .has_hw_keypad_evdev = true,
    .has_touch = false,
    .audio_via_pulse = false, // Ghost OS is detected at runtime (audio.h)
    .has_gpu_mem_power_mode = true,
    .battery_source = BatterySource::PowerSupplySysfs,
    .llama_threads = 4,
    .llama_ctx = 2048,
};
#endif

} // namespace platform
