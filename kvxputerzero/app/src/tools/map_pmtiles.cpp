#include "map_pmtiles.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <zlib.h>

namespace tools {
namespace {

constexpr size_t kMaxInflate = 512 * 1024;
constexpr size_t kMaxDirInflate = 1024 * 1024;
constexpr size_t kMaxRange = 1024 * 1024;

uint64_t read_u64_le(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
    return v;
}

bool read_varint(const uint8_t*& p, const uint8_t* end, uint64_t& out) {
    out = 0;
    int shift = 0;
    while (p < end) {
        const uint8_t b = *p++;
        out |= static_cast<uint64_t>(b & 0x7f) << shift;
        if ((b & 0x80) == 0) return true;
        shift += 7;
        if (shift > 63) return false;
    }
    return false;
}

void rotate(int64_t n, int64_t& x, int64_t& y, int64_t rx, int64_t ry) {
    if (ry != 0) return;
    if (rx == 1) {
        x = n - 1 - x;
        y = n - 1 - y;
    }
    const int64_t t = x;
    x = y;
    y = t;
}

uint64_t xy_to_hilbert(int64_t n, int64_t x, int64_t y) {
    uint64_t d = 0;
    for (int64_t s = n / 2; s > 0; s /= 2) {
        const int64_t rx = (x & s) > 0 ? 1 : 0;
        const int64_t ry = (y & s) > 0 ? 1 : 0;
        d += static_cast<uint64_t>(s) * static_cast<uint64_t>(s) * static_cast<uint64_t>((3 * rx) ^ ry);
        rotate(n, x, y, rx, ry);
    }
    return d;
}

void hilbert_to_xy(int64_t n, uint64_t d, int64_t& x, int64_t& y) {
    x = y = 0;
    for (int64_t s = 1; s < n; s *= 2) {
        const int64_t rx = static_cast<int64_t>(1 & (d / 2));
        const int64_t ry = static_cast<int64_t>(1 & (d ^ static_cast<uint64_t>(rx)));
        rotate(s, x, y, rx, ry);
        x += s * rx;
        y += s * ry;
        d /= 4;
    }
}

} // namespace

uint64_t pmtiles_zxy_to_id(int z, int x, int y) {
    if (z < 0 || z > 31) return 0;
    uint64_t acc = 0;
    for (int i = 0; i < z; ++i) acc += (1ULL << (2 * i));
    const int64_t n = 1LL << z;
    return acc + xy_to_hilbert(n, x, y);
}

void pmtiles_id_to_zxy(uint64_t id, int& z, int& x, int& y) {
    uint64_t acc = 0;
    int zz = 0;
    while (true) {
        const uint64_t num = 1ULL << (2 * zz);
        if (acc + num > id) break;
        acc += num;
        ++zz;
        if (zz > 31) break;
    }
    z = zz;
    int64_t xx = 0, yy = 0;
    hilbert_to_xy(1LL << z, id - acc, xx, yy);
    x = static_cast<int>(xx);
    y = static_cast<int>(yy);
}

std::vector<PmtilesRangeBatch> pmtiles_coalesce_ranges(const std::vector<PmtilesByteSpan>& spans,
                                                       int64_t max_range, int64_t max_gap) {
    std::vector<PmtilesRangeBatch> batches;
    if (spans.empty()) return batches;

    std::vector<size_t> order(spans.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(),
              [&](size_t a, size_t b) { return spans[a].off < spans[b].off; });

    PmtilesRangeBatch cur;
    for (const size_t idx : order) {
        const uint64_t off = spans[idx].off;
        const uint64_t tile_hi = off + spans[idx].len;
        if (cur.spans.empty()) {
            cur.lo = off;
            cur.hi = tile_hi;
            cur.spans.push_back(idx);
            continue;
        }
        const bool covered = off >= cur.lo && tile_hi <= cur.hi;
        const bool extend = off >= cur.hi && static_cast<int64_t>(off - cur.hi) <= max_gap &&
                            static_cast<int64_t>(tile_hi - cur.lo) <= max_range;
        if (covered || extend) {
            cur.spans.push_back(idx);
            if (extend) cur.hi = tile_hi;
            continue;
        }
        batches.push_back(std::move(cur));
        cur = PmtilesRangeBatch{};
        cur.lo = off;
        cur.hi = tile_hi;
        cur.spans.push_back(idx);
    }
    if (!cur.spans.empty()) batches.push_back(std::move(cur));
    return batches;
}

bool pmtiles_gunzip(const uint8_t* data, size_t len, std::vector<uint8_t>& out, size_t max_out,
                    std::string& error) {
    out.clear();
    if (!data || len == 0) {
        error = "empty gzip";
        return false;
    }
    z_stream strm{};
    if (inflateInit2(&strm, 16 + MAX_WBITS) != Z_OK) {
        error = "inflate init";
        return false;
    }
    strm.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data));
    strm.avail_in = static_cast<uInt>(len);
    out.resize(std::min(max_out, size_t{64 * 1024}));
    size_t have = 0;
    int ret = Z_OK;
    while (ret != Z_STREAM_END) {
        if (have >= out.size()) {
            if (out.size() >= max_out) {
                inflateEnd(&strm);
                error = "inflate too large";
                out.clear();
                return false;
            }
            out.resize(std::min(max_out, out.size() * 2));
        }
        strm.next_out = reinterpret_cast<Bytef*>(out.data() + have);
        strm.avail_out = static_cast<uInt>(out.size() - have);
        ret = inflate(&strm, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&strm);
            error = "inflate failed";
            out.clear();
            return false;
        }
        have = out.size() - strm.avail_out;
    }
    inflateEnd(&strm);
    out.resize(have);
    return true;
}

