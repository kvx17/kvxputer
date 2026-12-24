#include "map_tiles.h"

#include "map_pmtiles.h"
#include "user_paths.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/statvfs.h>

namespace tools {
namespace {

namespace fs = std::filesystem;
constexpr double kPi = 3.14159265358979323846;
constexpr int kTile = 256;

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string read_text(const std::string& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return trim(ss.str());
}

std::string json_escape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') {
            o.push_back('\\');
            o.push_back(c);
        } else
            o.push_back(c);
    }
    return o;
}

bool json_find_string(const std::string& j, const char* key, std::string& out) {
    const std::string pat = std::string("\"") + key + "\"";
    auto pos = j.find(pat);
    if (pos == std::string::npos) return false;
    pos = j.find(':', pos);
    if (pos == std::string::npos) return false;
    pos = j.find('"', pos);
    if (pos == std::string::npos) return false;
    ++pos;
    std::string v;
    while (pos < j.size() && j[pos] != '"') {
        if (j[pos] == '\\' && pos + 1 < j.size()) {
            v.push_back(j[pos + 1]);
            pos += 2;
        } else {
            v.push_back(j[pos++]);
        }
    }
    out = v;
    return true;
}

bool json_find_number(const std::string& j, const char* key, double& out) {
    const std::string pat = std::string("\"") + key + "\"";
    auto pos = j.find(pat);
    if (pos == std::string::npos) return false;
    pos = j.find(':', pos);
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < j.size() && (j[pos] == ' ' || j[pos] == '\t')) ++pos;
    char* end = nullptr;
    out = std::strtod(j.c_str() + pos, &end);
    return end != j.c_str() + pos;
}

bool maybe_gunzip(const std::vector<uint8_t>& in, std::vector<uint8_t>& out, std::string& error) {
    if (in.size() >= 2 && in[0] == 0x1f && in[1] == 0x8b)
        return pmtiles_gunzip(in.data(), in.size(), out, 512 * 1024, error);
    out = in;
    return true;
}

} // namespace

uint16_t map_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

void lonlat_to_pixel(double lon, double lat, int zoom, double& px, double& py) {
    const double n = static_cast<double>(1 << zoom);
    lat = std::max(-85.05112878, std::min(85.05112878, lat));
    const double sin_lat = std::sin(lat * kPi / 180.0);
    px = (lon + 180.0) / 360.0 * n * kTile;
    py = (0.5 - std::log((1.0 + sin_lat) / (1.0 - sin_lat)) / (4.0 * kPi)) * n * kTile;
}

void pixel_to_lonlat(double px, double py, int zoom, double& lon, double& lat) {
    const double n = static_cast<double>(1 << zoom);
    lon = px / (n * kTile) * 360.0 - 180.0;
    const double y = 0.5 - py / (n * kTile);
    lat = 90.0 - 360.0 * std::atan(std::exp(-y * 2.0 * kPi)) / kPi;
}

void lonlat_to_tile(double lon, double lat, int zoom, int& tx, int& ty) {
    double px = 0, py = 0;
    lonlat_to_pixel(lon, lat, zoom, px, py);
    tx = static_cast<int>(std::floor(px / kTile));
    ty = static_cast<int>(std::floor(py / kTile));
    const int max = 1 << zoom;
    if (tx < 0) tx = 0;
    if (ty < 0) ty = 0;
    if (tx >= max) tx = max - 1;
    if (ty >= max) ty = max - 1;
}

double meters_per_pixel(double lat, int zoom) {
    return std::cos(lat * kPi / 180.0) * 156543.03392 / static_cast<double>(1 << zoom);
}

std::string format_coord_decimal(double lat, double lon) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.5f, %.5f", lat, lon);
    return buf;
}

std::string format_coord_dms(double lat, double lon) {
    auto one = [](double v, char pos, char neg) {
        const char hemi = v >= 0 ? pos : neg;
        v = std::fabs(v);
        const int d = static_cast<int>(v);
        const double mf = (v - d) * 60.0;
        const int m = static_cast<int>(mf);
        const double s = (mf - m) * 60.0;
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%d°%02d'%04.1f\"%c", d, m, s, hemi);
        return std::string(buf);
    };
    return one(lat, 'N', 'S') + " " + one(lon, 'E', 'W');
}

