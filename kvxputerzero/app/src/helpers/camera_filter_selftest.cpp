#include "camera_filter.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

int main() {
    using tools::camfilter::Filter;
    std::set<std::string> names;
    for (int i = 0; i < static_cast<int>(Filter::Count); ++i) {
        const auto f = static_cast<Filter>(i);
        const char* name = tools::camfilter::filter_name(f);
        if (!name || !name[0]) {
            std::fprintf(stderr, "empty name at %d\n", i);
            return 1;
        }
        if (!names.insert(name).second) {
            std::fprintf(stderr, "duplicate name %s\n", name);
            return 1;
        }
        constexpr int w = 8;
        constexpr int h = 8;
        std::vector<uint16_t> rgb565(w * h, 0x07E0);
        std::vector<uint8_t> rgb888(w * h * 3, 128);
        tools::camfilter::apply_rgb565(rgb565, w, h, f);
        tools::camfilter::apply_rgb888(rgb888, w, h, f);
        if (rgb565.size() != static_cast<size_t>(w * h) || rgb888.size() != static_cast<size_t>(w * h * 3)) {
            std::fprintf(stderr, "size change for %s\n", name);
            return 1;
        }
    }

    auto f = Filter::Original;
    for (int i = 0; i < static_cast<int>(Filter::Count); ++i) {
        f = tools::camfilter::step_filter(f, 1);
    }
    if (f != Filter::Original) {
        std::fprintf(stderr, "step wrap failed forward\n");
        return 1;
    }
    for (int i = 0; i < static_cast<int>(Filter::Count); ++i) {
        f = tools::camfilter::step_filter(f, -1);
    }
    if (f != Filter::Original) {
        std::fprintf(stderr, "step wrap failed backward\n");
        return 1;
    }

    // Multi-exposure mask feather: a masked frame must hand off to the other frames
    // across a soft gradient, not a hard seam; fully-uncovered pixels stay black.
    {
        using tools::camfilter::MeMask;
        constexpr int w = 240;
        constexpr int h = 240;
        constexpr int n = w * h;
        const std::vector<uint8_t> dark(n * 3, 60);    // frame A, no mask
        const std::vector<uint8_t> bright(n * 3, 220); // frame B, left half masked
        std::vector<float> acc(n * 3, 0.0f);
        std::vector<float> cov(n, 0.0f);
        tools::camfilter::me_accumulate(dark, w, h, MeMask::None, 50, 20, acc, cov);
        tools::camfilter::me_accumulate(bright, w, h, MeMask::LeftHalf, 50, 20, acc, cov);
        std::vector<uint8_t> out;
        tools::camfilter::me_finish(acc, cov, w, h, 1.5f, 0, out);
        if (out.size() != static_cast<size_t>(n) * 3) {
            std::fprintf(stderr, "me_finish bad size\n");
            return 1;
        }
        const int row = h / 2;
        auto lum = [&](int x) { return out[(static_cast<size_t>(row) * w + x) * 3]; };
        const int left = lum(2), right = lum(w - 3);
        if (right <= left) {  // right half gets B's extra exposure, so it is brighter
            std::fprintf(stderr, "me feather: no A/B brightness step (%d vs %d)\n", left, right);
            return 1;
        }
        int distinct = 0, prev = -1;  // count intermediate steps across the border band
        for (int x = w / 2 - 14; x <= w / 2 + 14; ++x) {
            const int v = lum(x);
            if (v != prev) { ++distinct; prev = v; }
        }
        if (distinct < 3) {
            std::fprintf(stderr, "me feather: hard seam, not a gradient (%d levels)\n", distinct);
            return 1;
        }

        // A lone masked frame leaves its masked region uncovered -> black.
        std::vector<float> acc2(n * 3, 0.0f);
        std::vector<float> cov2(n, 0.0f);
        tools::camfilter::me_accumulate(bright, w, h, MeMask::LeftHalf, 50, 20, acc2, cov2);
        tools::camfilter::me_finish(acc2, cov2, w, h, 1.5f, 0, out);
        if (out[(static_cast<size_t>(row) * w + 1) * 3] != 0) {
            std::fprintf(stderr, "me: uncovered pixel not black\n");
            return 1;
        }

        // Each shaped mask covers its interior (filled) or its surround (inverted).
        // Hard edge (fade 0) makes centre vs corner decisive.
        constexpr int s = 200;
        struct ShapeCase {
            MeMask mask;
            bool centre_masked;  // true => centre black, corner kept
        };
        const ShapeCase cases[] = {
            {MeMask::Circle, true},    {MeMask::CircleInv, false}, {MeMask::Square, true},
            {MeMask::SquareInv, false}, {MeMask::Star, true},      {MeMask::StarInv, false},
        };
        for (const auto& c : cases) {
            const float centre = tools::camfilter::me_mask_coverage(s / 2, s / 2, s, s, c.mask, 50, 0);
            const float corner = tools::camfilter::me_mask_coverage(1, 1, s, s, c.mask, 50, 0);
            const float want_centre = c.centre_masked ? 0.0f : 1.0f;
            const float want_corner = c.centre_masked ? 1.0f : 0.0f;
            if (std::fabs(centre - want_centre) > 0.5f || std::fabs(corner - want_corner) > 0.5f) {
                std::fprintf(stderr, "me shape %s: centre %.2f corner %.2f\n",
                             tools::camfilter::me_mask_name(c.mask), centre, corner);
                return 1;
            }
        }
    }

    std::printf("camera_filter_selftest ok (%zu filters)\n", names.size());
    return 0;
}
