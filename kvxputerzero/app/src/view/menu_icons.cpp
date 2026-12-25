#include "menu_icons.h"
#include "ui_profile.h"

#include "i18n.h"
#include "ui_const.h"

#include "lvgl.h"

#include <cstring>

namespace view {
namespace {

const char* page_icon(const std::string& id) {
    if (id == "page:codec") return ICON_MENU_CODEC;
    if (id == "page:engcalc") return ICON_PDA_CALC;
    if (id == "page:passgen") return ICON_MENU_PASSGEN;
    if (id == "page:totp") return ICON_MENU_TOTP;
    if (id == "page:combo") return ICON_MENU_COMBO;
    if (id == "page:qr") return ICON_MENU_QR;
    if (id == "page:barcode") return ICON_MENU_BARCODE;
    if (id == "page:pda") return ICON_MENU_PDA;
    if (id == "page:timer") return ICON_MENU_TIMER;
    if (id == "page:world_clock") return ICON_PDA_WORLD;
    if (id == "page:matrix") return ICON_CH_SCRIPTS;
    if (id == "page:counter") return ICON_MENU_COMBO;
    if (id == "page:flashlight") return ICON_FLASHLIGHT;
    if (id == "page:keys") return ICON_CH_TOOLS;
    if (id == "page:qr_scan") return ICON_MENU_QR;
    if (id == "page:level") return ICON_COMPASS;
    if (id == "page:motion") return ICON_CH_TOOLS;
    if (id == "page:system") return ICON_LINUX_LOGO;
    if (id == "page:chronometer") return ICON_MENU_TIMER;
    if (id == "page:metronome") return ICON_METRONOME;
    if (id == "page:audio_analyzer") return ICON_MIC_STAGE;
    if (id == "page:guitar") return ICON_CH_MULTIMEDIA;
    if (id == "page:audio_bypass") return ICON_CH_MULTIMEDIA;
    if (id == "page:ai_code") return ICON_CH_SCRIPTS;
    if (id == "page:ai_chat") return ICON_CHATS;
    if (id == "page:ai_vision") return ICON_CH_CAMERA;
    if (id == "page:ai_models") return ICON_DATABASE;
    if (id == "page:ai_settings") return ICON_CH_CONFIG;
    if (id == "page:color_main") return ICON_MENU_MAIN_CLR;
    if (id == "page:color_accent") return ICON_MENU_ACCENT;
    if (id == "page:color_bg") return ICON_MENU_BG;
    if (id == "page:brightness") return ICON_SUN_BRIGHT;
    if (id == "page:dim") return ICON_MOON;
    if (id == "page:sound") return ICON_SPEAKER;
    if (id == "page:power") return ICON_BAT_CHARGING;
    if (id == "page:language") return ICON_GLOBE;
    if (id == "page:about") return ICON_MENU_ABOUT;
    if (id == "page:shortcuts") return ICON_OPTION;
    if (id == "page:home_layout") return ICON_CH_TOOLS;
    return ICON_CH_TOOLS;
}

} // namespace

const char* channel_icon(const char* id) {
    if (!id) return ICON_CH_TOOLS;
    if (std::strcmp(id, "wifi") == 0) return ICON_CH_WIFI;
    if (std::strcmp(id, "discovery") == 0) return ICON_CH_DISCOVERY;
    if (std::strcmp(id, "netops") == 0) return ICON_CH_NETOPS;
    if (std::strcmp(id, "ble") == 0) return ICON_CH_BLE;
    if (std::strcmp(id, "rf") == 0) return ICON_CH_RF;
    if (std::strcmp(id, "nrf24") == 0) return ICON_CH_NRF24;
    if (std::strcmp(id, "lora") == 0) return ICON_CH_LORA;
    if (std::strcmp(id, "fm") == 0) return ICON_CH_FM;
    if (std::strcmp(id, "infrared") == 0) return ICON_CH_IR;
    if (std::strcmp(id, "ethernet") == 0) return ICON_CH_ETH;
    if (std::strcmp(id, "usb") == 0) return ICON_CH_USB;
    if (std::strcmp(id, "gps") == 0) return ICON_CH_GPS;
    if (std::strcmp(id, "rfid") == 0) return ICON_CH_RFID;
    if (std::strcmp(id, "uhf") == 0) return ICON_CH_RFID;
    if (std::strcmp(id, "nfc") == 0) return ICON_CH_NFC;
    if (std::strcmp(id, "files") == 0) return ICON_CH_FILES;
    if (std::strcmp(id, "camera") == 0) return ICON_CH_CAMERA;
    if (std::strcmp(id, "multimedia") == 0) return ICON_CH_MULTIMEDIA;
    if (std::strcmp(id, "ai") == 0) return ICON_CH_AI;
    if (std::strcmp(id, "gallery") == 0) return ICON_CH_GALLERY;
    if (std::strcmp(id, "scripts") == 0) return ICON_CH_SCRIPTS;
    if (std::strcmp(id, "pcconnect") == 0) return ICON_DESKTOP_TOWER;
    if (std::strcmp(id, "clock") == 0) return ICON_WATCH;
    if (std::strcmp(id, "charge") == 0) return ICON_PLUG_CHARGING;
    if (std::strcmp(id, "level") == 0) return ICON_COMPASS;
    if (std::strcmp(id, "weather") == 0) return ICON_THERMOMETER;
    if (std::strcmp(id, "pda") == 0) return ICON_CH_PDA;
    if (std::strcmp(id, "others") == 0) return ICON_CH_TOOLS;
    if (std::strcmp(id, "modules") == 0) return ICON_CH_MODULES;
    if (std::strcmp(id, "config") == 0) return ICON_CH_CONFIG;
    return ICON_CH_TOOLS;
}

const char* tool_icon(model::ToolId id) {
    switch (id) {
    case model::ToolId::Calculator:
        return ICON_PDA_CALC;
    case model::ToolId::Dictionary:
        return ICON_MENU_DICT;
    case model::ToolId::MediaPlayer:
        return ICON_PLAY;
    case model::ToolId::FmBroadcast:
    case model::ToolId::WorldRadio:
    case model::ToolId::FmSpectrum:
        return ICON_CH_FM;
    case model::ToolId::FmStop:
        return ICON_STOP;
    case model::ToolId::Dtmf:
        return ICON_NUMPAD;
    case model::ToolId::Morse:
        return ICON_CHATS;
    case model::ToolId::TextToSam:
        return ICON_USER_SOUND;
    case model::ToolId::Microphone:
        return ICON_MIC_STAGE;
    case model::ToolId::RfSpectrum:
        return ICON_CH_NRF24;
    case model::ToolId::Nrf24Spectrum:
        return ICON_RSS;
    case model::ToolId::Mqtt:
        return ICON_RSS_SIMPLE;
    case model::ToolId::NetToolkit:
    case model::ToolId::WireGuard:
        return ICON_CH_NETOPS;
    case model::ToolId::LlmChat:
    case model::ToolId::UartLlm:
    case model::ToolId::UartShell:
    case model::ToolId::SshHint:
    case model::ToolId::ScriptsRunner:
    case model::ToolId::PcConnectScripts:
        return ICON_CH_SCRIPTS;
    case model::ToolId::DroneId:
        return ICON_DRONE;
    case model::ToolId::GpsTracker:
    case model::ToolId::GpsLive:
        return ICON_CH_GPS;
    case model::ToolId::Recon:
        return ICON_CH_DISCOVERY;
    case model::ToolId::FileShare:
        return ICON_FOLDERS;
    case model::ToolId::FilesBrowser:
    case model::ToolId::FilesShareHint:
    case model::ToolId::DeadDrop:
    case model::ToolId::GpsCaptures:
    case model::ToolId::GpsFolder:
        return ICON_CH_FILES;
    case model::ToolId::HidRemote:
        return ICON_KEYBOARD;
    case model::ToolId::UsbMassStorage:
        return ICON_CH_USB;
    case model::ToolId::Roku:
        return ICON_MONITOR_PLAY;
    case model::ToolId::TvBGone:
    case model::ToolId::IrUse:
    case model::ToolId::IrLearn:
    case model::ToolId::IrBrowse:
    case model::ToolId::IrRead:
    case model::ToolId::IrFavorites:
        return ICON_CH_IR;
    case model::ToolId::IButtonHint:
    case model::ToolId::IButtonRead:
        return ICON_RADIO_BUTTON;
    case model::ToolId::RfidRead:
    case model::ToolId::RfidScan:
        return ICON_CH_RFID;
    case model::ToolId::WallOfFlipper:
        return ICON_LINUX_LOGO;
    case model::ToolId::WallOfAirtag:
        return ICON_APPLE_PODCASTS;
    case model::ToolId::SkimmerDetector:
        return ICON_MENU_TOTP;
    case model::ToolId::PineapHunter:
        return ICON_DETECTIVE;
    case model::ToolId::BleHunter:
        return ICON_CH_DISCOVERY;
    case model::ToolId::WifiAnalyzer:
        return ICON_MAGNIFYING_GLASS;
    case model::ToolId::WifiDeauthIds:
        return ICON_WIFI_X;
    case model::ToolId::WifiConnect:
    case model::ToolId::WifiAp:
    case model::ToolId::WifiApInfo:
    case model::ToolId::WifiJamDetect:
    case model::ToolId::OpenNetworks:
        return ICON_CH_WIFI;
    case model::ToolId::BadUsbHunter:
        return ICON_DETECTIVE;
    case model::ToolId::NfcRead:
    case model::ToolId::NfcScan:
    case model::ToolId::NfcWriteNdef:
    case model::ToolId::NfcEmulateNdef:
        return ICON_CH_NFC;
    case model::ToolId::Printer:
        return ICON_PRINTER;
    case model::ToolId::CapProbe:
    case model::ToolId::BusScan:
        return ICON_CH_MODULES;
    default:
        break;
    }
    if (const auto* tool = model::find_tool(id)) return channel_icon(tool->channel_id);
    return ICON_CH_TOOLS;
}

namespace {

bool has_ci(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return false;
    for (const char* p = hay; *p; ++p) {
        const char* a = p;
        const char* b = needle;
        while (*a && *b &&
               ((*a >= 'A' && *a <= 'Z' ? *a - 'A' + 'a' : *a) ==
                (*b >= 'A' && *b <= 'Z' ? *b - 'A' + 'a' : *b))) {
            ++a;
            ++b;
        }
        if (!*b) return true;
    }
    return false;
}

} // namespace

const char* device_mark_icon(const char* mark, const char* vendor) {
    if (mark) {
        if (std::strcmp(mark, "APPLE") == 0) return ICON_APPLE_LOGO;
        if (std::strcmp(mark, "ANDROID") == 0) return ICON_ANDROID_LOGO;
        if (std::strcmp(mark, "LINUX") == 0) return ICON_LINUX_LOGO;
        if (std::strcmp(mark, "WINDOWS") == 0 || std::strcmp(mark, "PC") == 0) return ICON_WINDOWS_LOGO;
        if (std::strcmp(mark, "PHONE") == 0) return ICON_DEVICE_MOBILE;
        if (std::strcmp(mark, "ROUTER") == 0) return ICON_CH_LORA;
        if (std::strcmp(mark, "AP") == 0) return ICON_CH_NRF24;
        if (std::strcmp(mark, "AUDIO") == 0 || std::strcmp(mark, "SPEAKER") == 0) return ICON_SPEAKER_HIFI;
        if (std::strcmp(mark, "GOOGLE") == 0) return ICON_CHROME;
        if (std::strcmp(mark, "BLE") == 0) return ICON_CH_BLE;
        if (std::strcmp(mark, "FLIPPER") == 0) return ICON_CH_TOOLS;
        if (std::strcmp(mark, "DRONE") == 0 || std::strcmp(mark, "DRONE?") == 0) return ICON_DRONE;
        if (std::strcmp(mark, "AIRTAG") == 0 || std::strcmp(mark, "TILE") == 0 ||
            std::strcmp(mark, "SMARTTAG") == 0)
            return ICON_CH_BLE;
    }
    if (has_ci(vendor, "linux")) return ICON_LINUX_LOGO;
    if (has_ci(vendor, "android")) return ICON_ANDROID_LOGO;
    if (has_ci(vendor, "microsoft") || has_ci(vendor, "windows")) return ICON_WINDOWS_LOGO;
    if (has_ci(vendor, "apple")) return ICON_APPLE_LOGO;
    return nullptr;
}

uint32_t device_mark_color(const char* mark) {
    if (!mark || !mark[0]) return 0;
    struct Entry {
        const char* tag;
        uint32_t rgb;
    };
    // Keep in sync with Discovery / Recon row badges.
    static constexpr Entry kTable[] = {
        {"AIRTAG", 0xFF3B30},   {"TILE", 0x00C8B4},    {"SMARTTAG", 0x7B61FF}, {"SKIMMER", 0xD50000},
        {"DRONE", 0xFF4081},    {"FLIPPER", 0xFF7A18}, {"APPLE", 0xBFC7D0},   {"AIRPODS", 0xB8C0FF},
        {"IBEACON", 0x00B0FF},  {"PHONE", 0x4DD0E1},   {"SAMSUNG", 0x1E6FFF}, {"GOOGLE", 0x34A853},
        {"PC", 0x5C6BC0},       {"WATCH", 0xC08CF0},   {"AUDIO", 0xFFD60A},   {"SPEAKER", 0xFFA000},
        {"BEACON", 0x9CCC65},   {"EXPOSURE", 0x80D8FF}, {"DIY", 0x39FF14},    {"ROUTER", 0x00E5FF},
        {"CAST", 0xE040FB},     {"PRINTER", 0xBCAAA4}, {"AP", 0x8FA0B3},      {"ANDROID", 0x3DDC84},
        {"DRONE?", 0xFF80AB},   {"IOS", 0xA2AAAD},      {"BLE", 0x2979FF},     {"OPN", 0xFF1744},     {"OPEN", 0xFF1744},
        {"WEP", 0xFFC400},
    };
    for (const auto& e : kTable) {
        if (std::strcmp(mark, e.tag) == 0) return e.rgb;
    }
    return 0;
}

std::string device_type_text(const std::string& label) {
    const char* whole = tr(label.c_str());
    if (label != whole) return whole;
    // "<vendor> device": the vendor stays, the word after it is translated.
    for (const char* form : {N_("%s router/AP"), N_("%s AP"), N_("%s wearable"), N_("%s audio"), N_("%s device")}) {
        const char* end = form + 2;
        if (label.ends_with(end)) return sfmt(tr(form), i18n::ltr(label.substr(0, label.size() - std::strlen(end))).c_str());
    }
    return label;
}

const char* detail_label(const std::string& label) {
    // Words that mean something else in other apps: a postal address, the message "it is hidden now".
    for (const char* word : {NC_("device", "Address"), NC_("device", "Hidden"), NC_("device", "Keys"),
                             NC_("device", "Source"), NC_("device", "Vendor")}) {
        if (label == word) return trc("device", word);
    }
    if (label == "Open") return trc("Wi-Fi", "Open"); // i18n-ignore: compared
    return tr(label.c_str());
}

std::string detail_value(const std::string& key, const std::string& value) {
    if (key == "Type") return device_type_text(value); // i18n-ignore: stored value
    if (key == "GPS") {
        int sats = 0;
        for (const char* form : {"fix %d sats", "no fix (%d sats)"}) { // i18n-ignore: stored value
            if (std::sscanf(value.c_str(), form, &sats) == 1) return sfmt(tr(form), sats);
        }
    }
    if (key == "GPS" || key == "PMF" || key == "Hidden" || key == "Open" || key == "Connected" || key == "State" || value == "(no name)" || value == "(hidden)" || value == "<hidden>") return tr(value.c_str()); // i18n-ignore: stored value
    int cm = 0;
    if (key == "Est. range" && std::sscanf(value.c_str(), "%d cm (rough)", &cm) == 1) return sfmt(tr("%d cm (rough)"), cm); // i18n-ignore: stored value
    if (key == "Auth" || key == "Security") {
        if (value == "Open") return trc("Wi-Fi", "Open"); // i18n-ignore: stored value
        if (value == "open") return trc("Wi-Fi", "open");
    }
    return value;
}

const char* icon_for_target(const model::LaunchTarget& target) {
    if (target.kind == model::LaunchKind::Channel) {
        const char* id = target.id.c_str();
        if (std::strncmp(id, "ch:", 3) == 0) return channel_icon(id + 3);
        return channel_icon(nullptr);
    }
    if (target.kind == model::LaunchKind::Page) return page_icon(target.id);
    return tool_icon(target.tool);
}

void add_target_icon(lv_obj_t* row, const lv_font_t* icon_font, const KvxTokens& tokens,
                     const model::LaunchTarget& target) {
    if (!row) return;
    const char* glyph = icon_for_target(target);
    if (!glyph || !glyph[0]) return;
    const bool menu = target.kind == model::LaunchKind::Channel;
    lv_obj_t* parent = row;
    if (!menu && tokens.light_bg) {
        parent = lv_obj_create(row);
        lv_obj_remove_style_all(parent);
        lv_obj_set_size(parent, ui::px(14), ui::px(14));
        lv_obj_set_style_radius(parent, ui::px(3), 0);
        lv_obj_set_style_bg_color(parent, lv_color_hex(0x202020), 0);
        lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
        (is_rtl(parent) ? lv_obj_set_style_margin_left : lv_obj_set_style_margin_right)(parent, 4, 0);
        lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    }
    auto* icon = lv_label_create(parent);
    lv_label_set_text(icon, glyph);
    if (icon_font) lv_obj_set_style_text_font(icon, icon_font, 0);
    lv_obj_set_style_text_color(icon, menu ? tokens.accent : lv_color_hex(0xFFFFFF), 0);
    if (parent == row) {
        (is_rtl(icon) ? lv_obj_set_style_pad_left : lv_obj_set_style_pad_right)(icon, 4, 0);
    } else {
        lv_obj_center(icon);
    }
}

} // namespace view
