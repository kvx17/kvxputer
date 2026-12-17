#include "uhf_frame.h"
#include "uhf_session.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

using namespace tools::uhf;
using platform::UhfBytePort;
using platform::UhfSession;

static int fail(const char* m) {
    std::printf("uhf_session_test: FAIL %s\n", m);
    return 1;
}

// Scripted duplex port: UI writes go to tx log; scripted RX is drained by read_some.
class ScriptedPort final : public UhfBytePort {
public:
    std::mutex mu;
    std::vector<uint8_t> rx_q;
    std::vector<std::vector<uint8_t>> tx_log;
    bool fail_open{false};
    bool fail_io{false};

    bool open(std::string& error) override {
        if (fail_open) {
            error = "open failed";
            return false;
        }
        open_ = true;
        return true;
    }
    void close() override { open_ = false; }
    bool is_open() const override { return open_; }
    bool write_bytes(const uint8_t* data, size_t len, std::string& error) override {
        if (fail_io) {
            error = "write failed";
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mu);
            tx_log.emplace_back(data, data + len);
        }
        // Auto-respond outside the tx_log lock (push_rsp takes mu).
        if (len >= 5 && data[0] == 0xBB && data[2] == kCmdInfo) {
            const char* text = "M100 V1.00";
            std::vector<uint8_t> params;
            params.push_back(data[5]);
            params.insert(params.end(), text, text + std::strlen(text));
            push_rsp(kCmdInfo, params);
        } else if (len >= 5 && data[2] == kCmdGetRegion) {
            push_rsp(kCmdGetRegion, {0x03});
        } else if (len >= 5 && data[2] == kCmdGetPower) {
            push_rsp(kCmdGetPower, {0x07, 0xD0});
        } else if (len >= 5 && data[2] == kCmdGetQuery) {
            push_rsp(kCmdGetQuery, {0x10, 0x20});
        } else if (len >= 5 && data[2] == kCmdGetChannel) {
            push_rsp(kCmdGetChannel, {0x01});
        } else if (len >= 5 && data[2] == kCmdSetSelectMode) {
            push_rsp(kCmdSetSelectMode, {0x00});
        } else if (len >= 5 && data[2] == kCmdSetSelect) {
            push_rsp(kCmdSetSelect, {0x00});
        } else if (len >= 5 && data[2] == kCmdSinglePoll) {
            if (poll_tags == 0) {
                push_fail(0x15);
            } else if (poll_tags == 1) {
                push_inv(epc_a);
            } else {
                push_inv(epc_a);
                push_inv(epc_b);
            }
        } else if (len >= 5 && data[2] == kCmdWrite) {
            std::vector<uint8_t> params = {0x0E, 0x34, 0x00};
            params.insert(params.end(), epc_a.begin(), epc_a.end());
            params.push_back(0x00);
            push_rsp(kCmdWrite, params);
        } else if (len >= 5 && data[2] == kCmdRead) {
            std::vector<uint8_t> params = {0x0E, 0x34, 0x00};
            params.insert(params.end(), epc_a.begin(), epc_a.end());
            params.insert(params.end(), verify_data.begin(), verify_data.end());
            push_rsp(kCmdRead, params);
        } else if (len >= 5 && data[2] == kCmdMultiPoll) {
            push_inv(epc_a);
        } else if (len >= 5 && data[2] == kCmdStopMulti) {
            push_rsp(kCmdStopMulti, {0x00});
        } else if (len >= 5 && data[2] == kCmdIdle) {
            push_rsp(kCmdIdle, {0x00});
        }
        return true;
    }
    bool read_some(std::vector<uint8_t>& out, int timeout_ms, std::string& error) override {
        if (fail_io) {
            error = "read failed";
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mu);
            if (!rx_q.empty()) {
                out.insert(out.end(), rx_q.begin(), rx_q.end());
                rx_q.clear();
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeout_ms, 20)));
        return true;
    }

    void push_rsp(uint8_t cmd, const std::vector<uint8_t>& params) {
        std::vector<uint8_t> f = {0xBB, 0x01, cmd, static_cast<uint8_t>((params.size() >> 8) & 0xFF),
                                  static_cast<uint8_t>(params.size() & 0xFF)};
        f.insert(f.end(), params.begin(), params.end());
        f.push_back(checksum(0x01, cmd, params.data(), params.size()));
        f.push_back(0x7E);
        std::lock_guard<std::mutex> lock(mu);
        rx_q.insert(rx_q.end(), f.begin(), f.end());
    }
    void push_fail(uint8_t code) { push_rsp(kCmdFail, {code}); }
    void push_inv(const std::vector<uint8_t>& epc) {
        std::vector<uint8_t> params;
        params.push_back(0xC9);
        params.push_back(0x34);
        params.push_back(0x00);
        params.insert(params.end(), epc.begin(), epc.end());
        params.push_back(0x3A);
        params.push_back(0x76);
        std::vector<uint8_t> f = {0xBB, 0x02, kCmdSinglePoll,
                                  static_cast<uint8_t>((params.size() >> 8) & 0xFF),
                                  static_cast<uint8_t>(params.size() & 0xFF)};
        f.insert(f.end(), params.begin(), params.end());
        f.push_back(checksum(0x02, kCmdSinglePoll, params.data(), params.size()));
        f.push_back(0x7E);
        std::lock_guard<std::mutex> lock(mu);
        rx_q.insert(rx_q.end(), f.begin(), f.end());
    }

    int poll_tags{1};
    std::vector<uint8_t> epc_a = {0x30, 0x75, 0x1F, 0xEB, 0x70, 0x5C, 0x59, 0x04, 0xE3, 0xD5, 0x0D, 0x70};
    std::vector<uint8_t> epc_b = {0xE2, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA};
    std::vector<uint8_t> verify_data = {0x12, 0x34};

