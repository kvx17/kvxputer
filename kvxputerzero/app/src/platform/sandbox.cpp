#include "sandbox.h"

#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <string>
#include <unistd.h>

namespace platform {
namespace {

bool env_force_sandbox() {
    const char* v = std::getenv("KVX_FORCE_SANDBOX_ROOT");
    return v && v[0] == '1' && v[1] == '\0';
}

bool status_no_new_privs() {
    std::ifstream in("/proc/self/status");
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("NoNewPrivs:", 0) != 0) continue;
        const auto sep = line.find_first_of("\t ");
        if (sep == std::string::npos) continue;
        std::string val = line.substr(sep + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) {
            val.erase(val.begin());
        }
        return val == "1";
    }
    return false;
}

bool uid_map_without_host_root() {
    std::ifstream in("/proc/self/uid_map");
    if (!in) return false;
    std::string line;
    bool any = false;
    bool host_root = false;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        any = true;
        unsigned long inside = 0, outside = 0, count = 0;
        if (std::sscanf(line.c_str(), "%lu %lu %lu", &inside, &outside, &count) == 3 &&
            outside == 0) {
            host_root = true;
        }
    }
    return any && !host_root;
}

bool compute_sandbox_blocks_root() {
    if (env_force_sandbox()) return true;
    if (::geteuid() == 0) return false;
    return status_no_new_privs() || uid_map_without_host_root();
}

bool compute_is_ghostos() {
    return ::access("/usr/bin/gh0st", F_OK) == 0 || ::access("/var/lib/gh0st", F_OK) == 0;
}

} // namespace

bool sandbox_blocks_root() {
    static const bool k = compute_sandbox_blocks_root();
    return k;
}

bool is_ghostos() {
    static const bool k = compute_is_ghostos();
    return k;
}

std::string sandbox_root_copy_text() {
    if (!sandbox_blocks_root() || !is_ghostos()) return {};
    return "sudo gh0st helper isolation kvxputerzero off\n"
           "sudo gh0st helper nettools kvxputerzero on\n";
}

std::string sandbox_root_block_message() {
    if (!sandbox_blocks_root()) return {};
    if (is_ghostos()) {
        return "This app is sandboxed by Ghost OS, which blocks root tools.\n"
               "\n"
               "Disable Isolation for kvxputerzero: Settings > Apps > kvxputerzero > "
               "toggle Isolation off.\n"
               "\n"
               "Then run these once in Terminal (or SSH) with sudo, and fully relaunch "
               "this app:\n"
               "`sudo gh0st helper isolation kvxputerzero off`\n"
               "`sudo gh0st helper nettools kvxputerzero on`\n"
               "\n"
               "Copy (key 6) copies the commands so you can paste them in Terminal.";
    }
    return "This app is running in a restricted/sandboxed environment "
           "(no-new-privileges), so root tools can't elevate. Launch it without the "
           "sandbox to use these tools.";
}

} // namespace platform