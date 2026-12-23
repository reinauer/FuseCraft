// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

// Native permission panels run their own event loop. A test watchdog must
// also expire if that loop stops dispatching Qt timers. Only command-line
// sandbox workflow tests call this; the normal application has no deadline.
inline void startSandboxTestWatchdog() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(120));
        std::fputs("FuseCraft: sandbox workflow exceeded 120 seconds\n", stderr);
        std::fflush(stderr);
        std::_Exit(124);
    }).detach();
}
