#include "audio_bypass.h"

#include "sandbox.h"

#include <systemd/sd-bus.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform::btsink {
namespace {

constexpr const char* kAgentPath = "/kvx/audiobypass/agent";

// ---- shell helpers (control + metadata via busctl / pactl) ----
std::string run_capture(const std::string& cmd) {
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) return "";
    std::string out;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) out += buf;
    pclose(fp);
    return out;
}
bool have_cmd(const char* name) {
    return system((std::string("command -v ") + name + " >/dev/null 2>&1").c_str()) == 0;
}
void sh(const std::string& cmd) { system((cmd + " >/dev/null 2>&1").c_str()); }

// ---- busctl property helpers ----
std::vector<std::string> bluez_paths() {
    std::vector<std::string> out;
    const std::string tree = run_capture("busctl --system tree org.bluez 2>/dev/null");
    size_t pos = 0;
    while ((pos = tree.find("/org/bluez/hci", pos)) != std::string::npos) {
        size_t end = pos;
        while (end < tree.size() && (std::isalnum((unsigned char)tree[end]) || tree[end] == '/' ||
                                     tree[end] == '_'))
            ++end;
        out.push_back(tree.substr(pos, end - pos));
        pos = end;
    }
    return out;
}
std::string get_prop(const std::string& path, const std::string& iface, const std::string& prop) {
    return run_capture("busctl --system get-property org.bluez '" + path + "' " + iface + " " + prop +
                       " 2>/dev/null");
}
std::string parse_string(const std::string& blob) {
    const auto a = blob.find('"');
    if (a == std::string::npos) return "";
    const auto b = blob.find('"', a + 1);
    if (b == std::string::npos) return "";
    return blob.substr(a + 1, b - a - 1);
}
bool parse_bool(const std::string& blob) { return blob.find("true") != std::string::npos; }
std::string dict_string(const std::string& blob, const std::string& key) {
    const std::string needle = "\"" + key + "\" s \"";
    const auto p = blob.find(needle);
    if (p == std::string::npos) return "";
    const auto start = p + needle.size();
    const auto end = blob.find('"', start);
    if (end == std::string::npos) return "";
    return blob.substr(start, end - start);
}
long dict_uint(const std::string& blob, const std::string& key) {
    for (const char* ty : {"\" u ", "\" x ", "\" i "}) {
        const std::string needle = "\"" + key + ty;
        const auto p = blob.find(needle);
        if (p == std::string::npos) continue;
        return std::strtol(blob.c_str() + p + needle.size(), nullptr, 10);
    }
    return 0;
}
std::string addr_from_path(const std::string& path) {
    const auto p = path.find("/dev_");
    if (p == std::string::npos) return "";
    std::string a = path.substr(p + 5, 17);
    for (char& c : a)
        if (c == '_') c = ':';
    return a;
}
bool is_device_path(const std::string& path) {
    const auto p = path.find("/dev_");
    if (p == std::string::npos) return false;
    return path.find('/', p + 1) == std::string::npos;
}
std::string adapter_path() {
    for (const auto& p : bluez_paths()) {
        if (p.find("/dev_") != std::string::npos) continue;
        // "/org/bluez/hciN" -> exactly three '/'
        if (std::count(p.begin(), p.end(), '/') == 3) return p;
    }
    return "/org/bluez/hci0";
}
std::string dev_path(const std::string& addr) {
    std::string a = addr;
    for (char& c : a)
        if (c == ':') c = '_';
    return adapter_path() + "/dev_" + a;
}
const char* codec_name(long v) {
    switch (v) {
    case 0: return "SBC";
    case 1: return "MP3";
    case 2: return "AAC";
    case 4: return "aptX";
    default: return "BT";
    }
}
std::string device_alias(const std::string& devpath) {
    std::string n = parse_string(get_prop(devpath, "org.bluez.Device1", "Alias"));
    if (n.empty()) n = parse_string(get_prop(devpath, "org.bluez.Device1", "Name"));
    if (n.empty()) n = addr_from_path(devpath);
    return n;
}

