#include "favorites_actions.h"

#include "i18n.h"
#include "home_layout.h"
#include "launch_catalog.h"
#include "ui_const.h"

namespace view {

view::widgets::ContextAction favorite_context_action(viewmodel::BaseViewModel& vm,
                                                     const std::string& launch_id) {
    view::widgets::ContextAction act;
    act.icon = view::ICON_BADGE_STAR;

    auto& layout = vm.home_layout();
    const int cols = layout.file_present ? layout.cols : model::HomeGridMetrics::kDefaultCols;
    const int rows = layout.file_present ? layout.rows : model::HomeGridMetrics::kDefaultRows;
    const int cap = cols * rows;

    if (launch_id.empty() || !model::find_launch_target(launch_id)) {
        // i18n: max 174 px at 14
        act.label = tr("Add to Favorites");
        act.enabled = false;
        return act;
    }

    if (layout.is_favorite(launch_id)) {
        // i18n: max 174 px at 14
        act.label = tr("Remove from Favorites");
        act.enabled = true;
        act.on_select = [&vm, launch_id]() {
            vm.home_layout().remove_favorite(launch_id);
            vm.home_layout().file_present = true;
            vm.commit_home_layout();
        };
        return act;
    }

    if (static_cast<int>(layout.favorites.size()) >= cap) {
        // i18n: max 195 px at 14 (174 on screen: digits are narrower than the placeholders)
        act.label = sfmt(tr("Add to Favorites (full %dx%d)"), cols, rows);
        act.enabled = false;
        return act;
    }

    act.label = tr("Add to Favorites");
    act.enabled = true;
    act.on_select = [&vm, launch_id]() {
        auto& L = vm.home_layout();
        if (!L.file_present) {
            L = model::HomeLayout::catalog_default();
            L.file_present = true;
        }
        if (L.add_favorite(launch_id)) {
            vm.commit_home_layout();
        }
    };
    return act;
}

} // namespace view
