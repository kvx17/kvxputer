#pragma once

#include <cstdint>
#include <string>
#include <vector>

// CSI camera backend interface.
//
// The libcamera-using code lives in a separate plugin shared library
// (libkvxputerzero-camera.so) that the main binary dlopen's at runtime. This
// keeps libcamera out of the main executable's NEEDED list, so the app always
// starts even when the device ships a different libcamera soname (0.7 vs 0.8)
// or no libcamera at all — the Camera channel just reports "unavailable".
//
// The plugin is built with the same toolchain and loaded into the same process,
// so passing std::string / std::vector across this boundary is ABI-safe.

namespace platform {

// One full-sensor still, packed as I420 (Y, then U, then V) at `stride`.
struct SensorStill {
    int width{0};
    int height{0};
    int stride{0};
    std::vector<uint8_t> i420;
    std::vector<uint8_t> rgb888;
};

// Bump when the interface below changes. The loader refuses a plugin whose
// reported ABI differs, so a stale plugin .so can never be called into.
constexpr int kCameraBackendAbi = 1;

// Implemented by the plugin; driven by LibcameraPreview in the main binary.
class ICameraBackend {
public:
    virtual ~ICameraBackend() = default;

    virtual bool start(std::string& error) = 0;
    virtual void stop() = 0;
    virtual bool running() const = 0;
    virtual bool still_ready() const = 0;
    virtual bool capture_sensor_still(SensorStill& out, std::string& error) = 0;
    virtual bool capture_rgb888(std::vector<uint8_t>& rgb, int& width, int& height, std::string& error) = 0;
    virtual bool copy_frame(std::vector<uint16_t>& rgb565, int& width, int& height) = 0;
};

} // namespace platform

// C entry points exported by the plugin .so and resolved with dlsym.
extern "C" {
// The kCameraBackendAbi value the plugin was built against.
int kvx_camera_backend_abi(void);
// Allocate a backend (owned by the plugin); release with kvx_camera_backend_destroy.
platform::ICameraBackend* kvx_camera_backend_create(void);
void kvx_camera_backend_destroy(platform::ICameraBackend* backend);
}
