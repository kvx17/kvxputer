// User-configurable camera options (resolution, quality, save folders, self-timer).
// These are settings/preferences, so they live under ~/.config/kvxputerzero/
// (camera.cfg), NOT under the visible ~/kvxputer data dir. The capture/record
// pipeline reads the effective values at save time; the settings screen edits them.

#pragma once

#include <string>

namespace platform {

struct CameraConfig {
    std::string photo_dir;    // empty => default camera_stills_dir()
    std::string video_dir;    // empty => default camera_videos_dir()
    int photo_quality = 95;   // JPEG quality 1..100
    int video_quality = 70;   // JPEG quality 1..100 (per MJPEG frame)
    int photo_max_dim = 0;    // long-edge cap in px; 0 = full sensor resolution
    int video_max_dim = 320;  // long-edge cap in px for recordings
    int self_timer_sec = 0;   // countdown before a still (0 = off)
    int sounds = 1;           // shutter / self-timer tones (0 = off)
    int multi_exposure = 0;   // analog multi-exposure: 0 = off, else 2..9 shots
    int me_k_tenths = 15;     // film-shoulder strength k*10 (5..30 => k 0.5..3.0)
    int me_grain = 0;         // grain amount 0..100 (0 = none)
    int me_fade = 40;         // mask border softness 0..100 (0 = hard edge)
};

CameraConfig camera_load_config();
void camera_save_config(const CameraConfig& cfg);

// Effective save directories, honoring the overrides above and falling back to
// the default Pictures/Videos locations when unset.
std::string camera_effective_stills_dir();
std::string camera_effective_videos_dir();

} // namespace platform
