#pragma once

#include <string>
#include <unistd.h>

namespace platform {

// True when sudo / setuid / file-cap escalation cannot work in this process.
bool sandbox_blocks_root();

// Ghost OS (gh0st) image. Audio uses Pulse here; stock M5 Debian uses ALSA.
inline bool is_ghostos() {
    static const bool k =
        ::access("/usr/bin/gh0st", F_OK) == 0 || ::access("/var/lib/gh0st", F_OK) == 0;
    return k;
}

// Non-empty when sandbox_blocks_root(); ghost-specific text when is_ghostos().
std::string sandbox_root_block_message();

// Commands to copy (Ghost OS sudo lines). Empty when there is nothing to paste.
std::string sandbox_root_copy_text();

} // namespace platform