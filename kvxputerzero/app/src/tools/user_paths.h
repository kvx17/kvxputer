#pragma once

#include <string>

namespace tools {

// XDG config dir for kvxputerzero (~/.config/kvxputerzero), created if needed.
// For settings, caches and secrets (IPs, tokens, auth, TOTP, passwords, VPN keys).
std::string config_dir();
std::string config_file(const char* name);

// Visible per-app data dir under the user's home: ~/kvxputer and ~/kvxputer/<app>,
// created if needed. For user-facing generated files and data the user collects —
// captures, recordings, dumps, notes, images — so they're easy to find and share.
// NOT for settings or secrets (those stay in config_dir()). Camera keeps using the
// XDG Pictures/Videos dirs and does not come through here.
std::string data_root();
std::string data_dir(const char* app);

} // namespace tools