bool parse_coord(const std::string& text, double& lat, double& lon) {
    std::string t = trim(text);
    for (char& c : t) {
        if (c == ',') c = ' ';
    }
    {
        double a = 0, b = 0;
        if (std::sscanf(t.c_str(), "%lf %lf", &a, &b) == 2 && a >= -90 && a <= 90 && b >= -180 &&
            b <= 180) {
            lat = a;
            lon = b;
            return true;
        }
    }
    int d1 = 0, m1 = 0, d2 = 0, m2 = 0;
    double s1 = 0, s2 = 0;
    char h1 = 0, h2 = 0;
    if (std::sscanf(t.c_str(), "%d°%d'%lf\"%c %d°%d'%lf\"%c", &d1, &m1, &s1, &h1, &d2, &m2, &s2,
                    &h2) == 8) {
        lat = d1 + m1 / 60.0 + s1 / 3600.0;
        lon = d2 + m2 / 60.0 + s2 / 3600.0;
        if (h1 == 'S' || h1 == 's') lat = -lat;
        if (h2 == 'W' || h2 == 'w') lon = -lon;
        return lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180;
    }
    return false;
}

TileCache::TileCache(int capacity) : capacity_(capacity) {}

MapTilePixels* TileCache::get(const MapTileKey& key) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = map_.find(key);
    if (it == map_.end()) return nullptr;
    it->second.last_use = ++clock_;
    return &it->second;
}

void TileCache::put(MapTilePixels tile) {
    std::lock_guard<std::mutex> lock(mu_);
    tile.last_use = ++clock_;
    map_[tile.key] = std::move(tile);
    while (static_cast<int>(map_.size()) > capacity_) {
        auto oldest = map_.begin();
        for (auto it = map_.begin(); it != map_.end(); ++it) {
            if (it->second.last_use < oldest->second.last_use) oldest = it;
        }
        map_.erase(oldest);
    }
}

void TileCache::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    map_.clear();
}

std::string maps_data_dir() { return tools::data_dir("maps"); }

