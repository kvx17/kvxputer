// Self-check for RegionTilePack: all of a region's tiles in one pack file + a small index,
// which replaced one-file-per-tile (that exhausted the device's inodes on country downloads).
// A wrong offset/length or a bad crash-recovery scan = unreadable or lost tiles.
#include "map_tiles.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using tools::MapTileKey;
using tools::RegionTilePack;

static std::vector<uint8_t> blob(uint8_t tag, size_t n) {
    return std::vector<uint8_t>(n, tag);
}

static void pack_u32(std::ofstream& os, uint32_t v) {
    os.write(reinterpret_cast<const char*>(&v), sizeof(v));
}

int main() {
    const fs::path root = fs::temp_directory_path() / ("kvx_pack_test_" + std::to_string(::getpid()));
    const std::string date = "2026-01-01";
    fs::remove_all(root);

    const MapTileKey a{10, 1, 2}, b{12, 3, 4}, c{15, 5, 6};

    // Write three tiles, read them back; dedup must keep the first bytes.
    {
        RegionTilePack p;
        p.open(root.string(), date);
        p.put(a, blob(0xAA, 100));
        p.put(b, blob(0xBB, 50));
        p.put(c, blob(0xCC, 200));
        p.put(a, blob(0x11, 999));  // dedup: ignored
        assert(p.size() == 3);
        assert(p.contains(a) && p.contains(b) && p.contains(c));
        assert(!p.contains(MapTileKey{1, 1, 1}));
        std::vector<uint8_t> out;
        assert(p.get(a, out) && out == blob(0xAA, 100));  // not overwritten by dedup
        assert(p.get(b, out) && out == blob(0xBB, 50));
        assert(p.get(c, out) && out == blob(0xCC, 200));
        p.flush();
    }

    // Reopen a fresh instance: index must load from the .idx and reads must still work.
    {
        RegionTilePack p;
        p.open(root.string(), date);
        assert(p.size() == 3);
        std::vector<uint8_t> out;
        assert(p.get(c, out) && out == blob(0xCC, 200));
    }

    // Crash recovery: append a self-describing record straight to the pack WITHOUT updating
    // the idx (simulating a crash between the two appends). Reopen must recover it by scanning.
    {
        const MapTileKey d{14, 7, 8};
        std::ofstream pk((root / date / "tiles.pack").string(),
                         std::ios::binary | std::ios::app);
        pack_u32(pk, 14);
        pack_u32(pk, 7);
        pack_u32(pk, 8);
        pack_u32(pk, 30);
        const auto body = blob(0xDD, 30);
        pk.write(reinterpret_cast<const char*>(body.data()), 30);
        pk.close();

        RegionTilePack p;
        p.open(root.string(), date);
        assert(p.size() == 4);  // recovered the orphaned record
        std::vector<uint8_t> out;
        assert(p.get(d, out) && out == blob(0xDD, 30));
        assert(p.get(a, out) && out == blob(0xAA, 100));  // older records still intact
    }

    // Compaction: keep only z >= 13; dropped tiles gone, kept tiles still readable.
    {
        RegionTilePack p;
        p.open(root.string(), date);
        p.keep_only([](const MapTileKey& k) { return k.z >= 13; });
        assert(p.size() == 2);  // c(z15) and d(z14) kept; a(z10), b(z12) dropped
        assert(!p.contains(a) && !p.contains(b));
        std::vector<uint8_t> out;
        assert(p.get(c, out) && out == blob(0xCC, 200));
        assert(p.get(MapTileKey{14, 7, 8}, out) && out == blob(0xDD, 30));
    }

    // Compaction survives a reopen (pack + idx were rewritten consistently).
    {
        RegionTilePack p;
        p.open(root.string(), date);
        assert(p.size() == 2);
        std::vector<uint8_t> out;
        assert(p.get(c, out) && out == blob(0xCC, 200));
    }

    fs::remove_all(root);
    std::printf("map_tile_pack_test ok\n");
    return 0;
}
