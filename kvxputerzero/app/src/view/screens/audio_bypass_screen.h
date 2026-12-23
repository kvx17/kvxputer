#pragma once

#include "audio_bypass.h"
#include "kvx_screen.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

// Audio Bypass (kvxputer zero only): the device is a Bluetooth A2DP receiver,
// streaming a phone's audio out to the 3.5mm jack / speaker. Shows connection +
// now-playing, with transport, volume, a playing visualizer, output picker and
// paired-device management. New phones are confirmed before being trusted.
// Controls: Q play/pause (or toggle pairing when idle), W/E prev/next,
// A mute, S/D volume down/up, Tab options, H help. Arrow keys mirror these
// (Enter play/pause, Left/Right prev/next, Up/Down volume).
class AudioBypassScreen final : public KvxScreen {
public:
    AudioBypassScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AudioBypassScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    void refresh();              // redraw from state
    void do_poll();              // backend poll + new-device confirm
    void toggle_pairing();
    void change_volume(int delta);
    void toggle_mute();
    void open_options_menu();
    void open_paired_menu();
    void open_output_menu();
    void build_pair_modal();
    void show_pair_modal(const platform::btsink::PairRequest& pr);
    void hide_pair_modal();

    void build_help();
    void set_help(bool open);

    // BlueALSA takeover: stop the root service holding the A2DP PCM (with
    // elevation) so the phone's audio can reach the speaker via our own player.
    void begin_bluealsa_takeover();
    void stop_bluealsa_service();
    void build_pw_modal();
    void show_pw_modal();
    void hide_pw_modal();
    void show_sandbox_notice(const std::string& msg);

    // "Still in development" acknowledgment shown when the screen opens.
    void build_dev_modal();
    void show_dev_modal();
    void hide_dev_modal();

    static void poll_cb(lv_timer_t* t);
    static void viz_cb(lv_timer_t* t);

    platform::btsink::NowPlaying np_;
    bool available_{false};
    int volume_{0};
    bool muted_{false};

    // Widgets
    lv_obj_t* status_{nullptr};
    lv_obj_t* title_{nullptr};
    lv_obj_t* sub_{nullptr};
    lv_obj_t* meta_{nullptr};
    lv_obj_t* bar_bg_{nullptr};
    lv_obj_t* bar_fill_{nullptr};
    lv_obj_t* vol_{nullptr};
    std::array<lv_obj_t*, 5> viz_{};

    lv_timer_t* poll_timer_{nullptr};
    lv_timer_t* viz_timer_{nullptr};
    bool viz_idle_{false};  // bars parked at rest; skip redraws while not playing

    // Dedicated pairing confirmation (not a context menu, so stray keys can't
    // navigate/dismiss it). Only an explicit Accept/Deny key answers.
    bool pair_modal_{false};
    lv_obj_t* pair_overlay_{nullptr};
    lv_obj_t* pair_dev_{nullptr};
    lv_obj_t* pair_pin_{nullptr};

    const lv_font_t* big_font_{nullptr};
    const lv_font_t* font_{nullptr};
    const lv_font_t* small_font_{nullptr};

    bool help_open_{false};
    lv_obj_t* help_{nullptr};
    lv_obj_t* help_list_{nullptr};

    // BlueALSA root-service takeover state.
    bool ba_handled_{false};    // takeover attempted this session (avoid re-prompting)
    bool ba_we_stopped_{false}; // we stopped the system service (restore on exit)
    bool pw_modal_{false};          // administrator-password entry is open
    bool sandbox_notice_{false};    // pw overlay as read-only sandbox warning
    int pw_attempts_{0};        // wrong tries so far (max 3)
    std::string pw_buf_;
    lv_obj_t* pw_overlay_{nullptr};
    lv_obj_t* pw_field_{nullptr};
    lv_obj_t* pw_note_{nullptr};  // "wrong password, N left" feedback line

    // One-time "in development" notice shown on open; dismissed with OK/Esc.
    bool dev_modal_{false};
    lv_obj_t* dev_overlay_{nullptr};
};

}  // namespace screen
