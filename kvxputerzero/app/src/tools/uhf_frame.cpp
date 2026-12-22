#include "uhf_frame.h"

#include <cctype>
#include <cstdio>

namespace tools {
namespace uhf {
namespace {

void push_u16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
    v.push_back(static_cast<uint8_t>(x & 0xFF));
}

void push_u32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(static_cast<uint8_t>((x >> 24) & 0xFF));
    v.push_back(static_cast<uint8_t>((x >> 16) & 0xFF));
    v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
    v.push_back(static_cast<uint8_t>(x & 0xFF));
}

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

uint8_t checksum(uint8_t type, uint8_t cmd, const uint8_t* params, size_t len) {
    unsigned sum = type + cmd;
    sum += static_cast<uint8_t>((len >> 8) & 0xFF);
    sum += static_cast<uint8_t>(len & 0xFF);
    for (size_t i = 0; i < len; ++i) sum += params[i];
    return static_cast<uint8_t>(sum & 0xFF);
}

std::vector<uint8_t> build(uint8_t cmd, const uint8_t* params, size_t len) {
    std::vector<uint8_t> out;
    out.reserve(7 + len);
    out.push_back(kHdr);
    out.push_back(kTypeCmd);
    out.push_back(cmd);
    out.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(len & 0xFF));
    for (size_t i = 0; i < len; ++i) out.push_back(params[i]);
    out.push_back(checksum(kTypeCmd, cmd, params, len));
    out.push_back(kEnd);
    return out;
}

bool feed(std::vector<uint8_t>& rx_buf, const uint8_t* data, size_t len, std::vector<Frame>& out) {
    if (data && len) rx_buf.insert(rx_buf.end(), data, data + len);
    while (true) {
        size_t start = 0;
        while (start < rx_buf.size() && rx_buf[start] != kHdr) ++start;
        if (start > 0) rx_buf.erase(rx_buf.begin(), rx_buf.begin() + static_cast<std::ptrdiff_t>(start));
        if (rx_buf.size() < 7) return true;
        const uint8_t type = rx_buf[1];
        const uint8_t cmd = rx_buf[2];
        const size_t pl = (static_cast<size_t>(rx_buf[3]) << 8) | rx_buf[4];
        const size_t need = 7 + pl;
        if (rx_buf.size() < need) return true;
        if (rx_buf[need - 1] != kEnd) {
            // Bad framing — drop header and resync.
            rx_buf.erase(rx_buf.begin());
            continue;
        }
        const uint8_t* params = pl ? &rx_buf[5] : nullptr;
        const uint8_t got_sum = rx_buf[5 + pl];
        const uint8_t want = checksum(type, cmd, params, pl);
        if (got_sum == want) {
            Frame f;
            f.type = type;
            f.cmd = cmd;
            if (pl) f.params.assign(rx_buf.begin() + 5, rx_buf.begin() + 5 + static_cast<std::ptrdiff_t>(pl));
            out.push_back(std::move(f));
        }
        rx_buf.erase(rx_buf.begin(), rx_buf.begin() + static_cast<std::ptrdiff_t>(need));
    }
}

uint8_t epc_words_from_pc(uint16_t pc) {
    return static_cast<uint8_t>((pc >> 11) & 0x1F);
}

uint16_t pc_with_epc_words(uint16_t pc, uint8_t words) {
    return static_cast<uint16_t>((pc & 0x07FF) | (static_cast<uint16_t>(words & 0x1F) << 11));
}

bool parse_inventory(const Frame& f, InventoryTag& tag) {
    if (f.cmd != kCmdSinglePoll && f.cmd != kCmdMultiPoll) return false;
    if (f.type != kTypeRsp && f.type != kTypeNtf && f.type != kTypeCmd) return false;
    if (f.params.size() < 5) return false;
    tag.rssi = static_cast<int8_t>(f.params[0]);
    tag.pc = static_cast<uint16_t>((f.params[1] << 8) | f.params[2]);
    const size_t epc_len = static_cast<size_t>(epc_words_from_pc(tag.pc)) * 2;
    if (f.params.size() < 3 + epc_len + 2) {
        // Fallback: treat remaining-minus-CRC as EPC when PC length is wrong/missing.
        if (f.params.size() < 5) return false;
        const size_t alt = f.params.size() - 5;
        tag.epc.assign(f.params.begin() + 3, f.params.begin() + 3 + static_cast<std::ptrdiff_t>(alt));
        tag.crc = static_cast<uint16_t>((f.params[f.params.size() - 2] << 8) | f.params[f.params.size() - 1]);
        return !tag.epc.empty();
    }
    tag.epc.assign(f.params.begin() + 3, f.params.begin() + 3 + static_cast<std::ptrdiff_t>(epc_len));
    tag.crc = static_cast<uint16_t>((f.params[3 + epc_len] << 8) | f.params[4 + epc_len]);
    return true;
}

