#pragma once

#include "context_menu.h"

#include <functional>
#include <string>
#include <vector>

namespace view::widgets {

// Context-menu rows that pick the GPS source: Auto, gpsd, or each USB serial GPS found.
// The choice is saved to the gps config (source.txt / nmea_tty.txt); on_change then
// restarts the caller's GPS session.
std::vector<ContextAction> gps_source_actions(std::function<void()> on_change);

// "usb-u-blox_AG_-_..._GPS_GNSS_Receiver-if00" -> "u-blox AG - ... GPS GNSS Receiver"
std::string gps_device_name(const std::string& by_id);

} // namespace view::widgets
