// CSI camera: runtime loader for the libcamera plugin.
//
// The libcamera-using implementation lives in a separate plugin shared library
// (libkvxputerzero-camera.so, built from camera_backend_libcamera.cpp). The main
// binary links NO libcamera, so it always starts; this loader dlopen's the plugin
// on first use. When the plugin is missing, or links a libcamera soname the device
// does not have, start() returns a clear error and the Camera channel is simply
// unavailable — the rest of the app keeps working. This is what lets one package
// install across the Raspberry Pi OS libcamera 0.7 -> 0.8 migration.

#include "camera_libcamera.h"

#include <dirent.h>
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace platform {
namespace {

using AbiFn = int (*)();
using CreateFn = ICameraBackend* (*)();
using DestroyFn = void (*)(ICameraBackend*);

struct Plugin {
    void* handle{nullptr};
    CreateFn create{nullptr};
    DestroyFn destroy{nullptr};
    std::string error;
};

// Try one plugin path. dlopen fails here when the plugin's own NEEDED libcamera
// soname is not installed — that is exactly how we skip a 0.7 plugin on a 0.8
// device (and vice-versa) and move on to the next candidate.
bool try_load(const char* path, Plugin& out, std::string& err) {
    ::dlerror();
    void* handle = ::dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char* e = ::dlerror();
        err = e ? e : "dlopen failed";
        return false;
    }
    auto abi = reinterpret_cast<AbiFn>(::dlsym(handle, "kvx_camera_backend_abi"));
    auto create = reinterpret_cast<CreateFn>(::dlsym(handle, "kvx_camera_backend_create"));
    auto destroy = reinterpret_cast<DestroyFn>(::dlsym(handle, "kvx_camera_backend_destroy"));
    if (!abi || !create || !destroy) {
        err = "plugin missing entry points";
        ::dlclose(handle);
        return false;
    }
    if (abi() != kCameraBackendAbi) {
        err = "plugin ABI mismatch";
        ::dlclose(handle);
        return false;
    }
    out.handle = handle;
    out.create = create;
    out.destroy = destroy;
    return true;
}

std::string basename_of(const std::string& p) {
    const auto slash = p.rfind('/');
    return slash == std::string::npos ? p : p.substr(slash + 1);
}

// Collect every libkvxputerzero-camera*.so under the known plugin dirs, newest
// libcamera first (basename sorts "...-0.8.so" above "...-0.7.so").
std::vector<std::string> plugin_candidates() {
    // The executable's own folder too, so a build tree run from anywhere finds its plugin.
    std::string exe_dir;
    char buf[4096];
    if (const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf)); n > 0) {
        exe_dir.assign(buf, static_cast<size_t>(n));
        exe_dir.resize(exe_dir.rfind('/'));
    }
    const std::string dirs[] = {"/usr/lib/kvxputerzero", "/usr/local/lib/kvxputerzero", ".", "./Debug", exe_dir};
    std::vector<std::string> out;
    for (const std::string& dir : dirs) {
        if (dir.empty()) continue;
        DIR* dp = ::opendir(dir.c_str());
        if (!dp) continue;
        while (dirent* ent = ::readdir(dp)) {
            const std::string name = ent->d_name;
            if (name.rfind("libkvxputerzero-camera", 0) != 0) continue;
            if (name.size() < 3 || name.compare(name.size() - 3, 3, ".so") != 0) continue;
            out.push_back(dir + "/" + name);
        }
        ::closedir(dp);
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return basename_of(a) > basename_of(b);
    });
    return out;
}

// Resolved once, then cached for the process lifetime. The handle is intentionally
// never dlclose()d: libcamera spins up background threads, and unloading it while
// they exist is a known crash source.
const Plugin& load_plugin() {
    static Plugin plugin;
    static std::once_flag once;
    std::call_once(once, []() {
        std::string last_err;

        // 1. Explicit override (full path to a specific plugin).
        if (const char* env = ::getenv("KVX_CAMERA_PLUGIN"); env && *env) {
            if (try_load(env, plugin, last_err)) return;
        }

        // 2. Every shipped plugin, newest libcamera first. The first whose libcamera
        //    the device can actually load wins.
        for (const std::string& path : plugin_candidates()) {
            if (try_load(path.c_str(), plugin, last_err)) return;
        }

        // 3. Last resort: let the dynamic loader resolve a bare soname via its path.
        if (try_load("libkvxputerzero-camera.so", plugin, last_err)) return;

        plugin.error = last_err.empty() ? "no camera backend plugin found"
                                        : ("camera backend not available: " + last_err);
    });
    return plugin;
}

} // namespace

struct LibcameraPreview::Impl {
    ICameraBackend* backend{nullptr};

    ~Impl() {
        if (backend) {
            const Plugin& p = load_plugin();
            if (p.destroy) p.destroy(backend);
            backend = nullptr;
        }
    }

    bool ensure(std::string& error) {
        if (backend) return true;
        const Plugin& p = load_plugin();
        if (!p.create) {
            error = p.error.empty() ? "camera backend unavailable" : p.error;
            return false;
        }
        backend = p.create();
        if (!backend) {
            error = "camera backend could not be created";
            return false;
        }
        return true;
    }
};

LibcameraPreview::LibcameraPreview() : impl_(std::make_unique<Impl>()) {}
LibcameraPreview::~LibcameraPreview() { stop(); }

bool LibcameraPreview::start(std::string& error) {
    if (!impl_ || !impl_->ensure(error)) return false;
    return impl_->backend->start(error);
}

void LibcameraPreview::stop() {
    if (impl_ && impl_->backend) impl_->backend->stop();
}

bool LibcameraPreview::running() const {
    return impl_ && impl_->backend && impl_->backend->running();
}

bool LibcameraPreview::still_ready() const {
    return impl_ && impl_->backend && impl_->backend->still_ready();
}

bool LibcameraPreview::capture_sensor_still(SensorStill& out, std::string& error) {
    if (!impl_ || !impl_->backend) {
        error = "camera not started";
        return false;
    }
    return impl_->backend->capture_sensor_still(out, error);
}

bool LibcameraPreview::capture_rgb888(std::vector<uint8_t>& rgb, int& width, int& height, std::string& error) {
    if (!impl_ || !impl_->backend) {
        error = "camera not started";
        return false;
    }
    return impl_->backend->capture_rgb888(rgb, width, height, error);
}

bool LibcameraPreview::copy_frame(std::vector<uint16_t>& rgb565, int& width, int& height) {
    return impl_ && impl_->backend && impl_->backend->copy_frame(rgb565, width, height);
}

} // namespace platform
