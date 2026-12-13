#include "redteam_install.h"

#include <iostream>
#include <sstream>
#include <string>

namespace {

int fail(const char* msg) {
    std::cerr << "FAIL: " << msg << "\n";
    return 1;
}

bool apt_installs(const std::string& cmd, const std::string& pkg) {
    std::istringstream in(cmd);
    std::string line;
    while (std::getline(in, line)) {
        if (line.find("apt-get install") == std::string::npos) continue;
        std::istringstream ls(line);
        std::string tok;
        while (ls >> tok)
            if (tok == pkg) return true;
    }
    return false;
}

}  // namespace

int main() {
    const std::string all = kvx::redteam::install_cmd("");
    if (all.empty()) return fail("install all empty");
    if (!apt_installs(all, "tcpdump") || !apt_installs(all, "hcxdumptool")) return fail("apt list");
    if (apt_installs(all, "responder") || apt_installs(all, "enum4linux")) return fail("kali names still in apt");
    if (all.find("github.com/lgandx/Responder") == std::string::npos) return fail("no responder clone");
    if (all.find("github.com/cddmp/enum4linux-ng") == std::string::npos) return fail("no enum4linux-ng clone");

    const std::string one = kvx::redteam::install_cmd("responder");
    if (one.find("github.com/lgandx/Responder") == std::string::npos) return fail("single responder");
    if (apt_installs(one, "tcpdump") || apt_installs(one, "responder")) return fail("single pulled apt tools");
    if (!apt_installs(one, "python3-netifaces")) return fail("responder deps");

    const std::string tcp = kvx::redteam::install_cmd("tcpdump");
    if (!apt_installs(tcp, "tcpdump")) return fail("tcpdump apt");
    if (tcp.find("git clone") != std::string::npos) return fail("tcpdump cloned");

    if (!kvx::redteam::install_cmd("nope").empty()) return fail("unknown id");
    if (!kvx::redteam::install_cmd("tcpdump;rm -rf /").empty()) return fail("injection");
    if (kvx::redteam::find_bin("arpspoof") == nullptr || kvx::redteam::find_bin("arpspoof")->id != std::string("dsniff"))
        return fail("bin map");

    std::cout << "ok\n";
    return 0;
}
