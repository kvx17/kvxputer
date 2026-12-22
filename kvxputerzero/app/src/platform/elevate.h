#pragma once

#include <functional>
#include <string>
#include <vector>

namespace platform {

// sudo exists on PATH-equivalent locations used by the image.
bool sudo_available();

// Wi-Fi monitor and BLE raw scan can open their sockets (root, or file capabilities).
bool net_helpers_ready();

// HoneyPot low-port bind helper has cap_net_bind_service (separate from net_raw helpers).
bool honeypot_helper_ready();

// A root helper can be launched now: we are root, or a password was accepted this session.
bool root_session_ready();

// Check the password, then set cap_net_raw,cap_net_admin on the installed helpers,
// and cap_net_bind_service on the honeypot helper. The password stays in memory for
// later root commands and is not written to disk.
bool grant_net_helpers(const std::string& password, std::string& error);

// Check the password and remember it for this process. Does not change file modes.
bool accept_root_password(const std::string& password, std::string& error);

// argv[0] is the program. Runs it under sudo with the remembered password. No shell.
bool sudo_exec(const std::vector<std::string>& argv, std::string& output, std::string& error);

// Launch argv as root (directly if already root, else under sudo -S with the
// remembered password) in its own process group, streaming each output line to
// on_line as it arrives. Polls cancel() between reads; when it returns true the
// child's whole process group is signalled (TERM then KILL) and reaped. Blocks
// until the child exits or is cancelled. Returns true if it launched (whatever the
// child's exit code), false with error set if it could not start (no password, no
// sudo, exec/fork failure). Intended for long-running root tools wrapped in a
// RunScreen worker. Shared infrastructure for the ported attack/capture tools.
bool run_root_stream(const std::vector<std::string>& argv, const std::function<bool()>& cancel,
                     const std::function<void(const std::string&)>& on_line, std::string& error);

} // namespace platform
