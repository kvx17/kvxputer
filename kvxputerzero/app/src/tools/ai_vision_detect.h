#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tools {

struct AiVisionBox {
    std::string label;
    float conf{0.f};
    int x{0};
    int y{0};
    int w{0};
    int h{0};
};

bool ai_vision_model_ready();
std::string ai_vision_default_model_path();
// Prefer bundled share path, then AssetManager-relative ai/yolox_detect.py.
std::string ai_vision_detect_script_path(const std::string& asset_resolve_hint = {});

bool ai_vision_onnxruntime_ready();
// JPEG bytes or on-disk path (when bytes empty, path is required).
// Keeps one Python process with the model loaded so later frames are inference-only.
// frame_w/frame_h are the JPEG pixel size the boxes are in (0 if unknown).
bool ai_vision_detect_jpeg(const std::vector<std::uint8_t>& jpeg_bytes, const std::string& jpeg_path,
                           std::vector<AiVisionBox>& boxes, std::string& error,
                           const std::string& script_resolve_hint = {}, int* frame_w = nullptr,
                           int* frame_h = nullptr);
void ai_vision_detect_shutdown();

} // namespace tools