NowPlaying query_now_playing(std::string* player_out = nullptr,
                             std::string* transport_out = nullptr) {
    NowPlaying out;
    const auto paths = bluez_paths();
    std::string dev;
    for (const auto& p : paths)
        if (is_device_path(p) && parse_bool(get_prop(p, "org.bluez.Device1", "Connected"))) {
            dev = p;
            break;
        }
    if (dev.empty()) return out;
    out.connected = true;
    out.addr = addr_from_path(dev);
    out.device = device_alias(dev);

    // A device can expose several MediaPlayer1 objects (player0, player2, ...)
    // plus sub-objects (player0/Filesystem, player0/NowPlaying) — common on
    // iPhones. Match only a direct playerN object (not its sub-folders) and pick
    // the one that actually has a playback Status; otherwise the empty metadata
    // of a secondary/inactive player clobbers the real track and the transport
    // control targets the wrong player.
    const std::string prefix = dev + "/player";
    std::string chosen;
    for (const auto& p : paths) {
        if (p.rfind(prefix, 0) != 0) continue;                      // not under dev/playerN
        if (p.find('/', prefix.size()) != std::string::npos) continue;  // a sub-object, skip
        if (chosen.empty()) chosen = p;                             // fallback: first player
        const std::string st = parse_string(get_prop(p, "org.bluez.MediaPlayer1", "Status"));
        if (!st.empty()) {                                          // an active player: prefer it
            chosen = p;
            break;
        }
    }
    if (!chosen.empty()) {
        if (player_out) *player_out = chosen;  // for transport control (no re-scan)
        out.status = parse_string(get_prop(chosen, "org.bluez.MediaPlayer1", "Status"));
        const std::string pos = get_prop(chosen, "org.bluez.MediaPlayer1", "Position");
        const auto sp = pos.find(' ');
        if (sp != std::string::npos) out.position_s = std::atoi(pos.c_str() + sp) / 1000;
        const std::string track = get_prop(chosen, "org.bluez.MediaPlayer1", "Track");
        out.title = dict_string(track, "Title");
        out.artist = dict_string(track, "Artist");
        out.album = dict_string(track, "Album");
        out.duration_s = static_cast<int>(dict_uint(track, "Duration") / 1000);
    }

    // Codec + live stream state live on the MediaTransport1 (the fdN object
    // under the device). The transport State ("active"/"idle"/"pending") tells
    // us whether audio is *actually* flowing, which is reliable even when a
    // phone's AVRCP Status is stuck (iPhones report a permanent stale "paused").
    std::string xport, xport_state;
    for (const auto& p : paths) {
        if (p.rfind(dev + "/", 0) != 0) continue;
        if (out.codec.empty()) {
            const std::string c = get_prop(p, "org.bluez.MediaTransport1", "Codec");
            const auto sp = c.find(' ');
            if (sp != std::string::npos) out.codec = codec_name(std::atol(c.c_str() + sp));
        }
        if (xport_state.empty()) {
            const std::string st = parse_string(get_prop(p, "org.bluez.MediaTransport1", "State"));
            if (!st.empty()) {
                xport = p;
                xport_state = st;
            }
        }
    }
    if (!xport_state.empty()) {
        if (transport_out) *transport_out = xport;  // for the play/pause toggle
        // Trust the real stream state over the (often stale) AVRCP status.
        out.status = (xport_state == "active") ? "playing" : "paused";
    }
    return out;
}

// ---- state + native agent ----
struct Manager {
    std::mutex m;
    std::thread worker;
    std::atomic<bool> running{false};
    std::atomic<bool> pairing{false};
    std::atomic<int> answer{0};  // 0 none, 1 accept, 2 deny (UI -> worker)

    NowPlaying np;                // guarded by m
    std::string player_path;      // guarded by m: resolved MediaPlayer1 path for transport
    std::string transport_path;   // guarded by m: resolved MediaTransport1 path (stream state)
    bool pair_pending = false;    // guarded by m
    std::string pair_dev, pair_key, trusted_addr;

    sd_bus* bus = nullptr;              // worker thread only
    sd_bus_slot* slot = nullptr;        // worker thread only
    sd_bus_message* pending = nullptr;  // worker thread only (deferred reply)

    int loop_mod = -1;  // pactl module-loopback index routing BT audio -> sink
    int pw_pid = 0;     // pw-loopback pid (native PipeWire fallback, no pactl)
    int ba_pid = 0;     // bluealsa-aplay pid (BlueALSA backend, no PipeWire BT node)
    std::atomic<bool> ba_conflict{false};  // a root bluealsa-aplay holds the PCM
    std::string loop_src, loop_sink;
};
Manager g;

