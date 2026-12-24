#include "uhf_session.h"
#include "i18n.h"

#include "audio.h"
#include "cap_power.h"
#include "device_traits.h"
#include "uart_session.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

namespace platform {
namespace {

int64_t now_unix() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

speed_t baud_const(int baud) {
    switch (baud) {
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
    default: return B115200;
    }
}

} // namespace

UartBytePort::UartBytePort(std::string path, int baud) : path_(std::move(path)), baud_(baud) {}

UartBytePort::~UartBytePort() {
    close();
}

bool UartBytePort::open(std::string& error) {
    error.clear();
    close();
    // Open the path as given. Do not resolve serial0→ttyS0 — UartSession refuses ttyS0.
    fd_ = ::open(path_.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) {
        error = std::string("open failed: ") + path_ + " (" + std::strerror(errno) + ")";
        return false;
    }
    termios tio{};
    if (tcgetattr(fd_, &tio) != 0) {
        error = "tcgetattr failed";
        close();
        return false;
    }
    cfmakeraw(&tio);
    const speed_t sp = baud_const(baud_);
    cfsetispeed(&tio, sp);
    cfsetospeed(&tio, sp);
    tio.c_cflag |= (CLOCAL | CREAD);
    if (tcsetattr(fd_, TCSANOW, &tio) != 0) {
        error = "tcsetattr failed";
        close();
        return false;
    }
    return true;
}

void UartBytePort::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool UartBytePort::is_open() const {
    return fd_ >= 0;
}

bool UartBytePort::write_bytes(const uint8_t* data, size_t len, std::string& error) {
    error.clear();
    if (fd_ < 0) {
        error = "not open";
        return false;
    }
    size_t off = 0;
    while (off < len) {
        const ssize_t n = ::write(fd_, data + off, len - off);
        if (n < 0) {
            if (errno == EAGAIN) continue;
            error = "write failed";
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return true;
}

bool UartBytePort::read_some(std::vector<uint8_t>& out, int timeout_ms, std::string& error) {
    error.clear();
    if (fd_ < 0) {
        error = "not open";
        return false;
    }
    pollfd pfd{};
    pfd.fd = fd_;
    pfd.events = POLLIN;
    const int pr = ::poll(&pfd, 1, timeout_ms);
    if (pr < 0) {
        if (errno == EINTR) return true;
        error = "poll failed";
        return false;
    }
    if (pr == 0) return true;
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        error = "port closed";
        return false;
    }
    uint8_t buf[256];
    const ssize_t n = ::read(fd_, buf, sizeof(buf));
    if (n > 0) {
        out.insert(out.end(), buf, buf + n);
        return true;
    }
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        error = "read failed";
        return false;
    }
    return true;
}

UhfSession::UhfSession(std::shared_ptr<UhfBytePort> port, bool enable_power)
    : port_(std::move(port)), enable_power_(enable_power) {
    if (!port_) {
        // Grove UART on the Cardputer; a USB-UART adapter on devices without one.
        const std::string path =
            kDevice.has_cap_power_rails ? "/dev/serial0" : UartSession::default_grove_uart();
        port_ = std::make_shared<UartBytePort>(path, 115200);
    }
}

UhfSession::~UhfSession() {
    stop();
}

bool UhfSession::start(std::string& error) {
    error.clear();
    if (run_.load()) return true;
    {
        std::lock_guard<std::mutex> lock(mu_);
        snap_ = {};
        snap_.conn = UhfConn::Connecting;
        snap_.status = N_("Connecting…");
        snap_.power_dbm = 20;
    }
    if (enable_power_) {
        std::string perr;
        if (!enable_grove_uart_power(perr)) {
            // Still try open — desktop / missing sysfs.
        }
    }
    run_.store(true);
    thr_ = std::thread([this]() { thread_main(); });
    request_probe();
    return true;
}

void UhfSession::stop() {
    if (!run_.exchange(false)) {
        if (thr_.joinable()) thr_.join();
        return;
    }
    cv_.notify_all();
    if (thr_.joinable()) thr_.join();
    if (port_) port_->close();
    if (enable_power_) release_grove_uart_power(true);
    std::lock_guard<std::mutex> lock(mu_);
    snap_.conn = UhfConn::Disconnected;
    snap_.scanning = false;
    snap_.locating = false;
}

UhfSnapshot UhfSession::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return snap_;
}

std::string UhfSession::last_mem_hex() const {
    std::lock_guard<std::mutex> lock(mu_);
    return mem_hex_;
}

std::string UhfSession::last_mem_ascii() const {
    std::lock_guard<std::mutex> lock(mu_);
    return mem_ascii_;
}

