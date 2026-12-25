#pragma once

#include <cstdint>
#include <string>

namespace tools {

// WiGLE FirstSeen: UTC "yyyy-MM-dd HH:mm:ss". Uses GPS date+time when both
// are present; otherwise the system clock in UTC. gmt_offset is not applied.
std::string wigle_first_seen(const std::string& date_utc, const std::string& time_utc);

// GPX <time>: "yyyy-MM-ddTHH:mm:ssZ" from the same sources as FirstSeen.
std::string gpx_time_utc(const std::string& date_utc, const std::string& time_utc);

std::string fmt_coord(double v);
std::string fmt_alt(double v);

// One WiGLE-1.6 row. SSID, FirstSeen, and MfgrId go through csv_quote_field
// with no extra wrapping quotes.
std::string wigle_csv_row(const std::string& mac, const std::string& ssid, const std::string& auth,
                          const std::string& when, int ch, int freq, int rssi, double lat, double lon,
                          double alt, float accuracy_m, const std::string& mfg, const std::string& type,
                          const std::string& pmf);

// Sort key for FirstSeen / last-seen strings. ISO datetimes become epoch ns.
// Short digit strings (time-only, hit counts) stay packed. Else mtime_ns.
std::int64_t order_from_seen(const std::string& seen, std::int64_t mtime_ns);

// Bluetooth company ID from manufacturer hex (first two bytes, little-endian).
// Empty when the blob is too short.
std::string ble_company_id(const std::string& mfg_hex);

std::string bytes_to_hex(const uint8_t* p, size_t n);

} // namespace tools
