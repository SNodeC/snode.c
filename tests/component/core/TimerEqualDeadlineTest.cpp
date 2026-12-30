// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "core/SNodeC.h"
#include "core/timer/Timer.h"
#include "support/TestResult.h"
#include "utils/system/time.h"

#include <string>

namespace {
    bool freezeClock = false;
    timeval frozenTime{};
} // namespace

// Interpose the existing clock boundary only in this test executable. Timer
// creation gets identical deadlines without changing the production clock/API.
namespace utils::system {
    int gettimeofday(struct timeval* tv, struct timezone* tz) {
        const int result = ::gettimeofday(tv, tz);
        if (freezeClock) {
            *tv = frozenTime;
        }
        return result;
    }
} // namespace utils::system

int main(int argc, char* argv[]) {
    tests::support::TestResult testResult;
    int result = tests::support::cTestSkipReturnCode;
    if (tests::support::shouldSkipRootWithoutSNodeCGroup()) {
        tests::support::printRootWithoutSNodeCGroupSkipMessage("TimerEqualDeadlineTest");
    } else {
        core::SNodeC::init(argc, argv);
        int due = 0;
        core::timer::Timer::singleshotTimer(
            [&due] {
                ++due;
            },
            0.1);
        core::SNodeC::tick(1);
        testResult.expectEqual(1, due, "manual tick dispatches a timer due during its wait");
        int intervals = 0;
        freezeClock = true;
        frozenTime = {100, 0};
        auto interval = core::timer::Timer::intervalTimer(
            [&intervals] {
                ++intervals;
            },
            utils::Timeval({0, 10000}));
        frozenTime = {101, 5000};
        core::SNodeC::tick({});
        core::SNodeC::tick({});
        testResult.expectEqual(1, intervals, "missed periods do not cause catch-up bursts");
        frozenTime = {101, 10000};
        core::SNodeC::tick({});
        testResult.expectEqual(2, intervals, "next interval keeps the original phase");
        interval.cancel();
        core::SNodeC::tick({});

        int repeats = 0;
        core::timer::Timer self;
        self = core::timer::Timer::singleshotTimer(
            [&] {
                if (++repeats == 1) {
                    self.restart();
                }
            },
            utils::Timeval({0, 2000}));
        frozenTime = {101, 12000};
        core::SNodeC::tick({});
        testResult.expectEqual(1, repeats, "the first callback restarts the single-shot timer");
        frozenTime = {101, 14000};
        core::SNodeC::tick({});

        int first = 0, second = 0, cancelled = 0;
        core::timer::Timer one = core::timer::Timer::singleshotTimer(
            [&first] {
                ++first;
            },
            utils::Timeval(0.01));
        core::timer::Timer two = core::timer::Timer::singleshotTimer(
            [&second] {
                ++second;
            },
            utils::Timeval(0.01));
        core::timer::Timer three = core::timer::Timer::singleshotTimer(
            [&cancelled] {
                ++cancelled;
            },
            utils::Timeval(0.01));

        // Restart and cancellation must identify an individual timer even when
        // all three initially share a deadline.
        two.cancel();
        two.restart();
        three.cancel();
        frozenTime = {101, 24000};
        core::SNodeC::tick({});
        freezeClock = false;

        core::timer::Timer::singleshotTimer(
            [] {
                core::SNodeC::stop();
            },
            utils::Timeval(0.05));
        const int started = core::SNodeC::start(utils::Timeval(1));
        testResult.expectEqual(0, started, "event loop exits normally");
        testResult.expectEqual(2, repeats, "an explicit restart inside a single-shot callback is retained");
        testResult.expectEqual(1, first, "first equal-deadline timer remains registered after another restarts");
        testResult.expectEqual(1, second, "restart overrides pending cancellation and fires once");
        testResult.expectEqual(0, cancelled, "cancellation affects only its timer");
        core::SNodeC::free();
        result = testResult.processResult();
    }
    return result;
}