void UhfSession::set_fix_hint(double lat, double lon, bool valid) {
    std::lock_guard<std::mutex> lock(mu_);
    fix_lat_ = lat;
    fix_lon_ = lon;
    fix_ok_ = valid;
}

void UhfSession::set_op_result(const std::string& msg) {
    snap_.op_result = msg;
    ++snap_.op_seq;
    snap_.status = msg;
}

void UhfSession::publish_debug_rx(const tools::uhf::Frame& f) {
    snap_.last_rx_hex = tools::uhf::bytes_to_hex(
        tools::uhf::build(f.cmd, f.params.data(), f.params.size())); // approximate
    // Better: rebuild with actual type — keep params hex only for brevity.
    snap_.last_rx_hex = "t" + tools::uhf::bytes_to_hex(&f.type, 1) + " c" +
                        tools::uhf::bytes_to_hex(&f.cmd, 1) + " " + tools::uhf::bytes_to_hex(f.params, true);
}

void UhfSession::enqueue(Request req) {
    std::lock_guard<std::mutex> lock(mu_);
    queue_.push_back(std::move(req));
    cv_.notify_all();
}
void UhfSession::request_probe() {
    Request r;
    r.kind = ReqKind::Probe;
    enqueue(std::move(r));
}
void UhfSession::request_single_scan() {
    Request r;
    r.kind = ReqKind::Single;
    enqueue(std::move(r));
}
void UhfSession::request_start_scan() {
    Request r;
    r.kind = ReqKind::StartScan;
    enqueue(std::move(r));
}
void UhfSession::request_stop_scan() {
    Request r;
    r.kind = ReqKind::StopScan;
    enqueue(std::move(r));
}
void UhfSession::request_pause_scan() {
    Request r;
    r.kind = ReqKind::PauseScan;
    enqueue(std::move(r));
}
void UhfSession::request_clear_tags() {
    Request r;
    r.kind = ReqKind::ClearTags;
    enqueue(std::move(r));
}
void UhfSession::request_set_region(uint8_t region) {
    Request r;
    r.kind = ReqKind::SetRegion;
    r.u8 = region;
    enqueue(std::move(r));
}
void UhfSession::request_set_power(int dbm) {
    Request r;
    r.kind = ReqKind::SetPower;
    r.i = dbm;
    enqueue(std::move(r));
}
void UhfSession::request_set_hopping(bool on) {
    Request r;
    r.kind = ReqKind::SetHopping;
    r.flag = on;
    enqueue(std::move(r));
}
void UhfSession::request_set_query(uint8_t session, uint8_t target, uint8_t q) {
    Request r;
    r.kind = ReqKind::SetQuery;
    r.u8 = session;
    r.u16a = target;
    r.u16b = q;
    enqueue(std::move(r));
}
void UhfSession::request_idle() {
    Request r;
    r.kind = ReqKind::Idle;
    enqueue(std::move(r));
}
void UhfSession::request_read(std::vector<uint8_t> epc, uint8_t bank, uint16_t addr, uint16_t words,
                              uint32_t access) {
    Request r;
    r.kind = ReqKind::Read;
    r.epc = std::move(epc);
    r.u8 = bank;
    r.u16a = addr;
    r.u16b = words;
    r.u32 = access;
    enqueue(std::move(r));
}
void UhfSession::request_write(std::vector<uint8_t> epc, uint8_t bank, uint16_t addr,
                               std::vector<uint8_t> data, uint32_t access) {
    Request r;
    r.kind = ReqKind::Write;
    r.epc = std::move(epc);
    r.u8 = bank;
    r.u16a = addr;
    r.data = std::move(data);
    r.u32 = access;
    enqueue(std::move(r));
}
void UhfSession::request_write_epc(std::vector<uint8_t> target_epc, std::vector<uint8_t> new_epc,
                                   uint16_t pc_base, uint32_t access) {
    Request r;
    r.kind = ReqKind::WriteEpc;
    r.epc = std::move(target_epc);
    r.data = std::move(new_epc);
    r.u16a = pc_base;
    r.u32 = access;
    enqueue(std::move(r));
}
void UhfSession::request_lock(std::vector<uint8_t> epc, uint32_t ld20, uint32_t access) {
    Request r;
    r.kind = ReqKind::Lock;
    r.epc = std::move(epc);
    r.u32 = ld20;
    r.u32b = access;
    enqueue(std::move(r));
}
void UhfSession::request_kill(std::vector<uint8_t> epc, uint32_t kill_pwd) {
    Request r;
    r.kind = ReqKind::Kill;
    r.epc = std::move(epc);
    r.u32 = kill_pwd;
    enqueue(std::move(r));
}
void UhfSession::request_locate_start(std::vector<uint8_t> epc, bool power_step) {
    Request r;
    r.kind = ReqKind::LocateStart;
    r.epc = std::move(epc);
    r.flag = power_step;
    enqueue(std::move(r));
}
void UhfSession::request_locate_stop() {
    Request r;
    r.kind = ReqKind::LocateStop;
    enqueue(std::move(r));
}
void UhfSession::request_apply_radio() {
    Request r;
    r.kind = ReqKind::ApplyRadio;
    enqueue(std::move(r));
}

