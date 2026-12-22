#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tools {
namespace uhf {

constexpr uint8_t kHdr = 0xBB;
constexpr uint8_t kEnd = 0x7E;
constexpr uint8_t kTypeCmd = 0x00;
constexpr uint8_t kTypeRsp = 0x01;
constexpr uint8_t kTypeNtf = 0x02;

constexpr uint8_t kCmdInfo = 0x03;
constexpr uint8_t kCmdIdle = 0x04;
constexpr uint8_t kCmdSetRegion = 0x07;
constexpr uint8_t kCmdGetRegion = 0x08;
constexpr uint8_t kCmdGetSelect = 0x0B;
constexpr uint8_t kCmdSetSelect = 0x0C;
constexpr uint8_t kCmdGetQuery = 0x0D;
constexpr uint8_t kCmdSetQuery = 0x0E;
constexpr uint8_t kCmdSetSelectMode = 0x12;
constexpr uint8_t kCmdSinglePoll = 0x22;
constexpr uint8_t kCmdMultiPoll = 0x27;
constexpr uint8_t kCmdStopMulti = 0x28;
constexpr uint8_t kCmdRead = 0x39;
constexpr uint8_t kCmdWrite = 0x49;
constexpr uint8_t kCmdKill = 0x65;
constexpr uint8_t kCmdLock = 0x82;
constexpr uint8_t kCmdGetChannel = 0xAA;
constexpr uint8_t kCmdHopping = 0xAD;
constexpr uint8_t kCmdSetPower = 0xB6;
constexpr uint8_t kCmdGetPower = 0xB7;
constexpr uint8_t kCmdFail = 0xFF;

constexpr uint8_t kBankReserved = 0x00;
constexpr uint8_t kBankEpc = 0x01;
constexpr uint8_t kBankTid = 0x02;
constexpr uint8_t kBankUser = 0x03;

constexpr uint8_t kRegionChina900 = 0x01;
constexpr uint8_t kRegionAmerica = 0x02;
constexpr uint8_t kRegionEurope = 0x03;
constexpr uint8_t kRegionChina800 = 0x04;
constexpr uint8_t kRegionKorea = 0x06;

constexpr uint8_t kErrNoTag = 0x15;
constexpr uint8_t kErrAccess = 0x16;
constexpr uint8_t kErrReadFail = 0x09;
constexpr uint8_t kErrWriteFail = 0x10;
constexpr uint8_t kErrLockFail = 0x13;
constexpr uint8_t kErrKillFail = 0x12;

constexpr size_t kMaxWriteWords = 32;
constexpr size_t kMaxTags = 200;

struct Frame {
    uint8_t type{0};
    uint8_t cmd{0};
    std::vector<uint8_t> params;
};

struct InventoryTag {
    int8_t rssi{0};
    uint16_t pc{0};
    std::vector<uint8_t> epc;
    uint16_t crc{0};
};

struct FailInfo {
    uint8_t code{0};
    uint16_t pc{0};
    std::vector<uint8_t> epc;
    bool has_tag{false};
};

uint8_t checksum(uint8_t type, uint8_t cmd, const uint8_t* params, size_t len);
std::vector<uint8_t> build(uint8_t cmd, const uint8_t* params = nullptr, size_t len = 0);

// Feed bytes; completed frames are appended to out. Returns false on I/O-level issues only
// (always true for pure parsing). Bad checksums are dropped. Resyncs on BB.
bool feed(std::vector<uint8_t>& rx_buf, const uint8_t* data, size_t len, std::vector<Frame>& out);

bool parse_inventory(const Frame& f, InventoryTag& tag);
bool parse_fail(const Frame& f, FailInfo& info);
bool parse_info_ascii(const Frame& f, std::string& text);
bool parse_ok_byte(const Frame& f, uint8_t expect_cmd);
bool parse_u16_be(const Frame& f, uint8_t expect_cmd, uint16_t& v);
bool parse_u8(const Frame& f, uint8_t expect_cmd, uint8_t& v);

// PC bits 15..11 = EPC length in words.
uint8_t epc_words_from_pc(uint16_t pc);
uint16_t pc_with_epc_words(uint16_t pc, uint8_t words);

std::vector<uint8_t> cmd_info(uint8_t which); // 0 hw, 1 fw, 2 mfr
std::vector<uint8_t> cmd_single_poll();
std::vector<uint8_t> cmd_multi_poll(uint16_t count);
std::vector<uint8_t> cmd_stop_multi();
std::vector<uint8_t> cmd_set_region(uint8_t region);
std::vector<uint8_t> cmd_get_region();
std::vector<uint8_t> cmd_set_power_dbm(int dbm); // 18..26
std::vector<uint8_t> cmd_get_power();
std::vector<uint8_t> cmd_set_hopping(bool on);
std::vector<uint8_t> cmd_get_channel();
std::vector<uint8_t> cmd_get_query();
std::vector<uint8_t> cmd_set_query(uint16_t word);
std::vector<uint8_t> cmd_set_select_mode(uint8_t mode);
std::vector<uint8_t> cmd_set_select_epc(const std::vector<uint8_t>& epc);
std::vector<uint8_t> cmd_read(uint32_t access_pwd, uint8_t bank, uint16_t word_addr, uint16_t word_len);
std::vector<uint8_t> cmd_write(uint32_t access_pwd, uint8_t bank, uint16_t word_addr,
                               const std::vector<uint8_t>& data);
std::vector<uint8_t> cmd_lock(uint32_t access_pwd, uint32_t ld20);
std::vector<uint8_t> cmd_kill(uint32_t kill_pwd);
std::vector<uint8_t> cmd_idle(bool enter, uint8_t idle_min);

// Query word: DR=0 M=0 TRext=1 Sel=00 Session Target Q, pad 000. Example 0x1020 = S0 A Q4.
uint16_t make_query_word(uint8_t session, uint8_t target, uint8_t q);
void decode_query_word(uint16_t w, uint8_t& session, uint8_t& target, uint8_t& q);

// Gen2 lock payload (20 bits): mask(10) + action(10). Fields Kill, Access, EPC, TID, User — 2 bits each.
uint32_t make_lock_payload(uint8_t kill_mask, uint8_t kill_act, uint8_t access_mask, uint8_t access_act,
                           uint8_t epc_mask, uint8_t epc_act, uint8_t tid_mask, uint8_t tid_act,
                           uint8_t user_mask, uint8_t user_act);
// Worked example: lock access password → 0x020080.
constexpr uint32_t kLockAccessPwd = 0x020080;

std::string bytes_to_hex(const uint8_t* data, size_t len, bool spaced = false);
std::string bytes_to_hex(const std::vector<uint8_t>& data, bool spaced = false);
bool hex_to_bytes(const std::string& hex, std::vector<uint8_t>& out, std::string& error);
bool validate_write_hex(const std::string& hex, std::vector<uint8_t>& out, std::string& error);

std::string bytes_to_ascii(const uint8_t* data, size_t len);
const char* tid_vendor(const std::vector<uint8_t>& tid); // nullptr if unknown
const char* region_label(uint8_t code);
const char* region_short(uint8_t code);
const char* error_message(uint8_t code);

// Rough range guess for the Unit ceramic antenna (~1 m max). Not calibrated distance.
int approx_cm_from_rssi(int8_t rssi_dbm);

} // namespace uhf
} // namespace tools
