#include "world_radio_session.h"

#include "radio_player.h"

namespace platform {
namespace {

WorldRadioSession g_session;
std::mutex g_mu;
WorldRadioUiHook g_mini_hide = nullptr;

} // namespace

WorldRadioSession& world_radio_session() { return g_session; }

void world_radio_session_ensure() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_session.loaded) return;
    g_session.store = world_radio_load();
    g_session.globe_radius_km = g_session.store.settings.globe_radius_km;
    g_session.loaded = true;

    if (!g_session.resume_applied && g_session.store.settings.resume_last &&
        !g_session.store.last_uuid.empty()) {
        g_session.resume_applied = true;
        RadioStation found;
        for (const auto& s : g_session.store.favorites) {
            if (s.uuid == g_session.store.last_uuid) {
                found = s;
                break;
            }
        }
        if (found.uuid.empty()) {
            for (const auto& s : g_session.store.recents) {
                if (s.uuid == g_session.store.last_uuid) {
                    found = s;
                    break;
                }
            }
        }
        if (!found.uuid.empty()) {
            RadioPlayer::instance().seed_stopped(found);
        }
    }
    RadioPlayer::instance().set_sleep_minutes(g_session.store.settings.sleep_minutes);
}

void world_radio_session_save() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_session.loaded) return;
    g_session.store.settings.globe_radius_km = g_session.globe_radius_km;
    world_radio_save(g_session.store);
}

void world_radio_set_mini_hide_hook(WorldRadioUiHook fn) { g_mini_hide = fn; }

void world_radio_leave() {
    RadioPlayer::instance().stop();
    if (g_mini_hide) g_mini_hide();
    world_radio_session_save();
}

} // namespace platform
