#pragma once

namespace app {

// Registers the Discovery map overlay loader (idempotent). Call before opening MapScreen
// from Discovered Networks / Devices so the tools provider is not stripped from the archive.
void ensure_discovery_map_layers_registered();

} // namespace app
