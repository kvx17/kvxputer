#include "kvxgotchi_screen.h"

#include "asset_manager.h"
#include "cap_networks.h"
#include "elevate.h"
#include "i18n.h"
#include "instrument.h"
#include "kvx_style.h"
#include "theme.h"
#include "ui_const.h"
#include "user_paths.h"
#include "wifi_monitor.h"

#include <array>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace screen {
namespace {
void timer_cb(lv_timer_t* t) {
    auto* self = static_cast<KvxgotchiScreen*>(lv_timer_get_user_data(t));
    if (self) self->tick();
}

// Count EAPOL (802.1X) frames in a (possibly still-growing) capture by scanning for
// the 0x888e ethertype, straddle-safe across read chunks. Returns 0 if not readable.
int count_eapol_in_file(const std::string& path) {
    if (path.empty()) return 0;
    std::ifstream in(path, std::ios::binary);
    if (!in) return 0;
    int hits = 0;
    bool prev88 = false;
    std::vector<unsigned char> buf(64 * 1024);
    while (in) {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const std::streamsize n = in.gcount();
        for (std::streamsize i = 0; i < n; ++i) {
            if (prev88 && buf[i] == 0x8e) ++hits;
            prev88 = (buf[i] == 0x88);
        }
        if (n < static_cast<std::streamsize>(buf.size())) break;
    }
    return hits;
}

// Sum EAPOL frames across every capture file this session wrote (one per attempt).
int count_eapol_in_dir(const std::string& dir) {
    if (dir.empty()) return 0;
    int total = 0;
    std::error_code ec;
    for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
        std::error_code e2;
        if (!de.is_regular_file(e2)) continue;
        if (de.path().extension() != ".pcapng") continue;
        total += count_eapol_in_file(de.path().string());
    }
    return total;
}

// Count distinct APs (BSSIDs) across this session's captures, for the "APS" stat.
// Parses the stored pcapng records; never touches the live capture.
int count_aps_in_dir(const std::string& dir) {
    if (dir.empty()) return 0;
    std::map<std::string, kvx::redteam::CapNetwork> nets;
    std::error_code ec;
    for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
        std::error_code e2;
        if (!de.is_regular_file(e2)) continue;
        if (de.path().extension() != ".pcapng") continue;
        kvx::redteam::scan_capture_file(de.path().string(), nets);
    }
    return static_cast<int>(nets.size());
}

// Capture session that outlives the screen while the user browses the
// captured-nets list. Opening the list tears the gotchi screen down (freeing the
// table's RAM); returning rebuilds it and resumes this same dir + start time, so
// PWND/APS (derived from the files) and uptime carry over. A cold open (not a
// "resume") overwrites it with a fresh session.
struct GotchiSession {
    std::string dir;
    std::chrono::steady_clock::time_point start{};
    bool active{false};
};
GotchiSession g_session;  // UI thread only

// Canonical pwnagotchi faces (ui/faces.py), rendered with the bundled
// DejaVuSansMono which covers every glyph. Mapped to the states tick() already
// computes — no AI, peers or plugins. "good mood" = we have captures.
namespace faces {
constexpr const char* AWAKE        = "(◕‿‿◕)";
constexpr const char* LOOK_R       = "( ⚆_⚆)";
constexpr const char* LOOK_L       = "(☉_☉ )";
constexpr const char* LOOK_R_HAPPY = "( ◕‿◕)";
constexpr const char* LOOK_L_HAPPY = "(◕‿◕ )";
constexpr const char* SLEEP        = "(⇀‿‿↼)";
constexpr const char* SLEEP2       = "(≖‿‿≖)";
constexpr const char* HAPPY        = "(•‿‿•)";
constexpr const char* EXCITED      = "(ᵔ◡◡ᵔ)";
constexpr const char* BORED        = "(-__-)";
constexpr const char* BROKEN       = "(☓‿‿☓)";
}  // namespace faces
}  // namespace

