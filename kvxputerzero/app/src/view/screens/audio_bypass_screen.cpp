#include "audio_bypass_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "audio.h"
#include "clipboard.h"
#include "elevate.h"
#include "sandbox.h"
#include "instrument.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace screen {
namespace {
constexpr int kVizCount = 5;
constexpr int kVizBase = ui::px(37);    // baseline y the bars grow up from (top-right)
constexpr int kVizMax = ui::px(14);     // max bar height
constexpr int kVizX = ui::px(250);      // left of the first bar
constexpr int kVizW = ui::px(7);
constexpr int kVizGap = ui::px(3);

std::string fmt_time(int s) {
    if (s < 0) s = 0;
    char b[16];
    std::snprintf(b, sizeof(b), "%d:%02d", s / 60, s % 60);
    return b;
}
}  // namespace

AudioBypassScreen::AudioBypassScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    available_ = platform::btsink::available();
    if (available_) {
        std::string err;
        platform::btsink::start("Audio Bypass", err); // i18n-ignore: the Bluetooth name
    }
    platform::OutputLevel lvl;
    if (platform::get_output_volume(lvl)) {
        volume_ = lvl.percent;
        muted_ = lvl.muted;
    }
    init();
}

AudioBypassScreen::~AudioBypassScreen() {
    platform::set_text_entry(false);  // in case we leave with the password field open
    if (poll_timer_) lv_timer_delete(poll_timer_);
    if (viz_timer_) lv_timer_delete(viz_timer_);
    // Stop advertising and end the agent session on leaving. Any active A2DP
    // stream is owned by BlueZ/PipeWire, so playback continues regardless.
    if (available_) {
        platform::btsink::set_pairing_mode(false);
        platform::btsink::stop();
    }
    // Restore the stock system player we stopped, so leaving the screen returns
    // the device to its prior state (password is cached, so this won't prompt).
    if (ba_we_stopped_ && platform::root_session_ready()) {
        std::string out, err;
        platform::sudo_exec({"systemctl", "start", "bluealsa-aplay"}, out, err);
    }
}

void AudioBypassScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    make_header(root, tr("Audio Bypass"));

    big_font_ = assets().load_standard_font(20);
    font_ = assets().load_standard_font(14);
    small_font_ = assets().load_standard_font(11);

    // Row 1: device + codec (left), volume (right).
    status_ = lv_label_create(root);
    if (small_font_) lv_obj_set_style_text_font(status_, small_font_, 0);
    lv_obj_set_style_text_color(status_, tok.ink_dim, 0);
    lv_obj_set_width(status_, ui::px(228));
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(status_, ui::px(10), ui::px(22));

    vol_ = lv_label_create(root);
    if (small_font_) lv_obj_set_style_text_font(vol_, small_font_, 0);
    lv_obj_set_style_text_color(vol_, tok.main, 0);
    lv_obj_set_width(vol_, ui::px(80));
    lv_obj_set_style_text_align(vol_, view::is_rtl(root) ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(vol_, view::kScreenWidth - ui::px(90), ui::px(92));

    // Row 2: track title (big).
    title_ = lv_label_create(root);
    if (big_font_) lv_obj_set_style_text_font(title_, big_font_, 0);
    lv_obj_set_style_text_color(title_, tok.ink, 0);
    lv_obj_set_width(title_, view::kScreenWidth - ui::px(20));
    lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(title_, ui::px(10), ui::px(42));

    // Row 3: artist (— album).
    sub_ = lv_label_create(root);
    if (font_) lv_obj_set_style_text_font(sub_, font_, 0);
    lv_obj_set_style_text_color(sub_, tok.accent, 0);
    lv_obj_set_width(sub_, view::kScreenWidth - ui::px(20));
    lv_label_set_long_mode(sub_, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(sub_, ui::px(10), ui::px(68));

    // Row 4: status + elapsed/total.
    meta_ = lv_label_create(root);
    if (small_font_) lv_obj_set_style_text_font(meta_, small_font_, 0);
    lv_obj_set_style_text_color(meta_, tok.ink_dim, 0);
    lv_obj_set_width(meta_, ui::px(210));
    lv_label_set_long_mode(meta_, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(meta_, ui::px(10), ui::px(92));

    // Row 5: progress bar.
    bar_bg_ = lv_obj_create(root);
    lv_obj_remove_style_all(bar_bg_);
    lv_obj_set_pos(bar_bg_, ui::px(10), ui::px(110));
    lv_obj_set_size(bar_bg_, view::kScreenWidth - ui::px(20), ui::px(4));
    lv_obj_set_style_radius(bar_bg_, ui::px(2), 0);
    lv_obj_set_style_bg_color(bar_bg_, tok.surface, 0);
    lv_obj_set_style_bg_opa(bar_bg_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(bar_bg_, LV_OBJ_FLAG_SCROLLABLE);
    bar_fill_ = lv_obj_create(bar_bg_);
    lv_obj_remove_style_all(bar_fill_);
    lv_obj_set_pos(bar_fill_, 0, 0);
    lv_obj_set_size(bar_fill_, 0, ui::px(4));
    lv_obj_set_style_radius(bar_fill_, ui::px(2), 0);
    lv_obj_set_style_bg_color(bar_fill_, tok.accent, 0);
    lv_obj_set_style_bg_opa(bar_fill_, LV_OPA_COVER, 0);

    // Compact visualizer, top-right corner.
    for (int i = 0; i < kVizCount; ++i) {
        auto* b = lv_obj_create(root);
        lv_obj_remove_style_all(b);
        lv_obj_set_style_radius(b, ui::px(1), 0);
        lv_obj_set_style_bg_color(b, tok.accent, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(b, kVizX + i * (kVizW + kVizGap), kVizBase - ui::px(2));
        lv_obj_set_size(b, kVizW, ui::px(2));
        viz_[static_cast<size_t>(i)] = b;
    }

    // i18n: max 312 px at 11
    view::widgets::make_hint_bar(root, (ui::kLarge ? tr("Q play  Shift+W/E prev/next  Shift+A mute  Shift+S/D vol  Tab menu") : tr("Q play  W/E prev/next  A mute  S/D vol  Tab menu")), small_font_, tok);

    build_pair_modal();
    build_pw_modal();
    build_dev_modal();
    build_help();

    show_dev_modal();  // one-time "in development" notice, on top of everything
    poll_timer_ = lv_timer_create(&AudioBypassScreen::poll_cb, 600, this);
    viz_timer_ = lv_timer_create(&AudioBypassScreen::viz_cb, 130, this);
    do_poll();
}

void AudioBypassScreen::poll_cb(lv_timer_t* t) {
    static_cast<AudioBypassScreen*>(lv_timer_get_user_data(t))->do_poll();
}

void AudioBypassScreen::viz_cb(lv_timer_t* t) {
    auto* self = static_cast<AudioBypassScreen*>(lv_timer_get_user_data(t));
    const bool playing = self->np_.connected && self->np_.status == "playing";
    if (!playing) {
        // Park the bars once, then stop touching them so the framebuffer isn't
        // re-rendered every tick while idle/paused (saves CPU on the Pi).
        if (self->viz_idle_) return;
        self->viz_idle_ = true;
        for (int i = 0; i < kVizCount; ++i) {
            auto* b = self->viz_[static_cast<size_t>(i)];
            if (!b) continue;
            lv_obj_set_pos(b, kVizX + i * (kVizW + kVizGap), kVizBase - ui::px(2));
            lv_obj_set_size(b, kVizW, ui::px(2));
        }
        return;
    }
    self->viz_idle_ = false;
    for (int i = 0; i < kVizCount; ++i) {
        auto* b = self->viz_[static_cast<size_t>(i)];
        if (!b) continue;
        const int h = ui::px(4) + std::rand() % kVizMax;
        lv_obj_set_pos(b, kVizX + i * (kVizW + kVizGap), kVizBase - h);
        lv_obj_set_size(b, kVizW, h);
    }
}

void AudioBypassScreen::do_poll() {
    if (!available_) {
        refresh();
        return;
    }
    // Live pairing confirmation from the agent (shows the PIN instantly).
    platform::btsink::PairRequest pr;
    const bool pending = platform::btsink::pair_request(pr) && pr.pending;
    if (pending && !pair_modal_ && !context_menu_open() && !help_open_) {
        show_pair_modal(pr);
    } else if (!pending && pair_modal_) {
        hide_pair_modal();  // phone cancelled / timed out
    }
    platform::btsink::poll(np_);  // instant: cached by the background session

    // On BlueALSA images the stock root player holds the audio PCM but can't
    // reach the speaker; take it over (with a one-time password) so sound flows.
    // Prompt as soon as the screen opens, before a phone connects, so playback is
    // ready the moment one does.
    if (platform::btsink::bluealsa_conflict() && !ba_handled_ && !pw_modal_ &&
        !pair_modal_ && !dev_modal_ && !help_open_ && !context_menu_open()) {
        begin_bluealsa_takeover();
    }
    refresh();
}

void AudioBypassScreen::refresh() {
    const auto tok = tokens();
    auto show = [](lv_obj_t* o, bool v) {
        if (!o) return;
        if (v)
            lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    };

    const bool connected = available_ && np_.connected;
    show(bar_bg_, connected && np_.duration_s > 0);
    for (auto* b : viz_) show(b, connected);

    // i18n: max 80 px at 11
    view::set_label_text(vol_, muted_ ? tr("Muted") : sfmt(tr("Vol %d%%"), volume_).c_str());
    show(vol_, available_);  // volume is meaningful whenever audio can play

    if (!available_) {
        lv_label_set_text(status_, "");
        view::set_label_text(title_, "Not available"); // i18n-ignore: error
        lv_obj_set_style_text_color(sub_, tok.ink_dim, 0);
        view::set_label_text(sub_, "Needs BlueZ + PipeWire (bluez5)."); // i18n-ignore: error
        lv_label_set_text(meta_, "");
        return;
    }

    if (!connected) {
        const bool pm = platform::btsink::pairing_mode();
        view::set_label_text(status_, tr("Bluetooth receiver"));
        // i18n: max 300 px at 20
        view::set_label_text(title_, pm ? tr("Ready to pair") : tr("Paused"));
        lv_obj_set_style_text_color(sub_, pm ? tok.accent : tok.ink_dim, 0);
        // i18n: Audio Bypass is the Bluetooth name on the phone, keep it; max 300 px at 14
        view::set_label_text(sub_, pm ? tr("Discoverable as 'Audio Bypass'") : tr("Pairing off"));
        const int n = static_cast<int>(platform::btsink::paired().size());
        // i18n: max 220 px at 11 (207 on screen: digits are narrower than the placeholder)
        view::set_label_text(meta_, sfmt(tr("Paired: %d   connect a phone"), n).c_str());
        return;
    }

    // Connected view.
    std::string head = np_.device.empty() ? tr("Connected") : np_.device;
    if (!np_.codec.empty()) head += "  (" + np_.codec + ")";
    view::set_label_text(status_, head.c_str());

    view::set_label_text(title_, np_.title.empty() ? tr("(no track info)") : np_.title.c_str());
    lv_obj_set_style_text_color(sub_, tok.accent, 0);
    std::string s = np_.artist;
    if (!np_.album.empty()) s += (s.empty() ? "" : " - ") + np_.album;
    view::set_label_text(sub_, s.c_str());

    [[maybe_unused]] static const char* const kStates[] = {N_("playing"), N_("paused"), N_("stopped")}; // from BlueZ
    std::string m = np_.status.empty() ? tr("connected") : tr(np_.status.c_str());
    if (np_.duration_s > 0) {
        m += "   " + i18n::ltr(fmt_time(np_.position_s) + " / " + fmt_time(np_.duration_s));
    }
    view::set_label_text(meta_, m.c_str());

    if (np_.duration_s > 0) {
        const int w = view::kScreenWidth - ui::px(20);
        int fw = w * np_.position_s / np_.duration_s;
        if (fw < 0) fw = 0;
        if (fw > w) fw = w;
        lv_obj_set_size(bar_fill_, fw, ui::px(4));
    }
}

void AudioBypassScreen::toggle_pairing() {
    if (!available_) {
        show_toast("Bluetooth not available"); // i18n-ignore: error
        return;
    }
    platform::btsink::set_pairing_mode(!platform::btsink::pairing_mode());
    refresh();
}

void AudioBypassScreen::change_volume(int delta) {
    platform::OutputLevel lvl;
    if (platform::adjust_output_volume(delta, lvl)) {
        volume_ = lvl.percent;
        muted_ = lvl.muted;
    } else {
        volume_ += delta;
        if (volume_ < 0) volume_ = 0;
        if (volume_ > 100) volume_ = 100;
    }
    refresh();
}

void AudioBypassScreen::toggle_mute() {
    platform::OutputLevel lvl;
    if (platform::toggle_output_mute(lvl)) {
        volume_ = lvl.percent;
        muted_ = lvl.muted;
    } else {
        muted_ = !muted_;
    }
    refresh();
}

void AudioBypassScreen::build_pair_modal() {
    const auto tok = tokens();
    pair_overlay_ = lv_obj_create(root());
    lv_obj_remove_style_all(pair_overlay_);
    lv_obj_set_size(pair_overlay_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(pair_overlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(pair_overlay_, LV_OPA_70, 0);
    lv_obj_add_flag(pair_overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(pair_overlay_, LV_OBJ_FLAG_SCROLLABLE);

    auto* panel = lv_obj_create(pair_overlay_);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, ui::px(280), ui::px(140));
    lv_obj_center(panel);
    lv_obj_set_style_radius(panel, ui::px(6), 0);
    lv_obj_set_style_bg_color(panel, tok.surface, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, tok.accent, 0);
    lv_obj_set_style_border_width(panel, ui::px(2), 0);
    lv_obj_set_style_pad_all(panel, ui::px(10), 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    auto* hdr = lv_label_create(panel);
    if (font_) lv_obj_set_style_text_font(hdr, font_, 0);
    lv_obj_set_style_text_color(hdr, tok.ink, 0);
    lv_label_set_text(hdr, tr("Pairing request"));
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    pair_dev_ = lv_label_create(panel);
    if (small_font_) lv_obj_set_style_text_font(pair_dev_, small_font_, 0);
    lv_obj_set_style_text_color(pair_dev_, tok.ink_dim, 0);
    lv_obj_set_width(pair_dev_, ui::px(256));
    lv_label_set_long_mode(pair_dev_, LV_LABEL_LONG_DOT);
    lv_obj_align(pair_dev_, LV_ALIGN_TOP_LEFT, 0, ui::px(22));

    pair_pin_ = lv_label_create(panel);
    if (big_font_) lv_obj_set_style_text_font(pair_pin_, big_font_, 0);
    lv_obj_set_style_text_color(pair_pin_, tok.accent, 0);
    lv_obj_align(pair_pin_, LV_ALIGN_LEFT_MID, 0, ui::px(6));

    auto* note = lv_label_create(panel);
    if (small_font_) lv_obj_set_style_text_font(note, small_font_, 0);
    lv_obj_set_style_text_color(note, tok.ink_dim, 0);
    lv_obj_set_width(note, ui::px(256));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_label_set_text(note, tr("Check it matches your phone, then accept on both."));
    lv_obj_align(note, LV_ALIGN_BOTTOM_LEFT, 0, -ui::px(20));

    auto* keys = lv_label_create(panel);
    if (small_font_) lv_obj_set_style_text_font(keys, small_font_, 0);
    lv_obj_set_style_text_color(keys, tok.ink, 0);
    lv_label_set_text(keys, tr("Enter = Accept        Esc = Deny"));
    lv_obj_align(keys, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

void AudioBypassScreen::show_pair_modal(const platform::btsink::PairRequest& pr) {
    pair_modal_ = true;
    if (pair_dev_)
        lv_label_set_text(pair_dev_,
                          (pr.device.empty() ? std::string(tr("A device")) : pr.device).c_str());
    if (pair_pin_)
        lv_label_set_text(pair_pin_, pr.passkey.empty() ? tr("Confirm?") : ("PIN " + pr.passkey).c_str()); // i18n-ignore: PIN
    if (pair_overlay_) {
        lv_obj_clear_flag(pair_overlay_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(pair_overlay_);
    }
}

void AudioBypassScreen::hide_pair_modal() {
    pair_modal_ = false;
    if (pair_overlay_) lv_obj_add_flag(pair_overlay_, LV_OBJ_FLAG_HIDDEN);
}

// --- BlueALSA root-service takeover -----------------------------------------
void AudioBypassScreen::begin_bluealsa_takeover() {
    if (!platform::sudo_available()) {
        ba_handled_ = true;  // nothing we can do without elevation
        show_toast("Audio needs admin rights (sudo unavailable)", 2600); // i18n-ignore: error
        return;
    }
    if (platform::root_session_ready()) {
        stop_bluealsa_service();  // password already cached this session
        return;
    }
    if (const std::string msg = platform::sandbox_root_block_message(); !msg.empty()) {
        ba_handled_ = true;
        show_sandbox_notice(msg);
        return;
    }
    show_pw_modal();  // ask once; stop the service on accept
}

void AudioBypassScreen::stop_bluealsa_service() {
    std::string out, err;
    // Stop the stock root player so the single-reader A2DP PCM is freed; the
    // background worker then starts bluealsa-aplay in our own user session.
    if (platform::sudo_exec({"systemctl", "stop", "bluealsa-aplay"}, out, err)) {
        ba_we_stopped_ = true;
        ba_handled_ = true;
        show_toast(tr("Routing audio to the speaker"), 2000);
    } else {
        ba_handled_ = true;  // don't nag every poll; retry via Options
        show_toast(err.empty() ? "Could not enable audio output" : err, 2600); // i18n-ignore: error
    }
}

void AudioBypassScreen::build_pw_modal() {
    const auto tok = tokens();
    pw_overlay_ = lv_obj_create(root());
    lv_obj_remove_style_all(pw_overlay_);
    lv_obj_set_size(pw_overlay_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(pw_overlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(pw_overlay_, LV_OPA_70, 0);
    lv_obj_add_flag(pw_overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(pw_overlay_, LV_OBJ_FLAG_SCROLLABLE);

    auto* panel = lv_obj_create(pw_overlay_);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, ui::px(288), ui::px(120));
    lv_obj_center(panel);
    lv_obj_set_style_radius(panel, ui::px(6), 0);
    lv_obj_set_style_bg_color(panel, tok.surface, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, tok.accent, 0);
    lv_obj_set_style_border_width(panel, ui::px(2), 0);
    lv_obj_set_style_pad_all(panel, ui::px(10), 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    auto* hdr = lv_label_create(panel);
    if (font_) lv_obj_set_style_text_font(hdr, font_, 0);
    lv_obj_set_style_text_color(hdr, tok.ink, 0);
    lv_label_set_text(hdr, tr("Enable speaker output"));
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    pw_note_ = lv_label_create(panel);
    if (small_font_) lv_obj_set_style_text_font(pw_note_, small_font_, 0);
    lv_obj_set_style_text_color(pw_note_, tok.ink_dim, 0);
    lv_obj_set_width(pw_note_, ui::px(264));
    lv_label_set_long_mode(pw_note_, LV_LABEL_LONG_WRAP);
    lv_label_set_text(pw_note_, tr("Enter the device password once to route Bluetooth audio."));
    lv_obj_align(pw_note_, LV_ALIGN_TOP_LEFT, 0, ui::px(22));

    pw_field_ = lv_label_create(panel);
    if (big_font_) lv_obj_set_style_text_font(pw_field_, big_font_, 0);
    lv_obj_set_style_text_color(pw_field_, tok.accent, 0);
    lv_obj_align(pw_field_, LV_ALIGN_LEFT_MID, 0, ui::px(14));

    auto* keys = lv_label_create(panel);
    if (small_font_) lv_obj_set_style_text_font(keys, small_font_, 0);
    lv_obj_set_style_text_color(keys, tok.ink, 0);
    lv_label_set_text(keys, tr("Enter = OK     Esc = Cancel"));
    lv_obj_align(keys, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

void AudioBypassScreen::show_pw_modal() {
    pw_modal_ = true;
    sandbox_notice_ = false;
    pw_attempts_ = 0;
    pw_buf_.clear();
    if (pw_note_) {
        lv_label_set_text(pw_note_, tr("Enter the device password once to route Bluetooth audio."));
        lv_obj_set_style_text_color(pw_note_, tokens().ink_dim, 0);
    }
    if (pw_field_) {
        lv_obj_clear_flag(pw_field_, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(pw_field_, "_");
    }
    if (pw_overlay_) {
        if (auto* panel = lv_obj_get_child(pw_overlay_, 0)) {
            lv_obj_set_size(panel, ui::px(288), ui::px(120));
            lv_obj_center(panel);
        }
        lv_obj_clear_flag(pw_overlay_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(pw_overlay_);
    }
    // Type mode: bare F/X/Z/C enter their letters instead of acting as arrows,
    // so every character of the password is reachable.
    platform::set_text_entry(true);
}

void AudioBypassScreen::hide_pw_modal() {
    pw_modal_ = false;
    sandbox_notice_ = false;
    platform::set_text_entry(false);
    if (pw_overlay_) lv_obj_add_flag(pw_overlay_, LV_OBJ_FLAG_HIDDEN);
}

void AudioBypassScreen::show_sandbox_notice(const std::string& msg) {
    pw_modal_ = true;
    sandbox_notice_ = true;
    pw_buf_.clear();
    if (pw_note_) {
        lv_label_set_text(pw_note_, msg.c_str());
        lv_obj_set_style_text_color(pw_note_, tokens().ink, 0);
    }
    if (pw_field_) lv_obj_add_flag(pw_field_, LV_OBJ_FLAG_HIDDEN);
    if (pw_overlay_) {
        if (auto* panel = lv_obj_get_child(pw_overlay_, 0)) {
            lv_obj_set_size(panel, ui::px(300), ui::px(210));
            lv_obj_center(panel);
        }
        lv_obj_clear_flag(pw_overlay_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(pw_overlay_);
    }
    platform::set_text_entry(false);
}

void AudioBypassScreen::build_dev_modal() {
    const auto tok = tokens();
    dev_overlay_ = lv_obj_create(root());
    lv_obj_remove_style_all(dev_overlay_);
    lv_obj_set_size(dev_overlay_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(dev_overlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(dev_overlay_, LV_OPA_70, 0);
    lv_obj_add_flag(dev_overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(dev_overlay_, LV_OBJ_FLAG_SCROLLABLE);

    auto* panel = lv_obj_create(dev_overlay_);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, ui::px(288), ui::px(120));
    lv_obj_center(panel);
    lv_obj_set_style_radius(panel, ui::px(6), 0);
    lv_obj_set_style_bg_color(panel, tok.surface, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, tok.accent, 0);
    lv_obj_set_style_border_width(panel, ui::px(2), 0);
    lv_obj_set_style_pad_all(panel, ui::px(10), 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    auto* hdr = lv_label_create(panel);
    if (font_) lv_obj_set_style_text_font(hdr, font_, 0);
    lv_obj_set_style_text_color(hdr, tok.ink, 0);
    lv_label_set_text(hdr, tr("In development"));
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    auto* note = lv_label_create(panel);
    if (small_font_) lv_obj_set_style_text_font(note, small_font_, 0);
    lv_obj_set_style_text_color(note, tok.ink_dim, 0);
    lv_obj_set_width(note, ui::px(264));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_label_set_text(note,
                      tr("This app is still in development and may have issues "
                         "(playback state, metadata and audio routing vary by phone)."));
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, 0, ui::px(22));

    auto* keys = lv_label_create(panel);
    if (small_font_) lv_obj_set_style_text_font(keys, small_font_, 0);
    lv_obj_set_style_text_color(keys, tok.ink, 0);
    lv_label_set_text(keys, tr("Enter = OK"));
    lv_obj_align(keys, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

void AudioBypassScreen::show_dev_modal() {
    dev_modal_ = true;
    if (dev_overlay_) {
        lv_obj_clear_flag(dev_overlay_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(dev_overlay_);
    }
}

void AudioBypassScreen::hide_dev_modal() {
    dev_modal_ = false;
    if (dev_overlay_) lv_obj_add_flag(dev_overlay_, LV_OBJ_FLAG_HIDDEN);
}

void AudioBypassScreen::open_paired_menu() {
    auto devs = platform::btsink::paired();
    if (devs.empty()) {
        show_toast(tr("No paired devices"));
        return;
    }
    std::vector<view::widgets::ContextAction> items;
    for (const auto& d : devs) {
        const std::string addr = d.addr;
        const bool conn = d.connected;
        std::string label = d.name.empty() ? addr : d.name;
        if (conn) label = sfmt(tr("%s  (connected)"), label.c_str());
        items.push_back({label, conn ? view::ICON_CHECK : view::ICON_DOT, [this, addr, conn]() {
                             if (conn)
                                 platform::btsink::disconnect(addr);
                             else
                                 platform::btsink::connect(addr);
                         }, false, true});
    }
    open_context_menu(tr("Paired devices"), std::move(items));
}

void AudioBypassScreen::open_output_menu() {
    auto outs = platform::btsink::outputs();
    if (outs.empty()) {
        show_toast(tr("No audio outputs found"));
        return;
    }
    std::vector<view::widgets::ContextAction> items;
    for (const auto& o : outs) {
        const std::string id = o.id;
        std::string label = o.label;
        if (o.is_default) label += "  *";
        items.push_back({label, view::ICON_SPEAKER, [id]() { platform::btsink::set_output(id); }, false,
                         true});
    }
    open_context_menu(tr("Output"), std::move(items));
}

void AudioBypassScreen::open_options_menu() {
    std::vector<view::widgets::ContextAction> items;
    const bool pm = available_ && platform::btsink::pairing_mode();
    items.push_back({pm ? tr("Pairing mode: on") : tr("Pairing mode: off"), view::ICON_CH_BLE,
                     [this]() { toggle_pairing(); }, false, available_});
    // i18n: max 168 px at 14
    items.push_back({tr("Paired devices..."), view::ICON_DOT, [this]() { open_paired_menu(); }, false,
                     available_});
    items.push_back({tr("Output..."), view::ICON_SPEAKER, [this]() { open_output_menu(); }, false, true});
    if (available_ && platform::btsink::bluealsa_conflict()) {
        items.push_back({tr("Enable speaker output"), view::ICON_SPEAKER, [this]() {
                             ba_handled_ = false;
                             begin_bluealsa_takeover();
                         }, false, true});
    }
    if (available_ && np_.connected) {
        const std::string addr = np_.addr;
        items.push_back(
            {tr("Disconnect"), view::ICON_MINUS, [addr]() { platform::btsink::disconnect(addr); }, true,
             true});
    }
    items.push_back({tr("Help"), view::ICON_INFO, [this]() { set_help(true); }, false, true});
    open_context_menu(tr("Options"), std::move(items));
}

bool AudioBypassScreen::handle_key(uint32_t key) {
    // One-time "in development" notice: any acknowledgment key dismisses it, and
    // every other key is swallowed so nothing leaks through to the screen.
    if (dev_modal_) {
        if (key == LV_KEY_ENTER || key == '\n' || key == ' ' || key == LV_KEY_ESC ||
            key == 'q' || key == 'Q')
            hide_dev_modal();
        return true;
    }
    // Administrator-password entry (to enable speaker output). Collect printable
    // characters; Enter submits, Esc cancels. Swallow everything else.
    if (pw_modal_) {
        if (sandbox_notice_) {
            if (key == 'c' || key == 'C' || key == platform::kKeyTab || key == LV_KEY_NEXT) {
                const std::string t = platform::sandbox_root_copy_text();
                if (!t.empty()) {
                    const bool os = tools::clipboard_set_system(t);
                    show_toast(os ? tr("Copied. Paste in Terminal.") : tr("Copied (paste in this app only)"));
                }
                return true;
            }
            if (key == LV_KEY_ENTER || key == '\n' || key == ' ' || key == LV_KEY_ESC || key == 'q' ||
                key == 'Q')
                hide_pw_modal();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            const std::string pw = pw_buf_;
            std::string err;
            if (platform::accept_root_password(pw, err)) {
                hide_pw_modal();
                stop_bluealsa_service();
            } else if (++pw_attempts_ >= 3) {
                hide_pw_modal();
                ba_handled_ = true;  // give up; retry later from Options
                show_toast("Password rejected", 2400); // i18n-ignore: error
            } else {
                // Wrong, but attempts remain: clear the field and tell the user.
                pw_buf_.clear();
                if (pw_field_) lv_label_set_text(pw_field_, "_");
                if (pw_note_) {
                    const int left = 3 - pw_attempts_;
                    lv_label_set_text(
                        pw_note_,
                        (std::string("Wrong password. ") + std::to_string(left) + // i18n-ignore: error
                         (left == 1 ? " try left." : " tries left.")) // i18n-ignore: error
                            .c_str());
                    lv_obj_set_style_text_color(pw_note_, tokens().accent, 0);
                }
            }
        } else if (key == LV_KEY_ESC) {
            ba_handled_ = true;  // don't re-prompt until retried from Options
            hide_pw_modal();
        } else if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!pw_buf_.empty()) pw_buf_.pop_back();
            if (pw_field_)
                lv_label_set_text(pw_field_, (std::string(pw_buf_.size(), '*') + "_").c_str());
        } else if (key >= 32 && key < 127 && pw_buf_.size() < 128) {
            pw_buf_.push_back(static_cast<char>(key));
            if (pw_field_)
                lv_label_set_text(pw_field_, (std::string(pw_buf_.size(), '*') + "_").c_str());
        }
        return true;  // swallow everything while entering the password
    }
    // Pairing modal: only an explicit Accept/Deny answers; every other key is
    // swallowed so typing the digits (or nav keys) can't dismiss it.
    if (pair_modal_) {
        if (key == LV_KEY_ENTER || key == '\n' || key == ' ' || key == 'y' || key == 'Y') {
            platform::btsink::pair_respond(true);
            hide_pair_modal();
        } else if (key == LV_KEY_ESC || key == 'n' || key == 'N') {
            platform::btsink::pair_respond(false);
            hide_pair_modal();
        }
        return true;  // swallow everything while the modal is up
    }
    if (help_open_) {
        if (help_list_ && (key == LV_KEY_DOWN || key == LV_KEY_RIGHT)) {
            lv_obj_scroll_by(help_list_, 0, -ui::px(18), LV_ANIM_OFF);
            return true;
        }
        if (help_list_ && (key == LV_KEY_UP || key == LV_KEY_LEFT)) {
            lv_obj_scroll_by(help_list_, 0, ui::px(18), LV_ANIM_OFF);
            return true;
        }
        set_help(false);
        return true;
    }
    if (key == platform::kKeyTab) {
        open_options_menu();
        return true;
    }
    switch (key) {
    // Letter controls (requested): Q play/pause, W prev, E next, A mute, S/D vol.
    case 'q':
    case 'Q':
    case LV_KEY_ENTER:
    case ' ':
        if (available_ && np_.connected)
            platform::btsink::transport("play-pause");
        else
            toggle_pairing();
        return true;
    case 'w':
    case 'W':
    case LV_KEY_LEFT:
        if (np_.connected) platform::btsink::transport("previous");
        return true;
    case 'e':
    case 'E':
    case LV_KEY_RIGHT:
        if (np_.connected) platform::btsink::transport("next");
        return true;
    case 'a':
    case 'A': toggle_mute(); return true;
    case 'd':
    case 'D':
    case LV_KEY_UP: change_volume(5); return true;
    case 's':
    case 'S':
    case LV_KEY_DOWN: change_volume(-5); return true;
    case 'h':
    case 'H': set_help(true); return true;
    default: break;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> AudioBypassScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_SKIP_BACK, [this]() {
             if (np_.connected) platform::btsink::transport("previous");
         }},
        {view::ICON_PLAY, [this]() {
             if (available_ && np_.connected)
                 platform::btsink::transport("play-pause");
             else
                 toggle_pairing();
         }},
        {view::ICON_SKIP_FORWARD, [this]() {
             if (np_.connected) platform::btsink::transport("next");
         }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

void AudioBypassScreen::build_help() {
    help_ = lv_obj_create(root());
    lv_obj_remove_style_all(help_);
    lv_obj_set_size(help_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(help_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(help_, LV_OPA_60, 0);
    lv_obj_add_flag(help_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(help_, LV_OBJ_FLAG_SCROLLABLE);

    const auto tok = tokens();
    auto* panel = lv_obj_create(help_);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, ui::px(300), ui::px(156));
    lv_obj_center(panel);
    lv_obj_set_style_radius(panel, ui::px(6), 0);
    lv_obj_set_style_bg_color(panel, tok.surface, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, tok.accent, 0);
    lv_obj_set_style_border_width(panel, ui::px(1), 0);
    lv_obj_set_style_pad_all(panel, ui::px(8), 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    auto* title_font = assets().load_standard_font(14);
    auto* row_font = assets().load_standard_font(11);
    auto* title = lv_label_create(panel);
    lv_label_set_text(title, tr("Audio Bypass"));
    lv_obj_set_style_text_color(title, tok.ink, 0);
    if (title_font) lv_obj_set_style_text_font(title, title_font, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    auto* close = lv_label_create(panel);
    lv_label_set_text(close, tr("H close"));
    lv_obj_set_style_text_color(close, tok.accent, 0);
    if (row_font) lv_obj_set_style_text_font(close, row_font, 0);
    lv_obj_align(close, LV_ALIGN_TOP_RIGHT, 0, ui::px(2));

    help_list_ = lv_obj_create(panel);
    lv_obj_remove_style_all(help_list_);
    lv_obj_set_size(help_list_, ui::px(284), ui::px(124));
    lv_obj_align(help_list_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(help_list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(help_list_, ui::px(1), 0);
    lv_obj_set_scroll_dir(help_list_, LV_DIR_VER);
    lv_obj_add_flag(help_list_, LV_OBJ_FLAG_SCROLLABLE);

    auto* text = lv_label_create(help_list_);
    lv_label_set_text(text, tr("Turns the Cardputer into a Bluetooth\n"
                               "speaker: your phone streams audio and\n"
                               "it plays out the 3.5mm jack / speaker.\n"
                               "\n"
                               "Setup:\n"
                               "1. Press Enter to start pairing.\n"
                               "2. On your phone, pick 'Audio Bypass'.\n"
                               "3. Approve the new device when asked.\n"
                               "4. Play music — it comes out the jack.\n"
                               "\n"
                               "Q       Play / pause\n"
                               "W / E   Previous / next track\n"
                               "A       Mute\n"
                               "S / D   Volume down / up\n"
                               "Tab     Options (devices, output)\n"
                               "H       This help\n"
                               "\n"
                               "Output is chosen in Tab > Output.\n"
                               "Needs BlueZ + PipeWire on the device."));
    lv_obj_set_style_text_color(text, tok.ink, 0);
    if (row_font) lv_obj_set_style_text_font(text, row_font, 0);
    lv_obj_set_style_text_line_space(text, ui::px(1), 0);
    lv_obj_set_width(text, ui::px(276));
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
}

void AudioBypassScreen::set_help(bool open) {
    help_open_ = open;
    if (!help_) return;
    if (open) {
        lv_obj_clear_flag(help_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(help_);
    } else {
        lv_obj_add_flag(help_, LV_OBJ_FLAG_HIDDEN);
    }
}

}  // namespace screen
