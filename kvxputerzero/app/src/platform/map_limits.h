#pragma once

#include <cstdint>

namespace platform::map_limits {

// Kill switch: either this or the user's Online=Off setting blocks every map HTTP call.
constexpr bool kOnlineMapAccess = true;

// Contact placeholder — replace with a real page before shipping builds that hit OSM.
constexpr const char* kContactUrl = "https://example.invalid/kvxputerzero";
constexpr const char* kUserAgent = "kvxputerzero-map/0.1.0 (+https://example.invalid/kvxputerzero)";

// Nominatim usage policy: https://operations.osmfoundation.org/policies/nominatim/
// Max 1 req/s, identify with a real User-Agent, no bulk geocoding.
constexpr int kNominatimMaxPerSecond = 1;
constexpr int kNominatimMaxConnections = 1;
constexpr int kNominatimMaxPerDay = 50;

// OSM tile usage policy: https://operations.osmfoundation.org/policies/tiles/
// Bulk / offline prefetch is forbidden. Visible tiles only, low concurrency.
constexpr int kOsmTileMaxConnections = 2;
constexpr int kOsmTileMaxPerSecond = 2;
constexpr int kOsmTileMaxPerDay = 400;
constexpr int kOsmTileIdleDebounceMs = 400; // wait after pan/zoom before fetching

// Pack file download (user-supplied HTTPS origin only — never tile.openstreetmap.org
// or build.protomaps.com from the device). Be polite to community hosts.
constexpr int kPackMaxConnections = 2;
constexpr int kPackMinDelayMs = 200;
constexpr int kPackMaxPerDay = 3;
constexpr int64_t kPackMaxBytes = 512LL * 1024 * 1024;
constexpr int64_t kFreeSpaceMarginBytes = 64LL * 1024 * 1024;

// Shared backoff (HTTP 429 / 503 / 509 / timeout). Honor Retry-After when present.
constexpr int kBackoffStartMs = 2000;
constexpr int kBackoffCapMs = 5 * 60 * 1000;
constexpr int kMaxFailuresBeforeStop = 4;

// Manual pack updates only; refuse re-download of packs newer than this.
constexpr int kPackMinUpdateAgeDays = 30;

// Online tile disk cache (separate from offline packs).
constexpr int64_t kOnlineCacheMaxBytes = 50LL * 1024 * 1024;
constexpr int kOnlineCacheMinKeepDays = 7;

// In-memory decoded tile LRU (~12 * 256*256*2 ≈ 1.5 MB).
constexpr int kMemoryTileLru = 12;

} // namespace platform::map_limits