bool parse_fail(const Frame& f, FailInfo& info) {
    if (f.cmd != kCmdFail || f.params.empty()) return false;
    info.code = f.params[0];
    info.has_tag = false;
    info.pc = 0;
    info.epc.clear();
    // error + UL + PC + EPC
    if (f.params.size() >= 4) {
        const size_t ul = f.params[1];
        if (ul >= 2 && f.params.size() >= 2 + ul) {
            info.has_tag = true;
            info.pc = static_cast<uint16_t>((f.params[2] << 8) | f.params[3]);
            info.epc.assign(f.params.begin() + 4, f.params.begin() + 2 + static_cast<std::ptrdiff_t>(ul));
        }
    }
    return true;
}

bool parse_info_ascii(const Frame& f, std::string& text) {
    if (f.cmd != kCmdInfo || f.params.size() < 2) return false;
    // params[0] = info type, rest ASCII
    text.assign(reinterpret_cast<const char*>(f.params.data() + 1), f.params.size() - 1);
    while (!text.empty() && (text.back() == '\0' || text.back() == ' ')) text.pop_back();
    return true;
}

bool parse_ok_byte(const Frame& f, uint8_t expect_cmd) {
    return f.cmd == expect_cmd && f.params.size() == 1 && f.params[0] == 0x00;
}

bool parse_u16_be(const Frame& f, uint8_t expect_cmd, uint16_t& v) {
    if (f.cmd != expect_cmd || f.params.size() < 2) return false;
    v = static_cast<uint16_t>((f.params[0] << 8) | f.params[1]);
    return true;
}

bool parse_u8(const Frame& f, uint8_t expect_cmd, uint8_t& v) {
    if (f.cmd != expect_cmd || f.params.empty()) return false;
    v = f.params[0];
    return true;
}

std::vector<uint8_t> cmd_info(uint8_t which) {
    return build(kCmdInfo, &which, 1);
}

std::vector<uint8_t> cmd_single_poll() {
    return build(kCmdSinglePoll);
}

std::vector<uint8_t> cmd_multi_poll(uint16_t count) {
    uint8_t p[3] = {0x22, static_cast<uint8_t>((count >> 8) & 0xFF), static_cast<uint8_t>(count & 0xFF)};
    return build(kCmdMultiPoll, p, 3);
}

std::vector<uint8_t> cmd_stop_multi() {
    return build(kCmdStopMulti);
}

std::vector<uint8_t> cmd_set_region(uint8_t region) {
    return build(kCmdSetRegion, &region, 1);
}

std::vector<uint8_t> cmd_get_region() {
    return build(kCmdGetRegion);
}

std::vector<uint8_t> cmd_set_power_dbm(int dbm) {
    if (dbm < 18) dbm = 18;
    if (dbm > 26) dbm = 26;
    const uint16_t pow = static_cast<uint16_t>(dbm * 100);
    uint8_t p[2] = {static_cast<uint8_t>((pow >> 8) & 0xFF), static_cast<uint8_t>(pow & 0xFF)};
    return build(kCmdSetPower, p, 2);
}

std::vector<uint8_t> cmd_get_power() {
    return build(kCmdGetPower);
}

std::vector<uint8_t> cmd_set_hopping(bool on) {
    uint8_t p = on ? 0xFF : 0x00;
    return build(kCmdHopping, &p, 1);
}

std::vector<uint8_t> cmd_get_channel() {
    return build(kCmdGetChannel);
}

std::vector<uint8_t> cmd_get_query() {
    return build(kCmdGetQuery);
}

std::vector<uint8_t> cmd_set_query(uint16_t word) {
    uint8_t p[2] = {static_cast<uint8_t>((word >> 8) & 0xFF), static_cast<uint8_t>(word & 0xFF)};
    return build(kCmdSetQuery, p, 2);
}

std::vector<uint8_t> cmd_set_select_mode(uint8_t mode) {
    return build(kCmdSetSelectMode, &mode, 1);
}

