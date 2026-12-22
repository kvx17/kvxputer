#pragma once

// responder and enum4linux are Kali package names. Debian and Raspberry Pi OS apt
// do not ship them, so `apt-get install responder enum4linux` aborts the whole
// transaction. Those two are cloned from upstream; every other entry is a real apt package.

#include <cstring>
#include <string>

namespace kvx::redteam {

struct Dep {
    const char* id;
    const char* pkg;  // apt package; empty means install_cmd clones it (see git_steps)
    const char* bin;  // executable `command -v` should find
    const char* label;
};

inline constexpr Dep kDeps[] = {
    {"responder", "", "responder", "responder"},
    {"tcpdump", "tcpdump", "tcpdump", "tcpdump"},
    {"enum4linux", "", "enum4linux-ng", "enum4linux-ng"},
    {"smbclient", "smbclient", "smbclient", "smbclient"},
    {"dsniff", "dsniff", "arpspoof", "dsniff"},
    {"dnsmasq", "dnsmasq", "dnsmasq", "dnsmasq"},
    {"thc-ipv6", "thc-ipv6", "fake_router6", "thc-ipv6"},
    {"hcxdumptool", "hcxdumptool", "hcxdumptool", "hcxdumptool"},
    {"hostapd", "hostapd", "hostapd", "hostapd"},
    {"python3", "python3", "python3", "python3"},
    {"bluez", "bluez", "btmgmt", "bluez"},
    {"openssh-client", "openssh-client", "ssh", "openssh-client"},
};

inline const Dep* find_id(const std::string& id) {
    if (id.empty()) return nullptr;
    for (const auto& d : kDeps)
        if (id == d.id) return &d;
    return nullptr;
}

inline const Dep* find_bin(const char* bin) {
    if (!bin) return nullptr;
    for (const auto& d : kDeps)
        if (std::strcmp(d.bin, bin) == 0) return &d;
    return nullptr;
}

inline std::string git_steps(const char* id) {
    if (std::strcmp(id, "responder") == 0) {
        return R"SH(
apt-get install -y git ca-certificates python3 python3-netifaces python3-aioquic
mkdir -p /opt/kvxputerzero
rm -rf /opt/kvxputerzero/Responder
git clone --depth 1 https://github.com/lgandx/Responder.git /opt/kvxputerzero/Responder
cat > /usr/bin/responder << 'EOF'
#!/bin/sh
cd /opt/kvxputerzero/Responder
exec python3 ./Responder.py "$@"
EOF
chmod 755 /usr/bin/responder
echo responder installed
)SH";
    }
    if (std::strcmp(id, "enum4linux") == 0) {
        return R"SH(
apt-get install -y git ca-certificates python3 smbclient samba-common-bin python3-ldap3 python3-yaml python3-impacket
mkdir -p /opt/kvxputerzero
rm -rf /opt/kvxputerzero/enum4linux-ng
git clone --depth 1 https://github.com/cddmp/enum4linux-ng.git /opt/kvxputerzero/enum4linux-ng
cat > /usr/bin/enum4linux-ng << 'EOF'
#!/bin/sh
exec python3 /opt/kvxputerzero/enum4linux-ng/enum4linux-ng.py "$@"
EOF
chmod 755 /usr/bin/enum4linux-ng
echo enum4linux-ng installed
)SH";
    }
    return {};
}

// only_id empty installs every dep. Unknown ids return empty so the caller never
// pastes an arbitrary string into the shell.
inline std::string install_cmd(const std::string& only_id) {
    if (!only_id.empty() && !find_id(only_id)) return {};
    std::string apt;
    std::string extra;
    for (const auto& d : kDeps) {
        if (!only_id.empty() && only_id != d.id) continue;
        if (d.pkg[0]) apt += std::string(d.pkg) + ' ';
        else extra += git_steps(d.id);
    }
    std::string cmd = "set -e\nexport DEBIAN_FRONTEND=noninteractive\napt-get update\n";
    if (!apt.empty()) cmd += "apt-get install -y " + apt + "\n";
    cmd += extra;
    return cmd;
}

}  // namespace kvx::redteam
