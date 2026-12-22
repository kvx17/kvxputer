#pragma once

#include "imu.h"
#include "kvx_screen.h"

#include <deque>
#include <string>
#include <vector>

namespace screen {

// Acceleration per axis, a magnitude trace, shake detection and an impact log.
// (pocket-zero-tools "Motion".) Kickstarter-only notice when no IMU.
// Key 5 = live view, key 7 = impact list (Wardrive-style table).
class MotionScreen final : public KvxScreen {
public:
    MotionScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~MotionScreen() override;

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Mode { Live, List };

    struct Impact {
        int n{0};
        float peak{0.f};
        float ax{0.f};
        float ay{0.f};
        float az{0.f};
    };

    static void timer_cb(lv_timer_t* t);
    void on_timer();
    void draw();
    void set_mode(Mode mode);
    void clear_impacts();
    void refresh_list();
    void move_list(int delta);

    platform::Imu imu_;
    bool imu_ok_{false};
    Mode mode_{Mode::Live};

    lv_obj_t* notice_{nullptr};
    lv_obj_t* chip_{nullptr};
    lv_obj_t* mag_lbl_{nullptr};
    lv_obj_t* axis_lbl_[3]{nullptr, nullptr, nullptr};
    lv_obj_t* axis_bar_[3]{nullptr, nullptr, nullptr};
    lv_obj_t* axis_track_[3]{nullptr, nullptr, nullptr};
    lv_obj_t* imp_cap_{nullptr};
    lv_obj_t* canvas_{nullptr};
    lv_obj_t* list_status_{nullptr};
    lv_obj_t* list_grid_{nullptr};
    lv_obj_t* list_empty_{nullptr};
    lv_draw_buf_t* draw_{nullptr};
    lv_timer_t* timer_{nullptr};
    const lv_font_t* list_font_{nullptr};
    int stride_{0};
    int w_{0};
    int h_{0};

    std::deque<float> trace_;
    std::vector<Impact> impacts_;
    std::string latest_cap_;
    bool above_{false};
    float peak_cur_{0.f};
    float peak_ax_{0.f};
    float peak_ay_{0.f};
    float peak_az_{0.f};
    int impact_n_{0};
    float threshold_{1.8f};
    int list_sel_{0};
};

} // namespace screen