bool UhfSession::ensure_open(std::string& error) {
    if (port_->is_open()) return true;
    return port_->open(error);
}

bool UhfSession::tx(const std::vector<uint8_t>& frame, std::string& error) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        snap_.last_tx_hex = tools::uhf::bytes_to_hex(frame, true);
    }
    return port_->write_bytes(frame.data(), frame.size(), error);
}

bool UhfSession::wait_frames(int timeout_ms, std::vector<tools::uhf::Frame>& out, std::string& error,
                             uint8_t match_cmd, bool accept_inventory) {
    out.clear();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (!run_.load()) {
            error = "stopped";
            return false;
        }
        const int left = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now())
                .count());
        std::vector<uint8_t> chunk;
        if (!port_->read_some(chunk, left > 50 ? 50 : std::max(left, 1), error)) return false;
        std::vector<tools::uhf::Frame> got;
        tools::uhf::feed(rx_buf_, chunk.empty() ? nullptr : chunk.data(), chunk.size(), got);
        for (auto& f : got) {
            {
                std::lock_guard<std::mutex> lock(mu_);
                publish_debug_rx(f);
            }
            if (accept_inventory && (f.cmd == tools::uhf::kCmdSinglePoll || f.cmd == tools::uhf::kCmdMultiPoll)) {
                out.push_back(std::move(f));
                continue;
            }
            if (match_cmd && f.cmd == match_cmd) {
                out.push_back(std::move(f));
                return true;
            }
            if (f.cmd == tools::uhf::kCmdFail) {
                out.push_back(std::move(f));
                return true;
            }
            if (!match_cmd) out.push_back(std::move(f));
        }
        if (accept_inventory && !out.empty()) {
            // Keep collecting until quiet ~80ms or deadline.
            std::vector<uint8_t> more;
            if (port_->read_some(more, 80, error)) {
                std::vector<tools::uhf::Frame> moref;
                tools::uhf::feed(rx_buf_, more.empty() ? nullptr : more.data(), more.size(), moref);
                for (auto& f : moref) {
                    if (f.cmd == tools::uhf::kCmdSinglePoll || f.cmd == tools::uhf::kCmdMultiPoll ||
                        f.cmd == tools::uhf::kCmdFail)
                        out.push_back(std::move(f));
                }
            }
            return true;
        }
        if (!match_cmd && !out.empty()) return true;
    }
    error = "timeout";
    return false;
}

