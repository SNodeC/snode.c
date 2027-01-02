// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/DescriptorEventPublisher.h"
#include "core/EventLoop.h"
#include "core/EventMultiplexer.h" // IWYU pragma: keep
#include "core/SNodeC.h"
#include "core/eventreceiver/ReadEventReceiver.h"
#include "core/eventreceiver/WriteEventReceiver.h"
#include "core/pipe/Pipe.h"
#include "log/SemanticLogger.h"
#include "support/TestResult.h"
#include "utils/Timeval.h"

#include EXPECTED_MUX_HEADER

#include <cerrno>
#include <csignal> // IWYU pragma: keep
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h> // IWYU pragma: keep  // The select and epoll builds also intercept ppoll.
#include <string>
#ifdef __linux__
#include <sys/epoll.h>
#endif
#include <sys/select.h>
#include <sys/socket.h>
#include <type_traits>
#include <typeinfo>
#include <unistd.h>

struct timespec;

namespace core::multiplexer::epoll {
    class EventMultiplexer; // IWYU pragma: keep
}

namespace {
    int readyDescriptors = -1;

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
        using ReadEventReceiver::setTimeout;
        using ReadEventReceiver::suspend;
        int reads = 0;

    private:
        void readEvent() override {
            ++reads; // Leave the byte in the pipe: every poll can observe the same readiness.
        }

        void unobservedEvent() override {
        }
    };

    class Writer final : public core::eventreceiver::WriteEventReceiver {
    public:
        explicit Writer(const std::string& name)
            : WriteEventReceiver(
                  name,
                  logger::LogScope{
                      logger::LogOrigin::Framework, logger::LogBoundary::System, "core.eventreceiver", name, logger::LogRole::Unknown, {}},
                  TIMEOUT::DISABLE) {
        }

        using WriteEventReceiver::disable;
        using WriteEventReceiver::enable;
        using WriteEventReceiver::resume;
        using WriteEventReceiver::suspend;
        int events = 0;

    private:
        void writeEvent() override {
            ++events;
        }

        void unobservedEvent() override {
        }
    };

    void checkBrokenPipe(core::EventMultiplexer& mux, tests::support::TestResult& result) {
        core::pipe::Pipe pipe(O_NONBLOCK | O_CLOEXEC);
        char block[4096]{};
        while (::write(pipe.getWriteFd(), block, sizeof(block)) > 0) {
        }
        result.expectEqual(EAGAIN, errno, "pipe is full");
        core::pipe::Pipe other;
        Reader first("first"), second("second");
        result.expectTrue(first.enable(other.getReadFd()), "watch an independent pipe");
        result.expectTrue(second.enable(pipe.getReadFd()), "watch the reader before closing it");
        Writer writer("writer");
        result.expectTrue(writer.enable(pipe.getWriteFd()), "watch full pipe");
        sigset_t mask{};
        sigemptyset(&mask);
        mux.tick({}, mask);
        result.expectEqual(0, writer.events, "no space while reader is alive");
        result.expectEqual(1, second.reads, "the full pipe is readable");
        writer.suspend();
        first.disable();
        second.disable();
        mux.getDescriptorEventPublisher(core::EventMultiplexer::RD).releaseDisabledEvents({});
        pipe.closeRead();
        mux.tick({}, mask);
        readyDescriptors = -1;
        mux.tick({}, mask);
        result.expectEqual(0, readyDescriptors, "a suspended writer cannot repeatedly wake the loop on reader loss");
        result.expectEqual(0, writer.events, "a suspended writer stays suspended on error");

        result.expectTrue(writer.resume(), "resume after the loop has consumed any suspended notification");
        mux.tick({}, mask);
        result.expectEqual(1, writer.events, "the resumed writer observes the pending error");
        mux.tick({}, mask);
        result.expectEqual(2, writer.events, "the active writer keeps level-triggered interest");
        writer.suspend();

        Writer front("front");
        result.expectTrue(front.enable(pipe.getWriteFd()), "another writer takes over the suspended descriptor");
        mux.tick({}, mask);
        result.expectEqual(1, front.events, "the new writer observes the pending error");
        front.disable();
        mux.getDescriptorEventPublisher(core::EventMultiplexer::WR).releaseDisabledEvents({});
        mux.tick({}, mask);
        result.expectEqual(2, writer.events, "restoring a suspended writer preserves suspension");
        writer.resume();
        mux.tick({}, mask);
        result.expectEqual(3, writer.events, "reader loss wakes the writer even without free space");
        writer.disable();
        mux.getDescriptorEventPublisher(core::EventMultiplexer::WR).releaseDisabledEvents({});
    }

    void checkDuplex(core::EventMultiplexer& mux, tests::support::TestResult& result) {
        int pair[2]{-1, -1};
        const int status = ::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair);
        result.expectEqual(0, status, "create a duplex descriptor");
        if (status == 0) {
            Reader reader("duplex");
            Writer writer("duplex");
            result.expectTrue(reader.enable(pair[0]), "watch for input");
            result.expectTrue(writer.enable(pair[0]), "watch for output on the same descriptor");
            writer.suspend();
            result.expectTrue(::write(pair[1], "x", 1) == 1, "make the descriptor readable");
            sigset_t mask{};
            sigemptyset(&mask);
            mux.tick({}, mask);
            result.expectEqual(1, reader.reads, "suspending writes preserves read interest");
            result.expectEqual(0, writer.events, "read readiness leaves the writer suspended");
            reader.disable();
            mux.getDescriptorEventPublisher(core::EventMultiplexer::RD).releaseDisabledEvents({});
            writer.resume();
            mux.tick({}, mask);
            result.expectEqual(1, writer.events, "removing the reader preserves the writer's registration");
            writer.disable();
            mux.getDescriptorEventPublisher(core::EventMultiplexer::WR).releaseDisabledEvents({});
            ::close(pair[0]);
            ::close(pair[1]);
        }
    }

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

