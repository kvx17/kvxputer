#pragma once

#include "wifi_scan.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace platform {

struct WifiMonitorIface {
    std::string ifname;
    std::string phy;
    std::string driver;
    std::string usb_product; // empty if not USB
    std::string usb_vid_pid; // "vvvv:pppp" or empty
    bool selectable{false};
    std::string unavailable_reason;
};

struct WifiChannelSample {
    uint8_t ch{0};
    uint8_t load{0};
    uint8_t peak{0};
    int8_t rssi{0}; // 0 if none (matches ESP tool)
};

struct WifiApEntry {
    uint8_t bssid[6]{};
    char ssid[33]{};
    char revealed[33]{};
    uint8_t ssid_len{0};
    bool hidden{false};
    int8_t rssi{-128};
    uint8_t channel{0};
    uint16_t beacon_interval{0};
    uint16_t capab{0};
    bool has_wpa{false};
    bool has_rsn{false};
    bool has_sae{false};
    WifiPmf pmf{WifiPmf::Unknown};
    bool used{false};
};

// One hop/chart column. Never index load/peak by channel number (5 GHz ch 36+).
struct WifiChannelBin {
    uint16_t freq_mhz{0};
    uint8_t channel{0};
    uint8_t band{2}; // 2 = 2.4 GHz, 5 = 5 GHz, 6 = 6 GHz
    uint8_t load{0};
    uint8_t peak{0};
    int8_t rssi{-128};
    bool dfs{false};
    bool hop{true}; // false for DFS — locked dwell only
};

struct WifiAnalyzerState {
    static constexpr int kBinMax = 48;
    static constexpr int kApMax = 48;

    std::array<WifiChannelBin, kBinMax> bins{};
    int bin_count{0};
    std::array<WifiApEntry, kApMax> aps{};
    int ap_count{0};
    uint16_t dwell_ms{350};
    uint8_t nav_ch{1};
    uint16_t nav_freq{2412};
    uint8_t lock_ch{0}; // 0 = hop
    uint16_t lock_freq{0};
    uint8_t sweep_ch{1};
    uint16_t sweep_freq{2412};
    int sweep_idx{0};
    uint8_t view_band{2}; // drawn band: 2 or 5
};

uint16_t wifi_channel_to_freq(uint8_t ch);
uint8_t wifi_freq_to_channel(uint16_t mhz);

// Enumerate wireless interfaces. Desktop / missing iw returns empty with error set.
std::vector<WifiMonitorIface> list_monitor_ifaces(std::string& error);

// Empty or "onboard" => use nmcli STA scan (default). Else USB monitor iface name.
std::string load_monitor_iface();
void save_monitor_iface(const std::string& ifname);
bool monitor_iface_is_onboard(const std::string& ifname);
bool monitor_iface_valid(const std::string& ifname, std::string& error);

// Path to kvxputerzero-wifimon helper, or empty.
std::string find_wifimon_helper();

// Phy frequencies for ifname (or empty ifname / fail → default 2.4 ch 1–11).
// DFS marked hop=false. Builds st.bins (preserves peak/load for matching freqs when possible).
bool wifi_analyzer_build_bins(WifiAnalyzerState& st, const std::string& ifname, std::string& error);

// Default 2.4 bins 1–13 for onboard nmcli path (no empty 5 GHz columns).
void wifi_analyzer_default_24_bins(WifiAnalyzerState& st);

int wifi_analyzer_bin_index(const WifiAnalyzerState& st, uint16_t freq_mhz);
int wifi_analyzer_bin_index_ch(const WifiAnalyzerState& st, uint8_t ch);
int wifi_analyzer_bin_count_band(const WifiAnalyzerState& st, uint8_t band);
int wifi_analyzer_nth_bin_band(const WifiAnalyzerState& st, uint8_t band, int nth);

std::string wifi_ap_auth_label(const WifiApEntry& ap);
std::string wifi_ap_mac_str(const uint8_t bssid[6]);

void wifi_analyzer_reset(WifiAnalyzerState& st);
void wifi_analyzer_set_dwell(WifiAnalyzerState& st, int dwell_ms);
void wifi_analyzer_toggle_lock(WifiAnalyzerState& st);
void wifi_analyzer_toggle_band(WifiAnalyzerState& st);
void wifi_analyzer_finish_dwell(WifiAnalyzerState& st, uint32_t frame_bytes, uint32_t pkt_count,
                                int8_t peak_rssi, uint32_t elapsed_ms);