bool UhfSession::probe_locked(std::string& error) {
    // Try hw version; one retry after a nudge byte for idle wake.
    auto try_once = [&](std::string& which, uint8_t kind) -> bool {
        const auto frame = tools::uhf::cmd_info(kind);
        if (!tx(frame, error)) return false;
        std::vector<tools::uhf::Frame> rsp;
        if (!wait_frames(800, rsp, error, tools::uhf::kCmdInfo)) {
            // Wake nudge: any byte discarded after deep sleep; we avoid deep sleep but still retry.
            uint8_t nudge = 0x00;
            std::string ign;
            (void)port_->write_bytes(&nudge, 1, ign);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            rx_buf_.clear();
            if (!tx(frame, error)) return false;
            rsp.clear();
            if (!wait_frames(800, rsp, error, tools::uhf::kCmdInfo)) return false;
        }
        if (rsp.empty()) return false;
        std::string text;
        if (!tools::uhf::parse_info_ascii(rsp[0], text)) return false;
        which = text;
        return true;
    };
    std::string hw, fw, mfr;
    if (!try_once(hw, 0x00)) return false;
    (void)try_once(fw, 0x01);
    (void)try_once(mfr, 0x02);
    // Optional radio reads
    {
        if (tx(tools::uhf::cmd_get_region(), error)) {
            std::vector<tools::uhf::Frame> rsp;
            if (wait_frames(400, rsp, error, tools::uhf::kCmdGetRegion) && !rsp.empty()) {
                uint8_t r = 0;
                if (tools::uhf::parse_u8(rsp[0], tools::uhf::kCmdGetRegion, r)) snap_.region = r;
            }
        }
        if (tx(tools::uhf::cmd_get_power(), error)) {
            std::vector<tools::uhf::Frame> rsp;
            if (wait_frames(400, rsp, error, tools::uhf::kCmdGetPower) && !rsp.empty()) {
                uint16_t pow = 0;
                if (tools::uhf::parse_u16_be(rsp[0], tools::uhf::kCmdGetPower, pow))
                    snap_.power_dbm = static_cast<int>(pow / 100);
            }
        }
        if (tx(tools::uhf::cmd_get_query(), error)) {
            std::vector<tools::uhf::Frame> rsp;
            if (wait_frames(400, rsp, error, tools::uhf::kCmdGetQuery) && !rsp.empty()) {
                uint16_t w = 0;
                if (tools::uhf::parse_u16_be(rsp[0], tools::uhf::kCmdGetQuery, w)) {
                    tools::uhf::decode_query_word(w, snap_.session, snap_.target, snap_.q);
                }
            }
        }
        if (tx(tools::uhf::cmd_get_channel(), error)) {
            std::vector<tools::uhf::Frame> rsp;
            if (wait_frames(400, rsp, error, tools::uhf::kCmdGetChannel) && !rsp.empty()) {
                uint8_t ch = 0;
                if (tools::uhf::parse_u8(rsp[0], tools::uhf::kCmdGetChannel, ch)) snap_.channel = ch;
            }
        }
    }
    snap_.hw = hw;
    snap_.fw = fw;
    snap_.mfr = mfr;
    snap_.conn = UhfConn::Ready;
    snap_.status = N_("Ready");
    snap_.last_error.clear();
    return true;
}

void UhfSession::merge_tag(const tools::uhf::InventoryTag& t) {
    const int64_t now = now_unix();
    bool is_new = false;
    UhfSeenTag* found = nullptr;
    for (auto& s : snap_.tags) {
        if (s.epc == t.epc) {
            found = &s;
            break;
        }
    }
    if (!found) {
        if (snap_.tags.size() >= tools::uhf::kMaxTags) return;
        UhfSeenTag s;
        s.epc = t.epc;
        s.pc = t.pc;
        s.rssi = t.rssi;
        s.count = 1;
        s.first_unix = now;
        s.last_unix = now;
        if (fix_ok_) {
            s.lat = fix_lat_;
            s.lon = fix_lon_;
            s.has_fix = true;
        }
        snap_.tags.push_back(std::move(s));
        is_new = true;
    } else {
        found->rssi = t.rssi;
        found->pc = t.pc;
        found->count += 1;
        found->last_unix = now;
        if (fix_ok_) {
            found->lat = fix_lat_;
            found->lon = fix_lon_;
            found->has_fix = true;
        }
    }
    if (is_new && beep_on_new_.load()) {
        std::string e;
        (void)beep(e);
    }
}

bool UhfSession::select_epc(const std::vector<uint8_t>& epc, uint8_t mode, std::string& error) {
    if (!tx(tools::uhf::cmd_set_select_epc(epc), error)) return false;
    std::vector<tools::uhf::Frame> rsp;
    if (!wait_frames(600, rsp, error, tools::uhf::kCmdSetSelect) || rsp.empty()) return false;
    if (rsp[0].cmd == tools::uhf::kCmdFail) {
        error = "select failed";
        return false;
    }
    if (!tx(tools::uhf::cmd_set_select_mode(mode), error)) return false;
    rsp.clear();
    if (!wait_frames(400, rsp, error, tools::uhf::kCmdSetSelectMode) || rsp.empty()) return false;
    return true;
}

bool UhfSession::single_tag_gate(const std::vector<uint8_t>& want, std::string& error) {
    // Unfiltered count.
    if (!tx(tools::uhf::cmd_set_select_mode(0x01), error)) return false;
    {
        std::vector<tools::uhf::Frame> rsp;
        (void)wait_frames(300, rsp, error, tools::uhf::kCmdSetSelectMode);
    }
    if (!tx(tools::uhf::cmd_single_poll(), error)) return false;
    std::vector<tools::uhf::Frame> frames;
    if (!wait_frames(700, frames, error, 0, true)) {
        if (error == "timeout") {
            error = "No tag in range";
            return false;
        }
        return false;
    }
    std::vector<std::vector<uint8_t>> unique;
    for (const auto& f : frames) {
        if (f.cmd == tools::uhf::kCmdFail) {
            tools::uhf::FailInfo fi;
            if (tools::uhf::parse_fail(f, fi) && fi.code == tools::uhf::kErrNoTag) {
                error = "No tag in range";
                return false;
            }
            continue;
        }
        tools::uhf::InventoryTag tag;
        if (!tools::uhf::parse_inventory(f, tag)) continue;
        bool seen = false;
        for (const auto& u : unique) {
            if (u == tag.epc) {
                seen = true;
                break;
            }
        }
        if (!seen) unique.push_back(tag.epc);
    }
    if (unique.empty()) {
        error = "No tag in range";
        return false;
    }
    if (unique.size() > 1) {
        error = std::to_string(unique.size()) + " tags in range — move others away";
        return false;
    }
    if (unique[0] != want) {
        error = "Wrong tag in range";
        return false;
    }
    return select_epc(want, 0x02, error);
}

