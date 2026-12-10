/*
 * SNode.C - A Slim Toolkit for Network Communication
 * Copyright (C) Volker Christian <me@vchrist.at>
 *               2020, 2021, 2022, 2023, 2024, 2025, 2026
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

/*
 * MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "core/timer/Timer.h"
#include "support/TestResult.h"

#include <string>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <functional>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

int main(int argc, char* argv[]) {
    tests::support::TestResult testResult;
    int result = tests::support::cTestSkipReturnCode;

    if (tests::support::shouldSkipRootWithoutSNodeCGroup()) {
        tests::support::printRootWithoutSNodeCGroupSkipMessage("TimerCancelBeforeFireTest");
    } else {
        int cancelledCallbackCount = 0;
        int queuedCallbackCount = 0;
        int cancelCallbackCount = 0;
        int replacementCallbackCount = 0;
        int stopCallbackCount = 0;

        core::SNodeC::init(argc, argv);

        core::timer::Timer cancelledTimer = core::timer::Timer::singleshotTimer(
            [&cancelledCallbackCount]() {
                ++cancelledCallbackCount;
            },
            utils::Timeval({-1, 0}));
        cancelledTimer.cancel();

        core::timer::Timer queuedTimer = core::timer::Timer::singleshotTimer(
            [&queuedCallbackCount]() {
                ++queuedCallbackCount;
            },
            utils::Timeval({0, 0}));
        // This callback executes before the due timers in the same event batch.
        core::EventReceiver::atNextTick([&queuedTimer, &cancelCallbackCount]() {
            ++cancelCallbackCount;
            queuedTimer.cancel();
            queuedTimer.cancel();
        });

        core::timer::Timer replacement;
        core::timer::Timer stopTimer;
        core::EventReceiver::atNextTick([&replacement, &replacementCallbackCount, &stopTimer, &stopCallbackCount]() {
            replacement = core::timer::Timer::singleshotTimer(
                [] {
                },
                10);
            replacement.cancel();
            replacement = core::timer::Timer::singleshotTimer(
                [&replacementCallbackCount]() {
                    ++replacementCallbackCount;
                },
                0);
            // The first receiver is destroyed between these two ticks.
            core::EventReceiver::atNextTick([&replacement, &stopTimer, &stopCallbackCount]() {
                replacement.cancel();
                stopTimer = core::timer::Timer::singleshotTimer(
                    [&stopCallbackCount]() {
                        ++stopCallbackCount;
                        core::SNodeC::stop();
                    },
                    0);
            });
        });

        const int startResult = core::SNodeC::start(utils::Timeval({1, 0}));

        testResult.expectEqual(0, cancelledCallbackCount, "cancelled timer callback does not execute");
        testResult.expectEqual(0, queuedCallbackCount, "timer cancelled after queueing does not execute");
        testResult.expectEqual(1, cancelCallbackCount, "queued timer cancellation executes exactly once");
        testResult.expectEqual(0, replacementCallbackCount, "handle still cancels its replacement after the old receiver is destroyed");
        testResult.expectEqual(1, stopCallbackCount, "stop callback executes exactly once");
        testResult.expectEqual(0, startResult, "event loop exits cleanly after the stop callback");

        core::SNodeC::free();
        result = testResult.processResult();
    }

    return result;
}
