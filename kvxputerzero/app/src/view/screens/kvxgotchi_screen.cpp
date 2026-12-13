#include "kvxgotchi_screen.h"

#include "asset_manager.h"
#include "elevate.h"
#include "instrument.h"
#include "kvx_style.h"
#include "theme.h"
#include "ui_const.h"

#include <array>
#include <cstdio>

namespace screen {
namespace {
void timer_cb(lv_timer_t* t) {
    auto* self = static_cast<KvxgotchiScreen*>(lv_timer_get_user_data(t));
    if (self) self->tick();
}
}  // namespace

KvxgotchiScreen::KvxgotchiScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                                 std::string iface)
    : KvxScreen(view_model, assets), iface_(std::move(iface)) {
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
    lv_label_set_text(stats_, "UP 00:00  PWND 0  PMKID 0");
}

void KvxgotchiScreen::on_shown() { start_worker(); }

void KvxgotchiScreen::start_worker() {
    if (worker_.joinable()) return;
    start_ = std::chrono::steady_clock::now();
    cancel_ = false;
    const std::string mon = iface_;
    worker_ = std::thread([this, mon]() {
        const std::string cmd =
            "mkdir -p /tmp/kvxputerzero-captures; exec hcxdumptool -i " + mon +
            " -w /tmp/kvxputerzero-captures/gotchi-$(date +%Y%m%d-%H%M%S).pcapng --enable_status=3";
        std::string err;
        platform::run_root_stream(
            {"/bin/bash", "-c", cmd}, [this]() { return cancel_.load(); },
            [this](const std::string& line) {
                const bool pmkid = line.find("PMKID") != std::string::npos;
                const bool hs = line.find("M1M2") != std::string::npos ||
                                line.find("EAPOL") != std::string::npos ||
                                line.find("AUTHENTICATION") != std::string::npos;
                if (pmkid || hs) {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (pmkid) ++pmkids_;
                    else ++handshakes_;
                    last_event_ = std::chrono::steady_clock::now();
                }
            },
            err);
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
    int hs, pm;
    std::chrono::steady_clock::time_point last;
    {
        std::lock_guard<std::mutex> lk(mu_);
        hs = handshakes_;
        pm = pmkids_;
        last = last_event_;
    }
    const auto now = std::chrono::steady_clock::now();
    const long up = std::chrono::duration_cast<std::chrono::seconds>(now - start_).count();
    const int total = hs + pm;
    const bool has_event = last.time_since_epoch().count() != 0;
    const long since = has_event ? std::chrono::duration_cast<std::chrono::seconds>(now - last).count() : 1 << 30;

    const char* face;
    const char* say;
    if (up < 2) {
        face = "( o_o )";
        say = "waking up...";
    } else if (has_event && since < 4) {
        face = total >= 3 ? "\\( ^o^ )/" : "( ^o^ )";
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
        std::snprintf(buf, sizeof(buf), "UP %02ld:%02ld  PWND %d  PMKID %d  %s", up / 60, up % 60, hs,
                      pm, iface_.c_str());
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
        {"", {}},
        {"", {}},
        {view::ICON_HOUSE,
         [this]() {
             stop_worker();
             view_model().go_home();
         }},
    }};
}

} // namespace screen
