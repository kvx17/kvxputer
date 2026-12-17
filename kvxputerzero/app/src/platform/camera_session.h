#pragma once

#include "camera_filter.h"
#include "camera_libcamera.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform {

struct CameraFrame {
    int width{0};
    int height{0};
    std::vector<uint16_t> rgb565;
};

// Live camera session: desktop simulation, optional device CSI/V4L2.
class CameraSession {
public:
    CameraSession();
    ~CameraSession();

    CameraSession(const CameraSession&) = delete;
    CameraSession& operator=(const CameraSession&) = delete;

    bool start(std::string& error);
    void stop();
    bool running() const { return running_.load(); }

    // "simulation", "libcamera", "v4l2", or "none"
    const std::string& backend_name() const { return backend_; }

    void set_filter(tools::camfilter::Filter filter);
    tools::camfilter::Filter filter() const;

    // Software gain when hardware brightness is unavailable. Range ~0.4..2.0
    void set_brightness(float gain);
    float brightness() const;

    // Software white balance preset (index into a small built-in table).
    void set_white_balance(int index);
    int white_balance() const;
    const char* white_balance_name() const;
    static int white_balance_count();

    bool copy_preview(CameraFrame& out) const;

    // Save a full-resolution filtered still under ~/Pictures/DCIM/Camera.
    // When the footer is on, the file is stamped with device, time, and kvxputer.
    // In multi-exposure mode each call captures ONE frame into the running blend;
    // out_path is written (and non-empty) only on the final frame. me_shot/me_total
    // report blend progress (both 0 when not in multi-exposure mode).
    bool capture_still(std::string& out_path, std::string& error, int* saved_w = nullptr,
                       int* saved_h = nullptr, int* me_shot = nullptr, int* me_total = nullptr);
    // Discard a partial multi-exposure blend (e.g. when leaving the camera).
    void me_abort();
    bool me_in_progress() const { return me_total_ > 0; }
    // True when the next capture_still() will finalize the blend (the heavy frame).
    bool me_finalizes_next() const { return me_total_ > 0 && me_done_ + 1 >= me_total_; }
    // Coverage mask applied to each multi-exposure frame (blacks out a region).
    void set_me_mask(int mask) { me_mask_.store(mask); }
    int me_mask() const { return me_mask_.load(); }
    void set_me_circle_pct(int pct) { me_circle_pct_.store(pct < 10 ? 10 : (pct > 90 ? 90 : pct)); }
    int me_circle_pct() const { return me_circle_pct_.load(); }

    void set_details_footer(bool enabled);
    bool details_footer() const { return details_footer_.load(); }

    // Encode the current (filtered) preview frame to a small JPEG for the web remote.
    bool snapshot_jpeg(std::vector<uint8_t>& out, int max_dim = 320, int quality = 60);

    bool start_recording(std::string& out_path, std::string& error);
    void stop_recording();
    bool recording() const { return recording_.load(); }
    const std::string& record_path() const { return record_path_; }

private:
    void worker_loop();
    // Grab one full still as RGB888 with exposure gain + white balance applied (no
    // creative filter). Used by the multi-exposure path.
    bool acquire_rgb888(std::vector<uint8_t>& rgb, int& w, int& h, std::string& error);
    // Accumulate one frame of a user-paced multi-exposure blend; finalizes on the last.
    bool me_capture_shot(int shots, std::string& out_path, std::string& error, int* saved_w,
                         int* saved_h, int* me_shot, int* me_total);
    void generate_simulation_frame(std::vector<uint16_t>& out, int w, int h, uint32_t tick);
    bool open_libcamera(std::string& error);
    void close_libcamera();
    bool grab_libcamera(std::vector<uint16_t>& out, int& w, int& h);
    bool open_v4l2(std::string& error);
    bool open_v4l2_device(const std::string& path, std::string& error);
    void close_v4l2();
    bool grab_v4l2(std::vector<uint16_t>& out, int& w, int& h);
    bool encode_jpeg_rgb888(const std::vector<uint8_t>& rgb, int w, int h, const std::string& path,
                            std::string& error, int quality);
    void rgb565_to_rgb888(const std::vector<uint16_t>& src, std::vector<uint8_t>& dst);
    bool append_avi_frame(const std::vector<uint8_t>& jpeg);
    bool finish_avi();

    std::string backend_{"none"};
    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_{false};
    std::thread worker_;

    mutable std::mutex frame_mu_;
    CameraFrame latest_;
    std::atomic<bool> frame_ready_{false};

    std::atomic<int> filter_{static_cast<int>(tools::camfilter::Filter::Original)};
    std::atomic<float> brightness_{1.0f};
    std::atomic<int> wb_{0};  // white-balance preset index
    std::atomic<bool> details_footer_{false};

    LibcameraPreview libcamera_;

    // V4L2 (USB UVC fallback). Supports multiple mmap buffers.
    int v4l2_fd_{-1};
    int v4l2_w_{0};
    int v4l2_h_{0};
    uint32_t v4l2_pixfmt_{0};
    struct V4l2Buf {
        void* start{nullptr};
        size_t length{0};
    };
    std::vector<V4l2Buf> v4l2_bufs_;

    // Recording
    std::atomic<bool> recording_{false};
    std::atomic<int> video_quality_{70};  // per-frame MJPEG quality, from CameraConfig
    std::string record_path_;
    FILE* avi_fp_{nullptr};
    uint32_t avi_frames_{0};
    long avi_movi_list_pos_{0};
    long avi_frames_pos_{0};
    long avi_strh_len_pos_{0};
    int avi_w_{0};
    int avi_h_{0};
    struct AviChunk {
        uint32_t offset{0};
        uint32_t size{0};
    };
    std::vector<AviChunk> avi_index_;
    std::mutex record_mu_;
    uint32_t tick_{0};

    // User-paced multi-exposure blend state (one frame added per shutter press).
    std::vector<float> me_acc_;        // linear-light accumulator, me_w_*me_h_*3
    std::vector<float> me_cov_;        // per-pixel (fractional) coverage, me_w_*me_h_
    int me_w_{0};
    int me_h_{0};
    int me_total_{0};                  // frames in this blend (0 = not in progress)
    int me_done_{0};                   // frames accumulated so far
    int me_cap_{1920};                 // working long-edge cap for this blend
    float me_k_{1.5f};                 // film-shoulder strength
    int me_grain_{0};                  // grain amount
    int me_fade_{40};                  // mask border softness 0..100
    int me_quality_{85};               // output JPEG quality
    std::string me_out_path_;          // target file for the finished blend
    std::atomic<int> me_mask_{0};      // tools::camfilter::MeMask applied per frame
    std::atomic<int> me_circle_pct_{50};  // circle-mask diameter, % of shorter side
};

// Decode a still image (JPEG/PNG) into RGB565, optionally downscaling to max_pixels.
bool decode_image_rgb565(const std::string& path, std::vector<uint16_t>& out, int& width, int& height,
                         std::string& error, int max_pixels = 320 * 240 * 8);

// Decode a JPEG buffer (for example one MJPEG AVI frame) into RGB565.
bool decode_jpeg_rgb565(const uint8_t* data, size_t size, std::vector<uint16_t>& out, int& width, int& height,
                        std::string& error, int max_pixels = 320 * 240 * 8);

std::string pictures_dir();
std::string camera_stills_dir();
std::string camera_videos_dir();

} // namespace platform
