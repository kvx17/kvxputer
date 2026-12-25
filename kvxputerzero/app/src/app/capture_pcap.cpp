#include "capture_pcap.h"

#include "capture_fmt.h"
#include "user_paths.h"
#include "wifi_monitor.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace app {
namespace {

namespace fs = std::filesystem;

void put_u16(std::vector<uint8_t>& o, uint16_t v) {
    o.push_back(static_cast<uint8_t>(v));
    o.push_back(static_cast<uint8_t>(v >> 8));
}
void put_u32(std::vector<uint8_t>& o, uint32_t v) {
    o.push_back(static_cast<uint8_t>(v));
    o.push_back(static_cast<uint8_t>(v >> 8));
    o.push_back(static_cast<uint8_t>(v >> 16));
    o.push_back(static_cast<uint8_t>(v >> 24));
}

void write_block(FILE* fp, uint32_t type, const std::vector<uint8_t>& body) {
    const uint32_t tot = 12 + static_cast<uint32_t>(body.size());
    std::vector<uint8_t> blk;
    put_u32(blk, type);
    put_u32(blk, tot);
    blk.insert(blk.end(), body.begin(), body.end());
    put_u32(blk, tot);
    std::fwrite(blk.data(), 1, blk.size(), fp);
}

bool write_pcapng_header(FILE* fp) {
    std::vector<uint8_t> shb;
    put_u32(shb, 0x1A2B3C4D);
    put_u16(shb, 1);
    put_u16(shb, 0);
    put_u32(shb, 0xFFFFFFFF);
    put_u32(shb, 0xFFFFFFFF);
    write_block(fp, 0x0A0D0D0A, shb);

    std::vector<uint8_t> idb;
    put_u16(idb, 127); // LINKTYPE_IEEE802_11_RADIOTAP
    put_u16(idb, 0);
    put_u32(idb, 65535);
    write_block(fp, 1, idb);
    return std::fflush(fp) == 0;
}

void write_epb(FILE* fp, const std::vector<uint8_t>& pkt) {
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    std::vector<uint8_t> body;
    put_u32(body, 0);
    put_u32(body, static_cast<uint32_t>(static_cast<uint64_t>(us) >> 32));
    put_u32(body, static_cast<uint32_t>(us));
    put_u32(body, static_cast<uint32_t>(pkt.size()));
    put_u32(body, static_cast<uint32_t>(pkt.size()));
    body.insert(body.end(), pkt.begin(), pkt.end());
    while (body.size() % 4) body.push_back(0);
    write_block(fp, 6, body);
}

bool is_mgmt(const uint8_t* frame, size_t len) {
    return frame && len >= 2 && (frame[0] & 0x0c) == 0x00;
}
bool is_probe_req(const uint8_t* frame, size_t len) {
    return is_mgmt(frame, len) && ((frame[0] >> 4) & 0x0f) == 4;
}

} // namespace

std::string wifi_captures_dir() {
    return tools::data_dir("wifi") + "/captures";
}

CapturePcap::~CapturePcap() { stop(); }

bool CapturePcap::start(const std::string& ifname, const std::string& pcap_path, bool log_probes,
                        bool log_clients, std::string& err) {
    stop();
    if (platform::monitor_iface_is_onboard(ifname)) {
        err = "USB monitor adapter required";
        return false;
    }
    std::error_code ec;
    fs::create_directories(fs::path(pcap_path).parent_path(), ec);
    gps_sidecar_ = pcap_path + ".gps.csv";
    stop_ = false;
    running_ = true;
    thr_ = std::thread([this, ifname, pcap_path, log_probes, log_clients]() {
        thread_main(ifname, pcap_path, log_probes, log_clients);
    });
    return true;
}

void CapturePcap::set_gps(const platform::GpsSessionState& st, const std::string& when) {
    std::lock_guard<std::mutex> lock(mu_);
    gps_ = st;
    gps_when_ = when;
}

void CapturePcap::stop() {
    stop_ = true;
    if (thr_.joinable()) thr_.join();
    running_ = false;
}

