#pragma once

#include "camera_backend.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace platform {

// Thin CSI preview wrapper. It loads the libcamera plugin (libkvxputerzero-camera.so)
// at runtime and forwards to it; when the plugin is missing or a different libcamera
// version is installed, start() fails cleanly and the rest of the app keeps running.
class LibcameraPreview {
public:
    LibcameraPreview();
    ~LibcameraPreview();

    LibcameraPreview(const LibcameraPreview&) = delete;
    LibcameraPreview& operator=(const LibcameraPreview&) = delete;

    bool start(std::string& error);
    void stop();
    bool running() const;

    // True while the viewfinder is running and a still can be taken.
    bool still_ready() const;

    // Stop the viewfinder, capture one full-sensor still, then restore the viewfinder.
    bool capture_sensor_still(SensorStill& out, std::string& error);

    // Block until the next still frame is converted to RGB888 at sensor size.
    bool capture_rgb888(std::vector<uint8_t>& rgb, int& width, int& height, std::string& error);

    // Latest converted RGB565 frame (may be scaled toward 320-wide).
    bool copy_frame(std::vector<uint16_t>& rgb565, int& width, int& height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace platform
