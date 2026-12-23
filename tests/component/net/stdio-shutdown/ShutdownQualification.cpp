// Diagnostic extension of d193b3617's existing fixture. Only this test translation unit uses
// -fno-access-control, to inspect the child link and recorded status without changing the libraries.
#define main existingStdioLaunchTest
#include "component/net/StdioLaunchTest.cpp"
#undef main

#include "core/TimerEventPublisher.h"
#include "core/socket/stream/stdio/Launcher.h"
#include "log/SemanticLogger.h"

#include <ctime>
#include <poll.h>
#include <sys/timerfd.h>

namespace {
    using During = core::EventReceiver::DuringStopping;

    struct Attempt {
        std::shared_ptr<FlowController> flow;
        pid_t pid = -1;
        int reports = 0;
        int terminations = 0;
        int completed = 0;
    };

    std::vector<Attempt> attempts;
    std::string scenario;
    int gate[2] = {-1, -1};
    int pulses = 0;

    core::EventMultiplexer& mux() {
        return core::EventLoop::instance().getEventMultiplexer();
    }

    void mark(const char* label, int value = 0, int detail = 0) {
        timespec t{};
        clock_gettime(CLOCK_MONOTONIC, &t);
        dprintf(2,
                "F13 %lld %lu %d %s %d %d\n",
                t.tv_sec * 1000000000LL + t.tv_nsec,
                core::EventLoop::getTickCounter(),
                core::SNodeC::state() == core::State::STOPPING,
                label,
                value,
                detail);
    }

    void openGate() {
        if (gate[1] >= 0) {
            mark("allow-exit");
            ::close(gate[1]);
            gate[1] = -1;
        }
    }

    int gatedChild(int fd, bool supervised) {
        ::alarm(30);
        if (supervised) {
            ::signal(SIGTERM, SIG_IGN);
            writeAll(STDOUT_FILENO, "!");
        }

        char byte = 0;
        ssize_t result = -1;
        do {
            result = ::read(fd, &byte, 1);
        } while (result < 0 && errno == EINTR);

        return result == 0 ? 37 : 38;
    }

    int stored(const FlowController& flow) {
        int result = -1;
        if (const auto* exited = std::get_if<Exited>(&flow.completion.child)) {
            result = exited->rawWaitStatus;
        } else if (const auto* unavailable = std::get_if<StatusUnavailable>(&flow.completion.child)) {
            result = -unavailable->error;
        }

        return result;
    }

    // -ECHILD means already collected, 0 means still live, a positive PID is waitable.
    int inspect(pid_t pid, bool awaitExit = false) {
        siginfo_t info{};
        const int flags = WEXITED | WNOWAIT | (awaitExit ? 0 : WNOHANG);
        const int result = ::waitid(P_PID, pid, &info, flags);

        return result < 0 ? -errno : info.si_pid;
    }

    void firstGraceTick() {
        mark("first-dispatch", mux().getTimerEventPublisher().empty(), mux().hasPendingResources());
        if (scenario == "release") {
            mark("disable-reads");
            mux().getDescriptorEventPublisher(core::EventMultiplexer::RD).disable();
            core::EventReceiver::atNextTick(
                [] {
                    mark("second-dispatch");
                },
                During::Run);
        }
    }

    class Pulse final : public core::eventreceiver::ReadEventReceiver {
    public:
        Pulse()
            : ReadEventReceiver("independent clock",
                                logger::LogScope{logger::LogOrigin::Framework,
                                                 logger::LogBoundary::System,
                                                 "core.eventreceiver",
                                                 "clock",
                                                 logger::LogRole::Unknown,
                                                 {}},
                                TIMEOUT::DISABLE) {
            const int fd = ::timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
            test.expectTrue(fd >= 0 && enable(fd), "independent timerfd registered");
        }

    private:
        void shutdownEvent(const core::ShutdownContext&) override {
            mark("shutdown", mux().getTimerEventPublisher().empty(), static_cast<int>(attempts.size()));
            const itimerspec schedule{{0, 20000000}, {0, 20000000}};
            test.expectEqual(0, ::timerfd_settime(getRegisteredFd(), 0, &schedule, nullptr), "arm independent clock");
            core::EventReceiver::atNextTick(firstGraceTick, During::Run);
        }

        void readEvent() override {
            std::uint64_t expired = 0;
            test.expectTrue(::read(getRegisteredFd(), &expired, sizeof(expired)) == sizeof(expired), "read independent clock");
            ++pulses;
            mark("pulse", pulses, static_cast<int>(expired));

            if (pulses == 2 && (scenario == "grace" || scenario == "supervised")) {
                openGate();
            }
            if (pulses == 6) {
                for (const auto& a : attempts) {
                    mark("in-dispatch", a.pid, inspect(a.pid));
                }
                if (scenario != "late" && scenario != "final") {
                    disable();
                }
            }
        }

        void unobservedEvent() override {
            mark("clock-released", pulses);
            ::close(getRegisteredFd());
            delete this;
        }
    };