// The incoming Bluetooth audio appears as a PipeWire/Pulse "source"; it is not a
// playback stream, so it must be looped to the output sink to be heard. Devices
// vary in which CLI is present: PulseAudio / pipewire-pulse ship `pactl`, while a
// bare PipeWire + WirePlumber image may only ship `pw-loopback` / `pw-link`. We
// support both so audio flows regardless of the stack.
bool have_pactl() { return have_cmd("pactl"); }
bool have_pw() { return have_cmd("pw-loopback") && have_cmd("pw-link"); }

std::string node_before_colon(const std::string& line) {
    const auto c = line.find(':');
    return c == std::string::npos ? std::string() : line.substr(0, c);
}

// --- pactl (PulseAudio / pipewire-pulse) ---
std::string pactl_bt_source() {
    const std::string list = run_capture("pactl list short sources 2>/dev/null");
    size_t pos = 0;
    while (pos < list.size()) {
        const auto nl = list.find('\n', pos);
        const std::string line =
            list.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? list.size() : nl + 1;
        if (line.find("bluez") == std::string::npos) continue;
        if (line.find(".monitor") != std::string::npos) continue;  // sink monitor, not the phone
        const auto t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const auto t2 = line.find('\t', t1 + 1);
        return line.substr(t1 + 1, (t2 == std::string::npos ? line.size() : t2) - t1 - 1);
    }
    return "";
}
std::string pactl_default_sink() {
    std::string d = run_capture("pactl get-default-sink 2>/dev/null");
    while (!d.empty() && (d.back() == '\n' || d.back() == '\r')) d.pop_back();
    return d;
}

// --- native PipeWire (pw-link node discovery) ---
// pw-link -o lists output ports ("node:port"); the phone's A2DP source exposes
// capture_* ports on a bluez_input node. pw-link -i lists input (playback) ports.
std::string pw_bt_source() {
    const std::string list = run_capture("pw-link -o 2>/dev/null");
    size_t pos = 0;
    while (pos < list.size()) {
        const auto nl = list.find('\n', pos);
        std::string line = list.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? list.size() : nl + 1;
        if (line.find("bluez") == std::string::npos) continue;
        if (line.find("monitor") != std::string::npos) continue;
        const std::string node = node_before_colon(line);
        if (!node.empty()) return node;
    }
    return "";
}
std::string pw_sink_node() {
    const std::string list = run_capture("pw-link -i 2>/dev/null");
    std::string first;
    size_t pos = 0;
    while (pos < list.size()) {
        const auto nl = list.find('\n', pos);
        std::string line = list.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? list.size() : nl + 1;
        if (line.find("playback") == std::string::npos) continue;
        if (line.find("bluez") != std::string::npos) continue;  // don't loop back to a BT sink
        const std::string node = node_before_colon(line);
        if (node.empty()) continue;
        if (line.find("alsa_output") != std::string::npos) return node;  // real hardware, preferred
        if (first.empty()) first = node;
    }
    return first;
}

void unload_loopback() {
    if (g.loop_mod >= 0) {
        sh("pactl unload-module " + std::to_string(g.loop_mod));
        g.loop_mod = -1;
    }
    if (g.pw_pid > 0) {
        sh("kill " + std::to_string(g.pw_pid));
        g.pw_pid = 0;
    }
    if (g.ba_pid > 0) {
        sh("kill " + std::to_string(g.ba_pid));
        g.ba_pid = 0;
    }
    g.loop_src.clear();
    g.loop_sink.clear();
}

