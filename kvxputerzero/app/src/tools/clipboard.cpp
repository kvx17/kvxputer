#include "clipboard.h"

#include <utility>

namespace tools {
namespace {
std::string g_clip;
}

const std::string& clipboard_get() { return g_clip; }
void clipboard_set(std::string value) { g_clip = std::move(value); }
bool clipboard_has() { return !g_clip.empty(); }

} // namespace tools
