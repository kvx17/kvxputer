#include "cap_screens.h"
#include "i18n.h"

#include "nfc_screens.h"
#include "cap_detect.h"
#include "cap_power.h"
#include "cc1101.h"
#include "nrf24_radio.h"
#include "doc_screen.h"
#include "info_screen.h"
#include "options_list_screen.h"
#include "pahub.h"
#include "pn532_bus.h"
#include "st25r3916.h"
#include "prompt_screen.h"
#include "result_list_screen.h"
#include "rf_listen_screen.h"
#include "rf_record_screen.h"
#include "rf_replay_screen.h"
#include "rf_send_code_screen.h"
#include "rf_send_test_screen.h"
#include "rf_settings.h"
#include "rf_settings_screen.h"
#include "rf_spectrum_screen.h"
#include "run_screen.h"
#include "si4713.h"
#include "spi_device.h"
#include "meshtastic_serial.h"
#include "sx1262.h"
#include "uart_session.h"
#include "user_paths.h"
#include "w1_ibutton.h"
#include "wardrive_screen.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace app {
namespace {

namespace fs = std::filesystem;
using model::ToolId;
using screen::MenuEntry;
using VM = viewmodel::BaseViewModel;
using Screen = std::unique_ptr<screen::KvxScreen>;
using Cancel = std::atomic<bool>;
using Log = std::function<void(const std::string&)>;
using Status = std::function<void(const std::string&)>;
using Worker = screen::RunScreen::WorkerFn;

struct Stage {
    std::string name;
    std::string arg;
};

Stage parse_stage(const std::string& p) {
    const auto c = p.find(':');
    if (c == std::string::npos) return {p, {}};
    return {p.substr(0, c), p.substr(c + 1)};
}

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

void nav(VM& vm, ToolId id, const std::string& stage, const std::string& arg = {}) {
    const auto prev = vm.current_page();
    std::string param = stage;
    if (!arg.empty()) param += ":" + arg;
    vm.open_tool(id, param);
    if (prev == model::AppPage::ToolRun) vm.show_page(model::AppPage::ToolPrompt);
}

Screen make_options(VM& vm, AssetManager& assets, const std::string& title, std::vector<MenuEntry> entries) {
    if (entries.empty()) entries.push_back({tr("(empty)"), [&vm]() { vm.go_back(); }});
    return std::make_unique<screen::OptionsListScreen>(vm, assets, title, std::move(entries));
}

Screen make_results(VM& vm, AssetManager& assets, const std::string& title, std::vector<std::string> lines) {
    return std::make_unique<screen::ResultListScreen>(vm, assets, title, std::move(lines), nullptr);
}

Screen make_info(VM& vm, AssetManager& assets, const std::string& title, const std::string& text) {
    return std::make_unique<screen::DocScreen>(vm, assets, title, text);
}

Screen make_info_card(VM& vm, AssetManager& assets, const std::string& title,
                      screen::InfoScreen::Fields fields, const std::string& status = "OK",
                      view::StatusPillKind kind = view::StatusPillKind::Ok) {
    return std::make_unique<screen::InfoScreen>(vm, assets, title, std::move(fields), status, kind);
}

Screen make_info_card(VM& vm, AssetManager& assets, const std::string& title,
                      screen::InfoScreen::WorkerFn worker) {
    return std::make_unique<screen::InfoScreen>(vm, assets, title, std::move(worker));
}

Screen make_run(VM& vm, AssetManager& assets, const std::string& title, Worker worker,
                screen::RunScreen::DoneFn on_done = {}) {
    return std::make_unique<screen::RunScreen>(vm, assets, title, std::move(worker), std::move(on_done));
}

std::string mesh_chat_line(const platform::MeshChatLine& m) {
    std::ostringstream oss;
    oss << (m.from_label.empty() ? "?" : m.from_label) << ": " << m.text;
    if (m.has_snr) {
        char snr[16];
        std::snprintf(snr, sizeof(snr), "  (snr %.1f)", static_cast<double>(m.snr));
        oss << snr;
    }
    if (m.has_rssi) oss << "  (rssi " << m.rssi << ")";
    return oss.str();
}

Screen make_prompt(VM& vm, AssetManager& assets, const std::string& title, const std::string& hint,
                   const std::string& initial, screen::PromptScreen::ConfirmFn fn) {
    return std::make_unique<screen::PromptScreen>(vm, assets, title, hint, initial, std::move(fn));
}

MenuEntry stage_entry(VM& vm, ToolId id, const std::string& label, const std::string& stage,
                      const std::string& arg = {}) {
    return {label, [&vm, id, stage, arg]() { nav(vm, id, stage, arg); }};
}

bool* cancel_ptr(Cancel& c) {
    return reinterpret_cast<bool*>(&c);
}

std::string ensure_subdir(const std::string& name) {
    const fs::path p = fs::path(tools::config_dir()) / name;
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string read_config_value(const char* name, const std::string& def) {
    std::ifstream in(tools::config_file(name));
    if (!in) return def;
    std::string v;
    std::getline(in, v);
    v = trim(v);
    return v.empty() ? def : v;
}

void write_config_value(const char* name, const std::string& v) {
    std::ofstream out(tools::config_file(name), std::ios::trunc);
    if (out) out << v << "\n";
}

std::vector<uint8_t> parse_hex_bytes(const std::string& s) {
    std::vector<uint8_t> out;
    std::string hex;
    for (char c : s) {
        if (std::isxdigit(static_cast<unsigned char>(c))) hex.push_back(static_cast<char>(std::toupper(c)));
    }
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<uint8_t>(std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16)));
    }
    return out;
}

