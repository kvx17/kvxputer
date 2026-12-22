#pragma once

// UFI / SFF-8070i command handling for the USB floppy gadget, split out from the
// FunctionFS plumbing so it can be unit-tested on the desktop (no UDC needed).
// Pure except for pread/pwrite against the backing image fd.

#include <cstdint>
#include <vector>

namespace floppy {

enum class Geometry { F1440, F720 };

uint64_t geometry_blocks(Geometry g);  // 2880 (1.44M) or 1440 (720K), 512-byte blocks

struct Media {
    int fd = -1;              // backing image, O_RDWR (rw) or O_RDONLY (ro)
    bool read_only = false;
    uint32_t block_size = 512;
    uint64_t blocks = 2880;   // 1.44M by default
};

struct Sense {
    uint8_t key = 0, asc = 0, ascq = 0;  // last error; REQUEST SENSE returns + clears
};

enum class Dir { None, In, Out };

// Outcome of one command. For a data-in command `in` holds the bytes to send
// (the serve loop caps them to the host's requested length and computes residue).
// For a data-out command (WRITE) the loop reads `out_len` bytes from the host and
// pwrites them at `out_lba` — kept out of here so the loop owns the data phase.
struct Result {
    Dir dir = Dir::None;
    std::vector<uint8_t> in;
    uint64_t out_lba = 0;
    uint32_t out_len = 0;
    uint8_t status = 0;  // CSW status: 0 = good, 1 = failed (CHECK CONDITION)
};

// Decode and execute one SCSI/UFI command block against `m`, updating `sense`.
// READ commands pread into `result.in`; WRITE commands only report lba/len.
Result handle_command(Media& m, Sense& sense, const uint8_t* cdb, uint8_t cdb_len);

}  // namespace floppy