KvxgotchiScreen::KvxgotchiScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                                 std::string iface, std::string hcx_path, bool resume)
    : KvxScreen(view_model, assets),
      iface_(std::move(iface)),
      hcx_path_(std::move(hcx_path)),
      resume_(resume) {
    init();
}

KvxgotchiScreen::~KvxgotchiScreen() { stop_worker(); }

void KvxgotchiScreen::build() {
    make_header(content(), "Kvxgotchi");
    const auto tok = tokens();
    const lv_font_t* small = assets().load_standard_font(12);
    if (!small) small = KVX_FONT(12);
    // Monospace face font: the only one that renders every pwnagotchi glyph.
    const lv_font_t* big = assets().load_font("DejaVuSansMono.ttf", 28);
    if (!big) big = assets().load_standard_font(28);
    if (!big) big = small;

    auto rule = [&](int y) {
        lv_obj_t* r = lv_obj_create(content());
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, view::kScreenWidth - ui::px(12), ui::px(1));
        lv_obj_set_style_bg_color(r, tok.rule, 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        lv_obj_align(r, LV_ALIGN_TOP_MID, 0, y);
        return r;
    };

    // Top stat bar: APS + UP (CH has no live source), unit name on the right.
    top_ = view::widgets::make_caption(content(), small, tok);
    lv_obj_align(top_, LV_ALIGN_TOP_LEFT, ui::px(6), ui::px(22));
    lv_label_set_text(top_, "APS 0  UP 00:00:00");

    name_ = view::widgets::make_caption(content(), small, tok);
    lv_obj_align(name_, LV_ALIGN_TOP_RIGHT, -ui::px(6), ui::px(22));
    lv_label_set_text(name_, "kvxgotchi>");

    rule(38);  // pwnagotchi line1

    face_ = view::widgets::make_readout(content(), big, tok);
    lv_obj_align(face_, LV_ALIGN_CENTER, 0, -ui::px(8));
    lv_label_set_text(face_, faces::AWAKE);

    speech_ = view::widgets::make_caption(content(), small, tok);
    lv_obj_set_width(speech_, view::kScreenWidth - ui::px(16));
    lv_obj_set_style_text_align(speech_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(speech_, LV_LABEL_LONG_WRAP);
    lv_obj_align(speech_, LV_ALIGN_CENTER, 0, ui::px(22));
    lv_label_set_text(speech_, tr("waking up..."));

    {
        lv_obj_t* r = rule(0);  // pwnagotchi line2, re-anchored above the bottom stats
        lv_obj_align(r, LV_ALIGN_BOTTOM_MID, 0, -ui::px(16));
    }

    stats_ = view::widgets::make_caption(content(), small, tok);
    lv_obj_align(stats_, LV_ALIGN_BOTTOM_LEFT, ui::px(6), -ui::px(2));
    lv_label_set_text(stats_, "PWND 0");

    mode_ = view::widgets::make_caption(content(), small, tok);
    lv_obj_align(mode_, LV_ALIGN_BOTTOM_RIGHT, -ui::px(6), -ui::px(2));
    lv_label_set_text(mode_, "AUTO");
}

void KvxgotchiScreen::on_shown() { start_worker(); }

void KvxgotchiScreen::start_worker() {
    if (worker_.joinable()) return;
    cancel_ = false;
    if (resume_ && g_session.active && !g_session.dir.empty()) {
        // Resume the session paused while the list was open.
        session_dir_ = g_session.dir;
        start_ = g_session.start;
    } else {
        start_ = std::chrono::steady_clock::now();
        const std::time_t t = std::time(nullptr);
        char ts[32];
        std::strftime(ts, sizeof(ts), "%Y%m%d-%H%M%S", std::localtime(&t));
        session_dir_ = tools::data_dir("wifi") + "/captures/gotchi-" + ts;
        g_session.dir = session_dir_;
        g_session.start = start_;
        g_session.active = true;
    }
    const std::string iface = iface_;
    const std::string hcx = hcx_path_.empty() ? std::string("hcxdumptool") : hcx_path_;
    const std::string dir = session_dir_;
    worker_ = std::thread([this, iface, hcx, dir]() {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        // Resilient capture loop: a USB monitor adapter can reset mid-run and drop
        // hcxdumptool, so re-hold monitor mode and restart (short backoff) instead of
        // ending the session. Give up (x_x) only if it keeps failing fast.
        int fail_streak = 0;
        int attempt_no = 0;
        while (!cancel_.load()) {
            const auto attempt = std::chrono::steady_clock::now();
            ++attempt_no;
            // Hold monitor mode (modern hcxdumptool no longer sets it itself); capture
            // on the iface the helper reports.
            platform::WifiMonitorSession hold;
            std::string err;
            if (hold.start(iface, err, platform::WifiMonitorSession::Mode::Hold)) {
                { std::lock_guard<std::mutex> lk(mu_); retrying_ = false; }
                const std::string cap = hold.capture_ifname().empty() ? iface : hold.capture_ifname();
                char ats[32];
                const std::time_t tt = std::time(nullptr);
                std::strftime(ats, sizeof(ats), "%H%M%S", std::localtime(&tt));
                const std::string path =
                    dir + "/cap-" + ats + "-" + std::to_string(attempt_no) + ".pcapng";
                std::string e2;
                platform::run_root_stream(
                    {hcx, "-i", cap, "-w", path, "--disable_deauthentication", "--disable_association", "--disable_reassociation", "--disable_proberequest", "--disable_beacon"} /* passive: no frames sent */, [this]() { return cancel_.load(); },
                    [this](const std::string& line) {
                        if (line.empty()) return;
                        std::lock_guard<std::mutex> lk(mu_);
                        last_line_ = line;  // keep the latest for diagnostics on give-up
                    },
                    e2);
                hold.stop();
                if (!e2.empty()) { std::lock_guard<std::mutex> lk(mu_); last_line_ = e2; }
            } else {
                std::lock_guard<std::mutex> lk(mu_);
                last_line_ = err.empty() ? "monitor mode failed" : err;
            }
            if (cancel_.load()) break;
            // Ran a while before dying => treat as healthy and reset the streak.
            const long ran = std::chrono::duration_cast<std::chrono::seconds>(
                                 std::chrono::steady_clock::now() - attempt)
                                 .count();
            fail_streak = (ran >= 15) ? 0 : fail_streak + 1;
            if (fail_streak >= 5) break;  // persistent failure -> give up
            { std::lock_guard<std::mutex> lk(mu_); retrying_ = true; ++restarts_; }
            const int backoff = 1 + fail_streak;  // 1..5 s, cancelable
            for (int i = 0; i < backoff * 10 && !cancel_.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        std::lock_guard<std::mutex> lk(mu_);
        retrying_ = false;
        stopped_ = true;
    });
    timer_ = lv_timer_create(timer_cb, 600, this);
}

void KvxgotchiScreen::stop_worker() {
    cancel_ = true;
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (worker_.joinable()) worker_.join();
}

void KvxgotchiScreen::tick() {
    bool stopped, retrying;
    int restarts;
    std::string last_line;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopped = stopped_;
        retrying = retrying_;
        restarts = restarts_;
        last_line = last_line_;
    }

    const auto now = std::chrono::steady_clock::now();
    const long up = std::chrono::duration_cast<std::chrono::seconds>(now - start_).count();

    // Poll the capture files for new EAPOL frames (version-independent hit detector)
    // and the distinct-AP count for the stat bar. Throttled: the file set only needs
    // a glance every couple of seconds.
    if (++poll_div_ >= 4) {
        poll_div_ = 0;
        const int seen = count_eapol_in_dir(session_dir_);
        if (seen > captures_) {
            captures_ = seen;
            last_event_ = now;
        }
        aps_ = count_aps_in_dir(session_dir_);
        // Tell the user each time new capture data is written to disk.
        if (captures_ > last_toast_captures_) {
            last_toast_captures_ = captures_;
            char tb[64];
            std::snprintf(tb, sizeof(tb), tr("Capture saved (PWND %d)"), captures_);
            show_toast(tb);
        }
    }

    // Top stat bar: APS + UP (hh:mm:ss), unit name stays put; bottom: PWND.
    if (top_) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "APS %d  UP %02ld:%02ld:%02ld", aps_, up / 3600,
                      (up / 60) % 60, up % 60);
        lv_label_set_text(top_, buf);
    }
    if (stats_) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "PWND %d", captures_);
        lv_label_set_text(stats_, buf);
    }

    const bool good_mood = captures_ > 0;
    const char* face;
    const char* say;

    if (stopped && !cancel_) {
        // Gave up after repeated fast failures: show hcxdumptool's last line so the
        // real cause (bad option, no monitor mode, adapter gone) is visible.
        face = faces::BROKEN;
        say = last_line.empty() ? tr("Oops, something went wrong ...") : last_line.c_str();
    } else if (retrying) {
        // Capture dropped (adapter reset); re-holding monitor mode and restarting.
        static char sb[48];
        std::snprintf(sb, sizeof(sb), tr("reconnecting... (%d)"), restarts);
        face = faces::BORED;
        say = sb;
    } else {
        const bool has_event = last_event_.time_since_epoch().count() != 0;
        const long since = has_event
                               ? std::chrono::duration_cast<std::chrono::seconds>(now - last_event_).count()
                               : 1 << 30;
        if (up < 2) {
            face = faces::AWAKE;
            say = tr("New day, new hunt, new pwns!");
        } else if (has_event && since < 4) {
            face = captures_ >= 3 ? faces::EXCITED : faces::HAPPY;
            say = captures_ >= 3 ? tr("So many networks!!!") : tr("Cool, we got a handshake!");
        } else if (since > 90) {
            face = (blink_ % 2) ? faces::SLEEP : faces::SLEEP2;
            say = tr("Zzzzz");
        } else if (good_mood) {
            face = (blink_ % 2) ? faces::LOOK_R_HAPPY : faces::LOOK_L_HAPPY;
            say = tr("I'm living the life!");
        } else {
            face = (blink_ % 2) ? faces::LOOK_R : faces::LOOK_L;
            say = tr("Looking around ...");
        }
    }

    ++blink_;
    if (face_) lv_label_set_text(face_, face);
    if (speech_) lv_label_set_text(speech_, say);
}

