#pragma once

#include <string>

namespace platform {

// True when sudo / setuid / file-cap escalation cannot work in this process.
bool sandbox_blocks_root();

// Ghost OS image markers (message tailoring only).
bool is_ghostos();

// Non-empty when sandbox_blocks_root(); ghost-specific text when is_ghostos().
std::string sandbox_root_block_message();

// Commands to copy (Ghost OS sudo lines). Empty when there is nothing to paste.
std::string sandbox_root_copy_text();

} // namespace platform