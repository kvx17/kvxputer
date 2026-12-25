#include "capture_store.h"

#include "capture_fmt.h"
#include "db.h"
#include "user_paths.h"

#include <chrono>
#include <cstdio>

namespace app {

struct CaptureStore::Impl {
    tools::db::Db db;
    int pending{0};
};

CaptureStore::~CaptureStore() {
    flush();
    delete impl_;
}

bool CaptureStore::open(std::string& err) {
    if (!impl_) impl_ = new Impl;
    if (!impl_->db.open(tools::data_dir("db") + "/captures.sqlite", err)) return false;
    return impl_->db.exec(
        "CREATE TABLE IF NOT EXISTS sessions("
        "id TEXT PRIMARY KEY,kind TEXT,version TEXT,adapter TEXT,gps_hw TEXT,"
        "settings TEXT,start TEXT,end TEXT);"
        "CREATE TABLE IF NOT EXISTS gps_track("
        "session TEXT,time TEXT,lat REAL,lon REAL,alt REAL,hdop REAL,sats INT,"
        "fix INT,speed REAL,course REAL,age_ms INT);"
        "CREATE INDEX IF NOT EXISTS ix_gt_session ON gps_track(session);"
        "CREATE TABLE IF NOT EXISTS wifi_obs("
        "session TEXT,time TEXT,bssid TEXT,ssid TEXT,rssi INT,channel INT,freq INT,"
        "auth TEXT,pmf TEXT,lat REAL,lon REAL,alt REAL,hdop REAL,sats INT,fix INT,"
        "speed REAL,course REAL,age_ms INT,last_seen_ms INT,auth_detail TEXT,wps TEXT,"
        "bss_load TEXT,tsf TEXT,beacon INT,width TEXT,generation TEXT,country TEXT,"
        "rates TEXT,roam TEXT,iw_stanza TEXT);"
        "CREATE INDEX IF NOT EXISTS ix_wo_session ON wifi_obs(session);"
        "CREATE INDEX IF NOT EXISTS ix_wo_bssid ON wifi_obs(bssid);"
        "CREATE TABLE IF NOT EXISTS ble_obs("
        "session TEXT,time TEXT,address TEXT,addr_type TEXT,adv_type TEXT,name TEXT,"
        "rssi INT,tx_power TEXT,appearance TEXT,services TEXT,service_data TEXT,"
        "mfg TEXT,payload TEXT,scan_rsp TEXT,lat REAL,lon REAL,alt REAL,hdop REAL,"
        "sats INT,fix INT,speed REAL,course REAL,age_ms INT);"
        "CREATE INDEX IF NOT EXISTS ix_bo_session ON ble_obs(session);"
        "CREATE INDEX IF NOT EXISTS ix_bo_addr ON ble_obs(address);",
        err);
}

std::string CaptureStore::begin_session(const std::string& kind, const std::string& version,
                                        const std::string& adapter, const std::string& gps_hw,
                                        const std::string& settings, const std::string& start) {
    if (!impl_ || !impl_->db.is_open()) return {};
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    char id[64];
    std::snprintf(id, sizeof(id), "%s_%lld", kind.c_str(), static_cast<long long>(ms));
    std::string err;
    auto st = impl_->db.prepare(
        "INSERT INTO sessions(id,kind,version,adapter,gps_hw,settings,start,end) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,'');",
        err);
    if (!st.valid()) return {};
    st.bind(1, std::string(id));
    st.bind(2, kind);
    st.bind(3, version);
    st.bind(4, adapter);
    st.bind(5, gps_hw);
    st.bind(6, settings);
    st.bind(7, start);
    st.step();
    impl_->db.exec("BEGIN;", err);
    impl_->pending = 0;
    return id;
}

void CaptureStore::end_session(const std::string& id, const std::string& end) {
    if (!impl_ || !impl_->db.is_open() || id.empty()) return;
    flush();
    std::string err;
    auto st = impl_->db.prepare("UPDATE sessions SET end=?1 WHERE id=?2;", err);
    if (!st.valid()) return;
    st.bind(1, end);
    st.bind(2, id);
    st.step();
}

void CaptureStore::add_gps(const std::string& session, const std::string& when,
                           const platform::GpsSessionState& st) {
    if (!impl_ || !impl_->db.is_open() || session.empty()) return;
    std::string err;
    auto q = impl_->db.prepare(
        "INSERT INTO gps_track(session,time,lat,lon,alt,hdop,sats,fix,speed,course,age_ms) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11);",
        err);
    if (!q.valid()) return;
    q.bind(1, session);
    q.bind(2, when);
    q.bind(3, st.lat);
    q.bind(4, st.lon);
    q.bind(5, st.alt_m);
    q.bind(6, st.hdop);
    q.bind(7, static_cast<std::int64_t>(st.sats));
    q.bind(8, static_cast<std::int64_t>(st.fix_mode));
    q.bind(9, st.speed_mps);
    q.bind(10, st.course_deg);
    q.bind(11, static_cast<std::int64_t>(st.age_ms));
    q.step();
    if (++impl_->pending >= 32) flush();
}

void CaptureStore::add_wifi(const std::string& session, const std::string& when, const platform::WifiAp& ap,
                            const std::string& auth, const platform::GpsSessionState& st, double lat,
                            double lon) {
    if (!impl_ || !impl_->db.is_open() || session.empty()) return;
    std::string err;
    auto q = impl_->db.prepare(
        "INSERT INTO wifi_obs(session,time,bssid,ssid,rssi,channel,freq,auth,pmf,lat,lon,alt,hdop,"
        "sats,fix,speed,course,age_ms,last_seen_ms,auth_detail,wps,bss_load,tsf,beacon,width,"
        "generation,country,rates,roam,iw_stanza) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20,?21,?22,"
        "?23,?24,?25,?26,?27,?28,?29,?30);",
        err);
    if (!q.valid()) return;
    const char* pmf = platform::wifi_pmf_label(ap.pmf);
    q.bind(1, session);
    q.bind(2, when);
    q.bind(3, ap.bssid);
    q.bind(4, ap.ssid);
    q.bind(5, static_cast<std::int64_t>(ap.rssi));
    q.bind(6, static_cast<std::int64_t>(ap.channel));
    q.bind(7, static_cast<std::int64_t>(ap.frequency_mhz));
    q.bind(8, auth);
    q.bind(9, pmf ? std::string(pmf) : std::string());
    q.bind(10, lat);
    q.bind(11, lon);
    q.bind(12, st.alt_m);
    q.bind(13, st.hdop);
    q.bind(14, static_cast<std::int64_t>(st.sats));
    q.bind(15, static_cast<std::int64_t>(st.fix_mode));
    q.bind(16, st.speed_mps);
    q.bind(17, st.course_deg);
    q.bind(18, static_cast<std::int64_t>(st.age_ms));
    q.bind(19, static_cast<std::int64_t>(ap.last_seen_ms));
    q.bind(20, ap.auth_detail);
    q.bind(21, ap.wps);
    q.bind(22, ap.bss_load);
    q.bind(23, ap.tsf);
    q.bind(24, static_cast<std::int64_t>(ap.beacon_interval));
    q.bind(25, ap.width);
    q.bind(26, ap.generation);
    q.bind(27, ap.country);
    q.bind(28, ap.rates);
    q.bind(29, ap.roam);
    q.bind(30, ap.iw_stanza);
    q.step();
    if (++impl_->pending >= 32) flush();
}

void CaptureStore::add_ble(const std::string& session, const std::string& when, const platform::BleDevice& d,
                           const platform::GpsSessionState& st, double lat, double lon) {
    if (!impl_ || !impl_->db.is_open() || session.empty()) return;
    std::string err;
    auto q = impl_->db.prepare(
        "INSERT INTO ble_obs(session,time,address,addr_type,adv_type,name,rssi,tx_power,appearance,"
        "services,service_data,mfg,payload,scan_rsp,lat,lon,alt,hdop,sats,fix,speed,course,age_ms) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20,?21,?22,?23);",
        err);
    if (!q.valid()) return;
    q.bind(1, session);
    q.bind(2, when);
    q.bind(3, d.address);
    q.bind(4, d.addr_type);
    q.bind(5, d.adv_type);
    q.bind(6, d.name);
    q.bind(7, static_cast<std::int64_t>(d.rssi));
    q.bind(8, d.tx_power);
    q.bind(9, d.appearance);
    q.bind(10, d.services);
    q.bind(11, d.service_data);
    q.bind(12, d.mfg_hex);
    q.bind(13, tools::bytes_to_hex(d.adv_payload.data(), d.adv_payload.size()));
    q.bind(14, tools::bytes_to_hex(d.scan_rsp.data(), d.scan_rsp.size()));
    q.bind(15, lat);
    q.bind(16, lon);
    q.bind(17, st.alt_m);
    q.bind(18, st.hdop);
    q.bind(19, static_cast<std::int64_t>(st.sats));
    q.bind(20, static_cast<std::int64_t>(st.fix_mode));
    q.bind(21, st.speed_mps);
    q.bind(22, st.course_deg);
    q.bind(23, static_cast<std::int64_t>(st.age_ms));
    q.step();
    if (++impl_->pending >= 32) flush();
}

void CaptureStore::flush() {
    if (!impl_ || !impl_->db.is_open()) return;
    std::string err;
    impl_->db.exec("COMMIT;", err);
    impl_->db.exec("BEGIN;", err);
    impl_->pending = 0;
}

} // namespace app