std::vector<uint8_t> cmd_set_select_epc(const std::vector<uint8_t>& epc) {
    // SelParam 0x01, Ptr 0x00000020, MaskLen bits, Truncate 0, Mask=EPC
    std::vector<uint8_t> p;
    p.reserve(7 + epc.size());
    p.push_back(0x01);
    push_u32(p, 0x00000020);
    p.push_back(static_cast<uint8_t>((epc.size() * 8) & 0xFF));
    p.push_back(0x00);
    p.insert(p.end(), epc.begin(), epc.end());
    return build(kCmdSetSelect, p.data(), p.size());
}

std::vector<uint8_t> cmd_read(uint32_t access_pwd, uint8_t bank, uint16_t word_addr, uint16_t word_len) {
    std::vector<uint8_t> p;
    push_u32(p, access_pwd);
    p.push_back(bank);
    push_u16(p, word_addr);
    push_u16(p, word_len);
    return build(kCmdRead, p.data(), p.size());
}

std::vector<uint8_t> cmd_write(uint32_t access_pwd, uint8_t bank, uint16_t word_addr,
                               const std::vector<uint8_t>& data) {
    std::vector<uint8_t> p;
    push_u32(p, access_pwd);
    p.push_back(bank);
    push_u16(p, word_addr);
    push_u16(p, static_cast<uint16_t>(data.size() / 2));
    p.insert(p.end(), data.begin(), data.end());
    return build(kCmdWrite, p.data(), p.size());
}

std::vector<uint8_t> cmd_lock(uint32_t access_pwd, uint32_t ld20) {
    std::vector<uint8_t> p;
    push_u32(p, access_pwd);
    p.push_back(static_cast<uint8_t>((ld20 >> 16) & 0xFF));
    p.push_back(static_cast<uint8_t>((ld20 >> 8) & 0xFF));
    p.push_back(static_cast<uint8_t>(ld20 & 0xFF));
    return build(kCmdLock, p.data(), p.size());
}

std::vector<uint8_t> cmd_kill(uint32_t kill_pwd) {
    std::vector<uint8_t> p;
    push_u32(p, kill_pwd);
    return build(kCmdKill, p.data(), p.size());
}

std::vector<uint8_t> cmd_idle(bool enter, uint8_t idle_min) {
    uint8_t p[3] = {static_cast<uint8_t>(enter ? 0x01 : 0x00), 0x01, idle_min};
    return build(kCmdIdle, p, 3);
}

uint16_t make_query_word(uint8_t session, uint8_t target, uint8_t q) {
    // DR=0 M=00 TRext=1 Sel=00 Session(2) Target(1) Q(4) pad(3)
    uint16_t w = 0;
    w |= (0u << 15); // DR
    w |= (0u << 13); // M
    w |= (1u << 12); // TRext
    w |= (0u << 10); // Sel
    w |= (static_cast<uint16_t>(session & 3) << 8);
    w |= (static_cast<uint16_t>(target & 1) << 7);
    w |= (static_cast<uint16_t>(q & 0x0F) << 3);
    return w;
}

void decode_query_word(uint16_t w, uint8_t& session, uint8_t& target, uint8_t& q) {
    session = static_cast<uint8_t>((w >> 8) & 0x03);
    target = static_cast<uint8_t>((w >> 7) & 0x01);
    q = static_cast<uint8_t>((w >> 3) & 0x0F);
}

uint32_t make_lock_payload(uint8_t kill_mask, uint8_t kill_act, uint8_t access_mask, uint8_t access_act,
                           uint8_t epc_mask, uint8_t epc_act, uint8_t tid_mask, uint8_t tid_act,
                           uint8_t user_mask, uint8_t user_act) {
    uint32_t v = 0;
    // Top 4 bits reserved (0). Then mask(10) + action(10).
    // Order MSB→LSB: Kill, Access, EPC, TID, User for both mask and action.
    auto pack2 = [&](uint8_t m) { v = (v << 2) | (m & 3); };
    pack2(kill_mask);
    pack2(access_mask);
    pack2(epc_mask);
    pack2(tid_mask);
    pack2(user_mask);
    pack2(kill_act);
    pack2(access_act);
    pack2(epc_act);
    pack2(tid_act);
    pack2(user_act);
    return v & 0x0FFFFF;
}

std::string bytes_to_hex(const uint8_t* data, size_t len, bool spaced) {
    std::string out;
    out.reserve(len * (spaced ? 3 : 2));
    char buf[4];
    for (size_t i = 0; i < len; ++i) {
        std::snprintf(buf, sizeof(buf), "%02X", data[i]);
        if (spaced && i) out.push_back(' ');
        out += buf;
    }
    return out;
}

