#include "uhf_screens.h"
#include "i18n.h"

#include "context_menu.h"
#include "device_status.h"
#include "doc_screen.h"
#include "gps_fix.h"
#include "info_screen.h"
#include "options_list_screen.h"
#include "prompt_screen.h"
#include "uhf_frame.h"
#include "uhf_session.h"
#include "uhf_store.h"
#include "ui_const.h"
#include "user_paths.h"
#include "wardrive_screen.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>

namespace app {
namespace {

using model::ToolId;
using viewmodel::BaseViewModel;
using Screen = std::unique_ptr<screen::KvxScreen>;
using MenuEntry = screen::MenuEntry;
using Cancel = std::atomic<bool>;
using VM = BaseViewModel;

std::mutex g_sess_mu;
std::shared_ptr<platform::UhfSession> g_sess;
int g_sess_refs = 0;
bool g_adv_warned = false;

struct UhfHold {
    std::shared_ptr<platform::UhfSession> s;
    UhfHold() {
        std::lock_guard<std::mutex> lock(g_sess_mu);
        if (!g_sess) {
            auto cfg = tools::uhf::load_settings();
            auto port = std::make_shared<platform::UartBytePort>(cfg.uart.empty() ? platform::default_serial_tty() : cfg.uart,
                                                                115200);
            g_sess = std::make_shared<platform::UhfSession>(port, true);
            std::string e;
            g_sess->start(e);
            g_sess->set_beep_on_new(cfg.beep);
            double lat = 0, lon = 0;
            int64_t ts = 0;
            if (tools::uhf::read_last_fix(lat, lon, ts)) g_sess->set_fix_hint(lat, lon, true);
            if (cfg.region) g_sess->request_set_region(cfg.region);
            if (cfg.power_dbm >= 18) g_sess->request_set_power(cfg.power_dbm);
        }
        ++g_sess_refs;
        s = g_sess;
    }
    ~UhfHold() {
        std::lock_guard<std::mutex> lock(g_sess_mu);
        if (--g_sess_refs <= 0) {
            g_sess_refs = 0;
            if (g_sess) {
                g_sess->request_idle();
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                g_sess->stop();
                g_sess.reset();
            }
        }
    }
};

void nav(VM& vm, ToolId id, const std::string& stage = {}, const std::string& arg = {}) {
    const auto prev = vm.current_page();
    std::string param = stage;
    if (!arg.empty()) {
        if (!param.empty()) param += ":";
        param += arg;
    }
    vm.open_tool(id, param);
    if (prev == model::AppPage::ToolRun) vm.show_page(model::AppPage::ToolPrompt);
}

Screen make_options(VM& vm, AssetManager& assets, const std::string& title, std::vector<MenuEntry> entries) {
    if (entries.empty()) entries.push_back({tr("(empty)"), [&vm]() { vm.go_back(); }});
    return std::make_unique<screen::OptionsListScreen>(vm, assets, title, std::move(entries));
}

Screen make_prompt(VM& vm, AssetManager& assets, const std::string& title, const std::string& hint,
                   const std::string& initial, screen::PromptScreen::ConfirmFn fn, bool secret = false) {
    return std::make_unique<screen::PromptScreen>(vm, assets, title, hint, initial, std::move(fn), secret);
}

Screen make_doc(VM& vm, AssetManager& assets, const std::string& title, const std::string& text) {
    return std::make_unique<screen::DocScreen>(vm, assets, title, text);
}

bool sleep_cancel(Cancel& cancel, int ms) {
    int left = ms;
    while (left > 0 && !cancel.load()) {
        const int step = std::min(left, 50);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        left -= step;
    }
    return !cancel.load();
}

std::string epc_hex(const std::vector<uint8_t>& e) {
    return tools::uhf::bytes_to_hex(e);
}

std::string short_epc(const std::vector<uint8_t>& e) {
    const std::string h = epc_hex(e);
    if (h.size() <= 12) return h;
    return h.substr(0, 4) + "…" + h.substr(h.size() - 4);
}

std::string trim_line(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string read_gps_cfg(const char* name, const char* fallback = "") {
    std::ifstream in(std::filesystem::path(tools::config_dir()) / "gps" / name);
    std::string s;
    if (in) std::getline(in, s);
    s = trim_line(std::move(s));
    return s.empty() ? std::string(fallback) : s;
}

bool start_uhf_gps(platform::GpsSession& session, std::string& err) {
    const std::string src = read_gps_cfg("source.txt", "auto");
    const std::string tty = read_gps_cfg("nmea_tty.txt", platform::default_serial_tty().c_str());
    int baud = 115200;
    {
        const std::string b = read_gps_cfg("baud.txt");
        if (!b.empty()) {
            try {
                const int v = std::stoi(b);
                if (v > 0) baud = v;
            } catch (...) {
            }
        }
    }
    const auto hardware = platform::gps_hardware_from_string(read_gps_cfg("hardware.txt", "unit_v11"));
    return session.start(platform::gps_source_from_string(src), tty, baud, err, hardware);
}

// Leading token for WardriveScreen GPS chip: "fix" / "weak" / "no fix" / "no GPS".
std::string gps_chip(const platform::GpsSessionState& st) {
    if (!st.open && st.bytes == 0) return "no GPS";
    if (!st.valid || st.age_ms >= 15000) return "no fix";
    if (st.hdop > 0 && st.hdop > 4.0) return "weak";
    return "fix";
}

std::string radio_status(const platform::UhfSnapshot& s) {
    if (s.region == 0) return tr("no region");
    return std::string(tools::uhf::region_short(s.region)) + " " + std::to_string(s.power_dbm) + "dBm";
}

Screen maybe_region_gate(VM& vm, AssetManager& assets, ToolId next);

Screen make_not_connected(VM& vm, AssetManager& assets, const std::string& detail) {
    const std::string text = sfmt(tr("Unit not responding.\n\n"
                                     "Plug the Grove cable into the Cardputer Zero Grove port. 5V and UART, 115200.\n"
                                     "User must be in group dialout.\n\n"
                                     "%s\n\n"
                                     "To retry, open the tool again."),
                                  tr(detail.c_str()));
    return make_doc(vm, assets, "UHF-RFID", text);
}

Screen make_region_picker(VM& vm, AssetManager& assets, ToolId after) {
    std::vector<MenuEntry> e;
    auto pick = [&vm, after](uint8_t code) {
        auto s = tools::uhf::load_settings();
        s.region = code;
        tools::uhf::save_settings(s);
        {
            UhfHold hold;
            hold.s->request_set_region(code);
        }
        nav(vm, after);
    };
    e.push_back({tr("Europe (ETSI) — suggested"), [pick]() { pick(tools::uhf::kRegionEurope); }});
    e.push_back({tr("America (FCC)"), [pick]() { pick(tools::uhf::kRegionAmerica); }});
    e.push_back({tr("China 900 MHz"), [pick]() { pick(tools::uhf::kRegionChina900); }});
    e.push_back({tr("China 800 MHz"), [pick]() { pick(tools::uhf::kRegionChina800); }});
    e.push_back({tr("Korea"), [pick]() { pick(tools::uhf::kRegionKorea); }});
    e.push_back({tr("About regions"), [&vm]() { nav(vm, ToolId::UhfAboutRegion); }});
    return make_options(vm, assets, tr("UHF Region"), std::move(e));
}

Screen maybe_region_gate(VM& vm, AssetManager& assets, ToolId next) {
    auto s = tools::uhf::load_settings();
    if (s.region == 0) return make_region_picker(vm, assets, next);
    return nullptr;
}

// ---- Scan ----
// Default: first-seen order stays fixed; only RSSI/cm/count update in place.
// O applies a one-shot reorder (not live).
enum class SortMode { Fixed, Rssi, Count, Last };

Screen make_scan(VM& vm, AssetManager& assets) {
    if (auto g = maybe_region_gate(vm, assets, ToolId::UhfScan)) return g;
    auto cfg = std::make_shared<tools::uhf::Settings>(tools::uhf::load_settings());
    auto sort = std::make_shared<SortMode>(SortMode::Fixed);
    auto hold = std::make_shared<UhfHold>();
    auto lib = std::make_shared<std::vector<tools::uhf::LibraryTag>>(tools::uhf::load_library());
    auto watched_hit = std::make_shared<std::string>();
    auto reconnect_gps = std::make_shared<std::atomic<bool>>(false);
    auto gps_snap = std::make_shared<std::pair<std::mutex, platform::GpsSessionState>>();
    // Connect check runs in the worker (not here): start() queues probe then
    // region/power; a sync wait used to time out while still Connecting.

    auto on_key = [hold, cfg, sort](uint32_t key) -> bool {
        if (key == 'S' || key == 's') {
            hold->s->request_single_scan();
            return true;
        }
        if (key == 'C' || key == 'c') {
            auto sn = hold->s->snapshot();
            if (sn.scanning) hold->s->request_stop_scan();
            else hold->s->request_start_scan();
            return true;
        }
        if (key == 'P' || key == 'p') {
            hold->s->request_pause_scan();
            return true;
        }
        if (key == 'X' || key == 'x') {
            hold->s->request_clear_tags();
            *sort = SortMode::Fixed;
            return true;
        }
        if (key == 'B' || key == 'b') {
            cfg->beep = !cfg->beep;
            hold->s->set_beep_on_new(cfg->beep);
            tools::uhf::save_settings(*cfg);
            return true;
        }
        if (key == 'O' || key == 'o') {
            // One-shot reorder only — after applying, snap back to Fixed so rows stop jumping.
            *sort = (*sort == SortMode::Fixed)  ? SortMode::Rssi
                    : (*sort == SortMode::Rssi)  ? SortMode::Count
                    : (*sort == SortMode::Count) ? SortMode::Last
                                                 : SortMode::Fixed;
            return true;
        }
        if (key == 'V' || key == 'v') {
            auto sn = hold->s->snapshot();
            std::vector<tools::uhf::SessionRow> rows;
            for (const auto& t : sn.tags) {
                tools::uhf::SessionRow r;
                r.epc = epc_hex(t.epc);
                r.pc = t.pc;
                r.rssi = t.rssi;
                r.count = t.count;
                r.first_unix = t.first_unix;
                r.last_unix = t.last_unix;
                r.lat = t.lat;
                r.lon = t.lon;
                r.has_fix = t.has_fix;
                rows.push_back(std::move(r));
            }
            std::string err;
            (void)tools::uhf::save_session_csv(rows, err);
            return true;
        }
        return false;
    };

    auto scr = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("UHF Scan"), "EPC",
        [hold, cfg, sort, lib, watched_hit, reconnect_gps, gps_snap](
            Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
            const screen::WardriveScreen::StatusFn& set_status) {
            set_status(N_("Connecting…"));
            // Wait for probe (+ queued region/power). Re-probe once if still cold.
            bool ready = false;
            for (int i = 0; i < 100 && !cancel.load(); ++i) {
                auto sn = hold->s->snapshot();
                if (sn.conn == platform::UhfConn::Ready) {
                    ready = true;
                    break;
                }
                if (sn.conn == platform::UhfConn::Disconnected && i > 20) {
                    hold->s->request_probe();
                }
                if (sn.conn == platform::UhfConn::Disconnected && i > 60) {
                    set_status(sn.status.empty() ? "Unit not responding" : sn.status);
                    // Keep screen open so Esc returns to menu; user can retry by re-entering.
                    while (!cancel.load()) sleep_cancel(cancel, 200);
                    return;
                }
                sleep_cancel(cancel, 50);
            }
            if (!ready) {
                auto sn = hold->s->snapshot();
                set_status(sn.status.empty() ? "Unit not responding" : sn.status);
                while (!cancel.load()) sleep_cancel(cancel, 200);
                return;
            }

            // Live GPS stamps (Cap LoRa / gpsd). Unit GPS on Grove conflicts with UHF UART.
            platform::GpsSession gps;
            {
                std::string gerr;
                (void)start_uhf_gps(gps, gerr);
            }

            const auto start = std::chrono::steady_clock::now();
            hold->s->request_start_scan();
            // Stable row order: first-seen, new tags append. O reorders once then freezes again.
            std::vector<std::string> row_order;
            while (!cancel.load()) {
                if (reconnect_gps->exchange(false)) {
                    gps.stop();
                    std::string err;
                    if (start_uhf_gps(gps, err)) set_status(N_("GPS reconnecting…"));
                    else set_status(err.empty() ? "GPS reconnect failed" : err);
                }
                const auto gst = gps.state();
                {
                    std::lock_guard<std::mutex> lock(gps_snap->first);
                    gps_snap->second = gst;
                }
                const bool fresh = gst.valid && gst.age_ms < 15000;
                hold->s->set_fix_hint(gst.lat, gst.lon, fresh);
                const std::string chip = gps_chip(gst);

                auto sn = hold->s->snapshot();
                if (sn.conn == platform::UhfConn::Disconnected) {
                    set_status(chip + " " + (sn.status.empty() ? N_("Disconnected") : sn.status));
                    break;
                }
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start)
                        .count();
                if (cfg->scan_timeout_s > 0 && elapsed >= cfg->scan_timeout_s) {
                    hold->s->request_stop_scan();
                    set_status(chip + " " + N_("Timeout"));
                    break;
                }
                auto bat = platform::read_device_status();
                if (cfg->low_bat_pct > 0 && bat.battery_present && bat.battery_percent >= 0 &&
                    bat.battery_percent <= cfg->low_bat_pct) {
                    hold->s->request_stop_scan();
                    set_status(chip + " " + N_("Low battery"));
                    break;
                }

                if (sn.tags.empty()) row_order.clear();

                // Index current tags by EPC hex.
                std::unordered_map<std::string, const platform::UhfSeenTag*> by_epc;
                by_epc.reserve(sn.tags.size());
                for (const auto& t : sn.tags) by_epc.emplace(epc_hex(t.epc), &t);

                // Drop gone keys; append newly seen at the end (first-seen order).
                {
                    std::vector<std::string> kept;
                    kept.reserve(row_order.size());
                    for (const auto& hex : row_order) {
                        if (by_epc.count(hex)) kept.push_back(hex);
                    }
                    row_order = std::move(kept);
                    for (const auto& t : sn.tags) {
                        const std::string hex = epc_hex(t.epc);
                        if (std::find(row_order.begin(), row_order.end(), hex) == row_order.end())
                            row_order.push_back(hex);
                    }
                }

                // One-shot reorder when O selects a non-Fixed mode.
                if (*sort != SortMode::Fixed && !row_order.empty()) {
                    std::vector<const platform::UhfSeenTag*> ordered;
                    ordered.reserve(row_order.size());
                    for (const auto& hex : row_order) {
                        auto it = by_epc.find(hex);
                        if (it != by_epc.end()) ordered.push_back(it->second);
                    }
                    if (*sort == SortMode::Rssi) {
                        std::sort(ordered.begin(), ordered.end(),
                                  [](const auto* a, const auto* b) { return a->rssi > b->rssi; });
                    } else if (*sort == SortMode::Count) {
                        std::sort(ordered.begin(), ordered.end(),
                                  [](const auto* a, const auto* b) { return a->count > b->count; });
                    } else if (*sort == SortMode::Last) {
                        std::sort(ordered.begin(), ordered.end(),
                                  [](const auto* a, const auto* b) { return a->last_unix > b->last_unix; });
                    }
                    row_order.clear();
                    for (const auto* t : ordered) row_order.push_back(epc_hex(t->epc));
                    *sort = SortMode::Fixed;
                }

                std::vector<screen::WardriveRow> rows;
                rows.reserve(row_order.size());
                for (const auto& hex : row_order) {
                    auto it = by_epc.find(hex);
                    if (it == by_epc.end()) continue;
                    const auto& t = *it->second;
                    screen::WardriveRow r;
                    r.key = hex;
                    r.mac = hex;
                    const auto* lt = tools::uhf::find_library(*lib, hex);
                    r.name = lt && !lt->name.empty() ? lt->name : short_epc(t.epc);
                    const int cm = tools::uhf::approx_cm_from_rssi(t.rssi);
                    r.rssi = std::to_string(t.rssi);
                    r.channel = std::to_string(cm) + "cm";
                    r.mark = lt && lt->watch ? "WATCH" : ("x" + std::to_string(t.count));
                    r.details = {{"EPC", hex},
                                 {"PC", tools::uhf::bytes_to_hex(std::vector<uint8_t>{
                                            static_cast<uint8_t>(t.pc >> 8), static_cast<uint8_t>(t.pc & 0xFF)})},
                                 {"RSSI", std::to_string(t.rssi) + " dBm"},
                                 {N_("Est. range"), sfmt(N_("%d cm (rough)"), cm)},
                                 {N_("Count"), std::to_string(t.count)}};
                    if (t.has_fix) {
                        char latb[32], lonb[32];
                        std::snprintf(latb, sizeof(latb), "%.5f", t.lat);
                        std::snprintf(lonb, sizeof(lonb), "%.5f", t.lon);
                        r.details.push_back({N_("Latitude"), latb});
                        r.details.push_back({N_("Longitude"), lonb});
                    } else {
                        r.details.push_back({N_("Latitude"), "0"});
                        r.details.push_back({N_("Longitude"), "0"});
                    }
                    r.details.push_back({"GPS", chip});
                    if (lt && lt->watch) {
                        *watched_hit = lt->name.empty() ? hex : lt->name;
                    }
                    rows.push_back(std::move(r));
                }
                set_rows(std::move(rows));
                std::ostringstream st;
                st << chip << "  " << sfmt(tr("sats %d/%d"), gst.sats, gst.sats_in_view) << "  " << radio_status(sn)
                   << " · " << sfmt(trn("%zu tag", "%zu tags", sn.tags.size()), sn.tags.size());
                if (sn.scanning) st << " · " << trc("status", "RUN");
                else if (sn.paused) st << " · " << trc("status", "PAUSE");
                if (!watched_hit->empty()) {
                    st << " · !" << *watched_hit;
                    watched_hit->clear();
                }
                set_status(st.str());
                sleep_cancel(cancel, 200);
            }
            hold->s->request_stop_scan();
            gps.stop();
        },
        std::move(on_key));
    scr->set_save_slug("uhf");
    scr->set_column_headers("~cm", "dBm", N_("Cnt"));
    auto* raw = scr.get();
    scr->set_tab_menu([reconnect_gps, gps_snap, raw]() {
        std::vector<view::widgets::ContextAction> acts;
        // i18n: max 168 px at 14
        acts.push_back({tr("Reconnect GPS"), view::ICON_CH_GPS, [reconnect_gps]() { *reconnect_gps = true; }});
        // i18n: max 168 px at 14
        acts.push_back({tr("Current satellites"), view::ICON_COMPASS, [gps_snap, raw]() {
                            if (!raw) return;
                            platform::GpsSessionState st;
                            {
                                std::lock_guard<std::mutex> lock(gps_snap->first);
                                st = gps_snap->second;
                            }
                            std::vector<std::pair<std::string, std::string>> fields;
                            auto add = [&](const std::string& k, const std::string& v) {
                                fields.push_back({k, v});
                            };
                            char buf[48];
                            add(N_("Source"), st.open ? (st.source_label.empty() ? st.path : st.source_label)
                                                  : tr("not connected"));
                            add(N_("Hardware"), st.hardware_label.empty() ? "—" : st.hardware_label);
                            add(N_("Fix"), st.valid ? tr("yes") : tr("no"));
                            add(N_("Quality"), std::to_string(st.quality));
                            add(N_("Sats used"), std::to_string(st.sats));
                            add(N_("Sats view"), std::to_string(st.sats_in_view));
                            std::snprintf(buf, sizeof(buf), "%.1f", st.hdop < 0 ? 0.0 : st.hdop);
                            add("HDOP", buf);
                            std::snprintf(buf, sizeof(buf), "%u ms",
                                          st.age_ms == 0xFFFFFFFFu ? 0u : st.age_ms);
                            add(N_("Age"), buf);
                            std::snprintf(buf, sizeof(buf), "%.1f m", st.alt_m);
                            add(N_("Altitude"), buf);
                            add("UTC", st.time_utc.empty() ? "—" : st.time_utc);
                            if (st.valid) {
                                std::snprintf(buf, sizeof(buf), "%.5f", st.lat);
                                add(N_("Latitude"), buf);
                                std::snprintf(buf, sizeof(buf), "%.5f", st.lon);
                                add(N_("Longitude"), buf);
                            } else {
                                add(N_("Latitude"), "—");
                                add(N_("Longitude"), "—");
                            }
                            if (!st.path.empty()) add(N_("Path"), st.path);
                            add(N_("Baud"), std::to_string(st.baud));
                            add(N_("Bytes"), std::to_string(st.bytes));
                            add(N_("Sentences"), std::to_string(st.sentences));
                            if (!st.last_talker.empty()) add(N_("Talker"), st.last_talker);
                            if (!st.open_result.empty()) add(N_("Port"), st.open_result);
                            if (!st.last_error.empty()) add(N_("Error"), st.last_error);
                            raw->show_stats_grid(tr("GPS satellites"), std::move(fields));
                        }});
        // i18n: max 168 px at 14
        acts.push_back({tr("Blank display"), view::ICON_MOON, [raw]() {
                            if (raw) raw->request_display_blank();
                        }});
        return acts;
    });
    scr->set_row_menu([&vm](const screen::WardriveRow& row) {
        std::vector<view::widgets::ContextAction> a;
        // i18n: max 168 px at 14
        a.push_back({tr("Details"), nullptr, [&vm, epc = row.key]() {
                         auto s = tools::uhf::load_settings();
                         s.last_epc = epc;
                         tools::uhf::save_settings(s);
                         nav(vm, ToolId::UhfDetails, "epc", epc);
                     }});
        // i18n: max 168 px at 14
        a.push_back({tr("Locate"), nullptr, [&vm, epc = row.key]() { nav(vm, ToolId::UhfLocate, "epc", epc); }});
        // i18n: max 168 px at 14
        a.push_back({tr("Read"), nullptr, [&vm, epc = row.key]() { nav(vm, ToolId::UhfRead, "epc", epc); }});
        // i18n: max 168 px at 14
        a.push_back({tr("Write"), nullptr, [&vm, epc = row.key]() { nav(vm, ToolId::UhfWrite, "epc", epc); }});
        return a;
    });
    return scr;
}

Screen make_details(VM& vm, AssetManager& assets, const std::string& epc) {
    auto lib = tools::uhf::load_library();
    const auto* lt = tools::uhf::find_library(lib, epc);
    std::vector<MenuEntry> e;
    e.push_back({"EPC " + epc, []() {}});
    if (lt && !lt->name.empty()) e.push_back({sfmt(tr("Name: %s"), lt->name.c_str()), []() {}});
    if (lt && !lt->notes.empty()) e.push_back({sfmt(tr("Notes: %s"), lt->notes.c_str()), []() {}});
    if (lt && !lt->tid.empty()) {
        std::vector<uint8_t> tid;
        std::string err;
        tools::uhf::hex_to_bytes(lt->tid, tid, err);
        const char* v = tools::uhf::tid_vendor(tid);
        e.push_back({std::string("TID ") + (v ? v : "") + " " + lt->tid, []() {}});
    }
    e.push_back({tr("Set name"), [&vm, epc]() {
                     auto lib2 = tools::uhf::load_library();
                     auto* p = tools::uhf::find_library(lib2, epc);
                     const std::string cur = p ? p->name : "";
                     nav(vm, ToolId::UhfSetName, "epc", epc + "|" + cur);
                 }});
    e.push_back({tr("Set notes"), [&vm, epc]() { nav(vm, ToolId::UhfSetNotes, "epc", epc); }});
    e.push_back({tr("Toggle watch"), [epc]() {
                     auto lib2 = tools::uhf::load_library();
                     tools::uhf::LibraryTag row;
                     row.epc = epc;
                     if (auto* p = tools::uhf::find_library(lib2, epc)) {
                         p->watch = !p->watch;
                     } else {
                         row.watch = true;
                         lib2.push_back(row);
                     }
                     tools::uhf::save_library(lib2);
                 }});
    e.push_back({tr("Read TID"), [&vm, epc]() { nav(vm, ToolId::UhfRead, "epc", epc + "|tid"); }});
    e.push_back({tr("Read memory"), [&vm, epc]() { nav(vm, ToolId::UhfRead, "epc", epc); }});
    e.push_back({tr("Write"), [&vm, epc]() { nav(vm, ToolId::UhfWrite, "epc", epc); }});
    e.push_back({tr("Locate"), [&vm, epc]() { nav(vm, ToolId::UhfLocate, "epc", epc); }});
    return make_options(vm, assets, tr("Tag"), std::move(e));
}

Screen make_read_menu(VM& vm, AssetManager& assets, const std::string& epc) {
    if (auto g = maybe_region_gate(vm, assets, ToolId::UhfRead)) return g;
    std::vector<MenuEntry> e;
    auto go = [&vm, epc](uint8_t bank, const char* label) {
        nav(vm, ToolId::UhfReadRun, "epc", epc + "|" + std::to_string(bank));
    };
    e.push_back({"Reserved", [&vm, epc, go]() { go(tools::uhf::kBankReserved, "Reserved"); }});
    e.push_back({"EPC", [&vm, epc, go]() { go(tools::uhf::kBankEpc, "EPC"); }});
    e.push_back({"TID", [&vm, epc, go]() { go(tools::uhf::kBankTid, "TID"); }});
    e.push_back({"User", [&vm, epc, go]() { go(tools::uhf::kBankUser, "User"); }});
    if (epc.empty()) {
        e.clear();
        e.push_back({tr("Pick tag from scan first"), [&vm]() { nav(vm, ToolId::UhfScan); }});
        e.push_back({tr("Paste EPC"), [&vm]() { nav(vm, ToolId::UhfReadPaste); }});
    }
    return make_options(vm, assets, tr("Read"), std::move(e));
}

Screen make_read_run(VM& vm, AssetManager& assets, const std::string& epc, uint8_t bank) {
    return std::make_unique<screen::InfoScreen>(
        vm, assets, tr("Read"),
        [epc, bank](Cancel& cancel, const screen::InfoScreen::PublishFn& publish) {
            UhfHold hold;
            hold.s->request_read(
                [&]() {
                    std::vector<uint8_t> b;
                    std::string e;
                    tools::uhf::hex_to_bytes(epc, b, e);
                    return b;
                }(),
                bank, 0, bank == tools::uhf::kBankTid ? 6 : 4, 0);
            for (int i = 0; i < 60 && !cancel.load(); ++i) {
                auto sn = hold.s->snapshot();
                if (sn.op_seq > 0 && !sn.op_result.empty() && sn.op_result != "Ready") {
                    screen::InfoScreen::Fields f;
                    f.push_back({N_("Bank"), std::to_string(bank)});
                    f.push_back({"EPC", epc});
                    f.push_back({N_("Hex"), hold.s->last_mem_hex()});
                    f.push_back({"ASCII", hold.s->last_mem_ascii()});
                    f.push_back({N_("Result"), tr(sn.op_result.c_str())});
                    const bool ok = sn.op_result.find("OK") != std::string::npos;
                    publish(std::move(f), sn.op_result,
                            ok ? view::StatusPillKind::Ok : view::StatusPillKind::Error);
                    if (ok && bank == tools::uhf::kBankTid) {
                        auto lib = tools::uhf::load_library();
                        tools::uhf::LibraryTag row;
                        row.epc = epc;
                        row.tid = hold.s->last_mem_hex();
                        // strip spaces
                        row.tid.erase(std::remove(row.tid.begin(), row.tid.end(), ' '), row.tid.end());
                        tools::uhf::upsert_library(lib, row);
                        tools::uhf::save_library(lib);
                    }
                    return;
                }
                sleep_cancel(cancel, 50);
            }
            publish({{N_("Result"), "timeout"}}, "timeout", view::StatusPillKind::Error);
        });
}

Screen make_write_menu(VM& vm, AssetManager& assets, const std::string& epc) {
    if (auto g = maybe_region_gate(vm, assets, ToolId::UhfWrite)) return g;
    std::vector<MenuEntry> e;
    e.push_back({tr("Write EPC"), [&vm, epc]() { nav(vm, ToolId::UhfWriteEpc, "epc", epc); }});
    e.push_back({tr("Write User"), [&vm, epc]() { nav(vm, ToolId::UhfWriteUser, "epc", epc); }});
    e.push_back({tr("Set access password"), [&vm, epc]() { nav(vm, ToolId::UhfWriteAccess, "epc", epc); }});
    e.push_back({tr("Clone tag"), [&vm, epc]() { nav(vm, ToolId::UhfClone, "epc", epc); }});
    if (epc.empty()) {
        e.insert(e.begin(), {tr("Need a target EPC — Scan first"), [&vm]() { nav(vm, ToolId::UhfScan); }});
    }
    return make_options(vm, assets, tr("Write"), std::move(e));
}

Screen make_write_hex(VM& vm, AssetManager& assets, const std::string& title, const std::string& epc,
                      uint8_t bank, uint16_t addr, bool is_epc_write) {
    return make_prompt(vm, assets, title, tr("Hex data (word-aligned)"), "",
                       [&vm, epc, bank, addr, is_epc_write](const std::string& hex) {
                           std::vector<uint8_t> data;
                           std::string err;
                           if (!tools::uhf::validate_write_hex(hex, data, err)) {
                               return;
                           }
                           nav(vm, ToolId::UhfWriteRun,
                               "epc", epc + "|" + std::to_string(bank) + "|" + std::to_string(addr) + "|" +
                                          (is_epc_write ? "1" : "0") + "|" +
                                          tools::uhf::bytes_to_hex(data));
                       });
}

Screen make_write_run(VM& vm, AssetManager& assets, const std::string& epc, uint8_t bank, uint16_t addr,
                      bool is_epc, const std::vector<uint8_t>& data) {
    return std::make_unique<screen::InfoScreen>(
        vm, assets, tr("Write?"),
        [epc, bank, addr, is_epc, data](Cancel& cancel, const screen::InfoScreen::PublishFn& publish) {
            publish({{"EPC", epc},
                     {N_("Data"), tools::uhf::bytes_to_hex(data, true)},
                     {N_("Note"), tr("Waiting for the write to finish…")}},
                    N_("Writing"), view::StatusPillKind::Busy);
            UhfHold hold;
            std::vector<uint8_t> target;
            std::string e;
            tools::uhf::hex_to_bytes(epc, target, e);
            if (is_epc) {
                hold.s->request_write_epc(target, data, 0x0000, 0);
            } else {
                hold.s->request_write(target, bank, addr, data, 0);
            }
            uint64_t seen = 0;
            for (int i = 0; i < 80 && !cancel.load(); ++i) {
                auto sn = hold.s->snapshot();
                if (sn.op_seq != seen && !sn.op_result.empty()) {
                    seen = sn.op_seq;
                    const bool ok = sn.op_result.find("OK") != std::string::npos;
                    publish({{N_("Result"), tr(sn.op_result.c_str())}}, sn.op_result,
                            ok ? view::StatusPillKind::Ok : view::StatusPillKind::Error);
                    if (sn.op_result.find("Writing") == std::string::npos &&
                        sn.op_result != "Ready" && sn.op_result != "Probing…")
                        return;
                }
                sleep_cancel(cancel, 50);
            }
        });
}

Screen make_locate(VM& vm, AssetManager& assets, const std::string& epc) {
    if (auto g = maybe_region_gate(vm, assets, ToolId::UhfLocate)) return g;
    if (epc.empty()) {
        return make_prompt(vm, assets, tr("Locate"), tr("EPC hex"), tools::uhf::load_settings().last_epc,
                           [&vm](const std::string& v) { nav(vm, ToolId::UhfLocate, "epc", v); });
    }
    auto cfg = std::make_shared<tools::uhf::Settings>(tools::uhf::load_settings());
    return std::make_unique<screen::InfoScreen>(
        vm, assets, tr("Locate"),
        [epc, cfg](Cancel& cancel, const screen::InfoScreen::PublishFn& publish) {
            UhfHold hold;
            std::vector<uint8_t> target;
            std::string e;
            if (!tools::uhf::hex_to_bytes(epc, target, e)) {
                publish({{N_("Error"), e}}, e, view::StatusPillKind::Error);
                return;
            }
            hold.s->set_beep_on_new(cfg->beep);
            hold.s->request_locate_start(target, cfg->locate_power_step);
            while (!cancel.load()) {
                auto sn = hold.s->snapshot();
                const int age = sn.locate_last_unix
                                    ? static_cast<int>(
                                          std::chrono::duration_cast<std::chrono::seconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count() -
                                          sn.locate_last_unix)
                                    : -1;
                // Bar: map -70..-30 to 0..20 hashes
                int bars = 0;
                if (sn.locate_smooth > -120.f) {
                    bars = static_cast<int>((sn.locate_smooth + 70.f) / 2.f);
                    if (bars < 0) bars = 0;
                    if (bars > 20) bars = 20;
                }
                std::string bar(static_cast<size_t>(bars), '#');
                bar.resize(20, '.');
                screen::InfoScreen::Fields f;
                f.push_back({"EPC", epc});
                f.push_back({N_("Signal"), bar});
                f.push_back({"RSSI", std::to_string(static_cast<int>(sn.locate_smooth)) + " dBm"});
                f.push_back({N_("Est."), sfmt(tr("%d cm (rough)"), tools::uhf::approx_cm_from_rssi(
                                                                         static_cast<int8_t>(sn.locate_smooth)))});
                f.push_back({N_("Peak"), std::to_string(sn.locate_peak) + " dBm"});
                f.push_back({N_("Seen"), age < 0 ? tr("never") : sfmt(tr("%ds ago"), age)});
                f.push_back({N_("Note"), tr("Stronger/weaker estimate — not a tape measure.")});
                publish(std::move(f), radio_status(sn), view::StatusPillKind::Ok);
                sleep_cancel(cancel, 150);
            }
            hold.s->request_locate_stop();
        });
}

Screen make_library(VM& vm, AssetManager& assets) {
    auto tags = tools::uhf::load_library();
    std::vector<MenuEntry> e;
    e.push_back({tr("Import JSON"), [&vm]() { nav(vm, ToolId::UhfLibImportJson); }});
    e.push_back({tr("Export JSON"), []() {
                     auto t = tools::uhf::load_library();
                     std::string err;
                     const auto path = tools::uhf::data_dir_uhf() + "/library_export.json";
                     (void)tools::uhf::export_library_json(t, path, err);
                 }});
    e.push_back({tr("Export CSV"), []() {
                     auto t = tools::uhf::load_library();
                     std::string err;
                     const auto path = tools::uhf::data_dir_uhf() + "/library_export.csv";
                     (void)tools::uhf::export_library_csv(t, path, err);
                 }});
    for (const auto& t : tags) {
        const std::string label = (t.watch ? "* " : "") + (t.name.empty() ? t.epc : t.name);
        e.push_back({label, [&vm, epc = t.epc]() { nav(vm, ToolId::UhfDetails, "epc", epc); }});
    }
    if (tags.empty()) e.push_back({tr("(empty library)"), []() {}});
    return make_options(vm, assets, tr("Library"), std::move(e));
}

Screen make_lock_menu(VM& vm, AssetManager& assets) {
    auto cfg = tools::uhf::load_settings();
    if (!cfg.advanced) {
        return make_doc(vm, assets, tr("Lock / Kill"),
                        tr("Advanced mode is off.\n\n"
                           "Enable it in UHF Settings.\n"
                           "Only lock or kill tags you own or are allowed to change.\n"
                           "Permalock and kill cannot be undone."));
    }
    if (!g_adv_warned) {
        g_adv_warned = true;
        return make_doc(vm, assets, tr("Warning"),
                        tr("Only lock or kill tags you own or are allowed to change. "
                        "Permalock and kill cannot be undone.\n\n"
                        "Open Lock / Kill again to continue."));
    }
    std::vector<MenuEntry> e;
    e.push_back({tr("Lock access password"), [&vm]() { nav(vm, ToolId::UhfLockRun, "mode", "access"); }});
    e.push_back({tr("Lock EPC"), [&vm]() { nav(vm, ToolId::UhfLockRun, "mode", "epc"); }});
    e.push_back({tr("Lock User"), [&vm]() { nav(vm, ToolId::UhfLockRun, "mode", "user"); }});
    e.push_back({tr("Permalock User"), [&vm]() { nav(vm, ToolId::UhfLockRun, "mode", "perma_user"); }});
    e.push_back({tr("Kill tag"), [&vm]() { nav(vm, ToolId::UhfKill); }});
    return make_options(vm, assets, tr("Lock / Kill"), std::move(e));
}

Screen make_settings(VM& vm, AssetManager& assets) {
    auto cfg = tools::uhf::load_settings();
    std::vector<MenuEntry> e;
    e.push_back({sfmt(tr("Region: %s"), tr(tools::uhf::region_label(cfg.region))),
                 [&vm]() { nav(vm, ToolId::UhfSetRegion); }});
    e.push_back({sfmt(tr("TX power: %d dBm"), cfg.power_dbm), [&vm]() {
                     nav(vm, ToolId::UhfSetPower);
                 }});
    e.push_back({sfmt(tr("Hopping: %s"), cfg.hopping ? tr("on") : tr("off")), [cfg]() mutable {
                     cfg.hopping = !cfg.hopping;
                     tools::uhf::save_settings(cfg);
                     UhfHold hold;
                     hold.s->request_set_hopping(cfg.hopping);
                 }});
    e.push_back({sfmt(tr("Session S%d (S1–S3 quiet tags)"), cfg.session), [&vm]() {
                     nav(vm, ToolId::UhfSetSession);
                 }});
    e.push_back({sfmt(tr("Target: %s"), cfg.target ? "B" : "A"), [cfg]() mutable {
                     cfg.target = cfg.target ? 0 : 1;
                     tools::uhf::save_settings(cfg);
                     UhfHold hold;
                     hold.s->request_set_query(cfg.session, cfg.target, cfg.q);
                 }});
    e.push_back({sfmt(tr("Q value: %d"), cfg.q), [&vm]() { nav(vm, ToolId::UhfSetQ); }});
    e.push_back({sfmt(tr("Beep: %s"), cfg.beep ? tr("on") : tr("off")), [cfg]() mutable {
                     cfg.beep = !cfg.beep;
                     tools::uhf::save_settings(cfg);
                 }});
    e.push_back({sfmt(tr("Scan timeout: %ds"), cfg.scan_timeout_s), [&vm]() {
                     nav(vm, ToolId::UhfSetTimeout);
                 }});
    e.push_back({sfmt(tr("Low battery stop: %d%%"), cfg.low_bat_pct), [&vm]() { nav(vm, ToolId::UhfSetLowBat); }});
    e.push_back({sfmt(tr("Locate power step: %s"), cfg.locate_power_step ? tr("on") : tr("off")), [cfg]() mutable {
                     cfg.locate_power_step = !cfg.locate_power_step;
                     tools::uhf::save_settings(cfg);
                 }});
    e.push_back({sfmt(tr("Advanced: %s"), cfg.advanced ? tr("on") : tr("off")), [cfg]() mutable {
                     cfg.advanced = !cfg.advanced;
                     tools::uhf::save_settings(cfg);
                 }});
    e.push_back({tr("Module info"), [&vm]() { nav(vm, ToolId::UhfInfo); }});
    e.push_back({tr("Debug frames"), [&vm]() { nav(vm, ToolId::UhfDebug); }});
    const std::string uart = cfg.uart.empty() ? sfmt(tr("auto (%s)"), platform::default_serial_tty().c_str()) : cfg.uart;
    e.push_back({"UART: " + uart, [&vm]() { nav(vm, ToolId::UhfSetUart); }});
    return make_options(vm, assets, tr("UHF Settings"), std::move(e));
}

Screen make_info(VM& vm, AssetManager& assets) {
    return std::make_unique<screen::InfoScreen>(
        vm, assets, tr("UHF Info"),
        [](Cancel& cancel, const screen::InfoScreen::PublishFn& publish) {
            UhfHold hold;
            hold.s->request_probe();
            for (int i = 0; i < 60 && !cancel.load(); ++i) {
                auto sn = hold.s->snapshot();
                if (sn.conn == platform::UhfConn::Ready) {
                    publish({{N_("Hardware"), sn.hw},
                             {N_("Firmware"), sn.fw},
                             {N_("Vendor"), sn.mfr},
                             {N_("Region"), tr(tools::uhf::region_label(sn.region))},
                             {N_("Power"), std::to_string(sn.power_dbm) + " dBm"},
                             {N_("Channel"), sn.channel >= 0 ? std::to_string(sn.channel) : "?"},
                             {"Q", std::to_string(sn.q)}},
                            "OK", view::StatusPillKind::Ok);
                    return;
                }
                if (sn.conn == platform::UhfConn::Disconnected && i > 15) {
                    publish({{N_("Error"), sn.status}}, sn.status, view::StatusPillKind::Missing);
                    return;
                }
                sleep_cancel(cancel, 50);
            }
        });
}

Screen make_debug(VM& vm, AssetManager& assets) {
    return std::make_unique<screen::InfoScreen>(
        vm, assets, tr("UHF Debug"),
        [](Cancel& cancel, const screen::InfoScreen::PublishFn& publish) {
            UhfHold hold;
            while (!cancel.load()) {
                auto sn = hold.s->snapshot();
                publish({{"TX", sn.last_tx_hex}, {"RX", sn.last_rx_hex}, {N_("Status"), tr(sn.status.c_str())}}, sn.status,
                        view::StatusPillKind::Ok);
                sleep_cancel(cancel, 300);
            }
        });
}

std::string stage_of(const std::string& param) {
    const auto p = param.find(':');
    return p == std::string::npos ? param : param.substr(0, p);
}
std::string arg_of(const std::string& param) {
    const auto p = param.find(':');
    return p == std::string::npos ? std::string() : param.substr(p + 1);
}

} // namespace

