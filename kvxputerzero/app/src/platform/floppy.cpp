#include "floppy.h"

#include "elevate.h"
#include "shell_util.h"
#include "user_paths.h"

#include <sys/stat.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unistd.h>

namespace platform::floppy {
namespace fs = std::filesystem;
namespace {

std::string g_udc;
bool g_bound = false;

std::string read_line(const std::string& path) {
    std::ifstream in(path);
    std::string s;
    std::getline(in, s);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

std::string first_udc() {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/sys/class/udc", ec)) return e.path().filename().string();
    return {};
}

std::string quote(const std::string& s) {
    std::string q = "'";
    for (char c : s) q += (c == '\'') ? "'\\''" : std::string(1, c);
    return q + "'";
}

// Same search + elevation rules as platform::massstorage::run_helper, for the
// kvxputerzero-floppy binary (standalone gadget helpers; shared loader would be churn).
std::string find_helper() {
    for (const char* c : {"/usr/lib/kvxputerzero/kvxputerzero-floppy",
                          "/usr/libexec/kvxputerzero/kvxputerzero-floppy",
                          "/usr/bin/kvxputerzero-floppy"}) {
        if (::access(c, X_OK) == 0) return c;
    }
    std::error_code ec;
    const auto self = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) {
        const auto sibling = self.parent_path() / "kvxputerzero-floppy";
        if (::access(sibling.c_str(), X_OK) == 0) return sibling.string();
    }
    return {};
}

bool run_helper(const std::vector<std::string>& args, std::string& output, std::string& error) {
    output.clear();
    error.clear();
    const std::string helper = find_helper();
    if (helper.empty()) {
        error = "kvxputerzero-floppy missing (reinstall the package)";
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
    std::vector<std::string> argv{helper};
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
    err = sp == std::string::npos ? "floppy gadget failed" : out.substr(sp + 1);
    while (!err.empty() && (err.back() == '\n' || err.back() == '\r')) err.pop_back();
    if (err == "SWITCH_HOST") err = "Slide the USB switch (left side) to Slave";
    return false;
}

}  // namespace

bool start(const std::string& img, bool read_only, Geom geom, std::string& error) {
    if (img.empty()) {
        error = "no floppy image selected";
        return false;
    }
    std::string out, run_err;
    if (!run_helper({"up", img, read_only ? "ro" : "rw", geom == Geom::F720 ? "720" : "1440"}, out,
                    run_err)) {
        error = run_err.empty() ? "USB floppy gadget failed" : run_err;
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

std::string images_dir() {
    const std::string dir = tools::data_dir("floppy");
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

bool create_image(const std::string& name, Geom geom, std::string& path_out, std::string& error) {
    std::string safe;
    for (char c : name)
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.') safe += c;
    while (!safe.empty() && safe.front() == '.') safe.erase(safe.begin());
    if (safe.empty()) {
        error = "bad image name";
        return false;
    }
    if (safe.size() < 4 || safe.substr(safe.size() - 4) != ".img") safe += ".img";
    const std::string path = (fs::path(images_dir()) / safe).string();
    std::error_code ec;
    if (fs::exists(path, ec)) {
        error = "already exists: " + safe;
        return false;
    }
    { std::ofstream out(path, std::ios::binary); if (!out) { error = "cannot create " + safe; return false; } }
    const off_t bytes = off_t(geom == Geom::F720 ? kBytes720 : kBytes1440);
    if (::truncate(path.c_str(), bytes) != 0) {
        error = "cannot size image";
        fs::remove(path, ec);
        return false;
    }
    // FAT12 is the floppy filesystem; mkfs.vfat reads the (exact) file size for geometry.
    std::string out;
    if (platform::run_shell("mkfs.vfat -F 12 -n KVXFLOPPY " + quote(path) + " 2>&1", out) != 0) {
        error = "image created, but mkfs.vfat failed (format it on the host)";
        path_out = path;
        return true;
    }
    path_out = path;
    return true;
}

massstorage::Status status() {
    massstorage::Status s;
    s.bound = g_bound;
    s.udc = g_udc.empty() ? first_udc() : g_udc;
    if (!s.bound || s.udc.empty()) {
        s.state = massstorage::LinkState::Down;
        return s;
    }
    const std::string st = read_line("/sys/class/udc/" + s.udc + "/state");
    if (st == "configured") s.state = massstorage::LinkState::Ready;
    else if (st == "addressed" || st == "default") s.state = massstorage::LinkState::Handshake;
    else s.state = massstorage::LinkState::Waiting;
    return s;
}

}  // namespace platform::floppy
