#pragma once

#include "base_viewmodel.h"
#include "context_menu.h"

#include <string>

namespace view {

// Build the Add/Remove Favorites context action for a launch-target id.
// Disabled when id is empty/unresolvable, or when adding would exceed the cap.
view::widgets::ContextAction favorite_context_action(viewmodel::BaseViewModel& vm,
                                                     const std::string& launch_id);

} // namespace view