std::string maps_config_dir() {
    const fs::path p = fs::path(tools::config_dir()) / "map";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string maps_packs_dir() {
    const std::string override = read_text((fs::path(maps_config_dir()) / "pack_dir.txt").string());
    if (!override.empty()) {
        std::error_code ec;
        fs::create_directories(override, ec);
        return override;
    }
    const fs::path p = fs::path(maps_data_dir()) / "packs";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string maps_bundled_packs_dir() {
#ifndef MAP_PACK_BUILD_PATH
#define MAP_PACK_BUILD_PATH ""
#endif
    if (const char* env = std::getenv("KVX_MAP_PACKS")) {
        if (env[0]) return env;
    }
    const char* candidates[] = {
        MAP_PACK_BUILD_PATH,
        "/usr/share/kvxputerzero/maps/packs",
        "/usr/local/share/kvxputerzero/maps/packs",
    };
    for (const char* c : candidates) {
        if (!c || !c[0]) continue;
        std::error_code ec;
        if (fs::is_directory(c, ec)) return c;
    }
    return {};
}

std::string maps_bundled_tiles_dir() {
#ifndef MAP_TILES_BUILD_PATH
#define MAP_TILES_BUILD_PATH ""
#endif
    if (const char* env = std::getenv("KVX_MAP_TILES_SEED")) {
        if (env[0]) return env;
    }
    const char* candidates[] = {
        MAP_TILES_BUILD_PATH,
        "/usr/share/kvxputerzero/maps/tiles",
        "/usr/local/share/kvxputerzero/maps/tiles",
    };
    for (const char* c : candidates) {
        if (!c || !c[0]) continue;
        std::error_code ec;
        if (fs::is_directory(c, ec)) return c;
    }
    return {};
}

std::string maps_tiles_dir() {
    if (const char* env = std::getenv("KVX_MAP_TILES")) {
        if (env[0]) return env;
    }
    // Prefer writable user dir; seed tiles from the build/package are copied on first use.
    const fs::path p = fs::path(maps_data_dir()) / "tiles";
    std::error_code ec;
    fs::create_directories(p, ec);
    const std::string seed = maps_bundled_tiles_dir();
    if (!seed.empty() && fs::is_directory(seed, ec)) {
        for (const auto& de : fs::directory_iterator(seed, ec)) {
            if (!de.is_directory(ec)) continue;
            const fs::path dest = p / de.path().filename();
            fs::create_directories(dest, ec);
            // Always merge; skip_existing keeps user/region tiles, fills in world seed.
            fs::copy(de.path(), dest, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
        }
    }
    // Seed world.json into packs so offline zoom knows z0–z3 exist globally.
    const std::string bpacks = maps_bundled_packs_dir();
    if (!bpacks.empty()) {
        const fs::path world_src = fs::path(bpacks) / "world.json";
        const fs::path world_dst = fs::path(maps_packs_dir()) / "world.json";
        if (fs::is_regular_file(world_src, ec) && !fs::exists(world_dst, ec))
            fs::copy_file(world_src, world_dst, ec);
    }
    return p.string();
}

std::string maps_online_cache_dir() {
    const fs::path p = fs::path(maps_data_dir()) / "online-cache";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string maps_places_path() { return (fs::path(maps_data_dir()) / "places.json").string(); }

std::string maps_tracks_dir() {
    const fs::path p = fs::path(maps_data_dir()) / "tracks";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

int64_t maps_free_bytes(const std::string& path) {
    struct statvfs st {};
    if (statvfs(path.c_str(), &st) != 0) return 0;
    return static_cast<int64_t>(st.f_bavail) * static_cast<int64_t>(st.f_frsize);
}

// ---- RegionTilePack: all region tiles in one file + a small index (see map_tiles.h) ----
namespace {
constexpr uint32_t kPackHeaderBytes = 16;  // z,x,y,len as 4x u32

template <typename T>
void pack_write(std::ostream& os, T v) {
    os.write(reinterpret_cast<const char*>(&v), sizeof(T));
}
template <typename T>
bool pack_read(std::istream& is, T& v) {
    is.read(reinterpret_cast<char*>(&v), sizeof(T));
    return static_cast<size_t>(is.gcount()) == sizeof(T);
}
}  // namespace

void RegionTilePack::open(const std::string& tiles_dir, const std::string& date, bool read_only) {
    if (tiles_dir.empty() || date.empty()) return;
    const std::string dir = (fs::path(tiles_dir) / date).string();
    std::lock_guard<std::mutex> lock(mu_);
    if (!dir_.empty() && dir == dir_ && read_only == read_only_) return;  // already open on this path
    // Switching regions (new archive date): drop the old state.
    if (pack_.is_open()) pack_.close();
    if (idx_.is_open()) idx_.close();
    index_.clear();
    pack_end_ = 0;
    since_flush_ = 0;
    read_only_ = read_only;
    dir_ = dir;
    pack_path_ = (fs::path(dir) / "tiles.pack").string();
    idx_path_ = (fs::path(dir) / "tiles.idx").string();

    // Load the index cache if present.
    std::error_code ec;
    const uint64_t pack_size = fs::exists(pack_path_, ec)
                                   ? static_cast<uint64_t>(fs::file_size(pack_path_, ec))
                                   : 0;
    uint64_t covered = 0;
    {
        std::ifstream in(idx_path_, std::ios::binary);
        if (in) {
            uint32_t z, x, y, len;
            uint64_t off;
            while (pack_read(in, z) && pack_read(in, x) && pack_read(in, y) && pack_read(in, off) &&
                   pack_read(in, len)) {
                if (off + len > pack_size) break;  // torn/ahead of data -> stop, recover by scan
                index_[MapTileKey{static_cast<int>(z), static_cast<int>(x), static_cast<int>(y)}] =
                    Entry{off, len};
                covered = std::max(covered, off + len);
            }
        }
    }
    pack_end_ = pack_size;
    // Recover any tail the index is missing (e.g. crash between pack append and idx append).
    if (covered < pack_size) scan_pack_from(covered);
}

bool RegionTilePack::is_open() const {
    std::lock_guard<std::mutex> lock(mu_);
    return !dir_.empty();
}

// Rebuild index entries by walking self-describing records from `offset` to EOF. Appends
// recovered records to the idx file so the next open is fast. Caller holds mu_.
void RegionTilePack::scan_pack_from(uint64_t offset) {
    std::ifstream in(pack_path_, std::ios::binary);
    if (!in) return;
    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    // Persist recovered records so the next open is fast — but never when read_only (a reader
    // sharing the files with the writing resolver must not append to its .idx).
    std::ofstream idxfix;
    if (!read_only_) idxfix.open(idx_path_, std::ios::binary | std::ios::app);
    uint64_t pos = offset;
    uint32_t z, x, y, len;
    while (pack_read(in, z) && pack_read(in, x) && pack_read(in, y) && pack_read(in, len)) {
        const uint64_t data_off = pos + kPackHeaderBytes;
        if (data_off + len > pack_end_) break;  // truncated record at the tail
        index_[MapTileKey{static_cast<int>(z), static_cast<int>(x), static_cast<int>(y)}] =
            Entry{data_off, len};
        if (idxfix) {
            pack_write(idxfix, z);
            pack_write(idxfix, x);
            pack_write(idxfix, y);
            pack_write(idxfix, data_off);
            pack_write(idxfix, len);
        }
        pos = data_off + len;
        in.seekg(static_cast<std::streamoff>(pos), std::ios::beg);
    }
}

bool RegionTilePack::ensure_streams() {
    if (pack_.is_open()) return true;
    if (pack_path_.empty()) return false;
    std::error_code ec;
    fs::create_directories(fs::path(pack_path_).parent_path(), ec);
    if (!fs::exists(pack_path_, ec)) {
        std::ofstream create(pack_path_, std::ios::binary);  // touch
    }
    pack_.open(pack_path_, std::ios::binary | std::ios::in | std::ios::out);
    if (!pack_.is_open()) return false;
    if (!idx_.is_open()) idx_.open(idx_path_, std::ios::binary | std::ios::app);
    return true;
}

bool RegionTilePack::contains(const MapTileKey& key) const {
    std::lock_guard<std::mutex> lock(mu_);
    return index_.find(key) != index_.end();
}

bool RegionTilePack::get(const MapTileKey& key, std::vector<uint8_t>& out) const {
    std::lock_guard<std::mutex> lock(mu_);
    const auto it = index_.find(key);
    if (it == index_.end()) return false;
    if (!pack_.is_open()) {
        pack_.open(pack_path_, std::ios::binary | std::ios::in | std::ios::out);
        if (!pack_.is_open()) return false;
    }
    pack_.flush();  // make pending appends visible before switching to read
    pack_.clear();
    pack_.seekg(static_cast<std::streamoff>(it->second.off), std::ios::beg);
    out.resize(it->second.len);
    pack_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(it->second.len));
    const bool ok = static_cast<size_t>(pack_.gcount()) == it->second.len;
    if (!ok) out.clear();
    return ok;
}

void RegionTilePack::put(const MapTileKey& key, const std::vector<uint8_t>& bytes) {
    if (bytes.empty()) return;
    std::lock_guard<std::mutex> lock(mu_);
    if (index_.find(key) != index_.end()) return;  // dedup
    if (!ensure_streams()) return;
    pack_.clear();
    pack_.seekp(0, std::ios::end);
    const uint64_t header_off = static_cast<uint64_t>(pack_.tellp());
    const uint32_t len = static_cast<uint32_t>(bytes.size());
    pack_write(pack_, static_cast<uint32_t>(key.z));
    pack_write(pack_, static_cast<uint32_t>(key.x));
    pack_write(pack_, static_cast<uint32_t>(key.y));
    pack_write(pack_, len);
    pack_.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(len));
    if (!pack_) return;  // write failed (disk full etc.) — leave index untouched
    const uint64_t data_off = header_off + kPackHeaderBytes;
    pack_write(idx_, static_cast<uint32_t>(key.z));
    pack_write(idx_, static_cast<uint32_t>(key.x));
    pack_write(idx_, static_cast<uint32_t>(key.y));
    pack_write(idx_, data_off);
    pack_write(idx_, len);
    index_[key] = Entry{data_off, len};
    pack_end_ = data_off + len;
    if (++since_flush_ >= 128) {
        pack_.flush();
        idx_.flush();
        since_flush_ = 0;
    }
}

void RegionTilePack::flush() {
    std::lock_guard<std::mutex> lock(mu_);
    if (pack_.is_open()) pack_.flush();
    if (idx_.is_open()) idx_.flush();
    since_flush_ = 0;
}

void RegionTilePack::for_each_key(const std::function<void(const MapTileKey&)>& fn) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& [key, _] : index_) fn(key);
}

size_t RegionTilePack::size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return index_.size();
}

