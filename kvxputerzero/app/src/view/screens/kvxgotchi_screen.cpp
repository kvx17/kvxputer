#include "kvxgotchi_screen.h"

#include "asset_manager.h"
#include "elevate.h"
#include "instrument.h"
#include "kvx_style.h"
#include "theme.h"
#include "ui_const.h"
#include "wifi_monitor.h"

#include <array>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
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
}  // namespace

KvxgotchiScreen::KvxgotchiScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                                 std::string iface, std::string hcx_path)
    : KvxScreen(view_model, assets), iface_(std::move(iface)), hcx_path_(std::move(hcx_path)) {
    init();
}

KvxgotchiScreen::~KvxgotchiScreen() { stop_worker(); }

void KvxgotchiScreen::build() {
    make_header(content(), "Kvxgotchi");
    const auto tok = tokens();
    const lv_font_t* small = assets().load_standard_font(12);
    if (!small) small = &lv_font_montserrat_12;
    const lv_font_t* big = assets().load_standard_font(28);
    if (!big) big = small;

    speech_ = view::widgets::make_caption(content(), small, tok);
    lv_obj_align(speech_, LV_ALIGN_TOP_LEFT, 6, 22);
    lv_label_set_text(speech_, "waking up...");

    face_ = view::widgets::make_readout(content(), big, tok);
    lv_obj_align(face_, LV_ALIGN_CENTER, 0, -6);
    lv_label_set_text(face_, "( o_o )");

    // Pwnagotchi-style rule above the bottom stats bar.
    lv_obj_t* rule = lv_obj_create(content());
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, view::kScreenWidth - 12, 1);
    lv_obj_set_style_bg_color(rule, tok.rule, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    lv_obj_align(rule, LV_ALIGN_BOTTOM_MID, 0, -16);

    stats_ = view::widgets::make_caption(content(), small, tok);
    lv_obj_align(stats_, LV_ALIGN_BOTTOM_LEFT, 6, -2);
    lv_label_set_text(stats_, "UP 00:00  GOT 0");
}

void KvxgotchiScreen::on_shown() { start_worker(); }

void KvxgotchiScreen::start_worker() {
    if (worker_.joinable()) return;
    start_ = std::chrono::steady_clock::now();
    cancel_ = false;
    {
        const std::time_t t = std::time(nullptr);
        char ts[32];
        std::strftime(ts, sizeof(ts), "%Y%m%d-%H%M%S", std::localtime(&t));
        session_dir_ = std::string("/tmp/kvxputerzero-captures/gotchi-") + ts;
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
                    {hcx, "-i", cap, "-w", path}, [this]() { return cancel_.load(); },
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

    // Poll the capture files for new EAPOL frames (version-independent hit detector).
    // Throttled: the file set only needs a glance every couple of seconds.
    if (++poll_div_ >= 4) {
        poll_div_ = 0;
        const int seen = count_eapol_in_dir(session_dir_);
        if (seen > captures_) {
            captures_ = seen;
            last_event_ = now;
        }
    }

    if (stopped && !cancel_) {
        // Gave up after repeated fast failures: show hcxdumptool's last line so the
        // real cause (bad option, no monitor mode, adapter gone) is visible.
        if (face_) lv_label_set_text(face_, "( x_x )");
        if (speech_) lv_label_set_text(speech_, last_line.empty() ? "capture stopped" : last_line.c_str());
        if (stats_) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "GOT %d   %s", captures_, iface_.c_str());
            lv_label_set_text(stats_, buf);
        }
        return;
    }

    if (retrying) {
        // Capture dropped (adapter reset); re-holding monitor mode and restarting.
        if (face_) lv_label_set_text(face_, (blink_ % 2) ? "( o_O )" : "( O_o )");
        if (speech_) {
            char sb[48];
            std::snprintf(sb, sizeof(sb), "reconnecting... (%d)", restarts);
            lv_label_set_text(speech_, sb);
        }
        ++blink_;
        if (stats_) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "UP %02ld:%02ld  GOT %d  %s", up / 60, up % 60, captures_,
                          iface_.c_str());
            lv_label_set_text(stats_, buf);
        }
        return;
    }

    const bool has_event = last_event_.time_since_epoch().count() != 0;
    const long since =
        has_event ? std::chrono::duration_cast<std::chrono::seconds>(now - last_event_).count() : 1 << 30;

    const char* face;
    const char* say;
    if (up < 2) {
        face = "( o_o )";
        say = "waking up...";
    } else if (has_event && since < 4) {
        face = captures_ >= 3 ? "\\( ^o^ )/" : "( ^o^ )";
        say = "got one!";
    } else if (since > 90) {
        face = (blink_ % 2) ? "( u_u )" : "( -.- )";
        say = "zzz...";
    } else {
        face = (blink_ % 2) ? "( -_- )" : "( o_o )";  // blink/breathe while hunting
        say = "hunting...";
    }
    ++blink_;
    if (face_) lv_label_set_text(face_, face);
    if (speech_) lv_label_set_text(speech_, say);
    if (stats_) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "UP %02ld:%02ld  GOT %d  %s", up / 60, up % 60, captures_,
                      iface_.c_str());
        lv_label_set_text(stats_, buf);
    }
}

bool KvxgotchiScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        stop_worker();
        view_model().go_back();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> KvxgotchiScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK,
         [this]() {
             stop_worker();
             view_model().go_back();
         }},
        {"", {}},
        // View what has been captured so far (SSIDs / BSSIDs / handshakes). Stops the
        // live capture first so the two don't fight over the adapter.
        {view::ICON_FOLDERS,
         [this]() {
             stop_worker();
             view_model().open_tool(model::ToolId::CheckHandshakes);
         }},
        {"", {}},
        {view::ICON_HOUSE,
         [this]() {
             stop_worker();
             view_model().go_home();
         }},
    }};
}

} // namespace screen