// --- Cap Probe ---------------------------------------------------------------------------

Screen make_cap_probe(VM& vm, AssetManager& assets) {
    return make_info_card(vm, assets, tr("Cap Probe"), [](Cancel& cancel, screen::InfoScreen::Fields& fields,
                                                      std::string& status, view::StatusPillKind& kind) {
        for (const auto& line : platform::query_cap_power_status().lines) {
            fields.push_back({N_("power"), line});
        }
        std::string err;
        if (!platform::enable_cap_power(platform::CapKindHint::Generic, err, &cancel) && !err.empty()) {
            fields.push_back({N_("power"), err});
        }
        int present = 0;
        for (const auto& c : platform::detect_all_caps()) {
            if (c.present) {
                ++present;
                fields.push_back({c.name, c.path + (c.detail.empty() ? "" : "  " + c.detail)});
            } else {
                fields.push_back({c.name, c.error.empty() ? tr("missing") : c.error});
            }
        }
        const auto spis = platform::list_spidev();
        if (spis.empty()) fields.push_back({"spidev", tr("none")});
        for (const auto& p : spis) fields.push_back({"spidev", p});
        platform::release_cap_power(true);
        status = present > 0 ? sfmt(trn("%d present", "%d present", present), present) : N_("none found");
        kind = present > 0 ? view::StatusPillKind::Ok : view::StatusPillKind::Missing;
    });
}

// --- RF ----------------------------------------------------------------------------------

Screen make_rf_tool(VM& vm, AssetManager& assets, ToolId id, const Stage& st) {
    (void)st;
    if (id == ToolId::RfStatus) {
        return make_info_card(vm, assets, tr("Cap Status"), [](Cancel&, screen::InfoScreen::Fields& fields,
                                                       std::string& status, view::StatusPillKind& kind) {
            const auto c = platform::detect_cc1101();
            auto settings = platform::load_rf_settings();
            if (!c.present) {
                fields.push_back({N_("chip"), "CC1101"});
                fields.push_back({N_("status"), c.error.empty() ? tr("not present") : c.error});
                fields.push_back({N_("region"), settings.region == platform::RfRegion::Us ? "US" : "EU"});
                status = N_("missing");
                kind = view::StatusPillKind::Missing;
                return;
            }
            fields.push_back({N_("chip"), "CC1101"});
            fields.push_back({"spidev", c.path});
            if (!c.detail.empty()) fields.push_back({N_("detail"), c.detail});
            uint8_t part = 0, ver = 0;
            {
                platform::Cc1101Session radio;
                std::string err;
                if (radio.open({}, err) && radio.read_chip_id(part, ver, err)) {
                    char idbuf[32];
                    std::snprintf(idbuf, sizeof(idbuf), "0x%02X / 0x%02X", part, ver);
                    fields.push_back({"PART/VER", idbuf});
                    const bool genuine = (part == 0x00 && ver == 0x14) || ver == 0x04 || ver == 0x14;
                    fields.push_back({N_("id"), genuine ? "CC1101 OK" : tr("unexpected")});
                }
                radio.close();
            }
            bool sw0 = false, sw1 = false;
            platform::cc1101_rf_switch_levels(settings.freq_hz, sw0, sw1);
            fields.push_back({N_("freq"), platform::rf_format_mhz(settings.freq_hz) + " MHz"});
            fields.push_back({"RF_SW", std::string("SW0=") + (sw0 ? "1" : "0") + " SW1=" + (sw1 ? "1" : "0")});
            const char* ant = tr("868 MHz antenna (covers 915)");
            if (settings.freq_hz < 350000000u) ant = tr("315 MHz antenna");
            else if (settings.freq_hz < 500000000u) ant = tr("433 MHz antenna");
            fields.push_back({N_("antenna"), ant});
            fields.push_back({N_("region"), settings.region == platform::RfRegion::Us ? "US" : "EU"});
            fields.push_back({N_("step"), std::to_string(settings.step_hz) + " Hz"});
            status = "OK";
            kind = view::StatusPillKind::Ok;
        });
    }
    // Interactive RF tools always open; they show DEMO / missing state themselves.
    // Status-only gate remains above.
    if (id == ToolId::RfSpectrum) {
        return std::make_unique<screen::RfSpectrumScreen>(vm, assets);
    }
    if (id == ToolId::RfListen) {
        return std::make_unique<screen::RfListenScreen>(vm, assets);
    }
    if (id == ToolId::RfRecord) {
        return std::make_unique<screen::RfRecordScreen>(vm, assets);
    }
    if (id == ToolId::RfLibrary) {
        return std::make_unique<screen::RfReplayScreen>(vm, assets, true);
    }
    if (id == ToolId::RfReplay) {
        return std::make_unique<screen::RfReplayScreen>(vm, assets, false);
    }
    if (id == ToolId::RfSendTest || id == ToolId::RfCarrierTest) {
        return std::make_unique<screen::RfSendTestScreen>(vm, assets);
    }
    if (id == ToolId::RfConfig) {
        return std::make_unique<screen::RfSettingsScreen>(vm, assets);
    }
    if (id == ToolId::RfSendCode) {
        return std::make_unique<screen::RfSendCodeScreen>(vm, assets);
    }
    return nullptr;
}