void RegionTilePack::remove_files() {
    std::lock_guard<std::mutex> lock(mu_);
    if (pack_.is_open()) pack_.close();
    if (idx_.is_open()) idx_.close();
    index_.clear();
    pack_end_ = 0;
    since_flush_ = 0;
    std::error_code ec;
    if (!pack_path_.empty()) fs::remove(pack_path_, ec);
    if (!idx_path_.empty()) fs::remove(idx_path_, ec);
}

void RegionTilePack::keep_only(const std::function<bool(const MapTileKey&)>& keep) {
    std::lock_guard<std::mutex> lock(mu_);
    if (index_.empty() || pack_path_.empty()) return;
    // Compact: copy kept tiles into a fresh pack, then swap. Rare (user deletes a region),
    // so a full rewrite is fine; it reclaims disk and keeps inode count at 2.
    if (pack_.is_open()) pack_.flush();
    const std::string tmp_pack = pack_path_ + ".tmp";
    const std::string tmp_idx = idx_path_ + ".tmp";
    std::ifstream src(pack_path_, std::ios::binary);
    std::ofstream dp(tmp_pack, std::ios::binary | std::ios::trunc);
    std::ofstream di(tmp_idx, std::ios::binary | std::ios::trunc);
    if (!src || !dp || !di) return;
    std::unordered_map<MapTileKey, Entry, MapTileKeyHash> kept;
    std::vector<uint8_t> buf;
    uint64_t out_pos = 0;
    for (const auto& [key, e] : index_) {
        if (!keep(key)) continue;
        src.clear();
        src.seekg(static_cast<std::streamoff>(e.off), std::ios::beg);
        buf.resize(e.len);
        src.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(e.len));
        if (static_cast<size_t>(src.gcount()) != e.len) continue;
        pack_write(dp, static_cast<uint32_t>(key.z));
        pack_write(dp, static_cast<uint32_t>(key.x));
        pack_write(dp, static_cast<uint32_t>(key.y));
        pack_write(dp, e.len);
        dp.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(e.len));
        const uint64_t data_off = out_pos + kPackHeaderBytes;
        pack_write(di, static_cast<uint32_t>(key.z));
        pack_write(di, static_cast<uint32_t>(key.x));
        pack_write(di, static_cast<uint32_t>(key.y));
        pack_write(di, data_off);
        pack_write(di, e.len);
        kept[key] = Entry{data_off, e.len};
        out_pos = data_off + e.len;
    }
    dp.flush();
    di.flush();
    dp.close();
    di.close();
    src.close();
    if (pack_.is_open()) pack_.close();
    if (idx_.is_open()) idx_.close();
    std::error_code ec;
    fs::rename(tmp_pack, pack_path_, ec);
    fs::rename(tmp_idx, idx_path_, ec);
    index_.swap(kept);
    pack_end_ = out_pos;
}

