// A tiny process-wide text clipboard shared across apps, so the generic context
// menu's Copy / Cut / Paste work anywhere. In-memory only (not the OS clipboard).
#pragma once

#include <string>

namespace tools {

const std::string& clipboard_get();
void clipboard_set(std::string value);
bool clipboard_has();

} // namespace tools