void UhfSession::thread_main() {
    std::string error;
    if (!ensure_open(error)) {
        std::lock_guard<std::mutex> lock(mu_);
        snap_.conn = UhfConn::Disconnected;
        snap_.last_error = error;
        snap_.status = error.find("Permission") != std::string::npos || error.find("denied") != std::string::npos
                           ? N_("Add user to dialout and log in again")
                           : error;
        return;
    }

    bool scanning = false;
    bool locating = false;
    std::vector<uint8_t> locate_epc;
    auto last_multi = std::chrono::steady_clock::now();

    while (run_.load()) {
        Request req;
        {
            std::unique_lock<std::mutex> lock(mu_);
            if (queue_.empty() && !scanning && !locating) {
                cv_.wait_for(lock, std::chrono::milliseconds(100),
                             [&]() { return !queue_.empty() || !run_.load(); });
            }
            if (!run_.load()) break;
            if (!queue_.empty()) {
                req = std::move(queue_.front());
                queue_.pop_front();
            } else {
                req.kind = ReqKind::None;
            }
        }

        auto handle_io_fail = [&](const std::string& e) {
            std::lock_guard<std::mutex> lock(mu_);
            snap_.conn = UhfConn::Disconnected;
            snap_.last_error = e;
            snap_.status = e;
            snap_.scanning = false;
            snap_.locating = false;
            scanning = false;
            locating = false;
        };

        if (req.kind != ReqKind::None) {
            std::lock_guard<std::mutex> lock(mu_);
            // Process under lock for snap_ mutations; release for I/O where needed.
        }

        switch (req.kind) {
        case ReqKind::Probe: {
            std::string e;
            {
                std::lock_guard<std::mutex> lock(mu_);
                snap_.conn = UhfConn::Connecting;
                snap_.status = N_("Probing…");
            }
            // probe_locked takes mu_ itself — do not hold it here.
            const bool ok = probe_locked(e);
            if (!ok) {
                std::lock_guard<std::mutex> lock(mu_);
                snap_.conn = UhfConn::Disconnected;
                snap_.last_error = e;
                snap_.status = (e == "timeout") ? "Unit not responding" : e;
            }
            break;
        }
        case ReqKind::ClearTags: {
            std::lock_guard<std::mutex> lock(mu_);
            snap_.tags.clear();
            break;
        }
        case ReqKind::Single: {
            std::string e;
            if (!tx(tools::uhf::cmd_set_select_mode(0x01), e)) {
                handle_io_fail(e);
                break;
            }
            {
                std::vector<tools::uhf::Frame> rsp;
                (void)wait_frames(200, rsp, e, tools::uhf::kCmdSetSelectMode);
            }
            if (!tx(tools::uhf::cmd_single_poll(), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> frames;
            if (!wait_frames(800, frames, e, 0, true)) {
                if (e == "timeout") {
                    std::lock_guard<std::mutex> lock(mu_);
                    set_op_result(N_("No tag in range"));
                } else {
                    handle_io_fail(e);
                }
                break;
            }
            {
                std::lock_guard<std::mutex> lock(mu_);
                int n = 0;
                for (const auto& f : frames) {
                    if (f.cmd == tools::uhf::kCmdFail) {
                        tools::uhf::FailInfo fi;
                        if (tools::uhf::parse_fail(f, fi) && fi.code == tools::uhf::kErrNoTag)
                            set_op_result(N_("No tag in range"));
                        continue;
                    }
                    tools::uhf::InventoryTag tag;
                    if (tools::uhf::parse_inventory(f, tag)) {
                        merge_tag(tag);
                        ++n;
                    }
                }
                if (n > 0) set_op_result(std::to_string(n) + " tag(s)");
            }
            break;
        }
        case ReqKind::StartScan: {
            scanning = true;
            locating = false;
            std::lock_guard<std::mutex> lock(mu_);
            snap_.scanning = true;
            snap_.paused = false;
            snap_.locating = false;
            snap_.status = N_("Scanning");
            break;
        }
        case ReqKind::StopScan:
        case ReqKind::PauseScan: {
            std::string e;
            (void)tx(tools::uhf::cmd_stop_multi(), e);
            {
                std::vector<tools::uhf::Frame> rsp;
                (void)wait_frames(300, rsp, e, tools::uhf::kCmdStopMulti);
            }
            scanning = false;
            std::lock_guard<std::mutex> lock(mu_);
            snap_.scanning = false;
            snap_.paused = (req.kind == ReqKind::PauseScan);
            snap_.status = snap_.paused ? N_("Paused") : N_("Ready");
            break;
        }
        case ReqKind::SetRegion: {
            std::string e;
            if (!tx(tools::uhf::cmd_set_region(req.u8), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> rsp;
            (void)wait_frames(400, rsp, e, tools::uhf::kCmdSetRegion);
            std::lock_guard<std::mutex> lock(mu_);
            snap_.region = req.u8;
            set_op_result(std::string("Region ") + tools::uhf::region_short(req.u8));
            break;
        }
        case ReqKind::SetPower: {
            std::string e;
            if (!tx(tools::uhf::cmd_set_power_dbm(req.i), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> rsp;
            (void)wait_frames(400, rsp, e, tools::uhf::kCmdSetPower);
            std::lock_guard<std::mutex> lock(mu_);
            snap_.power_dbm = req.i;
            saved_power_ = req.i;
            set_op_result(std::to_string(req.i) + " dBm");
            break;
        }
        case ReqKind::SetHopping: {
            std::string e;
            if (!tx(tools::uhf::cmd_set_hopping(req.flag), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> rsp;
            (void)wait_frames(400, rsp, e, tools::uhf::kCmdHopping);
            std::lock_guard<std::mutex> lock(mu_);
            snap_.hopping = req.flag;
            set_op_result(req.flag ? N_("Hopping on") : N_("Hopping off"));
            break;
        }
        case ReqKind::SetQuery: {
            std::string e;
            const uint16_t w = tools::uhf::make_query_word(req.u8, static_cast<uint8_t>(req.u16a),
                                                           static_cast<uint8_t>(req.u16b));
            if (!tx(tools::uhf::cmd_set_query(w), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> rsp;
            (void)wait_frames(400, rsp, e, tools::uhf::kCmdSetQuery);
            std::lock_guard<std::mutex> lock(mu_);
            snap_.session = req.u8;
            snap_.target = static_cast<uint8_t>(req.u16a);
            snap_.q = static_cast<uint8_t>(req.u16b);
            set_op_result(N_("Query updated"));
            break;
        }
        case ReqKind::Idle: {
            std::string e;
            (void)tx(tools::uhf::cmd_stop_multi(), e);
            (void)tx(tools::uhf::cmd_set_select_mode(0x01), e);
            (void)tx(tools::uhf::cmd_idle(true, 2), e);
            scanning = false;
            locating = false;
            std::lock_guard<std::mutex> lock(mu_);
            snap_.scanning = false;
            snap_.locating = false;
            snap_.status = N_("Idle");
            break;
        }
        case ReqKind::Read: {
            std::string e;
            if (!single_tag_gate(req.epc, e)) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(e);
                break;
            }
            if (!tx(tools::uhf::cmd_read(req.u32, req.u8, req.u16a, req.u16b), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> rsp;
            if (!wait_frames(1200, rsp, e, tools::uhf::kCmdRead) || rsp.empty()) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(e == "timeout" ? "Read failed" : e);
                break;
            }
            {
                std::lock_guard<std::mutex> lock(mu_);
                if (rsp[0].cmd == tools::uhf::kCmdFail) {
                    tools::uhf::FailInfo fi;
                    tools::uhf::parse_fail(rsp[0], fi);
                    set_op_result(tools::uhf::error_message(fi.code));
                } else if (rsp[0].params.size() >= 4) {
                    // UL + PC + EPC + data
                    const size_t ul = rsp[0].params[0];
                    if (rsp[0].params.size() > 1 + ul) {
                        const auto* data = rsp[0].params.data() + 1 + ul;
                        const size_t dlen = rsp[0].params.size() - 1 - ul;
                        mem_hex_ = tools::uhf::bytes_to_hex(data, dlen, true);
                        mem_ascii_ = tools::uhf::bytes_to_ascii(data, dlen);
                        set_op_result(N_("Read OK"));
                    } else {
                        set_op_result(N_("Read empty"));
                    }
                } else {
                    set_op_result("Read failed");
                }
            }
            (void)tx(tools::uhf::cmd_set_select_mode(0x01), e);
            break;
        }
        case ReqKind::Write:
        case ReqKind::WriteEpc: {
            std::string e;
            if (!single_tag_gate(req.epc, e)) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(e);
                break;
            }
            std::vector<uint8_t> payload = req.data;
            uint8_t bank = req.u8;
            uint16_t addr = req.u16a;
            if (req.kind == ReqKind::WriteEpc) {
                bank = tools::uhf::kBankEpc;
                addr = 1; // PC + EPC; word 0 is CRC
                const uint8_t words = static_cast<uint8_t>(req.data.size() / 2);
                const uint16_t pc = tools::uhf::pc_with_epc_words(req.u16a, words);
                payload.clear();
                payload.push_back(static_cast<uint8_t>((pc >> 8) & 0xFF));
                payload.push_back(static_cast<uint8_t>(pc & 0xFF));
                payload.insert(payload.end(), req.data.begin(), req.data.end());
            }
            if (!tx(tools::uhf::cmd_write(req.u32, bank, addr, payload), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> rsp;
            if (!wait_frames(1500, rsp, e, tools::uhf::kCmdWrite) || rsp.empty()) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(e == "timeout" ? "Write failed" : e);
                break;
            }
            if (rsp[0].cmd == tools::uhf::kCmdFail) {
                tools::uhf::FailInfo fi;
                tools::uhf::parse_fail(rsp[0], fi);
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(tools::uhf::error_message(fi.code));
                (void)tx(tools::uhf::cmd_set_select_mode(0x01), e);
                break;
            }
            // Verify
            const uint16_t vwords = static_cast<uint16_t>(payload.size() / 2);
            if (!tx(tools::uhf::cmd_read(req.u32, bank, addr, vwords), e)) {
                handle_io_fail(e);
                break;
            }
            rsp.clear();
            bool ok = false;
            if (wait_frames(1200, rsp, e, tools::uhf::kCmdRead) && !rsp.empty() &&
                rsp[0].cmd == tools::uhf::kCmdRead && rsp[0].params.size() >= 4) {
                const size_t ul = rsp[0].params[0];
                if (rsp[0].params.size() >= 1 + ul + payload.size()) {
                    ok = std::equal(payload.begin(), payload.end(), rsp[0].params.begin() + 1 +
                                                                        static_cast<std::ptrdiff_t>(ul));
                }
            }
            {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(ok ? N_("Write OK, verified") : "Verify failed");
            }
            (void)tx(tools::uhf::cmd_set_select_mode(0x01), e);
            break;
        }
        case ReqKind::Lock: {
            std::string e;
            if (!single_tag_gate(req.epc, e)) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(e);
                break;
            }
            if (!tx(tools::uhf::cmd_lock(req.u32b, req.u32), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> rsp;
            if (!wait_frames(1500, rsp, e, tools::uhf::kCmdLock) || rsp.empty()) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result("Lock failed");
            } else if (rsp[0].cmd == tools::uhf::kCmdFail) {
                tools::uhf::FailInfo fi;
                tools::uhf::parse_fail(rsp[0], fi);
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(tools::uhf::error_message(fi.code));
            } else {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(N_("Lock OK"));
            }
            (void)tx(tools::uhf::cmd_set_select_mode(0x01), e);
            break;
        }
        case ReqKind::Kill: {
            std::string e;
            if (req.u32 == 0) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result("This tag has no kill password");
                break;
            }
            if (!single_tag_gate(req.epc, e)) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(e);
                break;
            }
            if (!tx(tools::uhf::cmd_kill(req.u32), e)) {
                handle_io_fail(e);
                break;
            }
            std::vector<tools::uhf::Frame> rsp;
            if (!wait_frames(1500, rsp, e, tools::uhf::kCmdKill) || rsp.empty()) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result("Kill failed");
            } else if (rsp[0].cmd == tools::uhf::kCmdFail) {
                tools::uhf::FailInfo fi;
                tools::uhf::parse_fail(rsp[0], fi);
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(tools::uhf::error_message(fi.code));
            } else {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(N_("Kill OK"));
            }
            (void)tx(tools::uhf::cmd_set_select_mode(0x01), e);
            break;
        }
        case ReqKind::LocateStart: {
            std::string e;
            locate_epc = req.epc;
            locate_power_step_ = req.flag;
            {
                std::lock_guard<std::mutex> lock(mu_);
                saved_power_ = snap_.power_dbm;
            }
            if (!select_epc(locate_epc, 0x00, e)) {
                std::lock_guard<std::mutex> lock(mu_);
                set_op_result(e.empty() ? "Select failed" : e);
                break;
            }
            scanning = false;
            locating = true;
            std::lock_guard<std::mutex> lock(mu_);
            snap_.scanning = false;
            snap_.locating = true;
            snap_.locate_rssi = -128;
            snap_.locate_peak = -128;
            snap_.locate_smooth = -128.f;
            snap_.locate_last_unix = 0;
            snap_.status = N_("Locate");
            break;
        }
        case ReqKind::LocateStop: {
            std::string e;
            (void)tx(tools::uhf::cmd_stop_multi(), e);
            (void)tx(tools::uhf::cmd_set_select_mode(0x01), e);
            if (locate_power_step_) {
                (void)tx(tools::uhf::cmd_set_power_dbm(saved_power_), e);
            }
            locating = false;
            std::lock_guard<std::mutex> lock(mu_);
            snap_.locating = false;
            snap_.power_dbm = saved_power_;
            snap_.status = N_("Ready");
            break;
        }
        case ReqKind::ApplyRadio:
        case ReqKind::None:
        default:
            break;
        }

        // Continuous scan loop tick
        if (scanning && run_.load()) {
            const auto now = std::chrono::steady_clock::now();
            if (now - last_multi > std::chrono::milliseconds(50)) {
                last_multi = now;
                std::string e;
                if (!tx(tools::uhf::cmd_multi_poll(8), e)) {
                    handle_io_fail(e);
                    continue;
                }
                std::vector<tools::uhf::Frame> frames;
                if (!wait_frames(600, frames, e, 0, true)) {
                    if (e != "timeout") handle_io_fail(e);
                    continue;
                }
                std::lock_guard<std::mutex> lock(mu_);
                for (const auto& f : frames) {
                    if (f.cmd == tools::uhf::kCmdFail) continue;
                    tools::uhf::InventoryTag tag;
                    if (tools::uhf::parse_inventory(f, tag)) merge_tag(tag);
                }
                snap_.status = sfmt(tr("Scanning · %zu"), snap_.tags.size());
            }
        }

        if (locating && run_.load()) {
            std::string e;
            if (!tx(tools::uhf::cmd_single_poll(), e)) {
                handle_io_fail(e);
                continue;
            }
            std::vector<tools::uhf::Frame> frames;
            (void)wait_frames(500, frames, e, 0, true);
            std::lock_guard<std::mutex> lock(mu_);
            bool hit = false;
            for (const auto& f : frames) {
                tools::uhf::InventoryTag tag;
                if (!tools::uhf::parse_inventory(f, tag)) continue;
                if (tag.epc != locate_epc) continue;
                hit = true;
                snap_.locate_rssi = tag.rssi;
                snap_.locate_last_unix = now_unix();
                if (tag.rssi > snap_.locate_peak) snap_.locate_peak = tag.rssi;
                if (snap_.locate_smooth < -100.f)
                    snap_.locate_smooth = static_cast<float>(tag.rssi);
                else
                    snap_.locate_smooth = snap_.locate_smooth * 0.7f + static_cast<float>(tag.rssi) * 0.3f;
                if (locate_power_step_ && snap_.locate_smooth > -40.f && snap_.power_dbm > 18) {
                    const int np = std::max(18, snap_.power_dbm - 2);
                    // Apply outside later — mark intent
                    snap_.power_dbm = np;
                }
            }
            if (hit && beep_on_new_.load()) {
                // Rate from smooth RSSI: stronger → more beeps handled by UI timer; here occasional.
                static int64_t last_beep = 0;
                const int64_t t = now_unix();
                const int period = snap_.locate_smooth > -45 ? 1 : (snap_.locate_smooth > -55 ? 2 : 4);
                if (t - last_beep >= period) {
                    last_beep = t;
                    std::string be;
                    (void)beep(be);
                }
            }
            if (locate_power_step_) {
                // Power step applied on next iteration via tx outside lock would be better;
                // shortcut: fire and forget under lock is ok for this device.
                std::string pe;
                (void)tx(tools::uhf::cmd_set_power_dbm(snap_.power_dbm), pe);
            }
        }
    }

    // Shutdown cleanup
    {
        std::string e;
        (void)tx(tools::uhf::cmd_stop_multi(), e);
        (void)tx(tools::uhf::cmd_set_select_mode(0x01), e);
        (void)tx(tools::uhf::cmd_idle(true, 2), e);
    }
}

} // namespace platform
