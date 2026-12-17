#include "uhf_frame.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace tools::uhf;

static int fail(const char* m) {
    std::printf("uhf_frame_test: FAIL %s\n", m);
    return 1;
}

static bool eq_bytes(const std::vector<uint8_t>& a, const std::initializer_list<uint8_t>& b) {
    if (a.size() != b.size()) return false;
    size_t i = 0;
    for (uint8_t x : b) {
        if (a[i++] != x) return false;
    }
    return true;
}

int main() {
    // Documented command frames (checksum from type..params).
    if (!eq_bytes(cmd_single_poll(), {0xBB, 0x00, 0x22, 0x00, 0x00, 0x22, 0x7E}))
        return fail("single poll");
    if (!eq_bytes(cmd_multi_poll(0x2710), {0xBB, 0x00, 0x27, 0x00, 0x03, 0x22, 0x27, 0x10, 0x83, 0x7E}))
        return fail("multi poll");
    if (!eq_bytes(cmd_info(0x00), {0xBB, 0x00, 0x03, 0x00, 0x01, 0x00, 0x04, 0x7E}))
        return fail("hw info");
    if (!eq_bytes(cmd_set_region(0x01), {0xBB, 0x00, 0x07, 0x00, 0x01, 0x01, 0x09, 0x7E}))
        return fail("region");
    if (!eq_bytes(cmd_set_power_dbm(20), {0xBB, 0x00, 0xB6, 0x00, 0x02, 0x07, 0xD0, 0x8F, 0x7E}))
        return fail("power 20");
    if (!eq_bytes(cmd_stop_multi(), {0xBB, 0x00, 0x28, 0x00, 0x00, 0x28, 0x7E}))
        return fail("stop");

    // No-tag error frame
    {
        std::vector<uint8_t> rx;
        std::vector<Frame> out;
        const uint8_t raw[] = {0xBB, 0x01, 0xFF, 0x00, 0x01, 0x15, 0x16, 0x7E};
        feed(rx, raw, sizeof(raw), out);
        if (out.size() != 1) return fail("no-tag count");
        FailInfo fi;
        if (!parse_fail(out[0], fi) || fi.code != 0x15) return fail("no-tag parse");
    }

    // Inventory body: RSSI -55, PC 3400, EPC 3075…0D70, CRC 3A76
    {
        // Build a valid notification: type 02 cmd 22 PL=0x0011 params...
        const uint8_t params[] = {0xC9, 0x34, 0x00, 0x30, 0x75, 0x1F, 0xEB, 0x70, 0x5C, 0x59,
                                  0x04, 0xE3, 0xD5, 0x0D, 0x70, 0x3A, 0x76};
        const uint8_t sum = checksum(0x02, 0x22, params, sizeof(params));
        std::vector<uint8_t> frame = {0xBB, 0x02, 0x22, 0x00, 0x11};
        frame.insert(frame.end(), params, params + sizeof(params));
        frame.push_back(sum);
        frame.push_back(0x7E);

        std::vector<uint8_t> rx;
        std::vector<Frame> out;
        // Slice feed
        for (uint8_t b : frame) {
            feed(rx, &b, 1, out);
        }
        if (out.size() != 1) return fail("inv slice count");
        InventoryTag tag;
        if (!parse_inventory(out[0], tag)) return fail("inv parse");
        if (tag.rssi != static_cast<int8_t>(0xC9)) return fail("rssi");
        if (tag.pc != 0x3400) return fail("pc");
        if (tag.epc.size() != 12) return fail("epc len");
        if (tag.crc != 0x3A76) return fail("crc");
    }

    // Bad checksum dropped
    {
        std::vector<uint8_t> rx;
        std::vector<Frame> out;
        const uint8_t bad[] = {0xBB, 0x00, 0x22, 0x00, 0x00, 0x00, 0x7E};
        feed(rx, bad, sizeof(bad), out);
        if (!out.empty()) return fail("bad checksum accepted");
    }

    // Two frames back-to-back
    {
        auto a = cmd_single_poll();
        auto b = cmd_stop_multi();
        // These are host cmds; feed as if echoed — still parseable as frames
        std::vector<uint8_t> rx;
        std::vector<Frame> out;
        std::vector<uint8_t> both = a;
        both.insert(both.end(), b.begin(), b.end());
        feed(rx, both.data(), both.size(), out);
        if (out.size() != 2) return fail("back-to-back");
    }

    // Noise before BB skipped
    {
        std::vector<uint8_t> rx;
        std::vector<Frame> out;
        std::vector<uint8_t> noisy = {0x00, 0xFF, 0x11};
        auto f = cmd_stop_multi();
        noisy.insert(noisy.end(), f.begin(), f.end());
        feed(rx, noisy.data(), noisy.size(), out);
        if (out.size() != 1 || out[0].cmd != kCmdStopMulti) return fail("resync");
    }

    // Query word 0x1020
    {
        uint8_t session = 0, target = 0, q = 0;
        decode_query_word(0x1020, session, target, q);
        if (session != 0 || target != 0 || q != 4) return fail("decode query");
        if (make_query_word(0, 0, 4) != 0x1020) return fail("make query");
    }

    // Lock access password payload
    {
        const uint32_t ld =
            make_lock_payload(0, 0, 2, 2, 0, 0, 0, 0, 0, 0);
        if (ld != kLockAccessPwd) {
            std::printf("lock got %06X want %06X\n", ld, kLockAccessPwd);
            return fail("lock payload");
        }
    }

    // PC length update
    {
        const uint16_t pc = pc_with_epc_words(0x0000, 6);
        if (epc_words_from_pc(pc) != 6) return fail("pc words");
        if ((pc & 0xF800) != 0x3000) return fail("pc field"); // 6<<11 = 0x3000
    }

    // Hex validation
    {
        std::vector<uint8_t> out;
        std::string err;
        if (validate_write_hex("ABC", out, err)) return fail("odd ok");
        if (validate_write_hex("GG", out, err)) return fail("bad nibble ok");
        if (!validate_write_hex("1234", out, err) || out.size() != 2) return fail("good hex");
        std::string longhex(65 * 2, 'A'); // 65 bytes = not words? 65*2 chars = 65 bytes odd words
        // 66 bytes = 33 words > 32
        longhex.assign(66 * 2, 'A');
        if (validate_write_hex(longhex, out, err)) return fail("over 32");
    }

    // Proximity estimate: stronger → closer (clamped).
    if (approx_cm_from_rssi(-30) > approx_cm_from_rssi(-60)) return fail("cm order");
    if (approx_cm_from_rssi(-30) < 1 || approx_cm_from_rssi(-70) > 120) return fail("cm range");

    std::printf("uhf_frame_test ok\n");
    return 0;
}