// Keep a route alive from the phone's A2DP audio to the speaker while connected.
// Order of preference:
//   1. PipeWire exposes a `bluez_input` source  -> module-loopback (pactl) or
//      pw-loopback to the output sink.
//   2. No PipeWire BT node, but `bluealsa-aplay` exists -> BlueALSA owns the A2DP
//      endpoint (typical on Raspberry Pi images); pump it straight to ALSA.
void ensure_loopback(bool connected, const std::string& addr) {
    if (!connected) {
        unload_loopback();
        return;
    }

    const bool pactl = have_pactl();
    const bool pw = have_pw();

    // --- 1. PipeWire path (only if a Bluetooth source node actually exists) ---
    if (pactl || pw) {
        const std::string src = pactl ? pactl_bt_source() : pw_bt_source();
        if (!src.empty()) {
            const std::string sink = pactl ? pactl_default_sink() : pw_sink_node();
            if (sink.empty()) return;
            if ((g.loop_mod >= 0 || g.pw_pid > 0) &&
                (src != g.loop_src || sink != g.loop_sink))
                unload_loopback();
            if (g.loop_mod >= 0 || g.pw_pid > 0) return;  // still valid
            if (pactl) {
                const std::string out = run_capture(
                    "pactl load-module module-loopback source='" + src + "' sink='" + sink +
                    "' latency_msec=120 2>/dev/null");
                const int mod = std::atoi(out.c_str());
                g.loop_mod = (mod > 0) ? mod : -1;
            } else {
                const std::string out = run_capture("pw-loopback -C '" + src + "' -P '" + sink +
                                                    "' >/dev/null 2>&1 & echo $!");
                g.pw_pid = std::atoi(out.c_str());
            }
            g.loop_src = src;
            g.loop_sink = sink;
            return;
        }
    }

    // --- 2. BlueALSA path (A2DP audio handled by bluez-alsa, not PipeWire) ---
    // Ghost OS already plays through PipeWire. bluealsa-aplay would open that
    // PCM and silence every other client, so stay on the Pulse route above.
    if (!is_ghostos() && have_cmd("bluealsa-aplay")) {
        // Our own player already running and healthy: it tracks the stream.
        if (g.ba_pid > 0 && ::kill(g.ba_pid, 0) == 0) {
            g.ba_conflict.store(false);
            return;
        }
        if (g.ba_pid > 0) g.ba_pid = 0;  // it died; allow a respawn

        // A root-owned bluealsa-aplay (the stock system service) holds the
        // single-reader PCM but, running as root, can't reach the user PipeWire,
        // so it plays nothing and blocks us too. Flag it; the UI stops it with
        // elevation, after which this cycle will spawn our own player.
        if (have_cmd("pgrep") &&
            !run_capture("pgrep -x -u root bluealsa-aplay 2>/dev/null").empty()) {
            g.ba_conflict.store(true);
            return;
        }
        g.ba_conflict.store(false);

        // A non-root bluealsa-aplay already running is a working user service:
        // leave it be rather than opening a second reader.
        if (have_cmd("pgrep") && !run_capture("pgrep -x bluealsa-aplay 2>/dev/null").empty())
            return;

        // Spawn our own, in the app's user session (inherits XDG_RUNTIME_DIR, so
        // ALSA `default` reaches PipeWire -> speaker). Empty MAC => all devices;
        // bluealsa-aplay keeps running and picks up the stream as it appears.
        //
        // Use bluealsa-aplay's default buffering. An oversized explicit buffer
        // (e.g. 1s) starves/stalls the ES8389 codec's PipeWire sink -- it holds
        // the shared PCM in a bad state and *all* audio (even a plain test tone)
        // drops to a single click. The defaults keep the stream healthy.
        const std::string mac = addr.empty() ? "00:00:00:00:00:00" : addr;
        const std::string out =
            run_capture("bluealsa-aplay '" + mac + "' >/dev/null 2>&1 & echo $!");
        g.ba_pid = std::atoi(out.c_str());
        g.loop_src = "bluealsa:" + mac;
    }
}

bool bluez_present() {
    return !run_capture("busctl --system tree org.bluez 2>/dev/null").empty();
}

