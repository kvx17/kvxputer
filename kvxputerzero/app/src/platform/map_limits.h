#pragma once

#include <cstdint>

namespace platform::map_limits {

// Kill switch: either this or the user's Online=Off setting blocks every map HTTP call.
constexpr bool kOnlineMapAccess = true;

// Contact placeholder — replace with a real page before shipping builds that hit OSM.
constexpr const char* kContactUrl = "https://example.invalid/kvxputerzero";
constexpr const char* kUserAgent = "kvxputerzero-map/0.1.1 (+https://example.invalid/kvxputerzero)";

// Nominatim usage policy: https://operations.osmfoundation.org/policies/nominatim/
constexpr int kNominatimMaxPerSecond = 1;
constexpr int kNominatimMaxConnections = 1;
constexpr int kNominatimMaxPerDay = 50;

// PMTiles range reads against the pinned Protomaps daily build (visible tiles + region extract).
constexpr const char* kPmtilesHost = "build.protomaps.com";
// Folder name of the stored tiles. Independent of the URL below: changing it hides installed regions.
constexpr const char* kPmtilesArchiveDate = "20261215";
// Daily builds are deleted after about a week; only one per version stays. Pick such a one from
// https://build-metadata.protomaps.dev/builds.json (older than two weeks), and the same in CMakeLists.txt.
constexpr const char* kPmtilesUrl = "https://build.protomaps.com/20260811.pmtiles";

// UI zoom ceiling. Source archive max is typically 15; z16–z17 overzoom from z15 tiles.
constexpr int kMapMaxZoom = KVX_UI_LARGE ? 19 : 17; // HackberryPi: z15+ redrawn from vector tiles
constexpr int kMapSourceMaxZoom = 15;
// VersaTiles fallback host only after Protomaps magic fails (must still be a .pmtiles URL).
constexpr const char* kPmtilesFallbackHost = "download.versatiles.org";

// Region extract is latency-bound: each range is a fresh curl process + TLS handshake,
// so throughput scales with how many run at once. 4 parallel reads are fine for the
// Protomaps build CDN (static byte-range GETs). Raise further only if the host tolerates
// it without 429s (a 429 triggers the shared backoff and makes the whole download slower).
constexpr int kPmtilesMaxConnections = 4;
constexpr int kPmtilesMaxPerSecond = 8; // pan / peek
// Region extract: each curl is a new process+TLS, so prefer large ranges and no gap.
constexpr int kPmtilesBulkMaxPerSecond = 0; // 0 = no artificial delay
constexpr int64_t kPmtilesMaxRangeBytes = 1024LL * 1024;      // peek / default
constexpr int64_t kPmtilesBulkMaxRangeBytes = 8LL * 1024 * 1024; // region extract
// Skip holes between tiles inside one range — pulling a few unused in-between bytes is
// cheaper than paying another TLS handshake for a separate request.
constexpr int64_t kPmtilesCoalesceGapBytes = 1024LL * 1024;
constexpr int kPmtilesIdleDebounceMs = 400;

// Pack/region download politeness (region extract uses PmtilesRange, not PackFile).
constexpr int kPackMaxConnections = 2;
constexpr int kPackMinDelayMs = 200;
constexpr int64_t kFreeSpaceMarginBytes = 64LL * 1024 * 1024;

// Visited-tile peek cache (separate from installed regions).
constexpr int64_t kOnlineCacheMaxBytes = 50LL * 1024 * 1024;
constexpr int kOnlineCacheMinKeepDays = 7;

// In-memory decoded tile LRU (~12 * 256*256*2 ≈ 1.5 MB).
constexpr int kMemoryTileLru = 12;

// Shared backoff (HTTP 429 / 503 / 509 / timeout).
constexpr int kBackoffStartMs = 2000;
constexpr int kBackoffCapMs = 5 * 60 * 1000;
constexpr int kMaxFailuresBeforeStop = 4;

} // namespace platform::map_limits
