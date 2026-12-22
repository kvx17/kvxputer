#include "map_layer.h"

namespace tools {
namespace {

MapLayerProvider g_provider = nullptr;

} // namespace

void map_layer_set_provider(MapLayerProvider fn) { g_provider = fn; }

std::vector<MapLayer> map_layers() {
    if (!g_provider) return {};
    return g_provider();
}

} // namespace tools
