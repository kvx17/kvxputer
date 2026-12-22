// kvxputerzero-msgadget — configfs USB mass-storage gadget.
//
// Lets the Cardputer appear to a host PC as one or more removable USB drives,
// backed by disk-image files (incl. bootable ISOs) and/or real block devices
// (the SD card, or the internal storage read-only). It is the mass-storage
// sibling of kvxputerzero-hidgadget and follows the same careful rules:
// configfs is root-only, the App Store forbids setuid in postinst, so this
// helper only elevates when the image already runs it as root.
//
// Verbs:
//   up <lun>...   build the gadget and bind it to the first UDC. Each <lun> is
//                 three arguments:  <kind> <path> <mode>
//                   kind: file | iso | blk
//                   path: image file (file/iso) or /dev node (blk)
//                   mode: ro | rw
//                 Any other gadget bound to that UDC is unbound and remembered
//                 so `down` can restore it. A writable block device that is
//                 mounted locally is unmounted first (remounted by `down`);
//                 if it cannot be unmounted it is exposed read-only instead,
//                 so the host can never corrupt a live filesystem.
//   down          unbind/remove the gadget, restore displaced gadgets, remount.
//   status        print the UDC state.
// Output is one line: "OK <udc> <luns>" / "OK <state>" / "ERR <reason>".
//
// The Cardputer Zero Host/Slave switch must be on Slave for a UDC to appear.

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <pwd.h>
#include <string>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr const char* kConfigfs = "/sys/kernel/config";
constexpr const char* kGadgetRoot = "/sys/kernel/config/usb_gadget";
constexpr const char* kGadget = "/sys/kernel/config/usb_gadget/kvxmassstorage";
constexpr const char* kFunc = "/sys/kernel/config/usb_gadget/kvxmassstorage/functions/mass_storage.0";
constexpr const char* kPrevFile = "/run/kvxputerzero-msgadget.prev";
constexpr const char* kMountsFile = "/run/kvxputerzero-msgadget.mounts";
constexpr int kMaxLuns = 4;

int fail(const std::string& why) {
    std::printf("ERR %s\n", why.c_str());
    return 1;
}

bool write_file(const std::string& path, const void* data, size_t len) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = ::write(fd, data, len);
    const int err = errno;
    ::close(fd);
    errno = err;
    return n == static_cast<ssize_t>(len);
}

bool write_str(const std::string& path, const std::string& s) {
    return write_file(path, s.data(), s.size());
}

std::string read_str(const std::string& path) {
    std::ifstream in(path);
    std::string s;
    std::getline(in, s);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

bool mkdir_p(const std::string& path) {
    if (::mkdir(path.c_str(), 0755) == 0 || errno == EEXIST) return true;
    return false;
}

std::vector<std::string> list_dir(const char* path) {
    std::vector<std::string> out;
    DIR* d = ::opendir(path);
    if (!d) return out;
    while (auto* e = ::readdir(d)) {
        if (e->d_name[0] == '.') continue;
        out.emplace_back(e->d_name);
    }
    ::closedir(d);
    return out;
}

// Run a fixed system tool with a scrubbed environment. Never goes through a
// shell; `name` is looked up only in the fixed system directories below.
int run_tool(const char* name, std::vector<const char*> args) {
    const pid_t pid = ::fork();
    if (pid == 0) {
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(name));
        for (const char* a : args) argv.push_back(const_cast<char*>(a));
        argv.push_back(nullptr);
        char* const envp[] = {const_cast<char*>("PATH=/usr/sbin:/usr/bin:/sbin:/bin"), nullptr};
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
        }
        for (const char* dir : {"/usr/sbin/", "/usr/bin/", "/sbin/", "/bin/"}) {
            const std::string path = std::string(dir) + name;
            ::execve(path.c_str(), argv.data(), envp);
        }
        ::_exit(127);
    }
    if (pid < 0) return -1;
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void modprobe(const char* module) { run_tool("modprobe", {module}); }