Screen make_uhf_tool_screen(BaseViewModel& vm, AssetManager& assets, ToolId id, const std::string& param) {
    const std::string stage = stage_of(param);
    const std::string arg = arg_of(param);

    switch (id) {
    case ToolId::UhfScan:
        return make_scan(vm, assets);
    case ToolId::UhfDetails: {
        std::string epc = arg;
        if (stage == "epc") epc = arg;
        if (epc.empty()) epc = tools::uhf::load_settings().last_epc;
        return make_details(vm, assets, epc);
    }
    case ToolId::UhfRead: {
        std::string epc = arg;
        if (stage == "epc") {
            const auto pipe = arg.find('|');
            if (pipe != std::string::npos) {
                epc = arg.substr(0, pipe);
                if (arg.substr(pipe + 1) == "tid") return make_read_run(vm, assets, epc, tools::uhf::kBankTid);
            } else {
                epc = arg;
            }
        }
        if (epc.empty()) epc = tools::uhf::load_settings().last_epc;
        return make_read_menu(vm, assets, epc);
    }
    case ToolId::UhfReadPaste:
        return make_prompt(vm, assets, tr("Read EPC"), tr("EPC hex"), "",
                           [&vm](const std::string& v) { nav(vm, ToolId::UhfRead, "epc", v); });
    case ToolId::UhfReadRun: {
        // epc|bank
        std::string epc = arg;
        uint8_t bank = tools::uhf::kBankUser;
        const auto pipe = arg.find('|');
        if (pipe != std::string::npos) {
            epc = arg.substr(0, pipe);
            bank = static_cast<uint8_t>(std::stoi(arg.substr(pipe + 1)));
        }
        return make_read_run(vm, assets, epc, bank);
    }
    case ToolId::UhfWrite: {
        std::string epc = (stage == "epc") ? arg : tools::uhf::load_settings().last_epc;
        return make_write_menu(vm, assets, epc);
    }
    case ToolId::UhfWriteEpc: {
        std::string epc = (stage == "epc") ? arg : "";
        return make_write_hex(vm, assets, tr("New EPC"), epc, tools::uhf::kBankEpc, 1, true);
    }
    case ToolId::UhfWriteUser: {
        std::string epc = (stage == "epc") ? arg : "";
        return make_write_hex(vm, assets, tr("User hex"), epc, tools::uhf::kBankUser, 0, false);
    }
    case ToolId::UhfWriteAccess:
        return make_prompt(
            vm, assets, tr("Access pwd"), tr("8 hex digits"), "00000000",
            [&vm, arg](const std::string& hex) {
                std::vector<uint8_t> data;
                std::string err;
                if (!tools::uhf::validate_write_hex(hex, data, err) || data.size() != 4) return;
                nav(vm, ToolId::UhfWriteRun,
                    "epc", arg + "|" + std::to_string(tools::uhf::kBankReserved) + "|2|0|" +
                               tools::uhf::bytes_to_hex(data));
            },
            true);
    case ToolId::UhfWriteRun: {
        // epc|bank|addr|is_epc|hex
        std::string rest = arg;
        auto next = [&]() {
            const auto p = rest.find('|');
            std::string v = p == std::string::npos ? rest : rest.substr(0, p);
            rest = p == std::string::npos ? std::string() : rest.substr(p + 1);
            return v;
        };
        const std::string epc = next();
        const uint8_t bank = static_cast<uint8_t>(std::stoi(next()));
        const uint16_t addr = static_cast<uint16_t>(std::stoi(next()));
        const bool is_epc = next() == "1";
        std::vector<uint8_t> data;
        std::string err;
        tools::uhf::hex_to_bytes(next(), data, err);
        return make_write_run(vm, assets, epc, bank, addr, is_epc, data);
    }
    case ToolId::UhfClone: {
        std::string src = (stage == "epc") ? arg : "";
        return make_prompt(vm, assets, tr("Clone dest EPC"), tr("Destination EPC hex"), "",
                           [src](const std::string& dest) {
                               // Read source EPC bank / write to dest — guided via WriteEpc of src value.
                               // Minimal: copy EPC string onto dest.
                               std::vector<uint8_t> data;
                               std::string err;
                               if (!tools::uhf::hex_to_bytes(src, data, err)) return;
                               // Fire-and-forget session write
                               UhfHold hold;
                               std::vector<uint8_t> target;
                               tools::uhf::hex_to_bytes(dest, target, err);
                               hold.s->request_write_epc(target, data, 0, 0);
                           });
    }
    case ToolId::UhfLocate: {
        std::string epc = (stage == "epc") ? arg : "";
        return make_locate(vm, assets, epc);
    }
    case ToolId::UhfLibrary:
        return make_library(vm, assets);
    case ToolId::UhfLibImportJson:
        return make_prompt(vm, assets, tr("Import JSON"), tr("Path"), tools::uhf::data_dir_uhf() + "/library_export.json",
                           [](const std::string& path) {
                               auto tags = tools::uhf::load_library();
                               std::string err;
                               (void)tools::uhf::import_library_json(tags, path, err);
                           });
    case ToolId::UhfLockKill:
        return make_lock_menu(vm, assets);
    case ToolId::UhfLockRun: {
        const std::string mode = (stage == "mode") ? arg : "access";
        return make_prompt(vm, assets, tr("Confirm LOCK"), tr("Type LOCK"), "", [mode](const std::string& conf) {
            if (conf != "LOCK") return;
            auto cfg = tools::uhf::load_settings();
            if (cfg.last_epc.empty()) return;
            uint32_t ld = tools::uhf::kLockAccessPwd;
            if (mode == "epc")
                ld = tools::uhf::make_lock_payload(0, 0, 0, 0, 2, 2, 0, 0, 0, 0);
            else if (mode == "user")
                ld = tools::uhf::make_lock_payload(0, 0, 0, 0, 0, 0, 0, 0, 2, 2);
            else if (mode == "perma_user")
                ld = tools::uhf::make_lock_payload(0, 0, 0, 0, 0, 0, 0, 0, 2, 3);
            UhfHold hold;
            std::vector<uint8_t> epc;
            std::string err;
            tools::uhf::hex_to_bytes(cfg.last_epc, epc, err);
            hold.s->request_lock(epc, ld, 0);
            for (int i = 0; i < 40; ++i) {
                auto sn = hold.s->snapshot();
                if (!sn.op_result.empty() && sn.op_result != "Ready") {
                    tools::uhf::append_lockkill_log("LOCK", cfg.last_epc, sn.op_result);
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        });
    }
    case ToolId::UhfKill:
        return make_prompt(
            vm, assets, tr("Kill password"), tr("8 hex + confirm next"), "",
            [&vm](const std::string& pwd) { nav(vm, ToolId::UhfKillConfirm, "pwd", pwd); }, true);
    case ToolId::UhfKillConfirm: {
        const std::string pwd = (stage == "pwd") ? arg : "";
        return make_prompt(vm, assets, tr("Confirm KILL"), tr("Type KILL"), "", [pwd](const std::string& conf) {
            if (conf != "KILL") return;
            auto cfg = tools::uhf::load_settings();
            if (cfg.last_epc.empty()) return;
            std::vector<uint8_t> pb;
            std::string err;
            if (!tools::uhf::hex_to_bytes(pwd, pb, err) || pb.size() != 4) return;
            uint32_t kp = (uint32_t(pb[0]) << 24) | (uint32_t(pb[1]) << 16) | (uint32_t(pb[2]) << 8) | pb[3];
            UhfHold hold;
            std::vector<uint8_t> epc;
            tools::uhf::hex_to_bytes(cfg.last_epc, epc, err);
            hold.s->request_kill(epc, kp);
            for (int i = 0; i < 40; ++i) {
                auto sn = hold.s->snapshot();
                if (!sn.op_result.empty() && sn.op_result != "Ready") {
                    tools::uhf::append_lockkill_log("KILL", cfg.last_epc, sn.op_result);
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        });
    }
    case ToolId::UhfSettings:
        return make_settings(vm, assets);
    case ToolId::UhfSetRegion:
        return make_region_picker(vm, assets, ToolId::UhfSettings);
    case ToolId::UhfAboutRegion:
        return make_doc(vm, assets, tr("Regions"),
                        tr("Pick the region where you are allowed to transmit.\n"
                        "Antenna is tuned near 922 MHz; Europe (~866) and China 800 (~840) read worse.\n"
                        "Japan / Taiwan / Malaysia are not in the module command set."));
    case ToolId::UhfSetPower:
        return make_prompt(vm, assets, tr("TX power"), "18-26 dBm",
                           std::to_string(tools::uhf::load_settings().power_dbm), [](const std::string& v) {
                               auto cfg = tools::uhf::load_settings();
                               cfg.power_dbm = std::clamp(std::stoi(v), 18, 26);
                               tools::uhf::save_settings(cfg);
                               UhfHold hold;
                               hold.s->request_set_power(cfg.power_dbm);
                           });
    case ToolId::UhfSetSession:
        return make_prompt(vm, assets, tr("Session"), "0-3", std::to_string(tools::uhf::load_settings().session),
                           [](const std::string& v) {
                               auto cfg = tools::uhf::load_settings();
                               cfg.session = static_cast<uint8_t>(std::clamp(std::stoi(v), 0, 3));
                               tools::uhf::save_settings(cfg);
                               UhfHold hold;
                               hold.s->request_set_query(cfg.session, cfg.target, cfg.q);
                           });
    case ToolId::UhfSetQ:
        return make_prompt(vm, assets, "Q", "0-15", std::to_string(tools::uhf::load_settings().q),
                           [](const std::string& v) {
                               auto cfg = tools::uhf::load_settings();
                               cfg.q = static_cast<uint8_t>(std::clamp(std::stoi(v), 0, 15));
                               tools::uhf::save_settings(cfg);
                               UhfHold hold;
                               hold.s->request_set_query(cfg.session, cfg.target, cfg.q);
                           });
    case ToolId::UhfSetTimeout:
        return make_prompt(vm, assets, tr("Scan timeout"), tr("seconds"),
                           std::to_string(tools::uhf::load_settings().scan_timeout_s), [](const std::string& v) {
                               auto cfg = tools::uhf::load_settings();
                               cfg.scan_timeout_s = std::max(0, std::stoi(v));
                               tools::uhf::save_settings(cfg);
                           });
    case ToolId::UhfSetLowBat:
        return make_prompt(vm, assets, tr("Low battery stop (%)"), tr("0 = off"),
                           std::to_string(tools::uhf::load_settings().low_bat_pct), [](const std::string& v) {
                               auto cfg = tools::uhf::load_settings();
                               cfg.low_bat_pct = std::clamp(std::stoi(v), 0, 50);
                               tools::uhf::save_settings(cfg);
                           });
    case ToolId::UhfSetUart:
        return make_prompt(vm, assets, tr("UART path"), platform::default_serial_tty(), tools::uhf::load_settings().uart,
                           [](const std::string& v) {
                               auto cfg = tools::uhf::load_settings();
                               cfg.uart = v;
                               tools::uhf::save_settings(cfg);
                           });
    case ToolId::UhfSetName: {
        // epc|current
        std::string epc = arg;
        std::string cur;
        const auto pipe = arg.find('|');
        if (pipe != std::string::npos) {
            epc = arg.substr(0, pipe);
            cur = arg.substr(pipe + 1);
        }
        return make_prompt(vm, assets, tr("Name"), tr("Friendly name"), cur, [epc](const std::string& name) {
            auto lib = tools::uhf::load_library();
            tools::uhf::LibraryTag row;
            row.epc = epc;
            row.name = name;
            tools::uhf::upsert_library(lib, row);
            tools::uhf::save_library(lib);
        });
    }
    case ToolId::UhfSetNotes: {
        std::string epc = (stage == "epc") ? arg : arg;
        return make_prompt(vm, assets, tr("Notes"), tr("Notes"), "", [epc](const std::string& notes) {
            auto lib = tools::uhf::load_library();
            tools::uhf::LibraryTag row;
            row.epc = epc;
            row.notes = notes;
            tools::uhf::upsert_library(lib, row);
            tools::uhf::save_library(lib);
        });
    }
    case ToolId::UhfInfo:
        return make_info(vm, assets);
    case ToolId::UhfDebug:
        return make_debug(vm, assets);
    default:
        return nullptr;
    }
}

} // namespace app
