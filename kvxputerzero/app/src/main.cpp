/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "app.h"

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ftw.h>
#include <pwd.h>
#include <string>
#include <unistd.h>

namespace {

uid_t g_uid = 0;
gid_t g_gid = 0;

int give_back(const char* path, const struct stat* st, int, struct FTW*) {
    if (st->st_uid == 0) (void)::lchown(path, g_uid, g_gid);
    return 0;
}

// `sudo kvxputerzero` runs with HOME=/root: other settings, and captures saved where the
// user's normal session cannot see them. Use the invoking user's home instead, and hand
// files the root session wrote there back to that user so the normal session can still
// write its own settings. Returns that home, or "" when this is not a sudo session.
std::string adopt_sudo_user_home() {
    if (::geteuid() != 0) return {};
    const char* name = std::getenv("SUDO_USER");
    const passwd* root = ::getpwuid(0);
    const char* home = std::getenv("HOME");
    if (!name || !*name || std::strcmp(name, "root") == 0 || !root || !home || std::strcmp(home, root->pw_dir) != 0)
        return {};  // not sudo, or HOME was set on purpose (sudo -E / sudo HOME=...)
    const passwd* user = ::getpwnam(name);
    if (!user || !user->pw_dir || user->pw_uid == 0) return {};
    g_uid = user->pw_uid;
    g_gid = user->pw_gid;
    ::setenv("HOME", user->pw_dir, 1);
    return user->pw_dir;
}

void return_files(const std::string& home) {
    if (home.empty()) return;
    for (const char* dir : {"/kvxputer", "/.config/kvxputerzero", "/.local/share/kvxputerzero"})
        ::nftw((home + dir).c_str(), give_back, 16, FTW_PHYS);
}

} // namespace

int main() {
    // Writing to a pipe whose reader has exited (e.g. a sudo stdin feed, or any popen)
    // must not deliver SIGPIPE and kill the whole app. Ignore it process-wide.
    std::signal(SIGPIPE, SIG_IGN);
    const std::string sudo_home = adopt_sudo_user_home();
    return_files(sudo_home);  // also repairs files left by an earlier root session that crashed
    int rc = 0;
    {
        app::Application application;
        rc = application.run();
    }
    return_files(sudo_home);
    return rc;
}
