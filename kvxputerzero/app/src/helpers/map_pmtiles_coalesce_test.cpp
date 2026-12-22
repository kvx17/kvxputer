// Self-check for pmtiles_coalesce_ranges: the batching that groups tile byte-spans into
// HTTP Range requests for a region download. A wrong boundary = corrupt / failed tiles.
#include "map_pmtiles.h"

#include <cassert>
#include <cstdio>
#include <vector>

using tools::PmtilesByteSpan;
using tools::pmtiles_coalesce_ranges;
using tools::PmtilesEntry;
using tools::pmtiles_find_entry;

int main() {
    // pmtiles_find_entry: binary search over a sorted directory (runs + leaf pointers).
    {
        std::vector<PmtilesEntry> dir = {
            {10, 0, 100, 5},     // ids 10..14 inline
            {20, 1000, 50, 0},   // leaf pointer, owns 20..39
            {40, 2000, 80, 3},   // ids 40..42 inline
        };
        PmtilesEntry out{};
        bool leaf = false;

        assert(pmtiles_find_entry(dir, 12, out, leaf) && !leaf && out.tile_id == 10);
        assert(!pmtiles_find_entry(dir, 15, out, leaf));  // past the run, before next entry
        assert(!pmtiles_find_entry(dir, 9, out, leaf));   // before everything
        assert(pmtiles_find_entry(dir, 25, out, leaf) && leaf && out.tile_id == 20);
        assert(pmtiles_find_entry(dir, 41, out, leaf) && !leaf && out.tile_id == 40);
        assert(!pmtiles_find_entry(dir, 100, out, leaf)); // past the last run
    }

    // Empty in, empty out.
    assert(pmtiles_coalesce_ranges({}, 100, 10).empty());

    // Contiguous + small gap merge; a gap over max_gap splits.
    {
        std::vector<PmtilesByteSpan> s = {
            {0, 10},   // idx0 [0,10)
            {10, 10},  // idx1 [10,20)  contiguous
            {35, 5},   // idx2 [35,40)  gap 15 > 10 -> new batch
            {45, 5},   // idx3 [45,50)  gap 5 <= 10 -> extend
        };
        const auto b = pmtiles_coalesce_ranges(s, 100, 10);
        assert(b.size() == 2);
        assert(b[0].lo == 0 && b[0].hi == 20);
        assert((b[0].spans == std::vector<size_t>{0, 1}));
        assert(b[1].lo == 35 && b[1].hi == 50);
        assert((b[1].spans == std::vector<size_t>{2, 3}));
    }

    // max_range stops a merge that would otherwise bridge the gap.
    {
        std::vector<PmtilesByteSpan> s = {{0, 10}, {10, 10}};  // merged span would be 20 bytes
        const auto b = pmtiles_coalesce_ranges(s, 15, 10);
        assert(b.size() == 2);
    }

    // Unsorted input is ordered by offset; span indices stay in original order.
    {
        std::vector<PmtilesByteSpan> s = {{10, 10}, {0, 10}};  // idx0 after idx1 by offset
        const auto b = pmtiles_coalesce_ranges(s, 100, 10);
        assert(b.size() == 1);
        assert(b[0].lo == 0 && b[0].hi == 20);
        assert((b[0].spans == std::vector<size_t>{1, 0}));
    }

    // A fully-nested span joins the batch without moving hi.
    {
        std::vector<PmtilesByteSpan> s = {{0, 20}, {5, 5}};  // [5,10) inside [0,20)
        const auto b = pmtiles_coalesce_ranges(s, 100, 10);
        assert(b.size() == 1);
        assert(b[0].lo == 0 && b[0].hi == 20);
        assert(b[0].spans.size() == 2);
    }

    std::printf("map_pmtiles_coalesce_test ok\n");
    return 0;
}
