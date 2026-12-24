#include "mass_storage.h"

#include "i18n.h"

#include "elevate.h"
#include "shell_util.h"
#include "user_paths.h"

#include <sys/stat.h>
#include <sys/sysmacros.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unistd.h>

namespace platform::massstorage {
namespace fs = std::filesystem;
namespace {

// Remembered across polls so the UI can read link state from /sys directly
// (world-readable) without spawning the helper under sudo every tick.
std::string g_udc;
bool g_bound = false;

std::string read_line(const std::string& path) {
    std::ifstream in(path);
    std::string s;
    std::getline(in, s);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

std::string human_size(uint64_t bytes) {
    char buf[32];
    const double b = static_cast<double>(bytes);
    if (b >= 1024.0 * 1024 * 1024) std::snprintf(buf, sizeof(buf), "%.1f GB", b / (1024.0 * 1024 * 1024));
    else if (b >= 1024.0 * 1024) std::snprintf(buf, sizeof(buf), "%.0f MB", b / (1024.0 * 1024));
    else if (b >= 1024.0) std::snprintf(buf, sizeof(buf), "%.0f KB", b / 1024.0);
    else std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    return buf;
}

std::string first_udc() {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/sys/class/udc", ec)) {
        return e.path().filename().string();
    }
    return {};
}

std::string quote(const std::string& s) {
    std::string q = "'";
    for (char c : s) {
        if (c == '\'') q += "'\\''";
        else q += c;
    }
    q += "'";
    return q;
}

std::string find_helper() {
    const char* candidates[] = {
        "/usr/lib/kvxputerzero/kvxputerzero-msgadget",
        "/usr/libexec/kvxputerzero/kvxputerzero-msgadget",
        "/usr/bin/kvxputerzero-msgadget",
    };
    for (const char* c : candidates) {
        if (::access(c, X_OK) == 0) return c;
    }
    std::error_code ec;
    const auto self = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) {
        const auto sibling = self.parent_path() / "kvxputerzero-msgadget";
        if (::access(sibling.c_str(), X_OK) == 0) return sibling.string();
    }
    return {};
}

// Run the helper, capturing its single status line. Elevates like run_hidgadget.
bool run_helper(const std::vector<std::string>& args, std::string& output, std::string& error) {
    output.clear();
    error.clear();
    const std::string helper = find_helper();
    if (helper.empty()) {
        error = "kvxputerzero-msgadget missing (reinstall the package)";
        return false;
    }
    struct stat st {};
    const bool setuid = ::stat(helper.c_str(), &st) == 0 && (st.st_mode & S_ISUID);
    if (::geteuid() == 0 || setuid) {
        std::string cmd = quote(helper);
        for (const auto& a : args) cmd += " " + quote(a);
        cmd += " 2>&1";
        platform::run_shell(cmd, output);
        return true;
    }
    std::vector<std::string> argv;
    argv.push_back(helper);
    for (const auto& a : args) argv.push_back(a);
    return platform::sudo_exec(argv, output, error);
}

bool parse_ok(const std::string& out, std::string& err, std::string* udc = nullptr) {
    std::istringstream ss(out);
    std::string tag;
    ss >> tag;
    if (tag == "OK") {
        if (udc) ss >> *udc;
        return true;
    }
    const auto sp = out.find(' ');
    err = sp == std::string::npos ? "mass storage gadget failed" : out.substr(sp + 1);
    while (!err.empty() && (err.back() == '\n' || err.back() == '\r')) err.pop_back();
    if (err == "SWITCH_HOST") err = "Slide the USB switch (left side) to Slave";
    return false;
}

const char* kind_arg(Kind k) {
    switch (k) {
    case Kind::Iso: return "iso";
    case Kind::Block: return "blk";
    case Kind::Image:
    default: return "file";
    }
}

#if !KVX_DESKTOP_BUILD
// Whole-disk /sys name backing "/", e.g. "mmcblk0" (from an mmcblk0p2 partition).
// Uses the device id of "/" and /sys/dev/block so it works through /dev/root
// symlinks and label-based fstab entries, not just literal /proc/mounts paths.
std::string root_disk_name() {
    struct stat st {};
    if (::stat("/", &st) != 0 || st.st_dev == 0) return {};
    char link[64];
    std::snprintf(link, sizeof(link), "/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
    std::error_code ec;
    const auto real = fs::canonical(link, ec);  // .../block/mmcblk0/mmcblk0p2
    if (ec) return {};
    std::string prev, disk;
    for (const auto& part : real) {
        if (prev == "block") disk = part.string();  // first component after "block"
        prev = part.string();
    }
    return disk;
}

// Mount point of a /dev node (or any of its partitions), empty if not mounted.
std::string mount_note(const std::string& dev) {
    std::ifstream in("/proc/mounts");
    std::string src, mnt, rest;
    while (in >> src >> mnt) {
        std::getline(in, rest);
        if (src.compare(0, dev.size(), dev) == 0) return mnt;
    }
    return {};
}

void discover_block(std::vector<Backing>& out) {
    const std::string root_name = root_disk_name();  // e.g. "mmcblk0", or empty
    std::error_code ec;
    std::vector<Backing> sd;
    for (const auto& e : fs::directory_iterator("/sys/block", ec)) {
        const std::string dev = e.path().filename().string();
        const bool known = dev.compare(0, 6, "mmcblk") == 0 || dev.compare(0, 2, "sd") == 0 ||
                           dev.compare(0, 4, "nvme") == 0;
        if (!known) continue;
        // eMMC exposes hardware boot/RPMB areas as mmcblkXboot0 / mmcblkXrpmb. They
        // are not real drives (boot areas are force-read-only, RPMB is auth-only) and
        // show up as a bogus extra "disk" that errors the moment a host touches it.
        if (dev.find("boot") != std::string::npos || dev.find("rpmb") != std::string::npos) continue;
        const std::string node = "/dev/" + dev;
        const uint64_t blocks = std::strtoull(read_line(e.path().string() + "/size").c_str(), nullptr, 10);
        const uint64_t bytes = blocks * 512ULL;
        if (bytes == 0) continue;  // empty SD slot
        const bool removable = read_line(e.path().string() + "/removable") == "1";
        const std::string mnt = mount_note(node);
        const bool is_root = !root_name.empty() && dev == root_name;

        // The disk that carries the running root filesystem is never shareable:
        // a live journaling fs can't be read-only mounted by a host (Windows/macOS
        // can't read ext4 at all), so it only ever produces a "cannot mount" error
        // on the PC. Leave it out of the list entirely. Share files via the SD card
        // or a disk image (which you can also populate from internal storage).
        if (is_root) continue;

        Backing b;
        b.kind = Kind::Block;
        b.path = node;
        b.size_bytes = bytes;
        b.label = removable ? N_("SD card") : node;
        b.read_only = false;
        b.detail = human_size(bytes) + " · " + (mnt.empty() ? N_("not mounted") : N_("unmounts while shared"));
        sd.push_back(std::move(b));
    }
    for (auto& b : sd) out.push_back(std::move(b));
}
#endif

bool has_image_ext(const std::string& name, bool& is_iso) {
    auto dot = name.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = name.substr(dot + 1);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    is_iso = (ext == "iso");
    return ext == "img" || ext == "bin" || ext == "iso" || ext == "vhd" || ext == "dd" || ext == "raw";
}

void scan_images(const std::string& dir, std::vector<Backing>& out) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        const std::string name = e.path().filename().string();
        bool is_iso = false;
        if (!has_image_ext(name, is_iso)) continue;
        Backing b;
        b.kind = is_iso ? Kind::Iso : Kind::Image;
        b.path = e.path().string();
        b.size_bytes = static_cast<uint64_t>(e.file_size(ec));
        b.read_only = is_iso;
        b.label = std::string(is_iso ? "ISO: " : "Image: ") + name;
        b.detail = human_size(b.size_bytes) + " · " + (is_iso ? N_("bootable/CD-ROM") : N_("read/write"));
        out.push_back(std::move(b));
    }
}

} // namespace