std::string bytes_to_hex(const std::vector<uint8_t>& data, bool spaced) {
    return bytes_to_hex(data.data(), data.size(), spaced);
}

bool hex_to_bytes(const std::string& hex, std::vector<uint8_t>& out, std::string& error) {
    out.clear();
    std::string clean;
    clean.reserve(hex.size());
    for (char c : hex) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == ':' || c == '-') continue;
        clean.push_back(c);
    }
    if (clean.size() % 2 != 0) {
        error = "odd hex length";
        return false;
    }
    out.reserve(clean.size() / 2);
    for (size_t i = 0; i < clean.size(); i += 2) {
        const int hi = hex_nibble(clean[i]);
        const int lo = hex_nibble(clean[i + 1]);
        if (hi < 0 || lo < 0) {
            error = "bad hex digit";
            return false;
        }
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

bool validate_write_hex(const std::string& hex, std::vector<uint8_t>& out, std::string& error) {
    if (!hex_to_bytes(hex, out, error)) return false;
    if (out.empty()) {
        error = "empty data";
        return false;
    }
    if (out.size() % 2 != 0) {
        error = "not word-aligned";
        return false;
    }
    if (out.size() / 2 > kMaxWriteWords) {
        error = "over 32 words";
        return false;
    }
    return true;
}

std::string bytes_to_ascii(const uint8_t* data, size_t len) {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = data[i];
        out.push_back((c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '.');
    }
    return out;
}

const char* tid_vendor(const std::vector<uint8_t>& tid) {
    if (tid.size() < 2) return nullptr;
    // EPC TID MDID: first byte class, bits of next bytes encode designer.
    // Common prefixes: E2 00 Impinj, E2 00 34 NXP G2iM-ish, E2 00 68 Alien, E2 80 EM.
    const uint8_t b0 = tid[0];
    const uint8_t b1 = tid.size() > 1 ? tid[1] : 0;
    if (b0 == 0xE2 && b1 == 0x00) {
        if (tid.size() >= 3) {
            const uint8_t b2 = tid[2];
            if (b2 == 0x34 || b2 == 0x35 || b2 == 0x36) return "NXP";
            if (b2 == 0x68 || b2 == 0x67) return "Alien";
            if (b2 == 0x14 || b2 == 0x15 || b2 == 0x16 || b2 == 0x17) return "Impinj";
        }
        return "Impinj";
    }
    if (b0 == 0xE2 && b1 == 0x80) return "EM";
    if (b0 == 0xE2) return "GS1";
    return nullptr;
}

const char* region_label(uint8_t code) {
    switch (code) {
    case kRegionChina900: return "China 900 MHz";
    case kRegionAmerica: return "America (FCC)";
    case kRegionEurope: return "Europe (ETSI)";
    case kRegionChina800: return "China 800 MHz";
    case kRegionKorea: return "Korea";
    default: return "Unknown";
    }
}

const char* region_short(uint8_t code) {
    switch (code) {
    case kRegionChina900: return "CN9";
    case kRegionAmerica: return "US";
    case kRegionEurope: return "EU";
    case kRegionChina800: return "CN8";
    case kRegionKorea: return "KR";
    default: return "??";
    }
}

const char* error_message(uint8_t code) {
    switch (code) {
    case kErrNoTag: return "No tag in range";
    case kErrAccess: return "Bad access password";
    case kErrReadFail: return "Read failed";
    case kErrWriteFail: return "Write failed";
    case kErrLockFail: return "Lock failed";
    case kErrKillFail: return "Kill failed";
    case 0xA3: return "Memory overrun";
    case 0xB3: return "Memory overrun";
    case 0xC4: return "Memory locked";
    case 0xD0: return "This tag has no kill password";
    default: return "Module error";
    }
}

int approx_cm_from_rssi(int8_t rssi_dbm) {
    // Linear map tuned for ~1 m Unit range: -30 dBm ≈ 5 cm, -70 dBm ≈ 100 cm.
    // RSSI is noisy — treat as warmer/colder estimate, not a tape measure.
    int r = static_cast<int>(rssi_dbm);
    if (r > -30) r = -30;
    if (r < -70) r = -70;
    return 5 + ((-30 - r) * 95) / 40;
}

} // namespace uhf
} // namespace tools