// --- NRF24 -------------------------------------------------------------------------------

Screen make_nrf_tool(VM& vm, AssetManager& assets, ToolId id, const Stage& st) {
    if (id == ToolId::Nrf24Info) {
        return make_info(vm, assets, "NRF24",
                         tr("Study-only disclaimer.\nNeeds nRF24L01+ on SPI.\nMouseJack / jammer stay out."));
    }
    if (id == ToolId::Nrf24Status) {
        return make_info_card(vm, assets, tr("nRF24 Status"), [](Cancel&, screen::InfoScreen::Fields& fields,
                                                             std::string& status, view::StatusPillKind& kind) {
            const auto c = platform::detect_nrf24();
            if (!c.present) {
                fields.push_back({N_("chip"), "nRF24"});
                fields.push_back({N_("status"), c.error.empty() ? tr("not present") : c.error});
                status = N_("missing");
                kind = view::StatusPillKind::Missing;
                return;
            }
            fields.push_back({"name", c.name});
            fields.push_back({"path", c.path});
            if (!c.detail.empty()) fields.push_back({N_("detail"), c.detail});
            status = "OK";
            kind = view::StatusPillKind::Ok;
        });
    }
    if (id == ToolId::Nrf24Spectrum) {
        return make_run(vm, assets, tr("nRF24 Spectrum"), [](Cancel& cancel, const Log& log, const Status& status) {
            platform::Nrf24Session s;
            std::string err;
            if (!s.open({}, err)) {
                log(err);
                return;
            }
            status(N_("RPD scan"));
            std::vector<std::string> lines;
            if (!s.spectrum_rpd(40, lines, err, cancel_ptr(cancel))) {
                log(err);
                return;
            }
            for (const auto& l : lines) log(l);
            s.close();
        });
    }
    if (id == ToolId::Nrf24Listen) {
        return make_run(vm, assets, tr("nRF24 Listen"), [](Cancel& cancel, const Log& log, const Status& status) {
            platform::Nrf24Session s;
            std::string err;
            if (!s.open({}, err)) {
                log(err);
                return;
            }
            status(N_("listening 8s"));
            std::vector<std::string> lines;
            if (!s.listen_payloads(8, lines, err, cancel_ptr(cancel))) {
                log(err);
                return;
            }
            for (const auto& l : lines) log(l);
            s.close();
        });
    }
    if (id == ToolId::Nrf24Send) {
        if (st.name == "run") {
            return make_run(vm, assets, tr("nRF24 Send"), [hex = st.arg](Cancel&, const Log& log, const Status&) {
                platform::Nrf24Session s;
                std::string err;
                if (!s.open({}, err)) {
                    log(err);
                    return;
                }
                const auto bytes = parse_hex_bytes(hex);
                if (bytes.empty()) {
                    log("bad hex");
                    return;
                }
                if (!s.send_payload(bytes.data(), bytes.size(), err)) log(err);
                else log("Payload written (CE GPIO needed for air TX)");
                s.close();
            });
        }
        return make_prompt(vm, assets, tr("Send Payload"), tr("hex bytes"), "010203",
                           [&vm](const std::string& v) { nav(vm, ToolId::Nrf24Send, "run", trim(v)); });
    }
    return nullptr;
}

// --- LoRa --------------------------------------------------------------------------------