void TileResolver::set_packs_dir(const std::string& dir) { packs_dir_ = dir; }
void TileResolver::set_tiles_dir(const std::string& dir) {
    tiles_dir_ = dir;
    open_region_pack();
}
void TileResolver::set_online_cache_dir(const std::string& dir) { online_cache_dir_ = dir; }

std::string TileResolver::tile_disk_path(const MapTileKey& key, bool peek) const {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s/%d/%d/%d.mvt", archive_date_.c_str(), key.z, key.x, key.y);
    const fs::path base = peek ? fs::path(online_cache_dir_) : fs::path(tiles_dir_);
    return (base / buf).string();
}

bool TileResolver::region_covers(const MapRegionManifest& m, const MapTileKey& key) const {
    if (key.z < m.min_zoom || key.z > m.max_zoom) return false;
    int tx0 = 0, ty0 = 0, tx1 = 0, ty1 = 0;
    lonlat_to_tile(m.west, m.north, key.z, tx0, ty0);
    lonlat_to_tile(m.east, m.south, key.z, tx1, ty1);
    if (tx0 > tx1) std::swap(tx0, tx1);
    if (ty0 > ty1) std::swap(ty0, ty1);
    return key.x >= tx0 && key.x <= tx1 && key.y >= ty0 && key.y <= ty1;
}

bool TileResolver::any_region_covers(const MapTileKey& key) const {
    for (const auto& m : manifests_) {
        if (region_covers(m, key)) return true;
    }
    return false;
}

int TileResolver::max_offline_zoom_at(double lat, double lon) const {
    int best = -1;
    for (const auto& m : manifests_) {
        if (lon < m.west || lon > m.east || lat < m.south || lat > m.north) continue;
        best = std::max(best, m.max_zoom);
    }
    return best;
}

bool TileResolver::load_manifest(const std::string& path, MapRegionManifest& m, std::string& error) const {
    const std::string j = read_text(path);
    if (j.empty()) {
        error = "empty manifest";
        return false;
    }
    if (!json_find_string(j, "id", m.id)) {
        error = "no id";
        return false;
    }
    json_find_string(j, "name", m.name);
    json_find_string(j, "archive_date", m.archive_date);
    double v = 0;
    if (json_find_number(j, "west", v)) m.west = v;
    if (json_find_number(j, "south", v)) m.south = v;
    if (json_find_number(j, "east", v)) m.east = v;
    if (json_find_number(j, "north", v)) m.north = v;
    if (json_find_number(j, "min_zoom", v)) m.min_zoom = static_cast<int>(v);
    if (json_find_number(j, "max_zoom", v)) m.max_zoom = static_cast<int>(v);
    if (json_find_number(j, "bytes", v)) m.bytes = static_cast<int64_t>(v);
    return true;
}

