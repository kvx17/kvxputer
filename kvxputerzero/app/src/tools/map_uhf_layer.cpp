#include "map_uhf_layer.h"

#include "uhf_store.h"

namespace tools {

MapLayer map_uhf_layer_from_library() {
    MapLayer layer;
    layer.id = "uhf";
    layer.name = "UHF tags";
    layer.visible = true;
    for (const auto& t : uhf::load_library()) {
        if (!t.has_fix) continue;
        MapLayerPoint p;
        p.lat = t.lat;
        p.lon = t.lon;
        p.color_rgb = 0xFC9800;
        p.label = t.name.empty() ? t.epc : t.name;
        p.detail = "EPC " + t.epc;
        if (!t.notes.empty()) p.detail += "\n" + t.notes;
        layer.points.push_back(std::move(p));
    }
    return layer;
}

std::vector<MapLayer> map_uhf_layers() {
    auto layer = map_uhf_layer_from_library();
    if (layer.points.empty()) return {};
    return {std::move(layer)};
}

} // namespace tools