const char* link_state_label(LinkState s) {
    switch (s) {
    case LinkState::Down: return N_("Stopped");
    case LinkState::Waiting: return N_("Waiting for host");
    case LinkState::Handshake: return N_("Linking");
    case LinkState::Ready: return N_("Mounted on host");
    }
    return "?";
}

std::string images_dir() {
    // User-created disk images are artifacts -> ~/kvxputer/mass-storage.
    const std::string dir = tools::data_dir("mass-storage");
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

std::vector<Backing> discover() {
    std::vector<Backing> out;
#if !KVX_DESKTOP_BUILD
    discover_block(out);
#endif
    scan_images(images_dir(), out);
    // Images sitting on removable media the user already mounted.
    std::error_code ec;
    for (const char* root : {"/run/media", "/media"}) {
        if (!fs::is_directory(root, ec)) continue;
        for (const auto& user : fs::directory_iterator(root, ec)) {
            if (!user.is_directory(ec)) continue;
            for (const auto& vol : fs::directory_iterator(user.path(), ec)) {
                if (vol.is_directory(ec)) scan_images(vol.path().string(), out);
            }
        }
    }
    return out;
}

bool create_image(const std::string& name, uint64_t size_mb, bool format_fat, std::string& path_out,
                  std::string& error) {
    std::string safe;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.') safe += c;
    }
    while (!safe.empty() && safe.front() == '.') safe.erase(safe.begin());
    if (safe.empty()) {
        error = "bad image name";
        return false;
    }
    bool is_iso = false;
    if (!has_image_ext(safe, is_iso)) safe += ".img";
    if (size_mb == 0 || size_mb > 32768) {
        error = "size must be 1-32768 MB";
        return false;
    }
    const std::string path = (fs::path(images_dir()) / safe).string();
    std::error_code ec;
    if (fs::exists(path, ec)) {
        error = "already exists: " + safe;
        return false;
    }
    // Sparse allocation: a hole, not 'size_mb' of writes.
    {
        std::ofstream out(path, std::ios::binary);
        if (!out) {
            error = "cannot create " + safe;
            return false;
        }
    }
    if (::truncate(path.c_str(), static_cast<off_t>(size_mb) * 1024 * 1024) != 0) {
        error = "cannot size image";
        fs::remove(path, ec);
        return false;
    }
    if (format_fat) {
        std::string out;
        const int rc = platform::run_shell("mkfs.vfat -n KVXDRIVE " + quote(path) + " 2>&1", out);
        if (rc != 0) {
            // Leave the raw image; the host can still format it. Report softly.
            error = "image created, but mkfs.vfat failed (format it on the host)";
            path_out = path;
            return true;
        }
    }
    path_out = path;
    return true;
}