bool TileResolver::save_manifest(const MapRegionManifest& m, std::string& error) {
    if (packs_dir_.empty()) {
        error = "no packs dir";
        return false;
    }
    std::error_code ec;
    fs::create_directories(packs_dir_, ec);
    const fs::path path = fs::path(packs_dir_) / (m.id + ".json");
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        error = "cannot write manifest";
        return false;
    }
    out << "{\n"
        << "  \"id\": \"" << json_escape(m.id) << "\",\n"
        << "  \"name\": \"" << json_escape(m.name) << "\",\n"
        << "  \"west\": " << m.west << ",\n"
        << "  \"south\": " << m.south << ",\n"
        << "  \"east\": " << m.east << ",\n"
        << "  \"north\": " << m.north << ",\n"
        << "  \"min_zoom\": " << m.min_zoom << ",\n"
        << "  \"max_zoom\": " << m.max_zoom << ",\n"
        << "  \"bytes\": " << m.bytes << ",\n"
        << "  \"archive_date\": \"" << json_escape(m.archive_date) << "\"\n"
        << "}\n";
    return true;
}

void TileResolver::reload_packs() {
    pack_infos_.clear();
    manifests_.clear();
    cache_.clear();
    auto load_dir = [&](const std::string& dir) {
        if (dir.empty()) return;
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return;
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            if (!de.is_regular_file(ec)) continue;
            if (de.path().extension() != ".json") continue;
            MapRegionManifest m;
            std::string err;
            if (!load_manifest(de.path().string(), m, err)) continue;
            bool skip = false;
            for (const auto& info : pack_infos_) {
                if (info.id == m.id) {
                    skip = true;
                    break;
                }
            }
            if (skip) continue;
            MapPackInfo info;
            info.id = m.id;
            info.path = de.path().string();
            info.name = m.name.empty() ? m.id : m.name;
            info.west = m.west;
            info.south = m.south;
            info.east = m.east;
            info.north = m.north;
            info.min_zoom = m.min_zoom;
            info.max_zoom = m.max_zoom;
            info.bytes = m.bytes;
            info.source_date = m.archive_date;
            pack_infos_.push_back(info);
            manifests_.push_back(std::move(m));
        }
    };
    load_dir(packs_dir_);
    load_dir(maps_bundled_packs_dir());
}

void TileResolver::delete_region(const std::string& id) {
    delete_region_manifest(id);
    purge_uncovered_tiles();
}

void TileResolver::delete_region_manifest(const std::string& id) {
    std::error_code ec;
    fs::remove(fs::path(packs_dir_) / (id + ".json"), ec);
    // Reload without this id so purge_uncovered_tiles sees the remaining coverage.
    reload_packs();
}

void TileResolver::purge_uncovered_tiles() {
    std::error_code ec;
    if (tiles_dir_.empty() || archive_date_.empty()) return;
    // Pack store: compact out tiles no remaining region covers (or drop the pack entirely).
    open_region_pack();
    if (manifests_.empty())
        region_pack_.remove_files();
    else
        region_pack_.keep_only([this](const MapTileKey& k) { return any_region_covers(k); });
    const fs::path root = fs::path(tiles_dir_) / archive_date_;
    if (!fs::is_directory(root, ec)) return;
    for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator();
         ++it) {
        if (!it->is_regular_file(ec)) continue;
        if (it->path().extension() != ".mvt") continue;
        // path: date/z/x/y.mvt
        const auto y_stem = it->path().stem().string();
        const auto x_str = it->path().parent_path().filename().string();
        const auto z_str = it->path().parent_path().parent_path().filename().string();
        MapTileKey key{};
        try {
            key.z = std::stoi(z_str);
            key.x = std::stoi(x_str);
            key.y = std::stoi(y_stem);
        } catch (...) {
            continue;
        }
        if (!any_region_covers(key)) fs::remove(it->path(), ec);
    }
}

void TileResolver::fill_placeholder(MapTilePixels& tile) const {
    tile.rgb565.assign(static_cast<size_t>(kTile * kTile), map_rgb565(36, 40, 48));
    tile.labels.clear();
    tile.from_online = false;
}