Screen make_lora_tool(VM& vm, AssetManager& assets, ToolId id, const Stage& st) {
    if (id == ToolId::LoraStatus) {
        return make_info_card(vm, assets, tr("Cap Status"), [](Cancel&, screen::InfoScreen::Fields& fields,
                                                          std::string& status, view::StatusPillKind& kind) {
            const auto c = platform::detect_sx1262();
            if (!c.present) {
                fields.push_back({N_("chip"), "SX1262"});
                fields.push_back({N_("status"), c.error.empty() ? tr("not present") : c.error});
                status = N_("missing");
                kind = view::StatusPillKind::Missing;
                return;
            }
            fields.push_back({"name", c.name});
            fields.push_back({"path", c.path});
            if (!c.detail.empty()) fields.push_back({N_("detail"), c.detail});
            fields.push_back({N_("freq"), read_config_value("lora_freq_mhz.txt", "868") + " MHz"});
            fields.push_back({"user", read_config_value("lora_user.txt", "kvx")});
            status = "OK";
            kind = view::StatusPillKind::Ok;
        });
    }
    if (id == ToolId::LoraAntenna) {
        return make_run(vm, assets, tr("Antenna Check"), [](Cancel&, const Log& log, const Status&) {
            platform::Sx1262Session s;
            std::string err;
            if (!s.open({}, err)) {
                log(err);
                return;
            }
            std::vector<std::string> lines;
            if (!s.antenna_check(lines, err)) {
                log(err);
                return;
            }
            for (const auto& l : lines) log(l);
            s.close();
        });
    }
    if (id == ToolId::LoraChat) {
        if (st.name == "rx") {
            return make_run(vm, assets, "LoRa RX", [](Cancel& cancel, const Log& log, const Status& status) {
                platform::Sx1262Session s;
                std::string err;
                if (!s.open({}, err)) {
                    log(err);
                    return;
                }
                status(N_("RX 15s"));
                std::string out;
                if (!s.receive_text(15000, out, err, cancel_ptr(cancel))) log(err);
                else log("RX: " + out);
                s.close();
            });
        }
        if (st.name == "tx") {
            return make_run(vm, assets, "LoRa TX", [msg = st.arg](Cancel&, const Log& log, const Status&) {
                platform::Sx1262Session s;
                std::string err;
                if (!s.open({}, err)) {
                    log(err);
                    return;
                }
                const std::string user = read_config_value("lora_user.txt", "kvx");
                if (!s.send_text(user + ": " + msg, err)) log(err);
                else log("TX ok");
                s.close();
            });
        }
        if (st.name == "ask") {
            return make_prompt(vm, assets, tr("LoRa Chat"), tr("message"), "",
                               [&vm](const std::string& v) { nav(vm, ToolId::LoraChat, "tx", trim(v)); });
        }
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("Send..."), "ask"));
        e.push_back(stage_entry(vm, id, tr("Receive 15s"), "rx"));
        return make_options(vm, assets, tr("LoRa Chat"), std::move(e));
    }
    if (id == ToolId::LoraFreq) {
        if (st.name == "set") {
            write_config_value("lora_freq_mhz.txt", st.arg);
            return make_info(vm, assets, tr("Frequency"), sfmt(tr("Saved %s MHz"), st.arg.c_str()));
        }
        return make_prompt(vm, assets, tr("LoRa Frequency"), "MHz", read_config_value("lora_freq_mhz.txt", "868"),
                           [&vm](const std::string& v) { nav(vm, ToolId::LoraFreq, "set", trim(v)); });
    }
    if (id == ToolId::LoraUser) {
        if (st.name == "set") {
            write_config_value("lora_user.txt", st.arg);
            return make_info(vm, assets, tr("Username"), sfmt(tr("Saved %s"), st.arg.c_str()));
        }
        return make_prompt(vm, assets, tr("LoRa Username"), tr("callsign"), read_config_value("lora_user.txt", "kvx"),
                           [&vm](const std::string& v) { nav(vm, ToolId::LoraUser, "set", trim(v)); });
    }
    if (id == ToolId::LoraMeshHint) {
        if (st.name == "menu") {
            std::vector<MenuEntry> e;
            e.push_back(stage_entry(vm, id, tr("Nodes"), "nodes"));
            e.push_back(stage_entry(vm, id, tr("Chat"), "chat"));
            e.push_back(stage_entry(vm, id, tr("Port"), "port"));
            return make_options(vm, assets, "Meshtastic", std::move(e));
        }
        if (st.name == "portset") {
            ensure_subdir("lora");
            write_config_value("lora/mesh_port.txt", st.arg);
            return make_info(vm, assets, tr("Meshtastic Port"),
                             st.arg.empty() ? tr("Cleared mesh_port.txt") : sfmt(tr("Saved %s"), st.arg.c_str()));
        }
        if (st.name == "port") {
            return make_prompt(vm, assets, tr("Mesh Port"), sfmt(tr("%s or empty"), i18n::ltr("/dev/ttyACM0").c_str()),
                               read_config_value("lora/mesh_port.txt", ""),
                               [&vm](const std::string& v) { nav(vm, ToolId::LoraMeshHint, "portset", trim(v)); });
        }
        if (st.name == "nodes") {
            auto scr = std::make_unique<screen::WardriveScreen>(
                vm, assets, tr("Mesh Nodes"), N_("Node"),
                [](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
                   const screen::WardriveScreen::StatusFn& status) {
                    const auto info = platform::probe_meshtastic_serial(&cancel);
                    if (!info.present) {
                        status(info.error.empty() ? "No mesh serial API" : info.error);
                        return;
                    }
                    platform::MeshtasticSerial mesh;
                    std::string err;
                    if (!mesh.open(info, err)) {
                        status(err);
                        return;
                    }
                    status(info.path);
                    if (info.mode == platform::MeshSerialMode::Text) {
                        status(N_("TEXTMSG has no node table"));
                        mesh.close();
                        return;
                    }
                    std::vector<platform::MeshNode> nodes;
                    if (!mesh.list_nodes(nodes, err, &cancel)) {
                        status(err.empty() ? "node list failed" : err);
                        mesh.close();
                        return;
                    }
                    std::vector<screen::WardriveRow> rows;
                    rows.reserve(nodes.size());
                    for (const auto& n : nodes) {
                        char id[16];
                        std::snprintf(id, sizeof(id), "!%08x", static_cast<unsigned>(n.num));
                        screen::WardriveRow row;
                        row.key = id;
                        row.name = n.short_name.empty() ? id : n.short_name;
                        if (n.has_rssi) row.rssi = std::to_string(n.rssi);
                        row.mark = "MESH";
                        row.details.push_back({"ID", id});
                        if (!n.long_name.empty()) row.details.push_back({N_("Long name"), n.long_name});
                        if (n.has_snr) {
                            char snr[16];
                            std::snprintf(snr, sizeof(snr), "%.1f", static_cast<double>(n.snr));
                            row.details.push_back({"SNR", snr});
                        }
                        if (n.last_heard != 0) {
                            row.details.push_back({N_("Last heard"), std::to_string(n.last_heard)});
                        }
                        rows.push_back(std::move(row));
                    }
                    set_rows(std::move(rows));
                    status(nodes.empty() ? N_("(no nodes yet)")
                                         : sfmt(trn("%zu node", "%zu nodes", nodes.size()), nodes.size()));
                    mesh.close();
                });
            scr->set_show_channel(false);
            return scr;
        }
        if (st.name == "chat") {
            std::vector<MenuEntry> e;
            e.push_back(stage_entry(vm, id, tr("Send..."), "chatask"));
            e.push_back(stage_entry(vm, id, tr("Listen"), "chatrx"));
            return make_options(vm, assets, tr("Mesh Chat"), std::move(e));
        }
        if (st.name == "chatask") {
            return make_prompt(vm, assets, tr("Mesh Chat"), tr("message"), "",
                               [&vm](const std::string& v) { nav(vm, ToolId::LoraMeshHint, "chattx", trim(v)); });
        }
        if (st.name == "chattx") {
            return make_run(vm, assets, "Mesh TX", [msg = st.arg](Cancel& cancel, const Log& log, const Status& status) {
                const auto info = platform::probe_meshtastic_serial(&cancel);
                if (!info.present) {
                    log(info.error.empty() ? "No mesh serial API" : info.error);
                    return;
                }
                platform::MeshtasticSerial mesh;
                std::string err;
                if (!mesh.open(info, err)) {
                    log(err);
                    return;
                }
                status(info.path);
                if (!mesh.send_text(msg, err)) log(err);
                else log("TX: " + msg);
                mesh.close();
            });
        }
        if (st.name == "chatrx") {
            return make_run(vm, assets, "Mesh RX", [](Cancel& cancel, const Log& log, const Status& status) {
                const auto info = platform::probe_meshtastic_serial(&cancel);
                if (!info.present) {
                    log(info.error.empty() ? "No mesh serial API" : info.error);
                    return;
                }
                platform::MeshtasticSerial mesh;
                std::string err;
                if (!mesh.open(info, err)) {
                    log(err);
                    return;
                }
                status(info.path + "  " + tr("Esc stop"));
                log("Listening...");
                mesh.listen_chat(
                    [&log](const platform::MeshChatLine& m) { log(mesh_chat_line(m)); }, err, cancel);
                mesh.close();
                if (!err.empty() && err != "cancelled") log(err);
            });
        }
        // Default: probe; open Nodes/Chat menu only when an API answers.
        auto ok = std::make_shared<bool>(false);
        return make_run(
            vm, assets, "Meshtastic",
            [ok](Cancel& cancel, const Log& log, const Status& status) {
                status("probing...");
                const auto info = platform::probe_meshtastic_serial(&cancel);
                if (!info.present) {
                    log(info.error.empty() ? "No mesh serial API" : info.error);
                    return;
                }
                *ok = true;
                log(info.mode == platform::MeshSerialMode::Text ? "TEXTMSG" : "PhoneAPI");
                log(info.path);
                log(std::to_string(info.baud) + " baud");
            },
            [&vm, ok](bool cancelled) {
                if (!cancelled && ok && *ok) {
                    nav(vm, ToolId::LoraMeshHint, "menu");
                    return true;
                }
                return false;
            });
    }
    return nullptr;
}