// STA / nmcli path: rebuild AP table + channel bars from a scan (no airtime).
void wifi_analyzer_apply_scan(WifiAnalyzerState& st, const std::vector<WifiAp>& aps);

// A channel the adapter may use under the current regulatory domain.
struct WifiPhyChannel {
    uint16_t mhz{0};
    uint8_t channel{0};
    uint8_t band{2}; // 2 = 2.4 GHz, 5 = 5 GHz
    bool dfs{false};
};

// 2.4 and 5 GHz channels from `iw phy … info`, disabled ones dropped, sorted by
// frequency. ifname empty: the first Wi-Fi device nmcli reports. Empty when iw or the
// phy is unavailable (desktop, no adapter).
std::vector<WifiPhyChannel> wifi_phy_channels(const std::string& ifname);

// Parse one 802.11 frame (radiotap already stripped). Counts toward airtime via out params.
void wifi_analyzer_ingest_frame(WifiAnalyzerState& st, const uint8_t* frame, size_t len, int8_t rssi_dbm,
                                uint8_t radiotap_ch, uint32_t& out_bytes, uint32_t& out_pkts,
                                int8_t& out_peak_rssi);

// Parse radiotap. channel + freq_mhz from Channel field (2.4 and 5 GHz).
bool wifi_parse_radiotap(const uint8_t* pkt, size_t len, size_t& header_len, int8_t& rssi_dbm,
                         uint8_t& channel, uint16_t& freq_mhz);

// From a data frame associated with `bssid`, write the station MAC into `sta_out` (6 bytes).
bool wifi_sta_from_data_frame(const uint8_t* frame, size_t len, const uint8_t bssid[6],
                              uint8_t sta_out[6]);

std::vector<std::string> wifi_ap_row_labels(const WifiAnalyzerState& st, uint8_t filter_ch);
int wifi_ap_index_at_row(const WifiAnalyzerState& st, uint8_t filter_ch, int row);
std::vector<std::pair<std::string, std::string>> wifi_ap_detail_fields(const WifiApEntry& ap);

bool wifi_analyzer_export_csv(const WifiAnalyzerState& st, std::string& path_out, std::string& error);

// Session that talks to kvxputerzero-wifimon over pipes.
class WifiMonitorSession {
public:
    enum class Mode { Frames, Hold };

    WifiMonitorSession() = default;
    ~WifiMonitorSession();

    WifiMonitorSession(const WifiMonitorSession&) = delete;
    WifiMonitorSession& operator=(const WifiMonitorSession&) = delete;

    // Frames: radiotap stream for the analyzer. Hold: monitor up for tcpdump/etc.
    bool start(const std::string& ifname, std::string& error, Mode mode = Mode::Frames);
    void stop();
    bool running() const { return running_; }

    // Capture iface name from the helper OK banner (may be kvxmon).
    const std::string& capture_ifname() const { return capture_; }

    // Tune by MHz. Returns false on write/tune failure (helper stderr E).
    bool set_freq(uint16_t mhz);

    // Drain pending frames briefly after a tune so prior-channel frames are discarded.
    void flush_frames(int timeout_ms);

    // Read one length-prefixed frame. Returns false on EOF/error/timeout (timeout_ms).
    bool read_frame(std::vector<uint8_t>& out, int timeout_ms, std::string& error);

private:
    void restore_child();
    bool read_exact(uint8_t* dst, size_t len, int timeout_ms, std::string& error);
    // 1 = T, 0 = E, -1 = timeout.
    int wait_tune_ack(uint16_t mhz, int timeout_ms);

    pid_t child_{-1};
    int stdin_fd_{-1};
    int stdout_fd_{-1};
    int stderr_fd_{-1};
    bool running_{false};
    std::string capture_;
    std::vector<uint8_t> pending_; // leftover after OK banner
    std::string stderr_pending_;
};

// Run kvxputerzero-wifimon <iface> --ids until cancel. Streams text lines (DEAUTH/DISASSOC/STATS).
bool run_deauth_ids(const std::string& ifname, std::atomic<bool>& cancel,
                    const std::function<void(const std::string&)>& on_line, std::string& error);

} // namespace platform
