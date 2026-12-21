#include "floppy_ufi.h"

#include <cstring>
#include <unistd.h>

namespace floppy {
namespace {

// SCSI command blocks carry multi-byte fields big-endian.
uint32_t be16(const uint8_t* p) { return (uint32_t(p[0]) << 8) | p[1]; }
uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
void put_be32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(uint8_t(x >> 24));
    v.push_back(uint8_t(x >> 16));
    v.push_back(uint8_t(x >> 8));
    v.push_back(uint8_t(x));
}

// SCSI sense keys / additional sense codes we use.
constexpr uint8_t kNoSense = 0x00;
constexpr uint8_t kNotReady = 0x02;
constexpr uint8_t kMediumError = 0x03;
constexpr uint8_t kIllegalRequest = 0x05;
constexpr uint8_t kDataProtect = 0x07;

void set_sense(Sense& s, uint8_t key, uint8_t asc, uint8_t ascq) {
    s.key = key;
    s.asc = asc;
    s.ascq = ascq;
}

Result good_no_data(Sense& s) {
    set_sense(s, kNoSense, 0, 0);
    Result r;
    r.status = 0;
    return r;
}

Result fail(Sense& s, uint8_t key, uint8_t asc, uint8_t ascq) {
    set_sense(s, key, asc, ascq);
    Result r;
    r.status = 1;
    return r;
}

std::vector<uint8_t> inquiry_data() {
    std::vector<uint8_t> d(36, 0);
    d[0] = 0x00;  // direct-access device
    d[1] = 0x80;  // RMB: removable medium
    d[2] = 0x00;  // ANSI version
    d[3] = 0x01;  // response data format (UFI)
    d[4] = 0x1F;  // additional length (31)
    const char vendor[8] = {'K', 'V', 'X', ' ', ' ', ' ', ' ', ' '};
    const char product[16] = {'F', 'l', 'o', 'p', 'p', 'y', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    const char rev[4] = {'1', '.', '0', ' '};
    std::memcpy(&d[8], vendor, 8);
    std::memcpy(&d[16], product, 16);
    std::memcpy(&d[32], rev, 4);
    return d;
}

}  // namespace

uint64_t geometry_blocks(Geometry g) { return g == Geometry::F720 ? 1440 : 2880; }

Result handle_command(Media& m, Sense& sense, const uint8_t* cdb, uint8_t cdb_len) {
    if (cdb_len == 0) return fail(sense, kIllegalRequest, 0x20, 0x00);
    const uint8_t op = cdb[0];
    switch (op) {
    case 0x00:  // TEST UNIT READY
        return m.fd >= 0 ? good_no_data(sense) : fail(sense, kNotReady, 0x3A, 0x00);
    case 0x1B:  // START STOP UNIT
    case 0x1E:  // PREVENT ALLOW MEDIUM REMOVAL
    case 0x04:  // FORMAT UNIT (no defect-list parameter phase accepted)
        return good_no_data(sense);

    case 0x03: {  // REQUEST SENSE
        Result r;
        r.dir = Dir::In;
        r.in.assign(18, 0);
        r.in[0] = 0x70;        // current error, fixed format
        r.in[2] = sense.key;
        r.in[7] = 10;          // additional sense length
        r.in[12] = sense.asc;
        r.in[13] = sense.ascq;
        set_sense(sense, kNoSense, 0, 0);  // consumed
        r.status = 0;
        return r;
    }

    case 0x12: {  // INQUIRY
        Result r;
        r.dir = Dir::In;
        r.in = inquiry_data();
        r.status = 0;
        return r;
    }

    case 0x1A:    // MODE SENSE(6)
    case 0x5A: {  // MODE SENSE(10)
        Result r;
        r.dir = Dir::In;
        const uint8_t wp = m.read_only ? 0x80 : 0x00;
        if (op == 0x1A) {
            r.in = {0x03, 0x00, wp, 0x00};  // mode data len, medium type, dev-specific(WP), blk desc len
        } else {
            r.in = {0x00, 0x06, 0x00, wp, 0x00, 0x00, 0x00, 0x00};
        }
        r.status = 0;
        return r;
    }

    case 0x25: {  // READ CAPACITY(10)
        Result r;
        r.dir = Dir::In;
        put_be32(r.in, uint32_t(m.blocks ? m.blocks - 1 : 0));  // last LBA
        put_be32(r.in, m.block_size);
        r.status = 0;
        return r;
    }

    case 0x23: {  // READ FORMAT CAPACITIES
        Result r;
        r.dir = Dir::In;
        r.in = {0x00, 0x00, 0x00, 0x08};        // capacity list header, list length = 8
        put_be32(r.in, uint32_t(m.blocks));     // number of blocks
        r.in.push_back(0x02);                   // descriptor code: formatted media
        r.in.push_back(uint8_t(m.block_size >> 16));
        r.in.push_back(uint8_t(m.block_size >> 8));
        r.in.push_back(uint8_t(m.block_size));
        r.status = 0;
        return r;
    }

    case 0x28:    // READ(10)
    case 0xA8: {  // READ(12)
        if (cdb_len < (op == 0x28 ? 10 : 12)) return fail(sense, kIllegalRequest, 0x20, 0x00);
        const uint64_t lba = be32(cdb + 2);
        const uint32_t count = op == 0x28 ? be16(cdb + 7) : be32(cdb + 6);
        if (lba + count > m.blocks) return fail(sense, kIllegalRequest, 0x21, 0x00);  // LBA out of range
        Result r;
        r.dir = Dir::In;
        r.in.resize(size_t(count) * m.block_size);
        if (count) {
            const ssize_t n = ::pread(m.fd, r.in.data(), r.in.size(), off_t(lba * m.block_size));
            if (n != ssize_t(r.in.size())) return fail(sense, kMediumError, 0x11, 0x00);  // unrecovered read
        }
        r.status = 0;
        return r;
    }

    case 0x2A:    // WRITE(10)
    case 0xAA:    // WRITE(12)
    case 0x2E: {  // WRITE AND VERIFY(10)
        const bool w12 = (op == 0xAA);
        if (cdb_len < (w12 ? 12 : 10)) return fail(sense, kIllegalRequest, 0x20, 0x00);
        if (m.read_only) return fail(sense, kDataProtect, 0x27, 0x00);  // write protected
        const uint64_t lba = be32(cdb + 2);
        const uint32_t count = w12 ? be32(cdb + 6) : be16(cdb + 7);
        if (lba + count > m.blocks) return fail(sense, kIllegalRequest, 0x21, 0x00);
        Result r;
        r.dir = Dir::Out;
        r.out_lba = lba;
        r.out_len = count * m.block_size;
        r.status = 0;  // provisional; the serve loop fails the CSW if pwrite falls short
        return r;
    }

    default:
        return fail(sense, kIllegalRequest, 0x20, 0x00);  // invalid command operation code
    }
}

}  // namespace floppy
