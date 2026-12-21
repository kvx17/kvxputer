// kvxputerzero-floppy — userspace USB floppy drive via FunctionFS.
//
// The kernel's configfs mass_storage function only speaks SCSI transparent
// (subclass 0x06), so a host sees it as a disk/CD-ROM, never a floppy. A real
// USB floppy is Mass Storage class 0x08 with subclass 0x04 (UFI). We get that by
// building a FunctionFS gadget whose interface descriptor says UFI and serving the
// SFF-8070i command set from userspace (Bulk-Only Transport). Command decoding
// lives in floppy_ufi.cpp so it can be unit-tested without a UDC.
//
// Unlike kvxputerzero-msgadget (fire-and-forget: the kernel then serves I/O), this
// helper must stay alive to answer every USB transfer, so `up` daemonizes after
// printing its OK line and the serve loop runs in the detached child.
//
// Verbs:
//   up <img> <ro|rw> <1440|720>   build the gadget, bind the UDC, daemonize, serve.
//   down                          signal the daemon, unbind/unmount/remove, restore.
//   status                        print the UDC state.
// Output is one line: "OK <udc>" / "OK <state>" / "OK down" / "ERR <reason>".
//
// shortcut: Bulk-Only Transport only (not CBI). Upgrade to CBI if a target BIOS
// rejects Bulk-Only UFI floppies.
//
// Some configfs/UDC plumbing mirrors msgadget_main.cpp; the two are standalone
// binaries, so a tiny shared lib would be more churn than the duplication.

#include "floppy_ufi.h"

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <string>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include <linux/usb/ch9.h>
#include <linux/usb/functionfs.h>

