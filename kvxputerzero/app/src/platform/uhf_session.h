#pragma once

#include "uhf_frame.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform {

// Serial seam for tests (ScriptedPort) and device (UartBytePort).
class UhfBytePort {
public:
    virtual ~UhfBytePort() = default;
    virtual bool open(std::string& error) = 0;
    virtual void close() = 0;
    virtual bool is_open() const = 0;
    virtual bool write_bytes(const uint8_t* data, size_t len, std::string& error) = 0;
    // Append available bytes; wait up to timeout_ms. Return false on hard I/O error.
    virtual bool read_some(std::vector<uint8_t>& out, int timeout_ms, std::string& error) = 0;
};

class UartBytePort final : public UhfBytePort {
public:
    explicit UartBytePort(std::string path, int baud = 115200);
    ~UartBytePort() override;
    bool open(std::string& error) override;
    void close() override;
    bool is_open() const override;
    bool write_bytes(const uint8_t* data, size_t len, std::string& error) override;
    bool read_some(std::vector<uint8_t>& out, int timeout_ms, std::string& error) override;

private:
    std::string path_;
    int baud_;
    int fd_{-1};
};

struct UhfSeenTag {
    std::vector<uint8_t> epc;
    uint16_t pc{0};
    int8_t rssi{0};
    uint32_t count{0};
    int64_t first_unix{0};
    int64_t last_unix{0};
    double lat{0};
    double lon{0};
    bool has_fix{false};
};

enum class UhfConn : uint8_t { Disconnected, Connecting, Ready };

struct UhfSnapshot {
    UhfConn conn{UhfConn::Disconnected};
    std::string status;
    std::string last_error;
    std::string hw;
    std::string fw;
    std::string mfr;
    std::vector<UhfSeenTag> tags;
    bool scanning{false};
    bool paused{false};
    uint8_t region{0};
    int power_dbm{20};
    bool hopping{true};
    uint8_t session{0};
    uint8_t target{0};
    uint8_t q{4};
    int channel{-1};
    std::string last_tx_hex;
    std::string last_rx_hex;
    // Locate
    bool locating{false};
    int8_t locate_rssi{-128};
    int8_t locate_peak{-128};
    int64_t locate_last_unix{0};
    float locate_smooth{-128.f};
    // One-shot op result for UI toasts
    std::string op_result;
    uint64_t op_seq{0};
};

class UhfSession {
public:
    // port may be null → UartBytePort(/dev/serial0). Owns power when enable_power.
    explicit UhfSession(std::shared_ptr<UhfBytePort> port = nullptr, bool enable_power = true);
    ~UhfSession();

    UhfSession(const UhfSession&) = delete;
    UhfSession& operator=(const UhfSession&) = delete;

    bool start(std::string& error);
    void stop();

    UhfSnapshot snapshot() const;

    void request_probe();
    void request_single_scan();
    void request_start_scan();
    void request_stop_scan();
    void request_pause_scan();
    void request_clear_tags();
    void request_set_region(uint8_t region);
    void request_set_power(int dbm);
    void request_set_hopping(bool on);
    void request_set_query(uint8_t session, uint8_t target, uint8_t q);
    void request_idle();
    void request_read(std::vector<uint8_t> epc, uint8_t bank, uint16_t addr, uint16_t words, uint32_t access);
    void request_write(std::vector<uint8_t> epc, uint8_t bank, uint16_t addr, std::vector<uint8_t> data,
                       uint32_t access);
    void request_write_epc(std::vector<uint8_t> target_epc, std::vector<uint8_t> new_epc, uint16_t pc_base,
                           uint32_t access);
    void request_lock(std::vector<uint8_t> epc, uint32_t ld20, uint32_t access);
    void request_kill(std::vector<uint8_t> epc, uint32_t kill_pwd);
    void request_locate_start(std::vector<uint8_t> epc, bool power_step);
    void request_locate_stop();
    void request_apply_radio(); // push region/power/query from snapshot settings already set

    // Last read/write payload for the UI (hex).
    std::string last_mem_hex() const;
    std::string last_mem_ascii() const;

    void set_fix_hint(double lat, double lon, bool valid);
    void set_beep_on_new(bool on) { beep_on_new_.store(on); }

private:
    enum class ReqKind : uint8_t {
        None,
        Probe,
        Single,
        StartScan,
        StopScan,
        PauseScan,
        ClearTags,
        SetRegion,
        SetPower,
        SetHopping,
        SetQuery,
        Idle,
        Read,
        Write,
        WriteEpc,
        Lock,
        Kill,
        LocateStart,
        LocateStop,
        ApplyRadio,
    };

    struct Request {
        ReqKind kind{ReqKind::None};
        uint8_t u8{0};
        uint16_t u16a{0};
        uint16_t u16b{0};
        uint32_t u32{0};
        uint32_t u32b{0};
        int i{0};
        bool flag{false};
        std::vector<uint8_t> epc;
        std::vector<uint8_t> data;
    };

    void thread_main();
    bool ensure_open(std::string& error);
    bool tx(const std::vector<uint8_t>& frame, std::string& error);
    bool wait_frames(int timeout_ms, std::vector<tools::uhf::Frame>& out, std::string& error,
                     uint8_t match_cmd = 0, bool accept_inventory = false);
    bool probe_locked(std::string& error);
    void merge_tag(const tools::uhf::InventoryTag& t);
    bool single_tag_gate(const std::vector<uint8_t>& want, std::string& error);
    bool select_epc(const std::vector<uint8_t>& epc, uint8_t mode, std::string& error);
    void set_op_result(const std::string& msg);
    void publish_debug_rx(const tools::uhf::Frame& f);
    void enqueue(Request req);

    std::shared_ptr<UhfBytePort> port_;
    bool enable_power_;
    std::thread thr_;
    std::atomic<bool> run_{false};
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Request> queue_;

    UhfSnapshot snap_;
    std::vector<uint8_t> rx_buf_;
    std::string mem_hex_;
    std::string mem_ascii_;
    double fix_lat_{0};
    double fix_lon_{0};
    bool fix_ok_{false};
    std::atomic<bool> beep_on_new_{true};
    int saved_power_{20};
    bool locate_power_step_{false};
};

} // namespace platform
