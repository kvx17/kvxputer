#pragma once

#include "mass_storage.h"  // reuse LinkState / Status / link_state_label / usb_switch_on_host

#include <string>

// USB floppy gadget control. Backed by kvxputerzero-floppy (FunctionFS, UFI), which
// daemonizes on `up` and serves until `down`. Launched via sudo like the other
// gadget helpers; start() needs root available (platform::root_session_ready()).
namespace platform::floppy {

enum class Geom { F1440, F720 };

// Exact backing-image sizes a floppy image must match.
constexpr unsigned long long kBytes1440 = 1474560ULL;  // 1.44M
constexpr unsigned long long kBytes720 = 737280ULL;    // 720K

// Bring the floppy gadget up serving `img` (must already be the exact size for
// `geom`). Read-only exposes it write-protected.
bool start(const std::string& img, bool read_only, Geom geom, std::string& error);
bool stop(std::string& error);
massstorage::Status status();  // bound = our daemon is serving

// Where created floppy images live (~/kvxputer/floppy).
std::string images_dir();

// Create a blank, exact-size FAT12 floppy image (unprivileged). `name` gets ".img"
// if it has no image extension.
bool create_image(const std::string& name, Geom geom, std::string& path_out, std::string& error);

}  // namespace platform::floppy
