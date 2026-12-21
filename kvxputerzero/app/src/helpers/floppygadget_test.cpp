// Desktop self-check for the UFI/SFF-8070i command dispatcher. No UDC/FunctionFS
// needed — exercises handle_command() against a temp 1.44M image.

#include "floppy_ufi.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

using namespace floppy;

static int make_image(uint64_t bytes) {
    char tmpl[] = "/tmp/kvxfloppyXXXXXX";
    const int fd = ::mkstemp(tmpl);
    assert(fd >= 0);
    ::unlink(tmpl);
    assert(::ftruncate(fd, off_t(bytes)) == 0);
    return fd;
}

static Result run(Media& m, Sense& s, std::vector<uint8_t> cdb) {
    cdb.resize(16, 0);
    return handle_command(m, s, cdb.data(), 12);
}

int main() {
    const uint64_t blocks = geometry_blocks(Geometry::F1440);
    assert(blocks == 2880);
    Media m;
    m.fd = make_image(blocks * 512);
    m.blocks = blocks;
    m.read_only = false;
    Sense s;

    // INQUIRY: direct-access (0x00), removable (RMB 0x80).
    Result inq = run(m, s, {0x12, 0, 0, 0, 36});
    assert(inq.dir == Dir::In && inq.status == 0);
    assert(inq.in.size() == 36 && inq.in[0] == 0x00 && (inq.in[1] & 0x80));

    // READ CAPACITY(10): last LBA = blocks - 1, block size 512.
    Result cap = run(m, s, {0x25});
    assert(cap.in.size() == 8);
    const uint32_t last = (cap.in[0] << 24) | (cap.in[1] << 16) | (cap.in[2] << 8) | cap.in[3];
    const uint32_t bsz = (cap.in[4] << 24) | (cap.in[5] << 16) | (cap.in[6] << 8) | cap.in[7];
    assert(last == blocks - 1 && bsz == 512);

    // READ FORMAT CAPACITIES: descriptor reports the full block count.
    Result rfc = run(m, s, {0x23, 0, 0, 0, 0, 0, 0, 0, 12});
    assert(rfc.in.size() == 12 && rfc.in[3] == 8);
    const uint32_t nblk = (rfc.in[4] << 24) | (rfc.in[5] << 16) | (rfc.in[6] << 8) | rfc.in[7];
    assert(nblk == blocks);

    // WRITE(10) one block at LBA 5, then READ(10) it back (loop owns the data phase).
    std::vector<uint8_t> payload(512, 0xAB);
    payload[0] = 0x55;
    payload[511] = 0x99;
    Result w = run(m, s, {0x2A, 0, 0, 0, 0, 5, 0, 0, 1});
    assert(w.dir == Dir::Out && w.out_lba == 5 && w.out_len == 512 && w.status == 0);
    assert(::pwrite(m.fd, payload.data(), payload.size(), off_t(w.out_lba * 512)) == 512);
    Result rd = run(m, s, {0x28, 0, 0, 0, 0, 5, 0, 0, 1});
    assert(rd.dir == Dir::In && rd.in.size() == 512);
    assert(std::memcmp(rd.in.data(), payload.data(), 512) == 0);

    // Out-of-range read is rejected.
    Result oor = run(m, s, {0x28, 0, 0, uint8_t(blocks >> 8), uint8_t(blocks), 0, 0, 0, 1});
    assert(oor.status == 1);

    // Unknown opcode -> CHECK CONDITION.
    Result bad = run(m, s, {0xFD});
    assert(bad.status == 1);

    // Write-protect: WRITE fails (data protect) and MODE SENSE(6) sets the WP bit.
    m.read_only = true;
    Result wp = run(m, s, {0x2A, 0, 0, 0, 0, 5, 0, 0, 1});
    assert(wp.status == 1 && s.key == 0x07);
    Result ms = run(m, s, {0x1A, 0, 0, 0, 192});
    assert(ms.in.size() == 4 && (ms.in[2] & 0x80));

    ::close(m.fd);
    std::printf("floppygadget_test ok (%llu blocks)\n", (unsigned long long)blocks);
    return 0;
}
