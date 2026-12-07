// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/DescriptorEventPublisher.h"
#include "core/EventLoop.h"
#include "core/EventMultiplexer.h"
#include "core/SNodeC.h"
#include "core/eventreceiver/ReadEventReceiver.h"
#include "core/pipe/Pipe.h"
#include "support/TestResult.h"

#include EXPECTED_MUX_HEADER

#include <csignal>
#include <string>
#include <typeinfo>
#include <unistd.h>

namespace {
    class Reader final : public core::eventreceiver::ReadEventReceiver {
    public:
        explicit Reader(const std::string& name)
            : ReadEventReceiver(
                  name,
                  logger::LogScope{
                      logger::LogOrigin::Framework, logger::LogBoundary::System, "core.eventreceiver", name, logger::LogRole::Unknown, {}},
                  TIMEOUT::DISABLE) {
        }

        using ReadEventReceiver::disable;
        using ReadEventReceiver::enable;
        using ReadEventReceiver::resume;
        using ReadEventReceiver::suspend;
        int reads = 0;

    private:
        void readEvent() override {
            ++reads; // Leave the byte in the pipe: every poll can observe the same readiness.
        }

        void unobservedEvent() override {
        }
    };

    enum class Removal { FrontOnly, FrontThenMiddle, MiddleThenFront };

    void checkHandover(core::EventMultiplexer& mux, tests::support::TestResult& result, bool suspended, Removal order) {
        core::pipe::Pipe pipe;
        Reader lower("lower"), middle("middle"), front("front");
        auto& publisher = mux.getDescriptorEventPublisher(core::EventMultiplexer::RD);
        const int baseline = publisher.getObservedEventReceiverCount();
        sigset_t mask{};
        sigemptyset(&mask);
        const auto poll = [&] {
            mux.tick({}, mask);
        };

        result.expectTrue(lower.enable(pipe.getReadFd()) && middle.enable(pipe.getReadFd()), "two readers registered on the same fd");
        result.expectTrue(write(pipe.getWriteFd(), "x", 1) == 1, "pipe is readable");
        lower.suspend();
        poll();
        result.expectEqual(1, middle.reads, "the front receives readiness after the shadowed reader suspends");
        const int beforeResume = middle.reads;
        lower.resume();
        poll();
        result.expectEqual(beforeResume + 1, middle.reads, "the front retains readiness after the shadowed reader resumes");
        result.expectEqual(0, lower.reads, "the shadowed reader received no readiness");

        const int beforeSuspend = middle.reads;
        middle.suspend();
        lower.suspend();
        lower.resume();
        poll();
        result.expectEqual(beforeSuspend, middle.reads, "a shadowed resume cannot wake the suspended front");
        if (suspended) {
            lower.suspend();
        }
        if (order != Removal::FrontOnly) {
            result.expectTrue(front.enable(pipe.getReadFd()), "third reader registered");
            if (order == Removal::FrontThenMiddle) {
                front.disable();
            }
        }
        middle.disable();
        if (order == Removal::MiddleThenFront) {
            front.disable();
        }
        const int beforeHandover = lower.reads;
        publisher.releaseDisabledEvents({});
        poll();
        result.expectEqual(beforeHandover + (suspended ? 0 : 1), lower.reads, "release restores the surviving reader's own interest");
        if (suspended) {
            lower.resume();
            poll();
            result.expectEqual(beforeHandover + 1, lower.reads, "the restored reader can resume");
        }
        result.expectEqual(baseline + 1, publisher.getObservedEventReceiverCount(), "one registration remains for the shared fd");
        lower.disable();
        publisher.releaseDisabledEvents({});
        result.expectEqual(baseline, publisher.getObservedEventReceiverCount(), "releasing the last reader removes the registration");
    }
} // namespace

int main(int, char** argv) {
    core::SNodeC::init(1, argv);
    tests::support::TestResult result;
    auto& mux = core::EventLoop::instance().getEventMultiplexer();
    result.expectTrue(&mux == &::EventMultiplexer(), "loop uses the linked multiplexer factory");
    result.expectTrue(typeid(mux) == typeid(EXPECTED_MUX_TYPE), "running the requested backend");
    for (bool suspended : {false, true}) {
        for (const auto order : {Removal::FrontOnly, Removal::FrontThenMiddle, Removal::MiddleThenFront}) {
            checkHandover(mux, result, suspended, order);
        }
    }
    core::SNodeC::free();
    return result.processResult();
}