bool TileResolver::paint_from_bytes(const MapTileKey& key, const std::vector<uint8_t>& bytes,
                                    bool from_online, MapTilePixels& out) {
    std::vector<uint8_t> mvt;
    std::string err;
    if (!maybe_gunzip(bytes, mvt, err)) return false;
    out.key = key;
    out.from_online = from_online;
    if (!map_paint_tile(mvt.data(), mvt.size(), key.z, theme_, out.rgb565, out.labels, err,
                        paint_layers_))
        return false;
    return true;
}

bool TileResolver::load_painted(const std::string& path, const MapTileKey& key, bool from_online,
                                MapTilePixels& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return false;
    return paint_from_bytes(key, bytes, from_online, out);
}

bool TileResolver::overzoom_from_parent(const MapTileKey& key, MapTilePixels& out) {
    if (key.z <= 0) return false;
    constexpr int kDim = 256;
    constexpr int kMaxShift = KVX_UI_LARGE ? 5 : 4;
    for (int shift = 1; shift <= key.z && shift <= kMaxShift; ++shift) {
        const int pz = key.z - shift;
        const int scale = 1 << shift;
        const int block = kDim / scale;
        if (block < 1) continue;
        const int px = key.x >> shift;
        const int py = key.y >> shift;
        const MapTileKey parent{pz, px, py};
        if constexpr (KVX_UI_LARGE) {
            // HackberryPi: redraw the parent's vectors at this zoom (sharp) instead of
            // stretching its pixels. Costs one MVT decode per tile; tiles are cached.
            std::vector<uint8_t> raw, mvt;
            bool online = false;
            auto read_file = [&raw](const fs::path& path) {
                std::ifstream in(path, std::ios::binary);
                if (in) raw.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                return !raw.empty();
            };
            if (!region_pack_.get(parent, raw) && !read_file(tile_disk_path(parent, false)))
                online = read_file(tile_disk_path(parent, true));
            std::string err;
            if (!raw.empty() && maybe_gunzip(raw, mvt, err) &&
                map_paint_tile(mvt.data(), mvt.size(), key.z, theme_, out.rgb565, out.labels, err, paint_layers_,
                               shift, key.x - (px << shift), key.y - (py << shift))) {
                out.key = key;
                out.from_online = online;
                if (online) any_online_ = true;
                return true;
            }
        }
        MapTilePixels src;
        bool got = false;
        if (auto* hit = cache_.get(parent)) {
            if (!hit->rgb565.empty()) {
                src = *hit;
                got = true;
            }
        }
        if (!got && load_region_painted(parent, src)) got = true;
        if (!got && load_painted(tile_disk_path(parent, true), parent, true, src)) got = true;
        if (!got || src.rgb565.size() < static_cast<size_t>(kDim * kDim)) continue;

        const int local_x = key.x - (px << shift);
        const int local_y = key.y - (py << shift);
        const int ox = local_x * block;
        const int oy = local_y * block;
        out.key = key;
        out.from_online = src.from_online;
        out.rgb565.assign(static_cast<size_t>(kDim * kDim), 0);
        out.labels.clear();
        for (int y = 0; y < kDim; ++y) {
            const int sy = oy + y / scale;
            for (int x = 0; x < kDim; ++x) {
                const int sx = ox + x / scale;
                out.rgb565[static_cast<size_t>(y * kDim + x)] =
                    src.rgb565[static_cast<size_t>(sy * kDim + sx)];
            }
        }
        for (const auto& L : src.labels) {
            if (L.tile_x < ox || L.tile_y < oy || L.tile_x >= ox + block || L.tile_y >= oy + block)
                continue;
            MapPaintLabel c = L;
            c.tile_x = (L.tile_x - ox) * scale;
            c.tile_y = (L.tile_y - oy) * scale;
            out.labels.push_back(std::move(c));
        }
        if (src.from_online) any_online_ = true;
        return true;
    }
    return false;
}