private:
    bool open_{false};
};

static bool wait_ready(UhfSession& s, int ms = 2000) {
    for (int i = 0; i < ms / 50; ++i) {
        auto sn = s.snapshot();
        if (sn.conn == platform::UhfConn::Ready) return true;
        if (sn.conn == platform::UhfConn::Disconnected && i > 5) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

int main() {
    // Probe timeout / disconnect
    {
        auto port = std::make_shared<ScriptedPort>();
        port->fail_open = true;
        UhfSession sess(port, false);
        std::string e;
        sess.start(e);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        auto sn = sess.snapshot();
        if (sn.conn != platform::UhfConn::Disconnected) return fail("expected disconnect on open fail");
        sess.stop();
    }

    // Probe + single inventory merges
    {
        auto port = std::make_shared<ScriptedPort>();
        port->poll_tags = 1;
        UhfSession sess(port, false);
        sess.set_beep_on_new(false);
        std::string e;
        sess.start(e);
        if (!wait_ready(sess)) return fail("probe ready");
        sess.request_single_scan();
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        sess.request_single_scan();
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        auto sn = sess.snapshot();
        if (sn.tags.size() != 1) return fail("merge unique");
        if (sn.tags[0].count < 2) return fail("merge count");
        sess.stop();
    }

    // Empty field 0x15
    {
        auto port = std::make_shared<ScriptedPort>();
        port->poll_tags = 0;
        UhfSession sess(port, false);
        sess.set_beep_on_new(false);
        std::string e;
        sess.start(e);
        if (!wait_ready(sess)) return fail("probe2");
        sess.request_single_scan();
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        auto sn = sess.snapshot();
        if (sn.op_result.find("No tag") == std::string::npos && sn.tags.size() != 0)
            return fail("empty field");
        sess.stop();
    }

    // Write refuses with 2 tags
    {
        auto port = std::make_shared<ScriptedPort>();
        port->poll_tags = 2;
        UhfSession sess(port, false);
        sess.set_beep_on_new(false);
        std::string e;
        sess.start(e);
        if (!wait_ready(sess)) return fail("probe3");
        const size_t writes_before = port->tx_log.size();
        sess.request_write(port->epc_a, kBankUser, 0, {0x12, 0x34}, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        auto sn = sess.snapshot();
        if (sn.op_result.find("tags in range") == std::string::npos) return fail("multi refuse");
        bool saw_write = false;
        {
            std::lock_guard<std::mutex> lock(port->mu);
            for (size_t i = writes_before; i < port->tx_log.size(); ++i) {
                const auto& f = port->tx_log[i];
                if (f.size() > 2 && f[2] == kCmdWrite) saw_write = true;
            }
        }
        if (saw_write) return fail("wrote with 2 tags");
        sess.stop();
    }

    // Write with 1 tag: select then write then read
    {
        auto port = std::make_shared<ScriptedPort>();
        port->poll_tags = 1;
        port->verify_data = {0x12, 0x34};
        UhfSession sess(port, false);
        sess.set_beep_on_new(false);
        std::string e;
        sess.start(e);
        if (!wait_ready(sess)) return fail("probe4");
        sess.request_write(port->epc_a, kBankUser, 0, {0x12, 0x34}, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        auto sn = sess.snapshot();
        bool saw_sel = false, saw_wr = false, saw_rd = false;
        for (const auto& f : port->tx_log) {
            if (f.size() > 2 && f[2] == kCmdSetSelect) saw_sel = true;
            if (f.size() > 2 && f[2] == kCmdWrite) saw_wr = true;
            if (f.size() > 2 && f[2] == kCmdRead) saw_rd = true;
        }
        if (!saw_sel || !saw_wr || !saw_rd) return fail("write path cmds");
        if (sn.op_result.find("verified") == std::string::npos &&
            sn.op_result.find("OK") == std::string::npos)
            return fail("write result");
        sess.stop();
    }

    std::printf("uhf_session_test ok\n");
    return 0;
}