// One generic BlueZ Agent1 handler. DisplayYesNo capability => the only user
// interaction is RequestConfirmation (numeric comparison): both sides show the
// same code and confirm. We defer that reply until the user answers; service
// authorization is auto-approved; code-entry methods are rejected (no typing).
int agent_cb(sd_bus_message* m, void* /*ud*/, sd_bus_error* err) {
    const char* member = sd_bus_message_get_member(m);
    const std::string name = member ? member : "";

    if (name == "RequestConfirmation") {
        const char* device = nullptr;
        uint32_t passkey = 0;
        sd_bus_message_read(m, "ou", &device, &passkey);
        char key[8];
        std::snprintf(key, sizeof(key), "%06u", passkey);
        std::string devname = device ? device_alias(device) : std::string();
        {
            std::lock_guard<std::mutex> lk(g.m);
            g.pair_key = key;
            g.pair_dev = devname;
            g.pair_pending = true;
        }
        g.answer.store(0);
        g.pending = sd_bus_message_ref(m);  // reply later from the worker loop
        return 1;                            // handled; reply deferred
    }
    if (name == "AuthorizeService" || name == "RequestAuthorization") {
        return sd_bus_reply_method_return(m, "");  // auto-approve (A2DP)
    }
    if (name == "Cancel") {
        if (g.pending) {
            sd_bus_message_unref(g.pending);
            g.pending = nullptr;
        }
        g.answer.store(0);
        std::lock_guard<std::mutex> lk(g.m);
        g.pair_pending = false;
        g.pair_key.clear();
        return sd_bus_reply_method_return(m, "");
    }
    if (name == "RequestPinCode" || name == "RequestPasskey") {
        // We never type codes; force the numeric-comparison path instead.
        return sd_bus_error_set_const(err, "org.bluez.Error.Rejected", "No input");
    }
    // Release, DisplayPinCode, DisplayPasskey, etc.
    return sd_bus_reply_method_return(m, "");
}

const sd_bus_vtable kAgentVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", agent_cb, 0),
    SD_BUS_METHOD("RequestPinCode", "o", "s", agent_cb, 0),
    SD_BUS_METHOD("DisplayPinCode", "os", "", agent_cb, 0),
    SD_BUS_METHOD("RequestPasskey", "o", "u", agent_cb, 0),
    SD_BUS_METHOD("DisplayPasskey", "ouq", "", agent_cb, 0),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", agent_cb, 0),
    SD_BUS_METHOD("RequestAuthorization", "o", "", agent_cb, 0),
    SD_BUS_METHOD("AuthorizeService", "os", "", agent_cb, 0),
    SD_BUS_METHOD("Cancel", "", "", agent_cb, 0),
    SD_BUS_VTABLE_END,
};

void set_adapter(const std::string& alias, bool discoverable) {
    const std::string a = adapter_path();
    sh("busctl --system set-property org.bluez '" + a + "' org.bluez.Adapter1 Powered b true");
    sh("busctl --system set-property org.bluez '" + a + "' org.bluez.Adapter1 Alias s '" + alias + "'");
    sh("busctl --system set-property org.bluez '" + a + "' org.bluez.Adapter1 Pairable b true");
    sh("busctl --system set-property org.bluez '" + a +
       "' org.bluez.Adapter1 PairableTimeout u 0");
    sh("busctl --system set-property org.bluez '" + a +
       "' org.bluez.Adapter1 DiscoverableTimeout u 0");
    sh("busctl --system set-property org.bluez '" + a + "' org.bluez.Adapter1 Discoverable b " +
       (discoverable ? "true" : "false"));
}