MapTilePixels TileResolver::resolve(const MapTileKey& key, bool* need_fetch) {
    if (need_fetch) *need_fetch = false;
    // Protomaps basemap tops out at z15 — higher zooms overzoom below; don't fetch.
    constexpr int kSourceMaxZoom = 15;
    if (auto* hit = cache_.get(key)) {
        if (hit->from_online) any_online_ = true;
        if (hit->stand_in && need_fetch && online_enabled_ && key.z <= kSourceMaxZoom) *need_fetch = true;
        return *hit;
    }
    MapTilePixels tile;
    tile.key = key;
    // Any tile already stored: region pack / legacy file, or bundled world seed (z0–z3).
    // Do not gate on region manifests — seed tiles have no country cover.
    if (load_region_painted(key, tile)) {
        cache_.put(tile);
        return tile;
    }
    if (load_painted(tile_disk_path(key, true), key, true, tile)) {
        any_online_ = true;
        cache_.put(tile);
        return tile;
    }
    // z16–z17 (and missing higher detail): overzoom from a parent tile on disk.
    if (overzoom_from_parent(key, tile)) {
        // HackberryPi: the parent is only a stand-in; keep asking for the real tile (it replaces this).
        tile.stand_in = KVX_UI_LARGE && online_enabled_ && key.z <= kSourceMaxZoom;
        if (tile.stand_in && need_fetch) *need_fetch = true;
        cache_.put(tile);
        return tile;
    }
    if (online_enabled_ && key.z <= kSourceMaxZoom) {
        if (need_fetch) *need_fetch = true;
    }
    fill_placeholder(tile);
    return tile;
}

void TileResolver::store_online_tile(const MapTileKey& key, const std::vector<uint8_t>& mvt_or_gzip) {
    if (mvt_or_gzip.empty()) return;
    if (!online_cache_dir_.empty()) {
        const fs::path path = tile_disk_path(key, true);
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (out)
            out.write(reinterpret_cast<const char*>(mvt_or_gzip.data()),
                      static_cast<std::streamsize>(mvt_or_gzip.size()));
        evict_online_cache(50LL * 1024 * 1024);
    }
    MapTilePixels tile;
    if (!paint_from_bytes(key, mvt_or_gzip, true, tile)) return;
    any_online_ = true;
    cache_.put(std::move(tile));
}

void TileResolver::store_region_tile_raw(const MapTileKey& key, const std::vector<uint8_t>& mvt_or_gzip) {
    if (mvt_or_gzip.empty() || tiles_dir_.empty()) return;
    open_region_pack();
    region_pack_.put(key, mvt_or_gzip);  // one pack file, not one inode per tile
}

bool TileResolver::load_region_painted(const MapTileKey& key, MapTilePixels& out) {
    std::vector<uint8_t> bytes;
    if (region_pack_.get(key, bytes)) return paint_from_bytes(key, bytes, false, out);
    // Legacy / bundled-seed tiles still live as individual files.
    return load_painted(tile_disk_path(key, false), key, false, out);
}

bool TileResolver::has_region_tile(const MapTileKey& key) const {
    if (region_pack_.contains(key)) return true;
    std::error_code ec;
    return fs::exists(tile_disk_path(key, false), ec);
}

int64_t TileResolver::packs_bytes() const {
    int64_t n = 0;
    for (const auto& p : pack_infos_) n += p.bytes;
    return n;
}

int64_t TileResolver::online_cache_bytes() const {
    if (online_cache_dir_.empty()) return 0;
    int64_t n = 0;
    std::error_code ec;
    if (!fs::is_directory(online_cache_dir_, ec)) return 0;
    for (auto it = fs::recursive_directory_iterator(online_cache_dir_, ec);
         it != fs::recursive_directory_iterator(); ++it) {
        if (it->is_regular_file(ec)) n += static_cast<int64_t>(it->file_size(ec));
    }
    return n;
}

void TileResolver::evict_online_cache(int64_t max_bytes) {
    if (online_cache_dir_.empty() || max_bytes <= 0) return;
    std::error_code ec;
    struct Ent {
        fs::path path;
        int64_t bytes;
        std::time_t mtime;
    };
    std::vector<Ent> files;
    int64_t total = 0;
    for (auto it = fs::recursive_directory_iterator(online_cache_dir_, ec);
         it != fs::recursive_directory_iterator(); ++it) {
        if (!it->is_regular_file(ec)) continue;
        Ent e;
        e.path = it->path();
        e.bytes = static_cast<int64_t>(it->file_size(ec));
        e.mtime = fs::last_write_time(it->path(), ec).time_since_epoch().count();
        total += e.bytes;
        files.push_back(std::move(e));
    }
    if (total <= max_bytes) return;
    std::sort(files.begin(), files.end(),
              [](const Ent& a, const Ent& b) { return a.mtime < b.mtime; });
    for (const auto& f : files) {
        if (total <= max_bytes) break;
        fs::remove(f.path, ec);
        total -= f.bytes;
    }
}

} // namespace tools
