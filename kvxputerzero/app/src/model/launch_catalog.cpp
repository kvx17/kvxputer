#include "launch_catalog.h"

#include "hw_profile.h"

#include <algorithm>
#include <cstring>

namespace model {
namespace {

std::string lower_copy(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

int channel_index_of(const char* id) {
    if (!id) return -1;
    for (size_t i = 0; i < kChannelCount; ++i) {
        if (std::strcmp(kChannels[i].id, id) == 0) return static_cast<int>(i);
    }
    return -1;
}

const char* channel_label(int index) {
    if (index < 0 || static_cast<size_t>(index) >= kChannelCount) return "";
    return kChannels[static_cast<size_t>(index)].label ? kChannels[static_cast<size_t>(index)].label : "";
}

void index_target(LaunchTarget& t) {
    t.fold_label = lower_copy(t.label);
    t.fold_group = lower_copy(t.group);
    t.fold_id = lower_copy(t.id);
}

void add_page(std::vector<LaunchTarget>& out,
              const char* id,
              const char* label,
              int channel_index,
              AppPage page,
              int aux = 0) {
    LaunchTarget t;
    t.id = id;
    t.label = label;
    t.group = channel_label(channel_index);
    t.kind = LaunchKind::Page;
    t.channel_index = channel_index;
    t.page = page;
    t.aux = aux;
    index_target(t);
    out.push_back(std::move(t));
}

std::vector<LaunchTarget> build_targets() {
    std::vector<LaunchTarget> out;
    out.reserve(kChannelCount + kToolCount + 16);

    for (size_t i = 0; i < kChannelCount; ++i) {
        if (!channel_available(kChannels[i].id)) continue;
        LaunchTarget t;
        t.id = std::string("ch:") + kChannels[i].id;
        t.label = kChannels[i].label ? kChannels[i].label : kChannels[i].id;
        t.group = N_("Menu");
        t.kind = LaunchKind::Channel;
        t.channel_index = static_cast<int>(i);
        index_target(t);
        out.push_back(std::move(t));
    }

    const int tools = channel_index_of("others");
    const int config = channel_index_of("config");
    const int clock = channel_index_of("clock");

    // First-level Tools entries that are screens rather than ToolId rows.
    add_page(out, "page:codec", N_("Codec / Hash"), tools, AppPage::CodecMenu);
    add_page(out, "page:engcalc", N_("Calculators"), tools, AppPage::EngCalcMenu);
    // aux matches tools::engcalc::Op::Oui (keep in sync with eng_calc_lib.h).
    constexpr int kOpOui = 35;
    add_page(out, "page:mac_vendor", N_("Vendor MAC Search"), tools, AppPage::EngCalcWork, kOpOui);
    add_page(out, "page:passgen", N_("Passgen"), tools, AppPage::Passgen);
    add_page(out, "page:totp", N_("TOTP"), tools, AppPage::TotpMenu);
    add_page(out, "page:combo", N_("Combo"), tools, AppPage::ComboMenu);
    add_page(out, "page:qr", N_("QRCodes"), tools, AppPage::QrMenu);
    add_page(out, "page:barcode", N_("Barcode"), tools, AppPage::BarcodeMenu);
    add_page(out, "page:pda", N_("PDA"), tools, AppPage::PdaHub);
    add_page(out, "page:world_clock", N_("World Clock"), clock >= 0 ? clock : tools, AppPage::ClockWorld);
    add_page(out, "page:timer", N_("Timer"), clock >= 0 ? clock : tools, AppPage::Timer);
    add_page(out, "page:chronometer", N_("Chronometer"), clock >= 0 ? clock : tools, AppPage::Chronometer);
    add_page(out, "page:matrix", N_("Matrix"), tools, AppPage::Matrix);
    add_page(out, "page:counter", N_("Counter"), tools, AppPage::Counter);
    add_page(out, "page:flashlight", N_("Flashlight"), tools, AppPage::Flashlight);
    add_page(out, "page:keys", N_("Keys"), tools, AppPage::Keys);
    add_page(out, "page:qr_scan", N_("QR Scan"), tools, AppPage::QrScan);
    if (platform::kDevice.has_imu) {
        add_page(out, "page:level", N_("Level"), tools, AppPage::Level);
        add_page(out, "page:motion", N_("Motion"), tools, AppPage::Motion);
    }
    add_page(out, "page:system", N_("System"), tools, AppPage::SystemInfo);
    const int multimedia = channel_index_of("multimedia");
    const int mm = multimedia >= 0 ? multimedia : tools;
    add_page(out, "page:guitar", N_("Guitar Chords"), mm, AppPage::GuitarChords);
    add_page(out, "page:audio_bypass", N_("Audio Bypass"), mm, AppPage::AudioBypass);
    add_page(out, "page:metronome", N_("Metronome"), mm, AppPage::Metronome);
    add_page(out, "page:audio_analyzer", N_("Audio Analyzer"), mm, AppPage::AudioAnalyzer);

    const int ai = channel_index_of("ai");
    const int ai_ch = ai >= 0 ? ai : tools;
    add_page(out, "page:ai_code", N_("Code"), ai_ch, AppPage::AiCode);
    add_page(out, "page:ai_chat", N_("Chat"), ai_ch, AppPage::AiChat);
    add_page(out, "page:ai_vision", N_("Vision"), ai_ch, AppPage::AiVision);
    add_page(out, "page:ai_models", N_("Models"), ai_ch, AppPage::AiModels);
    add_page(out, "page:ai_settings", N_("AI Settings"), ai_ch, AppPage::AiSettings);

    add_page(out, "page:color_main", N_("Main color"), config, AppPage::ColorPicker, 0);
    add_page(out, "page:color_accent", N_("Accent color"), config, AppPage::ColorPicker, 1);
    add_page(out, "page:color_bg", N_("Background"), config, AppPage::ColorPicker, 2);
    add_page(out, "page:brightness", N_("Brightness"), config, AppPage::Brightness);
    add_page(out, "page:dim", N_("Dim time"), config, AppPage::DimTime);
    add_page(out, "page:sound", N_("Sound"), config, AppPage::SoundMenu);
    add_page(out, "page:power", N_("Power"), config, AppPage::PowerMenu);
    add_page(out, "page:language", N_("Language"), config, AppPage::Language);
    add_page(out, "page:about", N_("About"), config, AppPage::About);
    add_page(out, "page:shortcuts", N_("Shortcuts"), config, AppPage::ShortcutMenu);
    add_page(out, "page:home_layout", N_("Home layout"), config, AppPage::HomeLayout);

    for (const auto* tool : available_unique_tools()) {
        if (!tool || !tool->key || tool->id == ToolId::None) continue;
        // Calculator is a tool id that opens the calculator screen. The page
        // entries above already cover the other Tools-menu screens.
        LaunchTarget t;
        t.id = std::string("tool:") + tool->key;
        t.label = tool->label ? tool->label : tool->key;
        t.channel_index = channel_index_of(tool->channel_id);
        t.group = channel_label(t.channel_index);
        t.kind = LaunchKind::Tool;
        t.tool = tool->id;
        index_target(t);
        out.push_back(std::move(t));
    }
    return out;
}

int match_rank(const LaunchTarget& t, const std::string& q) {
    if (t.fold_label == q) return 0;
    if (t.fold_label.find(q) == 0) return 1;
    if (t.fold_label.find(q) != std::string::npos) return 2;
    if (t.fold_group.find(q) != std::string::npos) return 3;
    if (t.fold_id.find(q) != std::string::npos) return 4;
    return 100;
}

} // namespace

const std::vector<LaunchTarget>& launch_targets() {
    static const std::vector<LaunchTarget> targets = build_targets();
    return targets;
}

const LaunchTarget* find_launch_target(const std::string& id) {
    if (id.empty()) return nullptr;
    for (const auto& t : launch_targets()) {
        if (t.id == id) return &t;
    }
    return nullptr;
}

std::vector<const LaunchTarget*> search_launch_targets(const std::string& query) {
    std::vector<const LaunchTarget*> hits;
    auto q = lower_copy(query);
    while (!q.empty() && q.front() == ' ') q.erase(q.begin());
    while (!q.empty() && q.back() == ' ') q.pop_back();
    if (q.empty()) return hits;

    struct Ranked {
        const LaunchTarget* target;
        int rank;
        size_t order;
    };
    std::vector<Ranked> ranked;
    size_t order = 0;
    for (const auto& t : launch_targets()) {
        // shortcut: only A-Z is case-folded and accents must be typed, fold them if users ask;
        // the English name always matches too.
        int rank = match_rank(t, q);
        const auto shown = lower_copy(tr(t.label.c_str()));
        if (const size_t at = shown.find(q); at != std::string::npos) {
            rank = std::min(rank, shown == q ? 0 : at == 0 ? 1 : 2);
        }
        if (rank < 100) ranked.push_back({&t, rank, order});
        ++order;
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        return a.order < b.order;
    });
    hits.reserve(ranked.size());
    for (const auto& r : ranked) hits.push_back(r.target);
    return hits;
}

const std::vector<DiscoveryEntry>& discovery_entries() {
    // Same set as the Cardputer ADV catalog items flagged discovery, keeping
    // only the tools this port actually ships.
    static const std::vector<DiscoveryEntry> entries = {
        // Shown immediately after Recon (prepended in make_discovery_screen).
        // Discovery UI appends BLE+WiFi Phosphor glyphs after this label.
        {ToolId::GpsScanBoth, N_("Wardriver")},
        {ToolId::MyNetworks, N_("My Networks")},
        {ToolId::DiscoveredNetworks, N_("Discovered Networks")},
        {ToolId::DiscoveredDevices, N_("Discovered Devices")},
        {ToolId::BleScan, N_("BLE Scan")},
        {ToolId::BleHunter, N_("BLE Hunter")},
        {ToolId::WallOfFlipper, N_("Wall Of Flipper")},
        {ToolId::WallOfAirtag, N_("Wall Of Airtag")},
        {ToolId::SkimmerDetector, N_("Skimmer Detector")},
        {ToolId::WifiAnalyzer, N_("WiFi Analyzer")},
        {ToolId::WifiJamDetect, N_("Jam Detect")},
        {ToolId::WifiDeauthIds, N_("Deauth IDS")},
        {ToolId::PineapHunter, N_("PineAP Hunter")},
        {ToolId::LanWatch, N_("LAN Watch")},
        {ToolId::ScanHosts, N_("Scan Hosts")},
        {ToolId::OpenNetworks, N_("Open networks")},
        {ToolId::Roku, N_("Roku Remote")},
        {ToolId::BadUsbHunter, N_("BadUSB Hunter")},
        {ToolId::RfSpectrum, N_("RF Spectrum")},
        {ToolId::Nrf24Spectrum, N_("NRF Spectrum")},
        {ToolId::GpsSiteSurvey, N_("Site Survey")},
        {ToolId::GpsWdMaster, N_("Wardriving Master")},
        {ToolId::UpnpList, N_("UPnP Tools")},
        {ToolId::NetResponder, N_("Responder")},
        {ToolId::NetReverseShell, N_("Reverse Shell")},
        {ToolId::NetEapSniff, N_("EAP Identity Sniff")},
        {ToolId::NetSsdpPoison, N_("SSDP Poisoner")},
        {ToolId::NetSmbEnum, N_("SMB Enum")},
        {ToolId::NetSwitchDns, N_("Switch DNS")},
        {ToolId::NetArpMitm, N_("Network Hijack")},
        {ToolId::NetReverseTunnel, N_("Reverse Tunnel")},
        {ToolId::NetRogueDhcp, N_("Rogue DHCP")},
        {ToolId::NetIpv6RaMitm, N_("IPv6-RA MITM")},
        {ToolId::WifiChangeMac, N_("Change MAC")},
        {ToolId::WifiSniffer, N_("Sniffer")},
        {ToolId::WifiHandshake, N_("Handshake / PMKID")},
        {ToolId::WifiEvilPortal, N_("Evil Portal")},
        {ToolId::WifiPassRecovery, N_("Pass Recovery")},
        {ToolId::WifiProbes, N_("Probes")},
        {ToolId::WifiKvxgotchi, N_("Kvxgotchi")},
        {ToolId::BleIBeacon, N_("iBeacon")},
        {ToolId::UsbBadUsb, N_("BadUSB")},
        {ToolId::BleBadBle, N_("BadUSB BLE")},
        {ToolId::InstallTools, N_("Install Tools")},
    };
    return entries;
}

} // namespace model