bool delete_image(const std::string& path, std::string& error) {
    std::error_code ec;
    if (path.empty() || !fs::is_regular_file(path, ec)) {
        error = "not a deletable image";
        return false;
    }
    // Guard against ever removing a /dev node or directory.
    if (path.compare(0, 5, "/dev/") == 0) {
        error = "refusing to delete a device";
        return false;
    }
    if (!fs::remove(path, ec) || ec) {
        error = ec ? ec.message() : "could not delete file";
        return false;
    }
    return true;
}

bool copy_into_image(const std::string& image_path, const std::string& src_path, std::string& error) {
    std::error_code ec;
    if (!fs::is_regular_file(image_path, ec)) {
        error = "image not found";
        return false;
    }
    bool is_iso = false;
    if (has_image_ext(fs::path(image_path).filename().string(), is_iso) && is_iso) {
        error = "can't add files to a read-only ISO";
        return false;
    }
    if (!fs::exists(src_path, ec)) {
        error = "source not found";
        return false;
    }
    const bool is_dir = fs::is_directory(src_path, ec);
    // mcopy writes into the FAT image with no mount and no root. -s recurses into
    // directories, -n overwrites silently, -o avoids any interactive prompt.
    std::string cmd = "mcopy -i " + quote(image_path) + (is_dir ? " -s" : "") + " -n -o " +
                      quote(src_path) + " ::/ 2>&1";
    std::string out;
    const int rc = platform::run_shell(cmd, out);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    if (rc != 0) {
        if (out.find("not found") != std::string::npos && out.find("mcopy") != std::string::npos)
            error = "mtools not installed";
        else if (out.empty())
            error = "copy failed (image full or not FAT?)";
        else
            error = out;
        return false;
    }
    return true;
}

bool start(const std::vector<Backing>& luns, std::string& error) {
    if (luns.empty()) {
        error = "nothing selected to share";
        return false;
    }
    std::vector<std::string> args;
    args.push_back("up");
    for (const auto& b : luns) {
        args.push_back(kind_arg(b.kind));
        args.push_back(b.path);
        args.push_back(b.read_only ? "ro" : "rw");
    }
    std::string out, run_err;
    if (!run_helper(args, out, run_err)) {
        error = run_err.empty() ? "USB gadget failed" : run_err;
        return false;
    }
    std::string udc;
    if (!parse_ok(out, error, &udc)) return false;
    g_udc = udc;
    g_bound = true;
    return true;
}

bool stop(std::string& error) {
    std::string out, run_err;
    const bool ok = run_helper({"down"}, out, run_err);
    g_bound = false;
    g_udc.clear();
    if (!ok) {
        error = run_err.empty() ? "stop failed" : run_err;
        return false;
    }
    std::string ignore;
    return parse_ok(out, error.empty() ? ignore : error);
}

Status status() {
    Status s;
    s.bound = g_bound;
    s.udc = g_udc.empty() ? first_udc() : g_udc;
    if (!s.bound || s.udc.empty()) {
        s.state = LinkState::Down;
        return s;
    }
    const std::string st = read_line("/sys/class/udc/" + s.udc + "/state");
    if (st == "configured") s.state = LinkState::Ready;
    else if (st == "addressed" || st == "default") s.state = LinkState::Handshake;
    else s.state = LinkState::Waiting;
    return s;
}

bool usb_switch_on_host() {
#if KVX_DESKTOP_BUILD
    return false;
#else
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/sys/bus/usb/devices", ec)) {
        const std::string name = e.path().filename().string();
        if (name.find('-') != std::string::npos && name.find(':') == std::string::npos) return true;
    }
    return false;
#endif
}

} // namespace platform::massstorage
