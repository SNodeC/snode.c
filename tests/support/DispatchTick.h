// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#pragma once

#include "core/EventLoop.h"
#include "core/EventMultiplexer.h"
#include "utils/Timeval.h"

#include <signal.h>

namespace tests::support {

    inline void dispatchTick() {
        sigset_t mask;
        sigemptyset(&mask);
        core::EventLoop::instance().getEventMultiplexer().tick({}, mask);
    }
} // namespace tests::support
