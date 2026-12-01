#pragma once

#include <cstdint>
#include <string>
#include <vector>

// USB mass-storage gadget control + backing-store discovery. The privileged work
// (configfs, (un)mounting) is done by kvxputerzero-msgadget; everything here is
// unprivileged (reads /proc, /sys, and the user's own files) except start()/stop(),
// which launch the helper via sudo, mirroring platform::hid.
namespace platform::massstorage {

enum class Kind {
    Image,  // regular file, read/write (a FAT/exFAT disk image)
    Iso,    // regular file, read-only, exposed as CD-ROM (bootable ISO)
    Block,  // a real block device (SD card, internal storage)
};

struct Backing {
    Kind kind{Kind::Image};
    std::string path;    // image file path, or /dev node
    std::string label;   // short name for the menu
    std::string detail;  // size / mount note
    bool read_only{false};
    uint64_t size_bytes{0};
};

enum class LinkState { Down, Waiting, Handshake, Ready };

struct Status {
    bool bound{false};
    LinkState state{LinkState::Down};
    std::string udc;
};

const char* link_state_label(LinkState s);

// Candidate things the user can expose: disk images (config dir + removable
// media), the SD card, and internal storage (read-only). Never includes a
// device that cannot be shared.
std::vector<Backing> discover();

// Where new disk images live (config dir / mass_storage), created on demand.
std::string images_dir();

// Create a zeroed image file of `size_mb` and, when `format_fat`, lay down a
// FAT filesystem on it (needs mkfs.vfat; best-effort). Unprivileged.
bool create_image(const std::string& name, uint64_t size_mb, bool format_fat, std::string& path_out,
                  std::string& error);

// Delete a disk-image / ISO file the user owns (a regular file, never a block
// device). Unprivileged. Used by the menu's Backspace-to-delete flow.
bool delete_image(const std::string& path, std::string& error);

// Copy a file or a whole folder from local storage into a FAT disk image, so its
// contents show up on the host when the image is shared. Uses mtools (mcopy), so
// it needs no mount and no root. `image_path` must be a FAT image (e.g. one made
// by create_image); `src_path` is any readable file or directory.
bool copy_into_image(const std::string& image_path, const std::string& src_path, std::string& error);

// Bring the gadget up exposing `luns` (one or more). Prompts nothing; the caller
// ensures root is available (platform::root_session_ready()).
bool start(const std::vector<Backing>& luns, std::string& error);
bool stop(std::string& error);
Status status();

// True on this build if the USB switch is on Host (so no UDC can appear).
bool usb_switch_on_host();

} // namespace platform::massstorage
