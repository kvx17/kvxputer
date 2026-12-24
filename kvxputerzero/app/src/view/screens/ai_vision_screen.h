#pragma once

#include "ai_vision_detect.h"
#include "camera_session.h"
#include "kvx_screen.h"
#include "theme.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

class AiVisionScreen final : public KvxScreen {
public:
    AiVisionScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AiVisionScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    void on_timer();
    void draw_preview();
    void draw_detections();
    void update_status();
    void stop_session();
    void do_ocr();
    void do_detect(bool force_now);
    void do_photo();
    void do_clip_stub();
    void maybe_prompt_model();
    void start_download_yolox();
    void schedule_detect();
    static void timer_cb(lv_timer_t* t);

    platform::CameraSession session_;
    lv_obj_t* canvas_{nullptr};
    lv_draw_buf_t* draw_{nullptr};
    int stride_{0};
    int plot_w_{ui::kUi.screen_width};
    int plot_h_{view::kContentHeight};
    int fit_x_{0};
    int fit_y_{0};
    int fit_w_{ui::kUi.screen_width};
    int fit_h_{ui::kUi.screen_height - ui::kUi.title_bar_height - ui::kUi.action_bar_height};

    lv_obj_t* status_lbl_{nullptr};
    lv_timer_t* timer_{nullptr};
    std::string status_msg_;
    bool flip_note_{false};

    std::atomic<bool> busy_{false};
    std::atomic<bool> detect_busy_{false};
    std::thread worker_;
    std::thread detect_worker_;

    std::mutex detect_mu_;
    std::vector<tools::AiVisionBox> detections_;
    int detect_frame_w_{0};
    int detect_frame_h_{0};
    std::string detect_summary_;

    int tick_{0};
    bool model_prompt_shown_{false};
    std::atomic<bool> download_cancel_{false};
};

} // namespace screen