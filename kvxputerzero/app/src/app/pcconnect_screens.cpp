#include "pcconnect_screens.h"
#include "i18n.h"

#include "doc_screen.h"
#include "options_list_screen.h"
#include "pcconnect_tty.h"
#include "prompt_screen.h"
#include "run_screen.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace app {
namespace {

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

Screen make_prompt(VM& vm, AssetManager& assets, const std::string& title, const std::string& hint,
                   const std::string& initial, screen::PromptScreen::ConfirmFn fn) {
    return std::make_unique<screen::PromptScreen>(vm, assets, title, hint, initial, std::move(fn), false);
}

Screen make_run(VM& vm, AssetManager& assets, const std::string& title, Worker worker,
                screen::RunScreen::DoneFn on_done = {}) {
    return std::make_unique<screen::RunScreen>(vm, assets, title, std::move(worker), std::move(on_done));
}

Screen make_info(VM& vm, AssetManager& assets, const std::string& title, const std::string& text) {
    return std::make_unique<screen::DocScreen>(vm, assets, title, text);
}

std::mutex g_mu;
std::vector<platform::PcConnectDevice> g_devs;
std::map<std::string, std::unique_ptr<platform::PcConnectSession>> g_sess;

void close_sessions() {
    for (auto& kv : g_sess) {
        if (kv.second) kv.second->close();
    }
    g_sess.clear();
}

platform::PcConnectDevice* find_dev(const std::string& mac) {
    for (auto& d : g_devs) {
        if (d.mac == mac) return &d;
    }
    return nullptr;
}

bool device_has(const platform::PcConnectDevice& d, const std::string& tool) {
    if (d.apps.empty()) return true;
    for (const auto& a : d.apps) {
        if (a == tool) return true;
    }
    return false;
}

platform::PcConnectSession* session_for(const platform::PcConnectDevice& d, std::string& error) {
    auto& slot = g_sess[d.mac];
    if (!slot) slot = std::make_unique<platform::PcConnectSession>();
    if (!slot->is_open()) {
        if (!slot->open(d.port, error)) return nullptr;
    }
    return slot.get();
}

std::string start_cmd(const std::string& tool) {
    if (tool == "gpio") return "gpio read 1";
    if (tool == "cli") return {};
    if (tool == "nfc.manage") return "nfc.manage start";
    if (tool == "ir.tx" || tool == "ir.tx_raw") return {};
    if (tool == "rf.tx") return "rf.tx";
    return tool + " start";
}

std::string format_event(const std::string& line) {
    const std::string evt = platform::json_get_string(line, "evt");
    if (evt == "cli") return platform::json_get_string(line, "text");
    if (evt == "rfid") return "UID " + platform::json_get_string(line, "uid");
    if (evt == "gps") {
        const bool data = platform::json_get_bool(line, "data", false);
        const bool fix = platform::json_get_bool(line, "fix", false);
        if (!data) return "GPS no-data";
        if (!fix) return "GPS no-fix " + line;
        return "GPS fix " + line;
    }
    return line;
}

Worker scan_worker(VM& vm) {
    return [&vm](Cancel& cancel, const Log& log, const Status& status) {
        status("Scanning USB…");
        {
            std::lock_guard<std::mutex> lock(g_mu);
            close_sessions();
        }
        std::string err;
        auto found = platform::pcconnect_scan(err);
        if (cancel.load()) return;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_devs = found;
        }
        if (found.empty()) {
            log(err.empty() ? "no device answered hello" : err);
            return;
        }
        for (const auto& d : found) {
            log((d.board.empty() ? d.name : d.board) + "  " + d.mac + "  " + d.port);
            log(std::string("  ready=") + (d.ready ? "yes" : "no") + "  tools=" +
                std::to_string(d.apps.size()));
        }
        (void)vm;
    };
}