bool pmtiles_parse_header(const uint8_t* data, size_t len, PmtilesHeader& out, std::string& error) {
    if (!data || len < 127) {
        error = "short header";
        return false;
    }
    if (std::memcmp(data, "PMTiles", 7) != 0) {
        error = "not PMTiles";
        return false;
    }
    if (data[7] != 3) {
        error = "unsupported PMTiles version";
        return false;
    }
    out.root_offset = read_u64_le(data + 8);
    out.root_length = read_u64_le(data + 16);
    out.metadata_offset = read_u64_le(data + 24);
    out.metadata_length = read_u64_le(data + 32);
    out.leaf_offset = read_u64_le(data + 40);
    out.leaf_length = read_u64_le(data + 48);
    out.tile_offset = read_u64_le(data + 56);
    out.tile_length = read_u64_le(data + 64);
    out.internal_compression = data[97];
    out.tile_compression = data[98];
    out.tile_type = data[99];
    out.min_zoom = data[100];
    out.max_zoom = data[101];
    if (out.root_length == 0 || out.root_length > kMaxRange) {
        error = "bad root length";
        return false;
    }
    return true;
}

bool pmtiles_decode_directory(const uint8_t* compressed, size_t len, uint8_t compression,
                              std::vector<PmtilesEntry>& out, std::string& error) {
    out.clear();
    std::vector<uint8_t> buf;
    const uint8_t* p = compressed;
    size_t n = len;
    if (compression == 2) {
        if (!pmtiles_gunzip(compressed, len, buf, kMaxDirInflate, error)) return false;
        p = buf.data();
        n = buf.size();
    } else if (compression != 1) {
        error = "unsupported directory compression";
        return false;
    }
    const uint8_t* end = p + n;
    uint64_t count = 0;
    if (!read_varint(p, end, count) || count == 0 || count > 200000) {
        error = "bad directory count";
        return false;
    }
    out.resize(static_cast<size_t>(count));
    uint64_t last = 0;
    for (size_t i = 0; i < out.size(); ++i) {
        uint64_t v = 0;
        if (!read_varint(p, end, v)) {
            error = "tile_id";
            return false;
        }
        last += v;
        out[i].tile_id = last;
    }
    for (auto& e : out) {
        uint64_t v = 0;
        if (!read_varint(p, end, v)) {
            error = "run_length";
            return false;
        }
        e.run_length = static_cast<uint32_t>(v);
    }
    for (auto& e : out) {
        uint64_t v = 0;
        if (!read_varint(p, end, v) || v == 0) {
            error = "length";
            return false;
        }
        e.length = static_cast<uint32_t>(v);
    }
    for (size_t i = 0; i < out.size(); ++i) {
        uint64_t v = 0;
        if (!read_varint(p, end, v)) {
            error = "offset";
            return false;
        }
        if (v == 0 && i > 0)
            out[i].offset = out[i - 1].offset + out[i - 1].length;
        else
            out[i].offset = v - 1;
    }
    return true;
}

