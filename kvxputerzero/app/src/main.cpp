/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "app.h"

#include <csignal>

int main() {
    // Writing to a pipe whose reader has exited (e.g. a sudo stdin feed, or any popen)
    // must not deliver SIGPIPE and kill the whole app. Ignore it process-wide.
    std::signal(SIGPIPE, SIG_IGN);
    app::Application application;
    return application.run();
}
