#pragma once

#include "i18n.h"

#include <cstddef>
#include <cstdint>

namespace model {

enum class ChannelKind {
    ToolsFill,      // has Wave 1 tools (+ leftovers)
    ConfigFill,     // theme colors
    MultimediaFill, // multimedia apps (Audio Bypass, players, camera, gallery)
    AiFill,         // local AI (Code, Chat, Vision, Models, Settings) + remote LLM Chat
    ClockFill,      // live clock face (+ Timer submenu)
    ChargeFill,     // charge / battery face
    CameraFill,     // live camera preview
    GalleryFill,    // Pictures browser
    ChannelFill,    // tool_registry menu for this channel id
    DiscoveryFill,  // discovery tools (BLE scan, walls, spectrum, wardrive)
    LevelFill,      // bubble level / compass instrument (opens Level directly)
    WeatherFill,    // Open-Meteo weather app (opens Weather directly)
    PdaFill,        // PDA organizer app (opens the PDA hub directly)
    ComingSoon,     // later wave
    UseStock,       // OS already covers
};

struct ChannelDesc {
    const char* id;
    const char* label;
    ChannelKind kind;
    const char* placeholder; // short message for UseStock / ComingSoon
};

inline constexpr ChannelDesc kChannels[] = {
    {"wifi", N_("WiFi"), ChannelKind::ChannelFill, nullptr},
    {"discovery", N_("Discovery"), ChannelKind::DiscoveryFill, nullptr},
    {"netops", N_("NetOps"), ChannelKind::ChannelFill, nullptr},
    {"ble", N_("BLE"), ChannelKind::ChannelFill, nullptr},
    {"rf", N_("RF"), ChannelKind::ChannelFill, nullptr},
    {"nrf24", N_("NRF24"), ChannelKind::ChannelFill, nullptr},
    {"lora", N_("LoRa"), ChannelKind::ChannelFill, nullptr},
    {"fm", N_("FM"), ChannelKind::ChannelFill, nullptr},
    {"infrared", N_("Infrared"), ChannelKind::ChannelFill, nullptr},
    {"ethernet", N_("Ethernet"), ChannelKind::ChannelFill, nullptr},
    {"usb", N_("USB"), ChannelKind::ChannelFill, nullptr},
    {"gps", N_("GPS"), ChannelKind::ChannelFill, N_("Live wardrive needs the GPS cap.")},
    {"rfid", N_("RFID"), ChannelKind::ChannelFill, nullptr},
    {"uhf", N_("UHF-RFID"), ChannelKind::ChannelFill, nullptr},
    {"nfc", N_("NFC"), ChannelKind::ChannelFill, nullptr},
    {"files", N_("Files"), ChannelKind::ChannelFill, nullptr},
    {"camera", N_("Camera"), ChannelKind::CameraFill, nullptr},
    {"gallery", N_("Gallery"), ChannelKind::GalleryFill, nullptr},
    {"scripts", N_("Scripts"), ChannelKind::ChannelFill, nullptr},
    {"pcconnect", N_("PC Connect"), ChannelKind::ChannelFill, nullptr},
    {"clock", N_("Clock"), ChannelKind::ClockFill, nullptr},
    {"charge", N_("Charge"), ChannelKind::ChargeFill, nullptr},
    {"level", N_("Level"), ChannelKind::LevelFill, nullptr},
    {"weather", N_("Weather"), ChannelKind::WeatherFill, nullptr},
    {"pda", N_("PDA"), ChannelKind::PdaFill, nullptr},
    {"multimedia", N_("Multimedia"), ChannelKind::MultimediaFill, nullptr},
    {"ai", N_("AI"), ChannelKind::AiFill, nullptr},
    {"others", N_("Tools"), ChannelKind::ToolsFill, nullptr},
    {"modules", N_("Modules"), ChannelKind::ChannelFill, nullptr},
    {"config", N_("Config"), ChannelKind::ConfigFill, nullptr},
};

inline constexpr size_t kChannelCount = sizeof(kChannels) / sizeof(kChannels[0]);

// Exact RGB565-derived swatches (kvxputer DEFAULT_PRICOLOR / DEFAULT_SECCOLOR / KVX_DEFAULT_BGCOLOR):
// 0x9818 -> R=0x13<<3=0x98, G=0x00<<2=0x00, B=0x18<<3=0xC0 -> 0x9800C0
// 0x07E0 -> R=0, G=0x3F<<2=0xFC, B=0 -> 0x00FC00
// 0x0000 -> black
inline constexpr uint32_t kPriFrom565 = 0x9800C0; // purple (picker swatch)
inline constexpr uint32_t kSecFrom565 = 0x00FC00; // green accent default
inline constexpr uint32_t kBgDefault  = 0x000000; // black background default
// Main UI color default for kvxputerzero (user-editable; Reset colors restores this).
inline constexpr uint32_t kPriDefault = 0xFFFFFF;

} // namespace model