bool switch_on_host() {
    for (const auto& name : list_dir("/sys/bus/usb/devices")) {
        if (name.find('-') != std::string::npos && name.find(':') == std::string::npos) return true;
    }
    return false;
}

bool ensure_configfs() {
    if (::access(kGadgetRoot, F_OK) == 0) return true;
    modprobe("libcomposite");
    if (::access(kGadgetRoot, F_OK) == 0) return true;
    ::mount("none", kConfigfs, "configfs", 0, nullptr);
    return ::access(kGadgetRoot, F_OK) == 0;
}

std::string first_udc() {
    auto udcs = list_dir("/sys/class/udc");
    return udcs.empty() ? std::string() : udcs.front();
}

std::string canon(const std::string& p) {
    char buf[PATH_MAX];
    if (::realpath(p.c_str(), buf)) return buf;
    return {};
}

// --- mount bookkeeping --------------------------------------------------------------

struct MountRow {
    std::string source;      // canonical /dev node
    std::string mountpoint;  // where it was mounted
};

// Every /proc/mounts entry whose source device is `dev` or a partition of it
// (mmcblk0 -> mmcblk0p1, sda -> sda1), deepest mountpoint first so nested
// mounts unmount cleanly.
std::vector<MountRow> mounts_under(const std::string& dev) {
    std::vector<MountRow> rows;
    std::ifstream in("/proc/mounts");
    std::string src, mnt, rest;
    while (in >> src >> mnt) {
        std::getline(in, rest);
        if (src.compare(0, 5, "/dev/") != 0) continue;
        const std::string csrc = canon(src);
        if (csrc.empty()) continue;
        // dev itself, or a partition: dev + ["p"] + digits.
        if (csrc != dev) {
            if (csrc.compare(0, dev.size(), dev) != 0) continue;
            const std::string tail = csrc.substr(dev.size());
            size_t i = (!tail.empty() && tail[0] == 'p') ? 1 : 0;
            if (i >= tail.size()) continue;
            bool digits = true;
            for (; i < tail.size(); ++i) digits = digits && (tail[i] >= '0' && tail[i] <= '9');
            if (!digits) continue;
        }
        // Un-escape \040 (space) etc. enough for umount of ordinary paths.
        std::string m;
        for (size_t i = 0; i < mnt.size(); ++i) {
            if (mnt[i] == '\\' && i + 3 < mnt.size()) {
                m += static_cast<char>((mnt[i + 1] - '0') * 64 + (mnt[i + 2] - '0') * 8 + (mnt[i + 3] - '0'));
                i += 3;
            } else {
                m += mnt[i];
            }
        }
        rows.push_back({csrc, m});
    }
    std::sort(rows.begin(), rows.end(),
              [](const MountRow& a, const MountRow& b) { return a.mountpoint.size() > b.mountpoint.size(); });
    return rows;
}

std::string root_device() {
    // Canonical device backing "/", reduced to its whole-disk node.
    std::ifstream in("/proc/mounts");
    std::string src, mnt, rest;
    while (in >> src >> mnt) {
        std::getline(in, rest);
        if (mnt == "/") {
            std::string d = canon(src);
            // mmcblk0p2 -> mmcblk0 ; sda2 -> sda
            auto ppos = d.rfind('p');
            if (d.compare(0, 11, "/dev/mmcblk") == 0 && ppos != std::string::npos) return d.substr(0, ppos);
            while (!d.empty() && d.back() >= '0' && d.back() <= '9') d.pop_back();
            return d;
        }
    }
    return {};
}

// --- gadget lifecycle ---------------------------------------------------------------