screen::RunScreen::DoneFn scan_done(VM& vm) {
    return [&vm](bool cancelled) {
        if (cancelled) return false;
        std::vector<platform::PcConnectDevice> devs;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            devs = g_devs;
        }
        if (devs.empty()) return false;
        if (devs.size() == 1) nav(vm, ToolId::PcConnectDevices, "dev", devs[0].mac);
        else nav(vm, ToolId::PcConnectDevices, "list");
        return true;
    };
}

Worker run_tool_worker(std::string mac, std::string tool, std::string extra) {
    return [mac, tool, extra](Cancel& cancel, const Log& log, const Status& status) {
        platform::PcConnectDevice dev;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            auto* d = find_dev(mac);
            if (!d) {
                log("device not in last scan");
                return;
            }
            dev = *d;
        }
        std::string err;
        platform::PcConnectSession* sess = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            sess = session_for(dev, err);
        }
        if (!sess) {
            log(err);
            return;
        }
        platform::PcConnectDevice hello;
        if (!sess->ensure_ready(hello, err)) {
            log(err);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (auto* d = find_dev(mac)) *d = hello;
        }
        status((hello.board.empty() ? hello.name : hello.board) + " " + hello.mac);

        std::string cmd = extra;
        if (cmd.empty()) cmd = start_cmd(tool);
        if (tool == "cli") cmd = "cli " + extra;
        if (cmd.empty()) {
            log("this tool needs extra input");
            return;
        }
        if (!sess->write_line(cmd, err)) {
            log(err);
            return;
        }
        log("> " + cmd);

        while (!cancel.load()) {
            bool hangup = false;
            std::string line = sess->read_line(200, hangup);
            if (hangup) {
                log("device disconnected");
                break;
            }
            if (line.empty() || line[0] != '{') continue;
            log(format_event(line));
            const std::string evt = platform::json_get_string(line, "evt");
            if (tool == "cli" && (evt == "ack" || evt == "err") &&
                platform::json_get_string(line, "cmd") == "cli") {
                break;
            }
            if (tool == "send" && (evt == "ack" || evt == "err")) break;
            if (evt == "err") break;
            if (evt == "bye") break;
        }
        sess->stop(err);
    };
}

Screen make_device_list(VM& vm, AssetManager& assets) {
    std::vector<platform::PcConnectDevice> devs;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        devs = g_devs;
    }
    if (devs.empty()) {
        return make_run(vm, assets, tr("PC Connect devices"), scan_worker(vm), scan_done(vm));
    }
    std::vector<MenuEntry> e;
    e.push_back({tr("Rescan"), [&vm]() { nav(vm, ToolId::PcConnectDevices, "scan"); }});
    for (const auto& d : devs) {
        const auto mac = d.mac;
        std::string label = (d.board.empty() ? d.name : d.board) + "  " + mac;
        label += "  " + std::to_string(d.apps.size()) + " tools";
        e.push_back({label, [&vm, mac]() { nav(vm, ToolId::PcConnectDevices, "dev", mac); }});
    }
    if (devs.size() > 1) {
        e.push_back({tr("Run a tool…"), [&vm]() { nav(vm, ToolId::PcConnectDevices, "tools"); }});
    }
    return make_options(vm, assets, tr("PC Connect devices"), std::move(e));
}

std::vector<std::string> union_tools() {
    std::vector<std::string> out;
    std::lock_guard<std::mutex> lock(g_mu);
    for (const auto& d : g_devs) {
        for (const auto& a : d.apps) {
            bool seen = false;
            for (const auto& x : out)
                if (x == a) seen = true;
            if (!seen) out.push_back(a);
        }
        if (d.apps.empty()) {
            for (const char* a : {"cli", "rfid.read", "gps.read", "nfc.manage"}) {
                bool seen = false;
                for (const auto& x : out)
                    if (x == a) seen = true;
                if (!seen) out.push_back(a);
            }
        }
    }
    return out;
}

