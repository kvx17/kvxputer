#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tools {

// PMTiles v3 archive reader. Bytes come from a caller-supplied range fetch
// (HTTP Range or local file). Never maps the whole archive.

struct PmtilesHeader {
    uint64_t root_offset{0};
    uint64_t root_length{0};
    uint64_t metadata_offset{0};
    uint64_t metadata_length{0};
    uint64_t leaf_offset{0};
    uint64_t leaf_length{0};
    uint64_t tile_offset{0};
    uint64_t tile_length{0};
    uint8_t internal_compression{0}; // 1=none 2=gzip
    uint8_t tile_compression{0};
    uint8_t tile_type{0}; // 1=MVT
    uint8_t min_zoom{0};
    uint8_t max_zoom{0};
};

struct PmtilesEntry {
    uint64_t tile_id{0};
    uint64_t offset{0};
    uint32_t length{0};
    uint32_t run_length{0}; // 0 = leaf directory
};

using PmtilesRangeFn = std::function<bool(uint64_t start, uint64_t end_inclusive, std::vector<uint8_t>& out,
                                          std::string& error)>;

uint64_t pmtiles_zxy_to_id(int z, int x, int y);
void pmtiles_id_to_zxy(uint64_t id, int& z, int& x, int& y);

// One tile's blob location in the archive.
struct PmtilesByteSpan {
    uint64_t off{0};
    uint32_t len{0};
};

// A set of tiles fetched in one HTTP Range request: [lo, hi) covers them all.
struct PmtilesRangeBatch {
    uint64_t lo{0};
    uint64_t hi{0};          // exclusive
    std::vector<size_t> spans; // indices into the input vector (original order)
};

// Group tile byte-spans into fetch batches: tiles that are contiguous, or separated by
// at most max_gap bytes, share one request (a request spans at most max_range bytes).
// Fewer, larger requests mean fewer TLS handshakes. Input order is preserved in the
// returned span indices; the function sorts internally by offset.
std::vector<PmtilesRangeBatch> pmtiles_coalesce_ranges(const std::vector<PmtilesByteSpan>& spans,
                                                       int64_t max_range, int64_t max_gap);

bool pmtiles_parse_header(const uint8_t* data, size_t len, PmtilesHeader& out, std::string& error);
bool pmtiles_decode_directory(const uint8_t* compressed, size_t len, uint8_t compression,
                              std::vector<PmtilesEntry>& out, std::string& error);
bool pmtiles_find_entry(const std::vector<PmtilesEntry>& entries, uint64_t tile_id, PmtilesEntry& out,
                        bool& is_leaf);

bool pmtiles_gunzip(const uint8_t* data, size_t len, std::vector<uint8_t>& out, size_t max_out,
                    std::string& error);

class PmtilesArchive {
public:
    void set_range_fn(PmtilesRangeFn fn) { range_ = std::move(fn); }
    bool open(std::string& error);
    bool ok() const { return opened_; }
    const PmtilesHeader& header() const { return hdr_; }

    // Returns decompressed MVT bytes for z/x/y. Empty + ok error if missing.
    bool get_tile(int z, int x, int y, std::vector<uint8_t>& mvt, std::string& error);

    // Locate tile blob without fetching body. offset/length relative to archive start.
    bool locate_tile(int z, int x, int y, uint64_t& abs_offset, uint32_t& length, std::string& error);

    // Directory walk for region sizing: invoke cb for each tile entry in bbox at zoom z.
    // Streams leaf directories; does not keep the full tile list.
    bool for_each_tile_in_bbox(int z, double west, double south, double east, double north,
                               const std::function<bool(uint64_t tile_id, uint64_t abs_offset,
                                                        uint32_t length)>& cb,
                               std::string& error);

private:
    bool ensure_root(std::string& error);
    bool fetch_range(uint64_t start, uint64_t end_inclusive, std::vector<uint8_t>& out,
                     std::string& error) const;

    PmtilesRangeFn range_;
    PmtilesHeader hdr_{};
    std::vector<PmtilesEntry> root_;
    bool opened_{false};
};

} // namespace tools