// --- FM ----------------------------------------------------------------------------------

Screen make_fm_tool(VM& vm, AssetManager& assets, ToolId id, const Stage& st) {
    if (id == ToolId::FmInfo) {
        return make_info(vm, assets, "FM", tr("Needs Si4713 on I2C.\nTA hijack stays out."));
    }
    if (id == ToolId::FmStatus) {
        return make_info_card(vm, assets, tr("FM Status"), [](Cancel&, screen::InfoScreen::Fields& fields,
                                                          std::string& status, view::StatusPillKind& kind) {
            platform::Si4713Session s;
            std::string err;
            if (!s.open(-1, err)) {
                fields.push_back({N_("chip"), "Si4713"});
                fields.push_back({N_("status"), err.empty() ? tr("not present") : err});
                status = N_("missing");
                kind = view::StatusPillKind::Missing;
                return;
            }
            std::vector<std::string> lines;
            s.status_lines(lines, err);
            int i = 0;
            for (const auto& l : lines) {
                fields.push_back({i == 0 ? "status" : ("#" + std::to_string(i)), l});
                ++i;
            }
            if (fields.empty()) fields.push_back({N_("chip"), "Si4713"});
            s.close();
            status = "OK";
            kind = view::StatusPillKind::Ok;
        });
    }
    if (id == ToolId::FmBroadcast) {
        if (st.name == "run") {
            return make_run(vm, assets, tr("FM Broadcast"), [freq = st.arg](Cancel&, const Log& log, const Status&) {
                platform::Si4713Session s;
                std::string err;
                if (!s.open(-1, err)) {
                    log(err);
                    return;
                }
                const int f = std::atoi(freq.c_str());
                if (!s.broadcast_start(f, err)) log(err);
                else log("TX tune " + freq);
                s.close();
            });
        }
        return make_prompt(vm, assets, tr("FM Broadcast"), tr("freq 10kHz units (8810=88.10)"), "8810",
                           [&vm](const std::string& v) { nav(vm, ToolId::FmBroadcast, "run", trim(v)); });
    }
    if (id == ToolId::FmStop) {
        return make_run(vm, assets, tr("FM Stop"), [](Cancel&, const Log& log, const Status&) {
            platform::Si4713Session s;
            std::string err;
            if (!s.open(-1, err)) {
                log(err);
                return;
            }
            if (!s.broadcast_stop(err)) log(err);
            else log("Powered down");
            s.close();
        });
    }
    if (id == ToolId::FmSpectrum) {
        return make_run(vm, assets, tr("FM Spectrum"), [](Cancel&, const Log& log, const Status&) {
            platform::Si4713Session s;
            std::string err;
            if (!s.open(-1, err)) {
                log(err);
                return;
            }
            std::vector<std::string> lines;
            s.spectrum_sample(lines, err);
            for (const auto& l : lines) log(l);
            s.close();
        });
    }
    return nullptr;
}

