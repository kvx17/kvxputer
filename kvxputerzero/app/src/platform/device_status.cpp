/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "device_status.h"

#include "cap_power.h"
#include "device_traits.h"

#include <algorithm>
#include <cstdlib>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <linux/i2c-dev.h>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>
#include <sys/ioctl.h>
#include <sys/statvfs.h>
#include <unistd.h>

#ifndef APP_POWER_SUPPLY_ROOT
#define APP_POWER_SUPPLY_ROOT "/sys/class/power_supply"
#endif

#ifndef APP_NETWORK_CLASS_ROOT
#define APP_NETWORK_CLASS_ROOT "/sys/class/net"
#endif

#ifndef APP_WIRELESS_STATUS_PATH
#define APP_WIRELESS_STATUS_PATH "/proc/net/wireless"
#endif

namespace platform {
namespace {

std::string trim(std::string value) {
    const auto not_space = [](unsigned char ch) { return std::isspace(ch) == 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

bool read_text_file(const std::filesystem::path& path, std::string& value) {
    std::ifstream file(path);
    if (!file) {
        return false;
    }
    std::getline(file, value);
    value = trim(value);
    return true;
}

int32_t read_int_file(const std::filesystem::path& path, int32_t fallback = -1) {
    std::ifstream file(path);
    int32_t value = fallback;
    return file >> value ? value : fallback;
}

void read_battery(DeviceStatus& status) {
    const std::filesystem::path root(APP_POWER_SUPPLY_ROOT);
    std::error_code ec;
    if (!std::filesystem::exists(root, ec)) {
        return;
    }

    // Prefer common names first so a busy/partial directory scan cannot hide the gauge.
    for (const char* name : {"bq27220", "bq27220-0", "max170xx_battery", "Battery", "battery"}) {
        const auto path = root / name;
        if (!std::filesystem::exists(path, ec)) continue;
        std::string type;
        if (read_text_file(path / "type", type) && type != "Battery") continue;
        const int32_t pct = read_int_file(path / "capacity");
        if (pct < 0) continue;
        status.battery_percent = pct;
        status.battery_present = true;
        std::string battery_state;
        status.battery_charging = read_text_file(path / "status", battery_state) &&
                                  battery_state == "Charging";
        return;
    }

    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (ec) {
            break;
        }
        std::string type;
        if (!read_text_file(entry.path() / "type", type) || type != "Battery") {
            continue;
        }

        status.battery_percent = read_int_file(entry.path() / "capacity");
        status.battery_present = status.battery_percent >= 0;
        std::string battery_state;
        status.battery_charging = read_text_file(entry.path() / "status", battery_state) &&
                                  battery_state == "Charging";
        return;
    }
}

// MAX17048 fuel gauge (HackberryPi CM5). There is no kernel driver, so it is read
// over i2c-dev. The bus number varies with the overlay setup: honour
// ~/.config/kvxputerzero/i2c_battery.txt ("13" or "/dev/i2c-13"), else scan for a
// chip at 0x36 whose VERSION register reads 0x001x.
constexpr uint8_t kMax17048Addr = 0x36;

bool max17048_read16(int fd, uint8_t reg, uint16_t& out) {
    if (::write(fd, &reg, 1) != 1) return false;
    uint8_t b[2]{};
    if (::read(fd, b, 2) != 2) return false;
    out = static_cast<uint16_t>((b[0] << 8) | b[1]); // MSB first on the wire
    return true;
}

int max17048_open(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    if (ioctl(fd, I2C_SLAVE, kMax17048Addr) < 0) {
        ::close(fd);
        return -1;
    }
    uint16_t version = 0;
    if (!max17048_read16(fd, 0x08, version) || (version & 0xfff0) != 0x0010) {
        ::close(fd);
        return -1;
    }
    return fd;
}

std::string max17048_bus_override() {
    const char* home = std::getenv("HOME");
    if (!home || !*home) return {};
    std::ifstream in(std::string(home) + "/.config/kvxputerzero/i2c_battery.txt");
    std::string line;
    if (!std::getline(in, line)) return {};
    line = trim(line);
    if (line.empty()) return {};
    return line[0] == '/' ? line : "/dev/i2c-" + line;
}

void read_battery_max17048(DeviceStatus& status) {
    static std::mutex mu;
    static std::string bus;
    static std::chrono::steady_clock::time_point next_scan{};
    std::lock_guard<std::mutex> lock(mu);

    int fd = bus.empty() ? -1 : max17048_open(bus);
    if (fd < 0) {
        bus.clear();
        const auto now = std::chrono::steady_clock::now();
        if (now < next_scan) return;
        next_scan = now + std::chrono::seconds(30);
        std::vector<std::string> candidates;
        if (auto forced = max17048_bus_override(); !forced.empty()) candidates.push_back(forced);
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator("/dev", ec)) {
            const auto name = entry.path().filename().string();
            if (name.rfind("i2c-", 0) == 0) candidates.push_back(entry.path().string());
        }
        for (const auto& path : candidates) {
            fd = max17048_open(path);
            if (fd >= 0) {
                bus = path;
                break;
            }
        }
        if (fd < 0) return;
    }

    uint16_t soc = 0;
    uint16_t crate = 0;
    const bool ok = max17048_read16(fd, 0x04, soc);
    const bool have_rate = max17048_read16(fd, 0x16, crate);
    ::close(fd);
    if (!ok) return;
    status.battery_present = true;
    status.battery_percent = std::clamp<int32_t>(soc >> 8, 0, 100); // 1/256 % per LSB
    // CRATE is signed, 0.208 %/h per LSB. Charging shows as a clearly positive rate.
    status.battery_charging = have_rate && static_cast<int16_t>(crate) > 5;
}

void read_wifi_strength(DeviceStatus& status, const std::string& interface_name) {
    std::ifstream file(APP_WIRELESS_STATUS_PATH);
    std::string line;
    while (std::getline(file, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        if (trim(line.substr(0, colon)) != interface_name) {
            continue;
        }
        std::istringstream values(line.substr(colon + 1));
        std::string state;
        double quality = -1.0;
        if (values >> state >> quality) {
            status.wifi_strength_percent = std::clamp(static_cast<int32_t>(quality * 100.0 / 70.0), 0, 100);
            return;
        }
    }
}

void read_network(DeviceStatus& status) {
    const std::filesystem::path root(APP_NETWORK_CLASS_ROOT);
    std::error_code ec;
    if (!std::filesystem::exists(root, ec)) {
        return;
    }

    std::string connected_wifi_interface;
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (ec || entry.path().filename() == "lo") {
            continue;
        }

        const bool wireless = std::filesystem::exists(entry.path() / "wireless", ec);
        const bool connected = read_int_file(entry.path() / "carrier", 0) == 1;
        if (wireless) {
            // An up but unassociated adapter (e.g. a USB monitor dongle) has carrier 1 but is
            // "dormant": only "up" is a real Wi-Fi link (else its missing signal shows as -1%).
            std::ifstream op(entry.path() / "operstate");
            std::string state;
            op >> state;
            const bool linked = connected && state == "up";
            status.wifi_present = true;
            status.wifi_connected |= linked;
            if (linked && connected_wifi_interface.empty()) {
                connected_wifi_interface = entry.path().filename().string();
            }
        }
        else if (read_int_file(entry.path() / "type") == 1) {
            status.ethernet_present = true;
            status.ethernet_connected |= connected;
        }
    }
    if (!connected_wifi_interface.empty()) {
        read_wifi_strength(status, connected_wifi_interface);
    }
}

void read_mem(DeviceStatus& status) {
    std::ifstream in("/proc/meminfo");
    long total_kb = -1;
    long avail_kb = -1;
    std::string key, unit;
    long val = 0;
    while (in >> key >> val >> unit) {
        if (key == "MemTotal:") total_kb = val;
        else if (key == "MemAvailable:") avail_kb = val;
        if (total_kb >= 0 && avail_kb >= 0) break;
    }
    if (total_kb > 0 && avail_kb >= 0) {
        const long used = total_kb - avail_kb;
        status.mem_percent = std::clamp(static_cast<int32_t>((used * 100) / total_kb), 0, 100);
    }
}

void read_disk(DeviceStatus& status) {
    struct statvfs s {};
    if (statvfs("/", &s) != 0 || s.f_blocks == 0) return;
    const uint64_t total = static_cast<uint64_t>(s.f_blocks);
    const uint64_t free = static_cast<uint64_t>(s.f_bavail);
    if (free > total) return;
    const uint64_t used = total - free;
    status.disk_percent = std::clamp(static_cast<int32_t>((used * 100) / total), 0, 100);
}

struct CpuSample {
    uint64_t idle{0};
    uint64_t total{0};
};

bool read_cpu_sample(CpuSample& out) {
    std::ifstream in("/proc/stat");
    std::string cpu;
    uint64_t user = 0, nice = 0, system = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
    if (!(in >> cpu >> user >> nice >> system >> idle >> iowait >> irq >> softirq >> steal)) return false;
    if (cpu != "cpu") return false;
    out.idle = idle + iowait;
    out.total = user + nice + system + idle + iowait + irq + softirq + steal;
    return out.total > 0;
}

void read_cpu(DeviceStatus& status) {
    static CpuSample prev{};
    static bool have_prev = false;
    CpuSample cur{};
    if (!read_cpu_sample(cur)) return;
    if (have_prev && cur.total > prev.total) {
        const uint64_t dt = cur.total - prev.total;
        const uint64_t di = cur.idle - prev.idle;
        if (dt > 0) {
            const uint64_t busy = dt > di ? dt - di : 0;
            status.cpu_percent = std::clamp(static_cast<int32_t>((busy * 100) / dt), 0, 100);
        }
    }
    prev = cur;
    have_prev = true;
}

bool i2c_ack(int bus, uint8_t addr) {
    const std::string path = "/dev/i2c-" + std::to_string(bus);
    const int fd = ::open(path.c_str(), O_RDWR);
    if (fd < 0) return false;
    if (ioctl(fd, I2C_SLAVE, addr) < 0) {
        ::close(fd);
        return false;
    }
    uint8_t b = 0;
    const ssize_t n = ::read(fd, &b, 1);
    ::close(fd);
    return n == 1;
}

int read_led_brightness(const char* name) {
    std::ifstream in(std::string("/sys/class/leds/") + name + "/brightness");
    int v = -1;
    if (in >> v) return v;
    return -1;
}

struct AccessoryCache {
    std::mutex mu;
    bool cap{false};
    bool grove{false};
    std::chrono::steady_clock::time_point next{};
};

AccessoryCache& accessory_cache() {
    static AccessoryCache c;
    return c;
}

void refresh_accessories(bool& cap_out, bool& grove_out) {
    auto& cache = accessory_cache();
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(cache.mu);
        if (now < cache.next) {
            cap_out = cache.cap;
            grove_out = cache.grove;
            return;
        }
        cache.next = now + std::chrono::seconds(20);
    }