void teardown_gadget() {
    if (::access(kGadget, F_OK) != 0) return;
    const std::string g = kGadget;
    write_str(g + "/UDC", "\n");
    ::unlink((g + "/configs/c.1/mass_storage.0").c_str());
    // Extra LUN dirs (lun.0 is auto-created and auto-removed with the function).
    for (int i = kMaxLuns - 1; i >= 1; --i) {
        ::rmdir((std::string(kFunc) + "/lun." + std::to_string(i)).c_str());
    }
    ::rmdir((g + "/configs/c.1/strings/0x409").c_str());
    ::rmdir((g + "/configs/c.1").c_str());
    ::rmdir((g + "/functions/mass_storage.0").c_str());
    ::rmdir((g + "/strings/0x409").c_str());
    ::rmdir(g.c_str());
}

void displace_other_gadgets(const std::string& udc) {
    std::string prev;
    for (const auto& name : list_dir(kGadgetRoot)) {
        if (name == "kvxmassstorage") continue;
        const std::string path = std::string(kGadgetRoot) + "/" + name + "/UDC";
        if (read_str(path) == udc && write_str(path, "\n")) prev += name + "\n";
    }
    if (prev.empty()) return;
    std::ifstream old(kPrevFile);
    std::string line;
    while (std::getline(old, line)) {
        if (!line.empty() && prev.find(line + "\n") == std::string::npos) prev += line + "\n";
    }
    const int fd = ::open(kPrevFile, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd >= 0) {
        (void)!::write(fd, prev.data(), prev.size());
        ::close(fd);
    }
}

void restore_other_gadgets(const std::string& udc) {
    std::ifstream in(kPrevFile);
    std::string name;
    while (std::getline(in, name)) {
        if (name.empty() || name.find('/') != std::string::npos || name == "." || name == "..") continue;
        const std::string path = std::string(kGadgetRoot) + "/" + name + "/UDC";
        if (::access(path.c_str(), W_OK) == 0 && !udc.empty()) write_str(path, udc + "\n");
    }
    ::unlink(kPrevFile);
}

void remember_unmount(const MountRow& r) {
    const int fd = ::open(kMountsFile, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd >= 0) {
        const std::string line = r.source + "\t" + r.mountpoint + "\n";
        (void)!::write(fd, line.data(), line.size());
        ::close(fd);
    }
}

void restore_mounts() {
    std::ifstream in(kMountsFile);
    std::string line;
    std::vector<std::pair<std::string, std::string>> rows;
    while (std::getline(in, line)) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        rows.emplace_back(line.substr(0, tab), line.substr(tab + 1));
    }
    // Remount shallowest first (reverse of unmount order).
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        if (it->first.empty() || it->second.empty()) continue;
        run_tool("mount", {it->first.c_str(), it->second.c_str()});
    }
    ::unlink(kMountsFile);
}

// --- validation ---------------------------------------------------------------------

std::string home_of(uid_t uid) {
    if (struct passwd* pw = ::getpwuid(uid); pw && pw->pw_dir) return pw->pw_dir;
    return {};
}

// The real (non-root) user who launched us. Under sudo getuid() is 0, so the
// caller's identity lives in $SUDO_UID — without it we'd look for images under
// /root and reject every image the app created in the user's own home.
uid_t invoking_uid() {
    if (const char* s = ::getenv("SUDO_UID"); s && *s) {
        char* end = nullptr;
        const unsigned long v = std::strtoul(s, &end, 10);
        if (end && *end == '\0') return static_cast<uid_t>(v);
    }
    return ::getuid();
}