// --- RFID / NFC --------------------------------------------------------------------------

Screen make_tag_tool(VM& vm, AssetManager& assets, ToolId id, const Stage& st) {
    (void)st;
    // RFID channel only — NFC is handled by make_nfc_tool_screen().
    if (id != ToolId::RfidStatus && id != ToolId::RfidRead && id != ToolId::RfidScan &&
        id != ToolId::RfidLoad && id != ToolId::RfidSave) {
        return nullptr;
    }
    const std::string dir = tools::data_dir("rfid");

    if (id == ToolId::RfidStatus) {
        return make_info_card(vm, assets, tr("RFID Status"), [](Cancel&, screen::InfoScreen::Fields& fields,
                                                            std::string& status, view::StatusPillKind& kind) {
            const auto st25 = platform::detect_st25r3916();
            if (st25.present) {
                fields.push_back({N_("chip"), "ST25R3916"});
                if (!st25.path.empty()) fields.push_back({"path", st25.path});
                if (!st25.detail.empty()) fields.push_back({N_("detail"), st25.detail});
                fields.push_back({N_("bus"), "SPI + GPIO22 soft-CS (mode 1)"});
                status = "OK";
                kind = view::StatusPillKind::Ok;
                return;
            }
            const auto c = platform::detect_pn532();
            if (!c.present) {
                fields.push_back({N_("chip"), "ST25R3916 / PN532"});
                fields.push_back({"ST25", st25.error.empty() ? tr("not present") : st25.error});
                fields.push_back({"PN532", c.error.empty() ? tr("not present") : c.error});
                fields.push_back({N_("hint"), tr("Cap-CC1101 NFC is ST25R3916 on SPI; PN532 is I2C 0x24")});
                status = N_("missing");
                kind = view::StatusPillKind::Missing;
                return;
            }
            platform::Pn532Session s;
            std::string err;
            if (!s.open(-1, err)) {
                fields.push_back({N_("chip"), "PN532"});
                fields.push_back({N_("status"), err});
                status = "error";
                kind = view::StatusPillKind::Error;
                return;
            }
            fields.push_back({N_("chip"), "PN532"});
            if (!c.path.empty()) fields.push_back({"path", c.path});
            std::string fw;
            if (s.get_firmware(fw, err)) fields.push_back({"firmware", fw});
            else fields.push_back({"firmware", err.empty() ? "?" : err});
            s.close();
            status = "OK";
            kind = view::StatusPillKind::Ok;
        });
    }
    if (id == ToolId::RfidRead || id == ToolId::RfidScan) {
        return make_run(vm, assets, tr("Read tag"), [dir](Cancel& cancel, const Log& log, const Status& status) {
            std::string err;
            {
                platform::St25Session st25;
                if (st25.open({}, err)) {
                    status(N_("ST25 present tag..."));
                    std::string uid;
                    if (st25.read_uid(uid, err, cancel_ptr(cancel))) {
                        log(uid);
                        const std::string path = dir + "/st25_" + std::to_string(std::time(nullptr)) + ".txt";
                        std::ofstream out(path);
                        if (out) {
                            out << uid << '\n';
                            log("Saved " + path);
                        }
                        st25.close();
                        return;
                    }
                    log(err.empty() ? "ST25 read failed" : err);
                    st25.close();
                    return;
                }
            }
            platform::Pn532Session s;
            if (!s.open(-1, err)) {
                log(err);
                return;
            }
            status(N_("present tag..."));
            std::string uid;
            if (!s.read_uid(uid, err, cancel_ptr(cancel), 10000)) {
                log(err);
                return;
            }
            log("UID " + uid);
            const std::string path = dir + "/uid_" + uid + ".txt";
            if (s.save_dump(path, uid, err)) log("Saved " + path);
            s.close();
        });
    }
    if (id == ToolId::RfidLoad) {
        std::vector<MenuEntry> e;
        std::error_code ec;
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            if (!de.is_regular_file()) continue;
            const std::string n = de.path().filename().string();
            e.push_back({n, [&vm, path = de.path().string()]() {
                             std::ifstream in(path);
                             std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                             vm.open_tool(ToolId::None, "info:" + all);
                             if (vm.current_page() == model::AppPage::ToolRun) vm.show_page(model::AppPage::ToolPrompt);
                         }});
        }
        if (e.empty()) e.push_back({tr("(no dumps)"), [&vm]() { vm.go_back(); }});
        return make_options(vm, assets, tr("Load"), std::move(e));
    }
    if (id == ToolId::RfidSave) {
        return make_info(vm, assets, tr("Save"), sfmt(tr("Read/Scan auto-saves UID dumps under %s"), dir.c_str()));
    }
    return nullptr;
}