#ifdef __linux__
extern "C" int epoll_pwait(int epfd, epoll_event* events, int count, int timeout, const sigset_t* mask) {
    static const auto real = reinterpret_cast<decltype(&epoll_pwait)>(dlsym(RTLD_NEXT, "epoll_pwait"));
    readyDescriptors = real(epfd, events, count, timeout, mask);

    return readyDescriptors;
}
#endif

extern "C" int ppoll(pollfd* fds, nfds_t count, const timespec* timeout, const sigset_t* mask) {
    static const auto real = reinterpret_cast<decltype(&ppoll)>(dlsym(RTLD_NEXT, "ppoll"));
    readyDescriptors = real(fds, count, timeout, mask);

    return readyDescriptors;
}

extern "C" int pselect(int count, fd_set* readfds, fd_set* writefds, fd_set* exceptfds, const timespec* timeout, const sigset_t* mask) {
    static const auto real = reinterpret_cast<decltype(&pselect)>(dlsym(RTLD_NEXT, "pselect"));
    readyDescriptors = real(count, readfds, writefds, exceptfds, timeout, mask);

    return readyDescriptors;
}

int main(int, char** argv) {
    core::SNodeC::init(1, argv);
    tests::support::TestResult result;
    auto& mux = core::EventLoop::instance().getEventMultiplexer();
    result.expectTrue(&mux == &::EventMultiplexer(), "loop uses the linked multiplexer factory");
    result.expectTrue(typeid(mux) == typeid(EXPECTED_MUX_TYPE), "running the requested backend");
    if constexpr (std::is_same_v<EXPECTED_MUX_TYPE, core::multiplexer::epoll::EventMultiplexer>) {
        auto& publisher = mux.getDescriptorEventPublisher(core::EventMultiplexer::RD);
        const int before = publisher.getObservedEventReceiverCount();
        core::pipe::Pipe pipe;
        Reader reader("failed resume");
        result.expectTrue(reader.enable(pipe.getReadFd()), "watch a real descriptor before suspension");
        reader.suspend();
        pipe.closeRead();
        result.expectTrue(!reader.resume() && errno == EBADF, "failed epoll rearm returns the descriptor error");
        result.expectTrue(reader.isEnabled(), "resume returns before error handling retires the receiver");
        reader.setTimeout(1);
        publisher.checkTimedOutEvents(utils::Timeval::currentTime() + 2);
        result.expectTrue(reader.isEnabled(), "a due timeout cannot consume the pending registration error");
        core::SNodeC::tick(0);
        result.expectTrue(!reader.isEnabled(), "the next tick retires the receiver");
        core::pipe::Pipe replacement;
        result.expectTrue(reader.enable(replacement.getReadFd()), "released receiver can register again");
        reader.suspend();
        replacement.closeRead();
        result.expectTrue(!reader.resume(), "second registration fails to resume");
        reader.disable();
        publisher.releaseDisabledEvents({});
        core::pipe::Pipe live;
        result.expectTrue(reader.enable(live.getReadFd()), "receiver registers a fresh descriptor before error delivery");
        core::SNodeC::tick(0);
        result.expectTrue(reader.isEnabled(), "stale error cannot retire a new registration");
        reader.disable();
        publisher.releaseDisabledEvents({});
        result.expectEqual(before, publisher.getObservedEventReceiverCount(), "failed resume leaves no logical interest");
    }
    checkBrokenPipe(mux, result);
    checkDuplex(mux, result);
    for (bool suspended : {false, true}) {
        for (const auto order : {Removal::FrontOnly, Removal::FrontThenMiddle, Removal::MiddleThenFront}) {
            checkHandover(mux, result, suspended, order);
        }
    }
    core::SNodeC::free();
    return result.processResult();
}