bool KvxgotchiScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        confirm_exit(false);
        return true;
    }
    return KvxScreen::handle_key(key);
}

void KvxgotchiScreen::confirm_exit(bool home) {
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Exit Kvxgotchi"), view::ICON_SIGN_OUT,
                    [this, home]() {
                        g_session.active = false;  // leaving for good: end the session
                        stop_worker();
                        if (home) view_model().go_home();
                        else view_model().go_back();
                    },
                    /*destructive=*/true});
    acts.push_back({tr("Keep hunting"), view::ICON_ARROW_BACK, []() {}});
    open_context_menu(tr("Stop the capture?"), std::move(acts));
}

std::array<view::widgets::ActionSlot, 5> KvxgotchiScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { confirm_exit(false); }},
        {"", {}},
        // View what has been captured so far (SSIDs / BSSIDs / handshakes). Pause the
        // live capture (frees the adapter + RAM for the table) but keep the session so
        // Esc / key 4 in the list resume it here.
        {view::ICON_FOLDERS,
         [this]() {
             stop_worker();
             view_model().open_tool(model::ToolId::CheckHandshakes, "from:gotchi");
         }},
        {"", {}},
        {view::ICON_HOUSE, [this]() { confirm_exit(true); }},
    }};
}

} // namespace screen
