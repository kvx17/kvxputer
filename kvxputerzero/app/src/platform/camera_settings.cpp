#include "camera_settings.h"

#include "camera_session.h"
#include "user_paths.h"

#include <cstdlib>
#include <fstream>
#include <string>

namespace platform {
namespace {

std::string config_path() {
    return tools::config_file("camera.cfg");
}

std::string trim(const std::string& s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

} // namespace

CameraConfig camera_load_config() {
    CameraConfig c;
    std::ifstream in(config_path());
    if (!in) return c;
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string val = trim(line.substr(eq + 1));
        if (key == "photo_dir") c.photo_dir = val;
        else if (key == "video_dir") c.video_dir = val;
        else if (key == "photo_quality") c.photo_quality = clampi(std::atoi(val.c_str()), 1, 100);
        else if (key == "video_quality") c.video_quality = clampi(std::atoi(val.c_str()), 1, 100);
        else if (key == "photo_max_dim") c.photo_max_dim = clampi(std::atoi(val.c_str()), 0, 8192);
        else if (key == "video_max_dim") c.video_max_dim = clampi(std::atoi(val.c_str()), 64, 1920);
        else if (key == "self_timer_sec") c.self_timer_sec = clampi(std::atoi(val.c_str()), 0, 60);
        else if (key == "sounds") c.sounds = clampi(std::atoi(val.c_str()), 0, 1);
        else if (key == "multi_exposure") {
            const int v = std::atoi(val.c_str());
            c.multi_exposure = (v < 2) ? 0 : clampi(v, 2, 9);
        } else if (key == "me_k_tenths") c.me_k_tenths = clampi(std::atoi(val.c_str()), 5, 30);
        else if (key == "me_grain") c.me_grain = clampi(std::atoi(val.c_str()), 0, 100);
        else if (key == "me_fade") c.me_fade = clampi(std::atoi(val.c_str()), 0, 100);
    }
    return c;
}

void camera_save_config(const CameraConfig& cfg) {
    std::ofstream out(config_path(), std::ios::trunc);
    if (!out) return;
    out << "photo_dir=" << cfg.photo_dir << "\n";
    out << "video_dir=" << cfg.video_dir << "\n";
    out << "photo_quality=" << clampi(cfg.photo_quality, 1, 100) << "\n";
    out << "video_quality=" << clampi(cfg.video_quality, 1, 100) << "\n";
    out << "photo_max_dim=" << clampi(cfg.photo_max_dim, 0, 8192) << "\n";
    out << "video_max_dim=" << clampi(cfg.video_max_dim, 64, 1920) << "\n";
    out << "self_timer_sec=" << clampi(cfg.self_timer_sec, 0, 60) << "\n";
    out << "sounds=" << clampi(cfg.sounds, 0, 1) << "\n";
    out << "multi_exposure=" << (cfg.multi_exposure < 2 ? 0 : clampi(cfg.multi_exposure, 2, 9)) << "\n";
    out << "me_k_tenths=" << clampi(cfg.me_k_tenths, 5, 30) << "\n";
    out << "me_grain=" << clampi(cfg.me_grain, 0, 100) << "\n";
    out << "me_fade=" << clampi(cfg.me_fade, 0, 100) << "\n";
}

std::string camera_effective_stills_dir() {
    const CameraConfig c = camera_load_config();
    return c.photo_dir.empty() ? camera_stills_dir() : c.photo_dir;
}

std::string camera_effective_videos_dir() {
    const CameraConfig c = camera_load_config();
    return c.video_dir.empty() ? camera_videos_dir() : c.video_dir;
}

} // namespace platform