void launch_tool(VM& vm, const std::string& tool) {
    std::vector<platform::PcConnectDevice> capable;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        for (const auto& d : g_devs) {
            if (device_has(d, tool)) capable.push_back(d);
        }
    }
    if (capable.empty()) return;
    if (capable.size() == 1) {
        nav(vm, ToolId::PcConnectDevices, "go", capable[0].mac + "|" + tool);
        return;
    }
    nav(vm, ToolId::PcConnectDevices, "pick", tool);
}

Screen make_nfc_menu(VM& vm, AssetManager& assets, const std::string& mac) {
    std::vector<MenuEntry> e;
    auto run = [&vm, mac](const std::string& cmd) {
        return [&vm, mac, cmd]() { nav(vm, ToolId::PcConnectDevices, "send", mac + "|" + cmd); };
    };
    e.push_back({tr("Manage start"), run("nfc.manage start")});
    e.push_back({tr("Live read"), run("nfc.read start")});
    e.push_back({tr("Read once"), run("nfc.read once")});
    e.push_back({tr("List files"), run("nfc.files list")});
    e.push_back({tr("Other nfc command"), [&vm, mac]() {
                     nav(vm, ToolId::PcConnectDevices, "nfcask", mac);
                 }});
    return make_options(vm, assets, tr("NFC"), std::move(e));
}

Screen make_tool_list(VM& vm, AssetManager& assets, const std::string& mac) {
    platform::PcConnectDevice dev;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (auto* d = find_dev(mac)) {
            dev = *d;
            found = true;
        } else if (g_devs.size() == 1) {
            dev = g_devs[0];
            found = true;
        }
    }
    if (!found && mac.empty()) {
        std::vector<MenuEntry> e;
        for (const auto& tool : union_tools()) {
            e.push_back({tool, [&vm, tool]() { launch_tool(vm, tool); }});
        }
        return make_options(vm, assets, tr("PC Connect tools"), std::move(e));
    }
    if (!found) return make_info(vm, assets, tr("PC Connect"), "Unknown device. Rescan.");
    std::vector<MenuEntry> e;
    auto apps = dev.apps;
    if (apps.empty()) apps = {"cli", "rfid.read", "gps.read"};
    for (const auto& tool : apps) {
        e.push_back({tool, [&vm, mac, tool]() { nav(vm, ToolId::PcConnectDevices, "go", mac + "|" + tool); }});
    }
    e.push_back({tr("PaHub settings"), [&vm, mac]() { nav(vm, ToolId::PcConnectDevices, "pahub", mac); }});
    return make_options(vm, assets, (dev.board.empty() ? "PC Connect" : dev.board) + " tools", std::move(e));
}

Screen make_pick_device(VM& vm, AssetManager& assets, const std::string& tool) {
    std::vector<MenuEntry> e;
    std::lock_guard<std::mutex> lock(g_mu);
    for (const auto& d : g_devs) {
        if (!device_has(d, tool)) continue;
        const auto mac = d.mac;
        e.push_back({(d.board.empty() ? d.name : d.board) + "  " + mac,
                     [&vm, mac, tool]() { nav(vm, ToolId::PcConnectDevices, "go", mac + "|" + tool); }});
    }
    return make_options(vm, assets, tr("Which device?"), std::move(e));
}