namespace {

constexpr const char* kConfigfs = "/sys/kernel/config";
constexpr const char* kGadgetRoot = "/sys/kernel/config/usb_gadget";
constexpr const char* kGadget = "/sys/kernel/config/usb_gadget/kvxfloppy";
constexpr const char* kFfsName = "floppy";  // functions/ffs.floppy + mount source name
constexpr const char* kFfsMount = "/run/kvxputerzero-floppy.ffs";
constexpr const char* kPidFile = "/run/kvxputerzero-floppy.pid";
constexpr const char* kPrevFile = "/run/kvxputerzero-floppy.prev";

volatile sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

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
bool write_str(const std::string& path, const std::string& s) { return write_file(path, s.data(), s.size()); }

std::string read_str(const std::string& path) {
    std::ifstream in(path);
    std::string s;
    std::getline(in, s);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

bool mkdir_p(const std::string& path) { return ::mkdir(path.c_str(), 0755) == 0 || errno == EEXIST; }

std::vector<std::string> list_dir(const char* path) {
    std::vector<std::string> out;
    if (DIR* d = ::opendir(path)) {
        while (auto* e = ::readdir(d))
            if (e->d_name[0] != '.') out.emplace_back(e->d_name);
        ::closedir(d);
    }
    return out;
}

void modprobe(const char* module) {
    if (::fork() == 0) {
        char* const argv[] = {const_cast<char*>("modprobe"), const_cast<char*>(module), nullptr};
        char* const envp[] = {const_cast<char*>("PATH=/usr/sbin:/usr/bin:/sbin:/bin"), nullptr};
        const int n = ::open("/dev/null", O_RDWR);
        if (n >= 0) { ::dup2(n, 1); ::dup2(n, 2); }
        for (const char* dir : {"/usr/sbin/", "/sbin/", "/usr/bin/", "/bin/"})
            ::execve((std::string(dir) + "modprobe").c_str(), argv, envp);
        ::_exit(127);
    }
    int st = 0;
    ::wait(&st);
}

bool switch_on_host() {
    for (const auto& name : list_dir("/sys/bus/usb/devices"))
        if (name.find('-') != std::string::npos && name.find(':') == std::string::npos) return true;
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

// --- displaced-gadget bookkeeping (share the single UDC with msgadget etc.) ---

void displace_other_gadgets(const std::string& udc) {
    std::string prev;
    for (const auto& name : list_dir(kGadgetRoot)) {
        if (name == "kvxfloppy") continue;
        const std::string path = std::string(kGadgetRoot) + "/" + name + "/UDC";
        if (read_str(path) == udc && write_str(path, "\n")) prev += name + "\n";
    }
    if (prev.empty()) return;
    const int fd = ::open(kPrevFile, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd >= 0) { (void)!::write(fd, prev.data(), prev.size()); ::close(fd); }
}

void restore_other_gadgets(const std::string& udc) {
    std::ifstream in(kPrevFile);
    std::string name;
    while (std::getline(in, name)) {
        if (name.empty() || name.find('/') != std::string::npos) continue;
        const std::string path = std::string(kGadgetRoot) + "/" + name + "/UDC";
        if (!udc.empty() && ::access(path.c_str(), W_OK) == 0) write_str(path, udc + "\n");
    }
    ::unlink(kPrevFile);
}

// --- gadget lifecycle ---

void teardown_gadget() {
    const std::string g = kGadget;
    if (::access(kGadget, F_OK) == 0) {
        write_str(g + "/UDC", "\n");  // unbind first
        ::unlink((g + "/configs/c.1/ffs." + kFfsName).c_str());
    }
    ::umount(kFfsMount);            // after unbind: releases the ffs instance
    ::rmdir(kFfsMount);
    if (::access(kGadget, F_OK) == 0) {
        ::rmdir((g + "/functions/ffs." + kFfsName).c_str());
        ::rmdir((g + "/configs/c.1/strings/0x409").c_str());
        ::rmdir((g + "/configs/c.1").c_str());
        ::rmdir((g + "/strings/0x409").c_str());
        ::rmdir(g.c_str());
    }
}

// FunctionFS v2 descriptor + string blocks for a Bulk-Only UFI floppy interface.
#pragma pack(push, 1)
struct IntfDesc {
    uint8_t bLength, bDescriptorType, bInterfaceNumber, bAlternateSetting, bNumEndpoints,
        bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, iInterface;
};
struct EpDesc {
    uint8_t bLength, bDescriptorType, bEndpointAddress, bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t bInterval;
};
struct FuncDesc {
    IntfDesc intf;
    EpDesc in, out;
};
struct DescsBlock {
    uint32_t magic, length, flags, fs_count, hs_count;
    FuncDesc fs, hs;
};
struct StringsBlock {
    uint32_t magic, length, str_count, lang_count;
    uint16_t lang;
    char str[11];  // "KVX Floppy\0"
};
#pragma pack(pop)

FuncDesc make_func(uint16_t maxpkt) {
    FuncDesc f{};
    f.intf = {9, USB_DT_INTERFACE, 0, 0, 2, USB_CLASS_MASS_STORAGE, 0x04 /*UFI*/, 0x50 /*BBB*/, 1};
    f.in = {7, USB_DT_ENDPOINT, 0x81, USB_ENDPOINT_XFER_BULK, maxpkt, 0};
    f.out = {7, USB_DT_ENDPOINT, 0x02, USB_ENDPOINT_XFER_BULK, maxpkt, 0};
    return f;
}

bool write_ffs_descriptors(int ep0) {
    DescsBlock d{};
    d.magic = FUNCTIONFS_DESCRIPTORS_MAGIC_V2;
    d.flags = FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC;
    d.fs_count = 3;
    d.hs_count = 3;
    d.fs = make_func(64);
    d.hs = make_func(512);
    d.length = sizeof(d);
    if (::write(ep0, &d, sizeof(d)) != static_cast<ssize_t>(sizeof(d))) return false;

    StringsBlock s{};
    s.magic = FUNCTIONFS_STRINGS_MAGIC;
    s.str_count = 1;
    s.lang_count = 1;
    s.lang = 0x0409;
    std::memcpy(s.str, "KVX Floppy", 10);
    s.length = sizeof(s);
    return ::write(ep0, &s, sizeof(s)) == static_cast<ssize_t>(sizeof(s));
}

// --- bulk transfer helpers ---

bool write_all(int fd, const void* buf, size_t len) {
    const auto* p = static_cast<const uint8_t*>(buf);
    while (len) {
        const ssize_t n = ::write(fd, p, len);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool read_all(int fd, void* buf, size_t len) {
    auto* p = static_cast<uint8_t*>(buf);
    while (len) {
        const ssize_t n = ::read(fd, p, len);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        if (n == 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// One Command/Data/Status cycle. Returns false only on an endpoint error (caller
// re-syncs by stalling / waiting for the next enable).
bool serve_one(int ep_in, int ep_out, floppy::Media& media, floppy::Sense& sense) {
    uint8_t cbw[31];
    if (!read_all(ep_out, cbw, sizeof(cbw))) return false;
    if (le32(cbw) != 0x43425355u) return true;  // bad signature: ignore this packet
    const uint32_t tag = le32(cbw + 4);
    const uint32_t dlen = le32(cbw + 8);
    const uint8_t cblen = cbw[14] & 0x1F;

    floppy::Result r = floppy::handle_command(media, sense, cbw + 15, cblen);
    uint8_t status = r.status;
    uint32_t residue = dlen;

    if (r.dir == floppy::Dir::In && status == 0) {
        const size_t send = r.in.size() < dlen ? r.in.size() : dlen;
        if (send && !write_all(ep_in, r.in.data(), send)) return false;
        residue = dlen - static_cast<uint32_t>(send);
    } else if (r.dir == floppy::Dir::Out && status == 0 && dlen) {
        std::vector<uint8_t> buf(dlen);
        if (!read_all(ep_out, buf.data(), dlen)) return false;
        const uint32_t w = r.out_len < dlen ? r.out_len : dlen;
        if (::pwrite(media.fd, buf.data(), w, off_t(r.out_lba * media.block_size)) != ssize_t(w)) {
            status = 1;
            floppy::Sense& s = sense;
            s.key = 0x03; s.asc = 0x0C; s.ascq = 0x00;  // medium error, write fault
        }
        residue = dlen - w;
    }

    uint8_t csw[13];
    csw[0] = 'U'; csw[1] = 'S'; csw[2] = 'B'; csw[3] = 'S';
    std::memcpy(csw + 4, &tag, 4);
    csw[8] = uint8_t(residue); csw[9] = uint8_t(residue >> 8);
    csw[10] = uint8_t(residue >> 16); csw[11] = uint8_t(residue >> 24);
    csw[12] = status;
    return write_all(ep_in, csw, sizeof(csw));
}

// Answer the two Bulk-Only class control requests delivered on ep0.
void handle_setup(int ep0, const struct usb_ctrlrequest& req) {
    const bool in = (req.bRequestType & USB_DIR_IN) != 0;
    if (req.bRequest == 0xFE && in) {  // Get Max LUN -> single LUN (0)
        uint8_t lun = 0;
        (void)!::write(ep0, &lun, 1);
        return;
    }
    // Bulk-Only Reset (0xFF) and anything else with no data: ack with a zero read/write.
    uint8_t dummy = 0;
    if (in) (void)!::write(ep0, &dummy, 0);
    else (void)!::read(ep0, &dummy, 0);
}

void serve_loop(int ep0, const std::string& mount, floppy::Media& media) {
    floppy::Sense sense;
    int ep_in = -1, ep_out = -1;
    bool enabled = false;
    while (!g_stop) {
        struct pollfd pfds[2];
        pfds[0] = {ep0, POLLIN, 0};
        int n = 1;
        if (enabled && ep_out >= 0) { pfds[1] = {ep_out, POLLIN, 0}; n = 2; }
        const int rc = ::poll(pfds, n, 500);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (pfds[0].revents & POLLIN) {
            struct usb_functionfs_event ev[8];
            const ssize_t got = ::read(ep0, ev, sizeof(ev));
            for (ssize_t i = 0; got > 0 && i < got / static_cast<ssize_t>(sizeof(ev[0])); ++i) {
                switch (ev[i].type) {
                case FUNCTIONFS_ENABLE:
                    if (ep_in < 0) ep_in = ::open((mount + "/ep1").c_str(), O_RDWR);
                    if (ep_out < 0) ep_out = ::open((mount + "/ep2").c_str(), O_RDWR);
                    enabled = (ep_in >= 0 && ep_out >= 0);
                    break;
                case FUNCTIONFS_DISABLE:
                    enabled = false;
                    break;
                case FUNCTIONFS_SETUP:
                    handle_setup(ep0, ev[i].u.setup);
                    break;
                case FUNCTIONFS_UNBIND:
                    g_stop = 1;
                    break;
                default:
                    break;
                }
            }
        }
        if (enabled && n == 2 && (pfds[1].revents & POLLIN)) {
            if (!serve_one(ep_in, ep_out, media, sense)) enabled = false;  // wait for re-enable
        }
    }
    if (ep_in >= 0) ::close(ep_in);
    if (ep_out >= 0) ::close(ep_out);
}

// --- up ---

int cmd_up(const std::string& img, bool ro, floppy::Geometry geo) {
    struct stat st {};
    if (::stat(img.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return fail("image not found");
    const uint64_t want = floppy::geometry_blocks(geo) * 512;
    if (static_cast<uint64_t>(st.st_size) != want)
        return fail("image must be exactly " + std::to_string(want) + " bytes");

    const int img_fd = ::open(img.c_str(), ro ? O_RDONLY : O_RDWR);
    if (img_fd < 0) return fail(std::string("open image: ") + std::strerror(errno));

    if (!ensure_configfs()) return fail("configfs/libcomposite unavailable");
    std::string udc = first_udc();
    if (udc.empty()) {
        modprobe("dwc2");
        for (int i = 0; i < 20 && udc.empty(); ++i) { ::usleep(50 * 1000); udc = first_udc(); }
    }
    if (udc.empty()) return fail(switch_on_host() ? "SWITCH_HOST" : "no USB device controller");

    teardown_gadget();
    displace_other_gadgets(udc);

    const std::string g = kGadget;
    auto bail = [&](const std::string& why) {
        teardown_gadget();
        restore_other_gadgets(udc);
        return fail(why);
    };
    bool ok = mkdir_p(g);
    ok = ok && write_str(g + "/idVendor", "0x1209");
    ok = ok && write_str(g + "/idProduct", "0x0011");  // msgadget uses 0x0010
    ok = ok && write_str(g + "/bcdDevice", "0x0100");
    ok = ok && write_str(g + "/bcdUSB", "0x0200");
    ok = ok && mkdir_p(g + "/strings/0x409");
    ok = ok && write_str(g + "/strings/0x409/manufacturer", "kvxputer");
    ok = ok && write_str(g + "/strings/0x409/product", "USB Floppy");
    ok = ok && write_str(g + "/strings/0x409/serialnumber", "1");
    ok = ok && mkdir_p(g + "/configs/c.1");
    ok = ok && mkdir_p(g + "/configs/c.1/strings/0x409");
    ok = ok && write_str(g + "/configs/c.1/strings/0x409/configuration", "Floppy");
    ok = ok && write_str(g + "/configs/c.1/MaxPower", "250");
    ok = ok && mkdir_p(g + "/functions/ffs." + kFfsName);
    if (!ok) return bail(std::string("configure gadget: ") + std::strerror(errno));

    if (!mkdir_p(kFfsMount)) return bail("mkdir ffs mount");
    if (::mount(kFfsName, kFfsMount, "functionfs", 0, nullptr) != 0)
        return bail(std::string("mount functionfs: ") + std::strerror(errno));

    const int ep0 = ::open((std::string(kFfsMount) + "/ep0").c_str(), O_RDWR);
    if (ep0 < 0) return bail(std::string("open ep0: ") + std::strerror(errno));
    if (!write_ffs_descriptors(ep0)) { ::close(ep0); return bail("write ffs descriptors"); }

    if (::symlink((g + "/functions/ffs." + kFfsName).c_str(),
                  (g + "/configs/c.1/ffs." + kFfsName).c_str()) != 0 && errno != EEXIST) {
        ::close(ep0);
        return bail(std::string("link function: ") + std::strerror(errno));
    }
    if (!write_str(g + "/UDC", udc + "\n")) { ::close(ep0); return bail("bind UDC"); }

    // Setup done: report success, then detach and serve in the background.
    std::printf("OK %s\n", udc.c_str());
    std::fflush(stdout);

    const pid_t pid = ::fork();
    if (pid < 0) { ::close(ep0); return bail("fork"); }
    if (pid > 0) return 0;  // parent: OK already printed

    ::setsid();
    if (const int fd = ::open(kPidFile, O_WRONLY | O_CREAT | O_TRUNC, 0600); fd >= 0) {
        const std::string line = std::to_string(::getpid());
        (void)!::write(fd, line.data(), line.size());
        ::close(fd);
    }
    ::signal(SIGTERM, on_signal);
    ::signal(SIGINT, on_signal);
    const int nul = ::open("/dev/null", O_RDWR);
    if (nul >= 0) { ::dup2(nul, 0); ::dup2(nul, 1); ::dup2(nul, 2); if (nul > 2) ::close(nul); }

    floppy::Media media;
    media.fd = img_fd;
    media.read_only = ro;
    media.blocks = floppy::geometry_blocks(geo);
    serve_loop(ep0, kFfsMount, media);

    ::close(ep0);
    ::close(img_fd);
    teardown_gadget();
    restore_other_gadgets(udc);
    ::unlink(kPidFile);
    ::_exit(0);
}

int cmd_down() {
    std::string udc = ::access(kGadget, F_OK) == 0 ? read_str(std::string(kGadget) + "/UDC") : "";
    if (udc.empty()) udc = first_udc();
    // Signal the serve daemon; it tears its own gadget down on SIGTERM.
    if (const std::string pid = read_str(kPidFile); !pid.empty()) {
        const long p = std::strtol(pid.c_str(), nullptr, 10);
        if (p > 1) {
            ::kill(static_cast<pid_t>(p), SIGTERM);
            for (int i = 0; i < 40 && ::kill(static_cast<pid_t>(p), 0) == 0; ++i) ::usleep(50 * 1000);
        }
    }
    // Best-effort cleanup in case the daemon was already gone.
    teardown_gadget();
    restore_other_gadgets(udc);
    ::unlink(kPidFile);
    std::printf("OK down\n");
    return 0;
}

int cmd_status() {
    const std::string udc = first_udc();
    if (udc.empty()) return fail("no UDC");
    const std::string state = read_str("/sys/class/udc/" + udc + "/state");
    const bool up = ::access(kGadget, F_OK) == 0;
    std::printf("OK %s %s %s\n", udc.c_str(), state.empty() ? "unknown" : state.c_str(),
                up ? "bound" : "idle");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) return fail("usage: kvxputerzero-floppy up|down|status");
    const std::string verb = argv[1];
    if (verb == "status") return cmd_status();

    if (::geteuid() != 0) return fail("Reinstall kvxputerzero: its USB helper lost its permissions");
    if (::setresgid(0, 0, 0) != 0 || ::setresuid(0, 0, 0) != 0) return fail("cannot become root");
    ::umask(022);

    if (verb == "down") return cmd_down();
    if (verb == "up") {
        if (argc < 5) return fail("usage: up <img> <ro|rw> <1440|720>");
        const std::string img = argv[2];
        const bool ro = std::string(argv[3]) == "ro";
        const floppy::Geometry geo = std::string(argv[4]) == "720" ? floppy::Geometry::F720
                                                                   : floppy::Geometry::F1440;
        if (img.find('\n') != std::string::npos) return fail("bad path");
        return cmd_up(img, ro, geo);
    }
    return fail("unknown verb");
}