void CapturePcap::thread_main(std::string ifname, std::string pcap_path, bool log_probes, bool log_clients) {
    platform::WifiMonitorSession session;
    std::string err;
    if (!session.start(ifname, err, platform::WifiMonitorSession::Mode::Frames)) {
        running_ = false;
        return;
    }
    platform::WifiAnalyzerState bins;
    platform::wifi_analyzer_build_bins(bins, ifname, err);

    FILE* fp = std::fopen(pcap_path.c_str(), "wb");
    if (!fp) {
        session.stop();
        running_ = false;
        return;
    }
    write_pcapng_header(fp);
    std::ofstream gps(gps_sidecar_, std::ios::binary | std::ios::trunc);
    if (gps) gps << "time,lat,lon,alt,hdop,sats\n";
    std::ofstream clients;
    if (log_clients) {
        clients.open(pcap_path + ".clients.csv", std::ios::binary | std::ios::trunc);
        if (clients) clients << "time,sta,bssid\n";
    }

    int hop = 0;
    auto last_hop = std::chrono::steady_clock::now();
    auto last_gps = last_hop;
    if (bins.bin_count > 0) session.set_freq(bins.bins[0].freq_mhz);

    while (!stop_) {
        const auto now = std::chrono::steady_clock::now();
        if (bins.bin_count > 0 && now - last_hop >= std::chrono::milliseconds(350)) {
            hop = (hop + 1) % bins.bin_count;
            int tries = 0;
            while (tries < bins.bin_count && !bins.bins[hop].hop) {
                hop = (hop + 1) % bins.bin_count;
                ++tries;
            }
            session.set_freq(bins.bins[hop].freq_mhz);
            session.flush_frames(20);
            last_hop = now;
        }
        if (now - last_gps >= std::chrono::seconds(1) && gps) {
            platform::GpsSessionState st;
            std::string when;
            {
                std::lock_guard<std::mutex> lock(mu_);
                st = gps_;
                when = gps_when_;
            }
            gps << when << ',' << tools::fmt_coord(st.lat) << ',' << tools::fmt_coord(st.lon) << ','
                << tools::fmt_alt(st.alt_m) << ',' << st.hdop << ',' << st.sats << '\n';
            gps.flush();
            last_gps = now;
        }

        std::vector<uint8_t> pkt;
        std::string rerr;
        if (!session.read_frame(pkt, 80, rerr)) continue;
        size_t hdr = 0;
        int8_t rssi = 0;
        uint8_t ch = 0;
        uint16_t freq = 0;
        if (!platform::wifi_parse_radiotap(pkt.data(), pkt.size(), hdr, rssi, ch, freq)) continue;
        if (hdr >= pkt.size()) continue;
        const uint8_t* frame = pkt.data() + hdr;
        const size_t flen = pkt.size() - hdr;
        if (is_mgmt(frame, flen)) {
            if (!log_probes && is_probe_req(frame, flen)) continue;
            write_epb(fp, pkt);
        } else if (log_clients && clients && (frame[0] & 0x0c) == 0x08 && flen >= 24) {
            const uint8_t* cand[3] = {frame + 4, frame + 10, frame + 16};
            uint8_t sta[6]{};
            const uint8_t* bssid = nullptr;
            for (const uint8_t* c : cand) {
                if (platform::wifi_sta_from_data_frame(frame, flen, c, sta)) {
                    bssid = c;
                    break;
                }
            }
            if (bssid) {
                char mac[18], ap[18];
                std::snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", sta[0], sta[1], sta[2], sta[3],
                              sta[4], sta[5]);
                std::snprintf(ap, sizeof(ap), "%02X:%02X:%02X:%02X:%02X:%02X", bssid[0], bssid[1], bssid[2],
                              bssid[3], bssid[4], bssid[5]);
                std::string when;
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    when = gps_when_;
                }
                clients << when << ',' << mac << ',' << ap << '\n';
            }
        }
    }
    std::fclose(fp);
    session.stop();
    running_ = false;
}

} // namespace app