void worker_loop(std::string alias) {
    set_adapter(alias, true);

    if (sd_bus_open_system(&g.bus) >= 0) {
        sd_bus_add_object_vtable(g.bus, &g.slot, kAgentPath, "org.bluez.Agent1", kAgentVtable, nullptr);
        sd_bus_error e = SD_BUS_ERROR_NULL;
        sd_bus_message* r = nullptr;
        sd_bus_call_method(g.bus, "org.bluez", "/org/bluez", "org.bluez.AgentManager1",
                           "RegisterAgent", &e, &r, "os", kAgentPath, "DisplayYesNo");
        sd_bus_error_free(&e);
        if (r) sd_bus_message_unref(r);
        e = SD_BUS_ERROR_NULL;
        r = nullptr;
        sd_bus_call_method(g.bus, "org.bluez", "/org/bluez", "org.bluez.AgentManager1",
                           "RequestDefaultAgent", &e, &r, "o", kAgentPath);
        sd_bus_error_free(&e);
        if (r) sd_bus_message_unref(r);
    }

    int cycles = 0;
    while (g.running.load()) {
        if (g.bus) {
            while (sd_bus_process(g.bus, nullptr) > 0) {
            }
            // Send the deferred RequestConfirmation reply once the user answers.
            const int ans = g.answer.exchange(0);
            if (ans != 0 && g.pending) {
                if (ans == 1)
                    sd_bus_reply_method_return(g.pending, "");
                else
                    sd_bus_reply_method_errorf(g.pending, "org.bluez.Error.Rejected", "Rejected");
                sd_bus_message_unref(g.pending);
                g.pending = nullptr;
            }
            sd_bus_wait(g.bus, 300000);  // 300ms
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }

        // ~2s: metadata + keep discoverable / auto-trust. Each pass spawns a
        // burst of busctl queries, which is costly on the Pi Zero; 2s keeps the
        // now-playing display responsive without loading the CPU (and starving
        // the Bluetooth stack, which shows up as audio dropouts).
        if (++cycles >= 6) {
            cycles = 0;
            std::string player, xport;
            NowPlaying np = query_now_playing(&player, &xport);
            std::string to_trust;
            {
                std::lock_guard<std::mutex> lk(g.m);
                g.np = np;
                g.player_path = player;
                g.transport_path = xport;
                if (np.connected && !np.addr.empty() && np.addr != g.trusted_addr) {
                    g.trusted_addr = np.addr;
                    to_trust = np.addr;
                }
            }
            if (!to_trust.empty())
                sh("busctl --system set-property org.bluez '" + dev_path(to_trust) +
                   "' org.bluez.Device1 Trusted b true");
            if (g.pairing.load() && !np.connected)
                sh("busctl --system set-property org.bluez '" + adapter_path() +
                   "' org.bluez.Adapter1 Discoverable b true");
            ensure_loopback(np.connected, np.addr);  // route BT audio -> speaker
            // Surface the root bluealsa-aplay conflict even before a phone is
            // connected, so the UI can ask for elevation as soon as it opens.
            if (!is_ghostos() && g.ba_pid <= 0 && have_cmd("bluealsa-aplay"))
                g.ba_conflict.store(have_cmd("pgrep") &&
                    !run_capture("pgrep -x -u root bluealsa-aplay 2>/dev/null").empty());
        }
    }

    if (g.bus) {
        sd_bus_error e = SD_BUS_ERROR_NULL;
        sd_bus_message* r = nullptr;
        sd_bus_call_method(g.bus, "org.bluez", "/org/bluez", "org.bluez.AgentManager1",
                           "UnregisterAgent", &e, &r, "o", kAgentPath);
        sd_bus_error_free(&e);
        if (r) sd_bus_message_unref(r);
        if (g.pending) {
            sd_bus_message_unref(g.pending);
            g.pending = nullptr;
        }
        if (g.slot) {
            sd_bus_slot_unref(g.slot);
            g.slot = nullptr;
        }
        sd_bus_flush_close_unref(g.bus);
        g.bus = nullptr;
    }
}

}  // namespace

bool available() {
    static int cached = -1;
    if (cached < 0) cached = (have_cmd("busctl") && bluez_present()) ? 1 : 0;
    return cached == 1;
}

bool bluealsa_conflict() { return g.ba_conflict.load(); }

bool start(const std::string& alias, std::string& error) {
    if (!available()) {
        error = "Bluetooth not available";
        return false;
    }
    if (g.running.load()) {
        set_adapter(alias, g.pairing.load());
        return true;
    }
    g.running.store(true);
    g.pairing.store(true);
    g.worker = std::thread(worker_loop, alias);
    return true;
}

void stop() {
    if (!g.running.load()) return;
    g.running.store(false);
    if (g.worker.joinable()) g.worker.join();
    unload_loopback();
    g.ba_conflict.store(false);
    // Stop advertising on the way out; an active A2DP stream keeps playing.
    sh("busctl --system set-property org.bluez '" + adapter_path() +
       "' org.bluez.Adapter1 Discoverable b false");
}

void set_pairing_mode(bool on) {
    g.pairing.store(on);
    const std::string a = adapter_path();
    sh("busctl --system set-property org.bluez '" + a + "' org.bluez.Adapter1 Pairable b " +
       (on ? "true" : "false"));
    sh("busctl --system set-property org.bluez '" + a + "' org.bluez.Adapter1 Discoverable b " +
       (on ? "true" : "false"));
}
bool pairing_mode() { return g.pairing.load(); }

bool pair_request(PairRequest& out) {
    std::lock_guard<std::mutex> lk(g.m);
    out.pending = g.pair_pending;
    out.device = g.pair_dev;
    out.passkey = g.pair_key;
    return g.pair_pending;
}

void pair_respond(bool accept) {
    {
        std::lock_guard<std::mutex> lk(g.m);
        g.pair_pending = false;
        g.pair_key.clear();
        g.pair_dev.clear();
    }
    g.answer.store(accept ? 1 : 2);  // the worker sends the actual D-Bus reply
}

