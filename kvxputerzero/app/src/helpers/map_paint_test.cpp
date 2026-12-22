#include "map_paint.h"
#include "map_pmtiles.h"

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

int fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    const char* path = "src/tools/testdata/caba_z12_1383_2468.mvt";
    int zoom = 12;
    if (argc > 1) path = argv[1];
    if (argc > 2) zoom = std::atoi(argv[2]);
    std::ifstream in(path, std::ios::binary);
    if (!in) return fail("open fixture");
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < 20) return fail("short fixture");
    std::vector<uint8_t> mvt;
    std::string err;
    if (bytes.size() >= 2 && bytes[0] == 0x1f && bytes[1] == 0x8b) {
        if (!tools::pmtiles_gunzip(bytes.data(), bytes.size(), mvt, 1024 * 1024, err))
            return fail(err.c_str());
    } else {
        mvt = std::move(bytes);
    }

    std::vector<uint16_t> pixels;
    std::vector<tools::MapPaintLabel> labels;
    if (!tools::map_paint_tile(mvt.data(), mvt.size(), zoom, tools::map_theme_night(), pixels, labels, err))
        return fail(err.c_str());
    if (pixels.size() != 256u * 256u) return fail("pixel count");

    const auto theme = tools::map_theme_night();
    int land = 0, park = 0, road = 0, water = 0;
    for (uint16_t c : pixels) {
        if (c == theme.land) ++land;
        else if (c == theme.park) ++park;
        else if (c == theme.road || c == theme.road_major) ++road;
        else if (c == theme.water) ++water;
    }
    // Low-zoom world tiles are mostly ocean + landcover; city fixtures have parks/roads.
    if (land + park < 1000) return fail("expected land pixels");
    if (water < 10) return fail("expected water pixels");
    if (zoom >= 12) {
        if (park < 10) return fail("expected park pixels");
        if (road < 10) return fail("expected road pixels");
        if (labels.empty()) return fail("expected place labels");
    }

    std::printf("map_paint_test: ok land=%d park=%d road=%d water=%d labels=%zu%s\n", land, park, road,
                water, labels.size(), labels.empty() ? "" : (" (" + labels[0].name + ")").c_str());
    return 0;
}