    void inspectReturn() {
        for (auto& a : attempts) {
            const auto& flow = *a.flow;
            mark("returned-child", a.pid, inspect(a.pid));
            mark("record", a.pid, stored(flow));
            mark("linked", a.pid, flow.childAwaitingReap != nullptr);
            mark("establishment", a.pid, flow.completion.establishmentError);
            test.expectEqual(1, a.reports, "one establishment report");
            test.expectEqual(0, a.completed, "STOPPING suppresses completion delivery");
            test.expectTrue(a.terminations <= 1, "no duplicate flow termination");
        }

        openGate();
        for (const auto& a : attempts) {
            mark("exit-observed", a.pid, inspect(a.pid, true));
        }
        mark("parent-alive", ::getpid());
        ::poll(nullptr, 0, 100);

        for (const auto& a : attempts) {
            const int state = inspect(a.pid);
            mark("before-cleanup", a.pid, state);
            mark("flow-end", a.pid, a.terminations);
            mark("deliveries", a.pid, a.completed);
            test.expectTrue(state == a.pid || state == -ECHILD, "child exited or already collected");
            if (state == a.pid) {
                siginfo_t info{};
                test.expectEqual(0, ::waitid(P_PID, a.pid, &info, WEXITED | WNOHANG), "test cleanup");
                mark("cleanup", info.si_pid, info.si_status);
            }
            test.expectEqual(-ECHILD, inspect(a.pid), "no child left after cleanup");
        }
        test.expectTrue(reaped(), "test owns no remaining children");
    }

    void exercise(char* executable, int count) {
        const bool supervised = scenario == "supervised" || scenario == "final" || scenario == "release";
        mode = supervised ? "shutdown" : scenario == "enospc" ? "enable-failure" : "observer-shutdown";
        test.expectEqual(0, ::pipe2(gate, O_CLOEXEC), "create exit gate");
        test.expectEqual(0, ::fcntl(gate[0], F_SETFD, 0), "inherit only the gate reader");

        const net::stdio::stream::Client<Factory> endpoint("launch");
        attempts.resize(count);
        int reports = 0;
        for (auto& a : attempts) {
            const std::vector<std::string> arguments{executable, "gate", std::to_string(gate[0]), supervised ? "yes" : "no"};
            a.flow = endpoint.launch(arguments, [&, supervised](const auto&, auto state) {
                ++a.reports;
                ++reports;
                test.expectTrue(state == (supervised ? core::socket::State::OK : core::socket::State::ERROR), "establishment result");
                const auto* launcher = a.flow->childAwaitingReap;
                test.expectTrue(launcher != nullptr, "launcher owns child at report");
                if (launcher != nullptr) {
                    a.pid = launcher->pid;
                    mark("status", a.pid, launcher->pidFd);
                }
                if (reports == count && !supervised) {
                    mark("stop", reports, mux().getTimerEventPublisher().empty());
                    core::SNodeC::stop();
                }
            });
            a.flow->setOnFlowTerminated([&a](auto* flow) {
                ++a.terminations;
                mark("terminated", a.pid, stored(*flow));
            });
            a.flow->setOnCompleted([&a](const Completion&) {
                ++a.completed;
                mark("callback", a.pid);
            });
        }

        char file[] = "--config-file=/dev/null";
        char quiet[] = "--quiet";
        char* args[] = {executable, file, quiet};
        core::SNodeC::init(3, args);
        new Pulse();
        if (supervised || denyObservation()) {
            mark("start");
            test.expectEqual(0, core::SNodeC::start(), "start returns normally");
            mark("returned", mux().hasPendingResources());
            inspectReturn();
        } else {
            test.expectTrue(false, "seccomp unavailable");
        }
        ::close(gate[0]);
        attempts.clear();
    }

    void finiteProbe(int step) {
        mark("probe-entry", step, mux().hasPendingResources());
        if (step < 3) {
            core::EventReceiver::atNextTick(
                [step] {
                    finiteProbe(step + 1);
                },
                During::Run);
            mark("probe-queued", step, mux().hasPendingResources());
        }
    }
} // namespace

int main(int argc, char** argv) {
    int result = 1;
    if (argc == 4 && std::string_view(argv[1]) == "gate") {
        result = gatedChild(std::atoi(argv[2]), std::string_view(argv[3]) == "yes");
    } else if (argc == 3) {
        scenario = argv[1];
        if (scenario == "probe") {
            char file[] = "--config-file=/dev/null";
            char quiet[] = "--quiet";
            char* args[] = {argv[0], file, quiet};
            core::SNodeC::init(3, args);
            core::EventReceiver::atNextTick([] {
                core::SNodeC::stop();
                finiteProbe(0);
            });
            test.expectEqual(0, core::SNodeC::start(), "finite probe returned");
            mark("returned", mux().hasPendingResources());
        } else {
            exercise(argv[0], std::atoi(argv[2]));
        }

        result = test.processResult();
    }

    return result;
}