void poll(NowPlaying& out) {
    std::lock_guard<std::mutex> lk(g.m);
    out = g.np;
}

void transport(const char* action) {
    // Use the player path the worker already resolved, so a key press doesn't
    // repeat the busctl tree scan.
    std::string player, xport;
    {
        std::lock_guard<std::mutex> lk(g.m);
        player = g.player_path;
        xport = g.transport_path;
    }
    if (player.empty()) return;
    std::string method;
    if (std::string(action) == "next") {
        method = "Next";
    } else if (std::string(action) == "previous") {
        method = "Previous";
    } else {
        // Play/pause toggle: decide from whether audio is *actually* flowing,
        // read live at keypress time. Prefer the A2DP transport State (reliable)
        // over the AVRCP Status, which some phones (iPhones) leave stuck at
        // "paused" forever. Reading live also avoids the up-to-2s-stale cache
        // that would otherwise make a second press repeat the same command.
        bool playing;
        if (!xport.empty())
            playing =
                parse_string(get_prop(xport, "org.bluez.MediaTransport1", "State")) == "active";
        else
            playing =
                parse_string(get_prop(player, "org.bluez.MediaPlayer1", "Status")) == "playing";
        method = playing ? "Pause" : "Play";
    }
    sh("busctl --system call org.bluez '" + player + "' org.bluez.MediaPlayer1 " + method);
}

std::vector<PairedDevice> paired() {
    std::vector<PairedDevice> out;
    if (!available()) return out;
    for (const auto& path : bluez_paths()) {
        if (!is_device_path(path)) continue;
        if (!parse_bool(get_prop(path, "org.bluez.Device1", "Paired"))) continue;
        PairedDevice d;
        d.addr = addr_from_path(path);
        d.name = device_alias(path);
        d.connected = parse_bool(get_prop(path, "org.bluez.Device1", "Connected"));
        d.trusted = parse_bool(get_prop(path, "org.bluez.Device1", "Trusted"));
        out.push_back(std::move(d));
    }
    return out;
}

void connect(const std::string& addr) {
    sh("busctl --system call org.bluez '" + dev_path(addr) + "' org.bluez.Device1 Connect");
}
void disconnect(const std::string& addr) {
    sh("busctl --system call org.bluez '" + dev_path(addr) + "' org.bluez.Device1 Disconnect");
}
void trust(const std::string& addr) {
    sh("busctl --system set-property org.bluez '" + dev_path(addr) +
       "' org.bluez.Device1 Trusted b true");
}
void forget(const std::string& addr) {
    sh("busctl --system call org.bluez '" + adapter_path() + "' org.bluez.Adapter1 RemoveDevice o '" +
       dev_path(addr) + "'");
}

std::vector<Output> outputs() {
    std::vector<Output> out;
    if (!have_cmd("pactl")) return out;
    std::string def = run_capture("pactl get-default-sink 2>/dev/null");
    while (!def.empty() && (def.back() == '\n' || def.back() == '\r')) def.pop_back();
    const std::string list = run_capture("pactl list short sinks 2>/dev/null");
    size_t pos = 0;
    while (pos < list.size()) {
        const auto nl = list.find('\n', pos);
        const std::string line =
            list.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? list.size() : nl + 1;
        if (line.empty()) continue;
        const auto t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const auto t2 = line.find('\t', t1 + 1);
        const std::string name =
            line.substr(t1 + 1, (t2 == std::string::npos ? line.size() : t2) - t1 - 1);
        Output o;
        o.id = name;
        o.label = name;
        o.is_default = (name == def);
        out.push_back(std::move(o));
    }
    return out;
}

void set_output(const std::string& id) {
    if (!have_cmd("pactl")) return;
    sh("pactl set-default-sink '" + id + "'");
    const std::string inputs = run_capture("pactl list short sink-inputs 2>/dev/null");
    size_t pos = 0;
    while (pos < inputs.size()) {
        const auto nl = inputs.find('\n', pos);
        const std::string line =
            inputs.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? inputs.size() : nl + 1;
        const auto t = line.find('\t');
        if (t == std::string::npos) continue;
        sh("pactl move-sink-input " + line.substr(0, t) + " '" + id + "'");
    }
}

}  // namespace platform::btsink