// Image files must be regular files the caller could already read, under a sane
// root (their home, or removable-media mountpoints). This stops `up` from being
// used to hand the host an arbitrary system file.
bool image_path_ok(const std::string& resolved, uid_t uid) {
    if (resolved.empty()) return false;
    struct stat st {};
    if (::stat(resolved.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    static const char* roots[] = {"/media/", "/mnt/", "/run/media/", "/tmp/"};
    for (const char* r : roots) {
        if (resolved.compare(0, std::strlen(r), r) == 0) return true;
    }
    const std::string home = home_of(uid);
    if (!home.empty() && resolved.compare(0, home.size(), home) == 0) return true;
    return false;
}

bool block_path_ok(const std::string& resolved) {
    if (resolved.compare(0, 5, "/dev/") != 0) return false;
    struct stat st {};
    if (::stat(resolved.c_str(), &st) != 0 || !S_ISBLK(st.st_mode)) return false;
    const std::string base = resolved.substr(5);
    return base.compare(0, 6, "mmcblk") == 0 || base.compare(0, 2, "sd") == 0 ||
           base.compare(0, 4, "nvme") == 0;
}

struct Lun {
    std::string kind;  // file | iso | blk
    std::string path;  // canonical
    bool ro{false};
    bool cdrom{false};
};

// Build the mass_storage function LUNs. `luns` already validated. Returns false
// on write failure (caller tears down).
bool configure_luns(const std::vector<Lun>& luns) {
    for (size_t i = 0; i < luns.size(); ++i) {
        const std::string dir = std::string(kFunc) + "/lun." + std::to_string(i);
        if (i > 0 && !mkdir_p(dir)) return false;  // lun.0 exists already
        write_str(dir + "/removable", "1");
        write_str(dir + "/cdrom", luns[i].cdrom ? "1" : "0");
        write_str(dir + "/nofua", "0");
        write_str(dir + "/ro", luns[i].ro ? "1" : "0");
        // `file` binds the backing store; set it last.
        if (!write_str(dir + "/file", luns[i].path)) return false;
    }
    return true;
}

int cmd_up(uid_t /*ruid*/, const std::vector<std::string>& specs) {
    // Parse <kind> <path> <mode> triples.
    if (specs.empty() || specs.size() % 3 != 0) return fail("usage: up (file|iso|blk <path> ro|rw)...");
    const uid_t owner = invoking_uid();  // the invoking (non-root) user, via $SUDO_UID under sudo
    std::vector<Lun> luns;
    std::vector<MountRow> to_unmount;
    const std::string rootdev = root_device();

    for (size_t i = 0; i + 2 < specs.size(); i += 3) {
        const std::string kind = specs[i];
        const std::string raw = specs[i + 1];
        const bool want_rw = specs[i + 2] == "rw";
        if (raw.find('\n') != std::string::npos) return fail("bad path");
        const std::string path = canon(raw);
        if (path.empty()) return fail("not found: " + raw);
        if (luns.size() >= kMaxLuns) return fail("too many LUNs");

        Lun lun;
        lun.path = path;
        if (kind == "file" || kind == "iso") {
            if (!image_path_ok(path, owner)) return fail("image not allowed: " + raw);
            lun.kind = kind;
            lun.cdrom = (kind == "iso");
            lun.ro = lun.cdrom || !want_rw;  // ISOs are always read-only media
        } else if (kind == "blk") {
            if (!block_path_ok(path)) return fail("not a shareable block device: " + raw);
            lun.kind = kind;
            // Never let the host write a live/mounted filesystem. Unmount for rw;
            // if that fails (e.g. it carries "/"), fall back to read-only.
            auto mounts = mounts_under(path);
            const bool is_root = !rootdev.empty() && path.compare(0, rootdev.size(), rootdev) == 0;
            if (want_rw && !is_root) {
                bool all = true;
                for (const auto& m : mounts) {
                    if (::umount2(m.mountpoint.c_str(), 0) == 0) {
                        remember_unmount(m);
                    } else {
                        all = false;
                    }
                }
                lun.ro = !all;  // any stuck mount -> share read-only
            } else {
                lun.ro = true;  // mounted & we won't unmount, or it is the rootfs
            }
        } else {
            return fail("bad kind: " + kind);
        }
        luns.push_back(std::move(lun));
    }
    if (luns.empty()) return fail("no LUNs");

    if (!ensure_configfs()) {
        restore_mounts();
        return fail("configfs/libcomposite unavailable");
    }
    std::string udc = first_udc();
    if (udc.empty()) {
        modprobe("dwc2");
        for (int i = 0; i < 20 && udc.empty(); ++i) {
            ::usleep(50 * 1000);
            udc = first_udc();
        }
    }
    if (udc.empty()) {
        restore_mounts();
        if (switch_on_host()) return fail("SWITCH_HOST");
        return fail("no USB device controller on this image");
    }

    teardown_gadget();
    displace_other_gadgets(udc);

    const std::string g = kGadget;
    auto bail = [&](const std::string& why) {
        teardown_gadget();
        restore_other_gadgets(udc);
        restore_mounts();
        return fail(why);
    };
    if (!mkdir_p(g)) return bail(std::string("mkdir gadget: ") + std::strerror(errno));
    bool ok = true;
    ok &= write_str(g + "/idVendor", "0x1209");   // pid.codes
    ok &= write_str(g + "/idProduct", "0x0010");  // mass storage (HID uses 0x0001)
    ok &= write_str(g + "/bcdDevice", "0x0100");
    ok &= write_str(g + "/bcdUSB", "0x0200");
    ok &= mkdir_p(g + "/strings/0x409");
    ok &= write_str(g + "/strings/0x409/manufacturer", "kvxputer");
    ok &= write_str(g + "/strings/0x409/product", "Mass Storage");
    ok &= write_str(g + "/strings/0x409/serialnumber", "1");
    ok &= mkdir_p(g + "/configs/c.1");
    ok &= mkdir_p(g + "/configs/c.1/strings/0x409");
    ok &= write_str(g + "/configs/c.1/strings/0x409/configuration", "Mass Storage");
    ok &= write_str(g + "/configs/c.1/MaxPower", "250");
    ok &= mkdir_p(g + "/functions/mass_storage.0");
    if (!ok) return bail(std::string("configure gadget: ") + std::strerror(errno));
    if (!configure_luns(luns)) return bail(std::string("configure LUN: ") + std::strerror(errno));
    if (::symlink((g + "/functions/mass_storage.0").c_str(), (g + "/configs/c.1/mass_storage.0").c_str()) != 0 &&
        errno != EEXIST) {
        return bail(std::string("link function: ") + std::strerror(errno));
    }
    if (!write_str(g + "/UDC", udc + "\n")) return bail(std::string("bind ") + udc + ": " + std::strerror(errno));

    std::printf("OK %s %zu\n", udc.c_str(), luns.size());
    return 0;
}

int cmd_down() {
    std::string udc = ::access(kGadget, F_OK) == 0 ? read_str(std::string(kGadget) + "/UDC") : "";
    if (udc.empty()) udc = first_udc();
    teardown_gadget();
    restore_other_gadgets(udc);
    restore_mounts();
    std::printf("OK down\n");
    return 0;
}

int cmd_status() {
    const std::string udc = first_udc();
    if (udc.empty()) return fail("no UDC");
    const std::string state = read_str("/sys/class/udc/" + udc + "/state");
    const bool up = ::access(kGadget, F_OK) == 0;
    std::printf("OK %s %s %s\n", udc.c_str(), state.empty() ? "unknown" : state.c_str(), up ? "bound" : "idle");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) return fail("usage: kvxputerzero-msgadget up|down|status");
    const std::string verb = argv[1];
    const uid_t ruid = ::getuid();
    if (verb == "status") return cmd_status();

    if (::geteuid() != 0) return fail("Reinstall kvxputerzero: its USB helper lost its permissions");
    if (::setresgid(0, 0, 0) != 0 || ::setresuid(0, 0, 0) != 0) return fail("cannot become root");
    ::umask(022);
    if (verb == "up") {
        std::vector<std::string> specs;
        for (int i = 2; i < argc; ++i) specs.emplace_back(argv[i]);
        return cmd_up(ruid, specs);
    }
    if (verb == "down") return cmd_down();
    return fail("unknown verb");
}