bool pmtiles_find_entry(const std::vector<PmtilesEntry>& entries, uint64_t tile_id, PmtilesEntry& out,
                        bool& is_leaf) {
    // PMTiles v3 directory entries are sorted ascending by tile_id, so binary-search for the
    // last entry whose tile_id <= target instead of scanning (this runs once per tile during a
    // region walk — linear was O(tiles * dir_size), minutes on a country).
    is_leaf = false;
    size_t lo = 0, hi = entries.size();  // first index with tile_id > tile_id
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (entries[mid].tile_id <= tile_id)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0) return false;  // nothing with tile_id <= target
    const PmtilesEntry& e = entries[lo - 1];
    if (e.run_length == 0) {  // leaf directory pointer owns ids up to the next entry
        out = e;
        is_leaf = true;
        return true;
    }
    if (tile_id - e.tile_id < e.run_length) {  // tile present inline in this run
        out = e;
        is_leaf = false;
        return true;
    }
    return false;
}

bool PmtilesArchive::fetch_range(uint64_t start, uint64_t end_inclusive, std::vector<uint8_t>& out,
                                 std::string& error) const {
    if (!range_) {
        error = "no range fn";
        return false;
    }
    if (end_inclusive < start || (end_inclusive - start + 1) > kMaxRange) {
        error = "range too large";
        return false;
    }
    return range_(start, end_inclusive, out, error);
}

bool PmtilesArchive::open(std::string& error) {
    opened_ = false;
    root_.clear();
    std::vector<uint8_t> first;
    if (!fetch_range(0, 16383, first, error)) return false;
    if (!pmtiles_parse_header(first.data(), first.size(), hdr_, error)) return false;
    if (hdr_.root_offset + hdr_.root_length > first.size()) {
        error = "root not in first range";
        return false;
    }
    if (!pmtiles_decode_directory(first.data() + hdr_.root_offset, static_cast<size_t>(hdr_.root_length),
                                  hdr_.internal_compression, root_, error))
        return false;
    opened_ = true;
    return true;
}

bool PmtilesArchive::ensure_root(std::string& error) {
    if (opened_) return true;
    return open(error);
}

bool PmtilesArchive::locate_tile(int z, int x, int y, uint64_t& abs_offset, uint32_t& length,
                                 std::string& error) {
    if (!ensure_root(error)) return false;
    if (z < hdr_.min_zoom || z > hdr_.max_zoom) {
        error = "zoom out of range";
        return false;
    }
    const uint64_t tid = pmtiles_zxy_to_id(z, x, y);
    PmtilesEntry e{};
    bool is_leaf = false;
    if (!pmtiles_find_entry(root_, tid, e, is_leaf)) {
        error = "missing";
        return false;
    }
    if (is_leaf) {
        if (e.length > kMaxRange) {
            error = "leaf too large";
            return false;
        }
        std::vector<uint8_t> leaf_bytes;
        if (!fetch_range(hdr_.leaf_offset + e.offset, hdr_.leaf_offset + e.offset + e.length - 1, leaf_bytes,
                         error))
            return false;
        std::vector<PmtilesEntry> leaf;
        if (!pmtiles_decode_directory(leaf_bytes.data(), leaf_bytes.size(), hdr_.internal_compression, leaf,
                                      error))
            return false;
        if (!pmtiles_find_entry(leaf, tid, e, is_leaf) || is_leaf) {
            error = "missing";
            return false;
        }
    }
    if (e.length == 0 || e.length > kMaxRange) {
        error = "bad tile length";
        return false;
    }
    abs_offset = hdr_.tile_offset + e.offset;
    length = e.length;
    return true;
}