// --- Modules extras ----------------------------------------------------------------------

Screen make_companion_bins(VM& vm, AssetManager& assets) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(tools::data_dir("companions"));
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::vector<std::string> lines;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        lines.push_back(tr("Create ~/kvxputer/companions/"));
        lines.push_back(tr("Put .bin files there."));
        lines.push_back(tr("Flash from a PC (pio companion-*)."));
        return make_results(vm, assets, tr("Companion bins"), std::move(lines));
    }
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!ent.is_regular_file(ec)) continue;
        const auto name = ent.path().filename().string();
        if (name.size() < 5 || name.substr(name.size() - 4) != ".bin") continue;
        const auto sz = ent.file_size(ec);
        lines.push_back(name + "  " + std::to_string(static_cast<unsigned long long>(sz)) + " B");
    }
    if (lines.empty()) {
        lines.push_back(tr("No .bin files in:"));
        lines.push_back(dir.string());
        lines.push_back(tr("Flash from a PC:"));
        lines.push_back("pio companion-*");
    } else {
        lines.push_back("---");
        lines.push_back(tr("Flash from a PC (do not flash on Zero)."));
    }
    return make_results(vm, assets, tr("Companion bins"), std::move(lines));
}

Screen make_modules_extra(VM& vm, AssetManager& assets, ToolId id, const Stage& st) {
    if (id == ToolId::CapProbe) return make_cap_probe(vm, assets);
    if (id == ToolId::CompanionBins) return make_companion_bins(vm, assets);
    if (id == ToolId::PahubScan) {
        auto scr = std::make_unique<screen::WardriveScreen>(
            vm, assets, tr("PaHub Scan"), N_("Channel"),
            [](Cancel&, const screen::WardriveScreen::RowsFn& set_rows,
               const screen::WardriveScreen::StatusFn& status) {
                status(N_("scanning"));
                std::vector<platform::PahubChannelHit> hits;
                std::string err;
                if (!platform::pahub_scan(1, 0x70, hits, err)) {
                    status(err);
                    return;
                }
                std::vector<screen::WardriveRow> rows;
                rows.reserve(hits.size());
                for (const auto& h : hits) {
                    const std::string ch = "ch" + std::to_string(h.channel);
                    screen::WardriveRow row;
                    row.key = ch;
                    row.name = ch;
                    row.channel = ch;
                    if (h.addresses.empty()) {
                        row.mark = tr("empty");
                    } else {
                        row.mark = std::to_string(h.addresses.size());
                        std::string addrs;
                        for (uint8_t a : h.addresses) {
                            char b[8];
                            std::snprintf(b, sizeof(b), "0x%02X", a);
                            if (!addrs.empty()) addrs += " ";
                            addrs += b;
                        }
                        row.details.push_back({N_("Addresses"), addrs});
                    }
                    rows.push_back(std::move(row));
                }
                set_rows(std::move(rows));
                status(sfmt(trn("%zu channel", "%zu channels", hits.size()), hits.size()));
            });
        scr->set_show_rssi(false);
        return scr;
    }
    if (id == ToolId::IButtonRead) {
        auto scr = std::make_unique<screen::WardriveScreen>(
            vm, assets, "iButton", "ROM",
            [](Cancel&, const screen::WardriveScreen::RowsFn& set_rows,
               const screen::WardriveScreen::StatusFn& status) {
                std::string err;
                const auto devs = platform::list_w1_devices(err);
                if (devs.empty()) {
                    status(err.empty() ? N_("no 1-Wire devices") : err);
                    return;
                }
                std::vector<screen::WardriveRow> rows;
                for (const auto& d : devs) {
                    std::string rom;
                    if (!platform::read_w1_id_file(d.path, rom, err)) continue;
                    const std::string path = tools::data_dir("ibutton") + "/" + d.id + ".txt";
                    platform::save_ibutton(path, rom, err);
                    screen::WardriveRow row;
                    row.key = d.id;
                    row.name = rom.empty() ? d.id : rom;
                    row.mark = "1WIRE";
                    row.details.push_back({"Sysfs", d.id});
                    row.details.push_back({N_("Saved"), path});
                    rows.push_back(std::move(row));
                }
                set_rows(std::move(rows));
                status(rows.empty() ? (err.empty() ? N_("no 1-Wire devices") : err)
                                    : sfmt(trn("%zu device", "%zu devices", rows.size()), rows.size()));
            });
        scr->set_show_channel(false);
        scr->set_show_rssi(false);
        return scr;
    }
    if (id == ToolId::Pn532KillerUart) {
        return make_run(vm, assets, "PN532Killer", [](Cancel& cancel, const Log& log, const Status& status) {
            platform::UartSession uart;
            std::string err;
            const std::string dev = platform::UartSession::default_grove_uart();
            if (!uart.open(dev, 115200, err)) {
                log(err.empty() ? "UART open failed" : err);
                return;
            }
            status(dev);
            log("Listening 3s on " + dev);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (std::chrono::steady_clock::now() < deadline && !cancel) {
                std::string chunk;
                if (uart.read_available(chunk, err) && !chunk.empty()) log(chunk);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            uart.close();
            log("Done (status/read only)");
        });
    }
    if (id == ToolId::UartLlm) {
        if (st.name == "run") {
            return make_run(vm, assets, "UART LLM", [arg = st.arg](Cancel& cancel, const Log& log, const Status& status) {
                int baud = 115200;
                std::string msg;
                const auto sp = arg.find(' ');
                if (sp == std::string::npos) baud = std::atoi(arg.c_str());
                else {
                    baud = std::atoi(arg.substr(0, sp).c_str());
                    msg = trim(arg.substr(sp + 1));
                }
                if (baud <= 0) baud = 115200;
                platform::UartSession uart;
                std::string err;
                const std::string dev = platform::UartSession::default_grove_uart();
                if (!uart.open(dev, baud, err)) {
                    log(err);
                    return;
                }
                status(dev);
                if (!msg.empty()) {
                    const std::string data = msg + "\r\n";
                    uart.write_bytes(reinterpret_cast<const uint8_t*>(data.data()), data.size(), err);
                    log("> " + msg);
                }
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
                while (std::chrono::steady_clock::now() < deadline && !cancel) {
                    std::string chunk;
                    if (uart.read_available(chunk, err) && !chunk.empty()) log(chunk);
                    std::this_thread::sleep_for(std::chrono::milliseconds(40));
                }
                uart.close();
            });
        }
        return make_prompt(vm, assets, "UART LLM", tr("baud [prompt]"), "115200 hello",
                           [&vm](const std::string& v) { nav(vm, ToolId::UartLlm, "run", trim(v)); });
    }
    return nullptr;
}

} // namespace

std::unique_ptr<screen::KvxScreen> make_cap_tool_screen(viewmodel::BaseViewModel& vm, AssetManager& assets,
                                                        model::ToolId id, const std::string& param) {
    const Stage st = parse_stage(param);
    if (Screen s = make_nfc_tool_screen(vm, assets, id, param)) return s;
    if (Screen s = make_rf_tool(vm, assets, id, st)) return s;
    if (Screen s = make_nrf_tool(vm, assets, id, st)) return s;
    if (Screen s = make_lora_tool(vm, assets, id, st)) return s;
    if (Screen s = make_fm_tool(vm, assets, id, st)) return s;
    if (Screen s = make_tag_tool(vm, assets, id, st)) return s;
    if (Screen s = make_modules_extra(vm, assets, id, st)) return s;
    return nullptr;
}

} // namespace app
