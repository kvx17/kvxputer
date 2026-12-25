#pragma once

#include "ble_scan.h"
#include "gps_fix.h"
#include "wifi_scan.h"

#include <cstdint>
#include <string>

namespace app {

// Live full-detail log in captures.sqlite. CSV ingest tables stay separate.
class CaptureStore {
public:
    CaptureStore() = default;
    ~CaptureStore();
    CaptureStore(const CaptureStore&) = delete;
    CaptureStore& operator=(const CaptureStore&) = delete;

    bool open(std::string& err);
    std::string begin_session(const std::string& kind, const std::string& version, const std::string& adapter,
                              const std::string& gps_hw, const std::string& settings, const std::string& start);
    void end_session(const std::string& id, const std::string& end);
    void add_gps(const std::string& session, const std::string& when, const platform::GpsSessionState& st);
    void add_wifi(const std::string& session, const std::string& when, const platform::WifiAp& ap,
                  const std::string& auth, const platform::GpsSessionState& st, double lat, double lon);
    void add_ble(const std::string& session, const std::string& when, const platform::BleDevice& d,
                 const platform::GpsSessionState& st, double lat, double lon);
    void flush();

private:
    struct Impl;
    Impl* impl_{nullptr};
};

} // namespace app