bool PmtilesArchive::get_tile(int z, int x, int y, std::vector<uint8_t>& mvt, std::string& error) {
    mvt.clear();
    uint64_t off = 0;
    uint32_t len = 0;
    if (!locate_tile(z, x, y, off, len, error)) return false;
    std::vector<uint8_t> blob;
    if (!fetch_range(off, off + len - 1, blob, error)) return false;
    if (hdr_.tile_compression == 2) {
        if (!pmtiles_gunzip(blob.data(), blob.size(), mvt, kMaxInflate, error)) return false;
    } else if (hdr_.tile_compression == 1) {
        mvt = std::move(blob);
    } else {
        error = "unsupported tile compression";
        return false;
    }
    return true;
}

bool PmtilesArchive::for_each_tile_in_bbox(
    int z, double west, double south, double east, double north,
    const std::function<bool(uint64_t, uint64_t, uint32_t)>& cb, std::string& error) {
    if (!ensure_root(error)) return false;
    if (z < hdr_.min_zoom || z > hdr_.max_zoom) return true;
    const double n = static_cast<double>(1 << z);
    auto lon_to_x = [&](double lon) {
        return static_cast<int>(std::floor((lon + 180.0) / 360.0 * n));
    };
    auto lat_to_y = [&](double lat) {
        lat = std::clamp(lat, -85.05112878, 85.05112878);
        const double s = std::sin(lat * 3.14159265358979323846 / 180.0);
        return static_cast<int>(
            std::floor((0.5 - std::log((1.0 + s) / (1.0 - s)) / (4.0 * 3.14159265358979323846)) * n));
    };
    int x0 = lon_to_x(west), x1 = lon_to_x(east);
    int y0 = lat_to_y(north), y1 = lat_to_y(south);
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    x0 = std::clamp(x0, 0, (1 << z) - 1);
    x1 = std::clamp(x1, 0, (1 << z) - 1);
    y0 = std::clamp(y0, 0, (1 << z) - 1);
    y1 = std::clamp(y1, 0, (1 << z) - 1);

    // Collect unique leaf entries covering the bbox, then walk each leaf once.
    std::vector<PmtilesEntry> leaves;
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const uint64_t tid = pmtiles_zxy_to_id(z, x, y);
            PmtilesEntry e{};
            bool is_leaf = false;
            if (!pmtiles_find_entry(root_, tid, e, is_leaf)) continue;
            if (!is_leaf) {
                if (!cb(tid, hdr_.tile_offset + e.offset, e.length)) return true;
                continue;
            }
            bool have = false;
            for (const auto& L : leaves) {
                if (L.offset == e.offset && L.length == e.length) {
                    have = true;
                    break;
                }
            }
            if (!have) leaves.push_back(e);
        }
    }

    for (const auto& leaf_e : leaves) {
        if (leaf_e.length > kMaxRange) {
            error = "leaf too large";
            return false;
        }
        std::vector<uint8_t> leaf_bytes;
        if (!fetch_range(hdr_.leaf_offset + leaf_e.offset,
                         hdr_.leaf_offset + leaf_e.offset + leaf_e.length - 1, leaf_bytes, error))
            return false;
        std::vector<PmtilesEntry> leaf;
        if (!pmtiles_decode_directory(leaf_bytes.data(), leaf_bytes.size(), hdr_.internal_compression, leaf,
                                      error))
            return false;
        for (const auto& e : leaf) {
            if (e.run_length == 0) continue;
            for (uint32_t r = 0; r < e.run_length; ++r) {
                int tz = 0, tx = 0, ty = 0;
                pmtiles_id_to_zxy(e.tile_id + r, tz, tx, ty);
                if (tz != z || tx < x0 || tx > x1 || ty < y0 || ty > y1) continue;
                if (!cb(e.tile_id + r, hdr_.tile_offset + e.offset, e.length)) return true;
            }
        }
    }
    return true;
}

} // namespace tools
