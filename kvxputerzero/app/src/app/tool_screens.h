#pragma once

#include "asset_manager.h"
#include "base_viewmodel.h"
#include "kvx_screen.h"
#include "tool_registry.h"

#include <memory>

namespace tools {
struct CveData;
}

namespace app {

// Shared, cached CVE pack (prefers the updater's data_dir copy over the bundled one).
// Exposed so Recon (gps_screens) can match devices against the same data the Pocket CVSS tool uses.
const tools::CveData& cve_data(AssetManager& assets);

std::unique_ptr<screen::KvxScreen> make_channel_tool_menu(viewmodel::BaseViewModel& vm,
                                                          AssetManager& assets);
std::unique_ptr<screen::KvxScreen> make_discovery_screen(viewmodel::BaseViewModel& vm,
                                                         AssetManager& assets);
std::unique_ptr<screen::KvxScreen> make_tool_run_screen(viewmodel::BaseViewModel& vm,
                                                        AssetManager& assets);

// Per-tool help text (what it does, controls, example, required peripheral) for the
// ported attack/capture tools. Empty for tools without bespoke help. Used by the
// global Fn+H handler so help shows on every stage of a tool (prompt / gate / run).
std::string tool_help_text(model::ToolId id);

} // namespace app