Screen make_go(VM& vm, AssetManager& assets, const std::string& spec) {
    const auto bar = spec.find('|');
    if (bar == std::string::npos) return make_info(vm, assets, "PC Connect", "Bad tool spec");
    const std::string mac = spec.substr(0, bar);
    const std::string tool = spec.substr(bar + 1);
    if (tool == "cli") {
        return make_prompt(vm, assets, tr("CLI command"), "i2c", "i2c",
                           [&vm, mac](const std::string& cmd) {
                               nav(vm, ToolId::PcConnectDevices, "clirun", mac + "|" + cmd);
                           });
    }
    if (tool == "nfc.manage") return make_nfc_menu(vm, assets, mac);
    if (tool == "ir.tx") {
        return make_prompt(vm, assets, tr("IR TX"), "NEC 00 FF", "NEC 00 FF",
                           [&vm, mac](const std::string& args) {
                               nav(vm, ToolId::PcConnectDevices, "send", mac + "|ir.tx " + args);
                           });
    }
    if (tool == "ir.tx_raw") {
        return make_prompt(vm, assets, tr("IR TX raw"), "38000 9000 4500", "",
                           [&vm, mac](const std::string& args) {
                               nav(vm, ToolId::PcConnectDevices, "send", mac + "|ir.tx_raw " + args);
                           });
    }
    if (tool == "gpio") {
        return make_prompt(vm, assets, tr("GPIO"), "read 1", "read 1",
                           [&vm, mac](const std::string& args) {
                               nav(vm, ToolId::PcConnectDevices, "send", mac + "|gpio " + args);
                           });
    }
    return make_run(vm, assets, tool, run_tool_worker(mac, tool, {}));
}

} // namespace

Screen make_pcconnect_tool_screen(VM& vm, AssetManager& assets, ToolId id, const std::string& param) {
    if (id != ToolId::PcConnectDevices) return nullptr;
    const Stage st = parse_stage(param);
    if (st.name.empty() || st.name == "scan") {
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_devs.clear();
        }
        return make_run(vm, assets, tr("PC Connect devices"), scan_worker(vm), scan_done(vm));
    }
    if (st.name == "list") return make_device_list(vm, assets);
    if (st.name == "dev") return make_tool_list(vm, assets, st.arg);
    if (st.name == "tools") return make_tool_list(vm, assets, {});
    if (st.name == "pick") return make_pick_device(vm, assets, st.arg);
    if (st.name == "go") return make_go(vm, assets, st.arg);
    if (st.name == "clirun") {
        const auto bar = st.arg.find('|');
        if (bar == std::string::npos) return make_info(vm, assets, "PC Connect", "Bad CLI");
        return make_run(vm, assets, tr("CLI"),
                        run_tool_worker(st.arg.substr(0, bar), "cli", st.arg.substr(bar + 1)));
    }
    if (st.name == "send") {
        const auto bar = st.arg.find('|');
        if (bar == std::string::npos) return make_info(vm, assets, "PC Connect", "Bad send");
        const std::string cmd = st.arg.substr(bar + 1);
        const auto sp = cmd.find(' ');
        const std::string tool = sp == std::string::npos ? cmd : cmd.substr(0, sp);
        return make_run(vm, assets, tool, run_tool_worker(st.arg.substr(0, bar), tool, cmd));
    }
    if (st.name == "nfcask") {
        const std::string mac = st.arg;
        return make_prompt(vm, assets, tr("NFC command"), "nfc.read once", "nfc.read once",
                           [&vm, mac](const std::string& cmd) {
                               nav(vm, ToolId::PcConnectDevices, "send", mac + "|" + cmd);
                           });
    }
    if (st.name == "pahub") {
        const std::string mac = st.arg;
        std::vector<MenuEntry> e;
        e.push_back({tr("Enable PaHub"), [&vm, mac]() {
                         nav(vm, ToolId::PcConnectDevices, "clirun", mac + "|settings pahubEnabled 1");
                     }});
        e.push_back({tr("Assign channel"), [&vm, mac]() {
                         nav(vm, ToolId::PcConnectDevices, "pahubask", mac);
                     }});
        return make_options(vm, assets, tr("PaHub"), std::move(e));
    }
    if (st.name == "pahubask") {
        const std::string mac = st.arg;
        return make_prompt(vm, assets, tr("PaHub channel"), "pahubCh0 RFID2", "pahubCh0 RFID2",
                           [&vm, mac](const std::string& args) {
                               nav(vm, ToolId::PcConnectDevices, "clirun", mac + "|settings " + args);
                           });
    }
    return make_device_list(vm, assets);
}

} // namespace app