    bool cap = false;
    bool grove = false;

#if defined(USE_DESKTOP) && USE_DESKTOP
    (void)cap;
    (void)grove;
#else
    if (!kDevice.has_caps_bus) {
        std::lock_guard<std::mutex> lock(cache.mu);
        cache.cap = cache.grove = cap_out = grove_out = false;
        return;
    }
    // Cap session already on the bus ⇒ something is present; do not fight SPI.
    if (cap_session_held()) {
        cap = true;
    } else {
        // Passive LoRa PI4IOE@0x43 on I2C1, plus Cap I2C modules.
        if (i2c_ack(1, 0x43) || i2c_ack(1, 0x63) || i2c_ack(1, 0x24)) cap = true;
    }

    // Grove UART GPS: grove_fun=0 (UART) and grove_5v_out on.
    const int grove_fun = read_led_brightness("grove_fun");
    const int grove_5v = read_led_brightness("grove_5v_out");
    if (grove_5v > 0 && grove_fun == 0) grove = true;

    // Grove I2C accessories on bus 1 (Unit Scroll, etc.), skip Cap addresses.
    if (!grove) {
        for (int addr = 0x08; addr <= 0x77; ++addr) {
            if (addr == 0x43 || addr == 0x63 || addr == 0x24) continue;
            if (i2c_ack(1, static_cast<uint8_t>(addr))) {
                grove = true;
                break;
            }
        }
    }
#endif

    {
        std::lock_guard<std::mutex> lock(cache.mu);
        cache.cap = cap;
        cache.grove = grove;
        cap_out = cap;
        grove_out = grove;
    }
}

} // namespace

DeviceStatus read_device_status() {
#if USE_DESKTOP
    DeviceStatus status;
    status.wifi_present = true;
    status.wifi_connected = true;
    status.wifi_strength_percent = 100;
    status.ethernet_present = true;
    status.ethernet_connected = true;
    status.battery_present = true;
    status.battery_charging = true;
    status.battery_percent = 100;
    status.cpu_percent = 12;
    status.mem_percent = 45;
    status.disk_percent = 60;
    status.cap_present = false;
    status.grove_present = false;
    return status;
#else
    DeviceStatus status;
    read_network(status);
    if (kDevice.battery_source == BatterySource::Max17048I2c) {
        read_battery_max17048(status);
    }
    if (!status.battery_present) read_battery(status);
    read_mem(status);
    read_disk(status);
    read_cpu(status);
    refresh_accessories(status.cap_present, status.grove_present);
    return status;
#endif
}

} // namespace platform
