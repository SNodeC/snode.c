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

#include "core/DescriptorEventPublisher.h"
#include "core/EventLoop.h"
#include "core/EventMultiplexer.h"
#include "core/SNodeC.h"
#include "core/eventreceiver/ReadEventReceiver.h"
#include "core/pipe/Pipe.h"
#include "log/SemanticLogger.h"
#include "support/TestResult.h"
#include "utils/Timeval.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <stdexcept>
#include <string>
#include <unistd.h>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {

    class RejectingPublisher final : public core::DescriptorEventPublisher {
    public:
        explicit RejectingPublisher(bool throwOnAdd, bool accept = false)
            : core::DescriptorEventPublisher("rejecting test publisher")
            , throwOnAdd(throwOnAdd)
            , accept(accept) {
        }

        int deleteCount = 0;

    private:
        bool muxAdd([[maybe_unused]] core::DescriptorEventReceiver* receiver) override {
            if (throwOnAdd) {
                throw std::runtime_error("injected muxAdd failure");
            }

            return accept;
        }

        void muxDel([[maybe_unused]] int fd) override {
            ++deleteCount;
        }

        bool muxOn([[maybe_unused]] core::DescriptorEventReceiver* receiver) override {
            return accept;
        }

        void muxOff([[maybe_unused]] core::DescriptorEventReceiver* receiver) override {
        }

        void spanActiveEvents() override {
        }

        bool throwOnAdd;
        bool accept;
    };

    class PublisherProbe final : public core::DescriptorEventReceiver {
    public:
        explicit PublisherProbe(RejectingPublisher& publisher)
            : core::DescriptorEventReceiver("publisher registration probe", publisher, TIMEOUT::DISABLE)
            , publisher(publisher) {
        }

        ~PublisherProbe() override = default;

        bool registerFd(int fd) {
            return enable(fd);
        }

        using DescriptorEventReceiver::disable;

        int released = 0;

    private:
        void dispatchEvent() override {
        }

        void timeoutEvent() override {
        }

        void signalEvent([[maybe_unused]] int signalNumber) override {
        }

        void unobservedEvent() override {
            released += 10;
        }

        void releasedEvent() override {
            released = 1 + 100 * publisher.deleteCount;
        }

        RejectingPublisher& publisher;
    };

    class RealPublisherProbe final : public core::eventreceiver::ReadEventReceiver {
    public:
        RealPublisherProbe()
            : ReadEventReceiver("real descriptor registration probe",
                                logger::LogScope{logger::LogOrigin::Framework,
                                                 logger::LogBoundary::System,
                                                 "core.eventreceiver",
                                                 "real descriptor registration probe read",
                                                 logger::LogRole::Unknown,
                                                 {}},
                                TIMEOUT::DISABLE) {
        }

        ~RealPublisherProbe() override = default;

        bool registerFd(int fd) {
            return enable(fd);
        }

        void unregisterFd() {
            disable();
        }

    private:
        void readEvent() override {
        }

        void unobservedEvent() override {
        }
    };

} // namespace

int main(int argc, char* argv[]) {
    tests::support::TestResult testResult;
    if (tests::support::shouldSkipRootWithoutSNodeCGroup()) {
        tests::support::printRootWithoutSNodeCGroupSkipMessage("DescriptorRegistrationFailureTest");

        return tests::support::cTestSkipReturnCode;
    }

    RejectingPublisher rejectingPublisher(false);
    PublisherProbe rejectedProbe(rejectingPublisher);
    testResult.expectTrue(!rejectedProbe.registerFd(42), "muxAdd rejection propagates through DescriptorEventReceiver::enable");
    testResult.expectTrue(!rejectedProbe.isEnabled() && rejectedProbe.getRegisteredFd() < 0,
                          "a rejected receiver remains disabled and forgets the attempted descriptor");
    testResult.expectEqual(
        0, rejectingPublisher.getObservedEventReceiverCount(), "publisher bookkeeping is rolled back after muxAdd rejection");
    testResult.expectEqual(0, rejectingPublisher.deleteCount, "failed registration does not issue a muxDel for an unregistered descriptor");

    RejectingPublisher throwingPublisher(true);
    PublisherProbe throwingProbe(throwingPublisher);
    testResult.expectTrue(!throwingProbe.registerFd(43), "muxAdd exceptions are converted into observable registration failure");
    testResult.expectEqual(
        0, throwingPublisher.getObservedEventReceiverCount(), "publisher bookkeeping is rolled back after a muxAdd exception");

    RejectingPublisher stack(false, true);
    PublisherProbe lower(stack);
    PublisherProbe upper(stack);
    testResult.expectTrue(lower.registerFd(44) && upper.registerFd(44), "stacked receivers register");
    upper.disable();
    testResult.expectTrue(!upper.registerFd(45) && upper.getRegisteredFd() == 44,
                          "a receiver awaiting release cannot replace the registered descriptor");
    testResult.expectEqual(0, upper.released, "disable does not synchronously release publisher interest");
    stack.releaseDisabledEvents({});
    testResult.expectTrue(upper.released == 11 && lower.isEnabled() && stack.deleteCount == 0,
                          "hook precedes unobserved; handover retains fd");
    lower.disable();
    stack.releaseDisabledEvents({});
    testResult.expectTrue(lower.released == 111 && stack.deleteCount == 1, "final hook follows removal and precedes deletion");

    testResult.expectTrue(upper.registerFd(45), "a released receiver may register another descriptor");
    upper.disable();
    stack.releaseDisabledEvents({});
    testResult.expectEqual(0, stack.getObservedEventReceiverCount(), "reused receiver leaves no publisher entries behind");

    core::SNodeC::init(argc, argv);
    core::DescriptorEventPublisher& readPublisher =
        core::EventLoop::instance().getEventMultiplexer().getDescriptorEventPublisher(core::EventMultiplexer::DISP_TYPE::RD);
    const int registrationsBefore = readPublisher.getObservedEventReceiverCount();

    core::pipe::Pipe closedDescriptorPipe;
    const int closedFd = closedDescriptorPipe.releaseReadFd();
    ::close(closedFd);
    RealPublisherProbe closedDescriptorProbe;
    testResult.expectTrue(!closedDescriptorProbe.registerFd(closedFd), "the configured multiplexer rejects a closed positive descriptor");
    testResult.expectEqual(registrationsBefore,
                           readPublisher.getObservedEventReceiverCount(),
                           "real multiplexer rejection leaves publisher bookkeeping unchanged");

    core::pipe::Pipe doubleEnablePipe;
    RealPublisherProbe doubleEnableProbe;
    testResult.expectTrue(doubleEnableProbe.registerFd(doubleEnablePipe.getReadFd()), "the first valid descriptor registration succeeds");
    testResult.expectTrue(!doubleEnableProbe.registerFd(doubleEnablePipe.getWriteFd()),
                          "double enable returns false because the supplied descriptor was not registered");
    testResult.expectTrue(doubleEnableProbe.getRegisteredFd() == doubleEnablePipe.getReadFd(),
                          "double enable leaves the original registered descriptor unchanged");
    doubleEnableProbe.unregisterFd();

    core::SNodeC::free();

    return testResult.processResult();
}
