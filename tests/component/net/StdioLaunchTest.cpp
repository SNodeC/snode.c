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
#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "core/socket/stream/SocketContext.h"
#include "net/stdio/phy/stream/PhysicalSocket.h"
#include "net/stdio/stream/Client.h"
#include "support/TestResult.h"
#include "utils/Timeval.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <iterator>
#include <linux/bpf_common.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <memory>
#include <string>
#include <string_view>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <variant>
#include <vector>

namespace {

    using namespace core::socket::stream::stdio;
    tests::support::TestResult test;
    std::string mode;
    std::string received;
    int eof = 0;
    int ready = 0;
    bool reapedWithUnreadOutput = false;
    std::shared_ptr<FlowController> active;
    std::function<void()> releaseDescendant;

    int observerError() {
        return mode == "enable-failure" ? ENOSPC : mode.starts_with("observer-") ? EMFILE : 0;
    }

    bool reaped() {
        siginfo_t info{};
        return ::waitid(P_ALL, 0, &info, WEXITED | WNOHANG | WNOWAIT) < 0 && errno == ECHILD;
    }

    bool writeAll(int fd, const std::string& data) {
        size_t sent = 0;
        ssize_t count = 0;
        do {
            count = ::write(fd, data.data() + sent, data.size() - sent);
            if (count > 0) {
                sent += static_cast<size_t>(count);
            }
        } while (sent < data.size() && (count > 0 || (count < 0 && errno == EINTR)));

        return sent == data.size();
    }

    int child() {
        int result = 0;
        if (mode == "escalation" || mode == "shutdown" || mode == "destroy") {
            ::signal(SIGTERM, SIG_IGN);
            writeAll(STDOUT_FILENO, "!");
            for (;;) {
                ::pause();
            }
        } else if (observerError() != 0 || mode == "activation-failure") {
            for (;;) {
                ::pause();
            }
        } else if (mode == "half-close" || mode == "reply-after-eof") {
            if (mode == "half-close") {
                ::close(STDOUT_FILENO);
            }
            std::string input;
            char byte = 0;
            while (::read(STDIN_FILENO, &byte, 1) == 1) {
                input += byte;
            }
            if (mode == "half-close") {
                result = input == "after EOF" ? 0 : 1;
            } else {
                result = input.empty() && writeAll(STDOUT_FILENO, "reply") ? 0 : 1;
            }
        } else if (mode == "descendant") {
            writeAll(STDOUT_FILENO, "leader\n");
            const pid_t descendant = ::fork();
            if (descendant == 0) {
                char byte = 0;
                ::_exit(::read(STDIN_FILENO, &byte, 1) == 1 && byte == '!' && writeAll(STDOUT_FILENO, "descendant\n") ? 0 : 1);
            }
            result = descendant < 0 ? 1 : 0;
        } else if (mode == "final-output" || mode == "large-output") {
            result = writeAll(STDOUT_FILENO, std::string(mode == "final-output" ? 4096 : 60 * 1024, 'x')) ? 0 : 1;
        }

        return result;
    }

    class Context final : public core::socket::stream::SocketContext {
    public:
        using SocketContext::SocketContext;

    private:
        void onConnected() override {
        }

        void onDisconnected() override {
        }

        std::size_t onReceivedFromPeer() override {
            char buffer[128];
            const auto count = readFromPeer(buffer, sizeof(buffer));
            received.append(buffer, count);
            if (mode == "final-output" && received.size() < 4096 && reaped()) {
                reapedWithUnreadOutput = true;
            } else if (mode == "escalation") {
                active->stop();
                active->stop();
            } else if (mode == "destroy") {
                active.reset();
                close();
                core::EventReceiver::atNextTick([] {
                    auto& reads = core::EventLoop::instance().getEventMultiplexer().getDescriptorEventPublisher(core::EventMultiplexer::RD);
                    test.expectTrue(core::SNodeC::state() == core::State::RUNNING && !reaped(),
                                    "live child after flow handle and stream release");
                    test.expectEqual(1, reads.getObservedEventReceiverCount(), "only the pidfd remains");
                    reads.disable();
                });
            } else if (mode == "shutdown" && ++ready == 2) {
                core::SNodeC::stop();
            } else if (mode == "descendant" && received == "leader\n") {
                releaseDescendant = [this] {
                    if (reaped()) {
                        sendToPeer("!", 1);
                    } else {
                        core::EventReceiver::atNextTick(releaseDescendant);
                    }
                };
                core::EventReceiver::atNextTick(releaseDescendant);
            }
            return count;
        }

        void onReadError(int error) override {
            test.expectEqual(0, error, "stdout ends with EOF");
            ++eof;
            if (mode == "half-close") {
                sendToPeer("after EOF", 9);
            }
            shutdownWrite();
        }

        bool onSignal(int) override {
            return true;
        }
    };

    class Factory final : public core::socket::stream::SocketContextFactory {
    public:
        core::socket::stream::SocketContext* create(core::socket::stream::SocketConnection* connection) override {
            return new Context(connection);
        }
    };

    class FailedWriter : public net::stdio::phy::stream::PhysicalSocket {
    public:
        using PhysicalSocket::PhysicalSocket;
        int getWriteFd() const {
            return -1;
        }
    };

    // The loop's own epoll registrations precede this filter. The first new watch is the pidfd.
    bool denyObservation() {
        const unsigned int operation = mode == "enable-failure" ? SYS_epoll_ctl : SYS_pidfd_open;
        sock_filter filter[] = {BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
                                BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, operation, 0, 1),
                                BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | static_cast<unsigned int>(observerError())),
                                BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)};
        sock_fprog program{static_cast<unsigned short>(std::size(filter)), filter};
        return ::prctl(PR_SET_NO_NEW_PRIVS, 1UL, 0UL, 0UL, 0UL) == 0 && ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
    }

    template <typename Endpoint>
    void run(char* executable) {
        const Endpoint endpoint("launch");
        auto config = endpoint.getConfig();
        config->Remote::setTermTimeout(.2)->setKillTimeout(.1);
        config->Connection::setReadBlockSize(128);
        test.expectTrue(config->Remote::getTermTimeout() == utils::Timeval(.2) && config->Remote::getKillTimeout() == utils::Timeval(.1),
                        "grace periods retain fractional seconds");
        char file[] = "--config-file=/dev/null";
        char quiet[] = "--quiet";
        char* args[] = {executable, file, quiet};
        int statuses = 0;
        int completions = 0;
        int readFd = -1;
        int writeFd = -1;
        const auto status = [&](const auto& address, auto state) {
            ++statuses;
            readFd = address.getInputFd();
            writeFd = address.getOutputFd();
            if (mode == "activation-failure") {
                test.expectTrue(state == core::socket::State::ERROR && ::fcntl(readFd, F_GETFD) >= 0 && ::fcntl(writeFd, F_GETFD) >= 0,
                                "failed writer registration reports before either adopted descriptor is released");
            } else if (observerError() != 0) {
                test.expectTrue(state == core::socket::State::ERROR &&
                                    state.what() == "Program launch [" + std::to_string(observerError()) + "]",
                                "observer failure reports the launch errno");
                test.expectTrue(!reaped() && completions == 0, "launch error precedes asynchronous reap and completion");
                if (mode == "observer-shutdown") {
                    core::SNodeC::stop();
                }
            } else {
                test.expectTrue(state == core::socket::State::OK, "launch succeeded");
                if (mode == "reply-after-eof") {
                    active->stop();
                } else if (mode == "final-output") {
                    siginfo_t childInfo{};
                    test.expectEqual(0, ::waitid(P_ALL, 0, &childInfo, WEXITED | WNOWAIT), "child exited with all output still unread");
                }
            }
        };
        const auto completed = [&](const Completion& completion) {
            ++completions;
            test.expectTrue(statuses == 1 && reaped(), "completion follows status and collection of the child");
            const auto* exited = std::get_if<Exited>(&completion.child);
            if (mode == "unavailable") {
                const auto* unavailable = std::get_if<StatusUnavailable>(&completion.child);
                test.expectTrue(unavailable && unavailable->error == ECHILD && completion.establishmentError == 0,
                                "automatic reap is recorded");
            } else if (observerError() != 0 || mode == "destroy" || mode == "escalation" || mode == "activation-failure") {
                const int signal = mode == "activation-failure" ? SIGTERM : SIGKILL;
                test.expectTrue(exited && WIFSIGNALED(exited->rawWaitStatus) && WTERMSIG(exited->rawWaitStatus) == signal,
                                "direct child termination signal");
                test.expectEqual(mode == "activation-failure" ? EBADF : observerError(),
                                 completion.establishmentError,
                                 "setup errno is independent of child status");
            } else {
                test.expectTrue(exited && WIFEXITED(exited->rawWaitStatus) && WEXITSTATUS(exited->rawWaitStatus) == 0,
                                "direct child collected normally");
            }
            if (readFd >= 0) {
                test.expectTrue(::fcntl(readFd, F_GETFD) < 0 && errno == EBADF && ::fcntl(writeFd, F_GETFD) < 0 && errno == EBADF,
                                "both parent pipe ends released at completion");
            }
        };
        const std::vector<std::string> arguments{executable, "child", mode};
        std::shared_ptr<FlowController> cancelled;
        active = endpoint.launch(arguments, status);
        const std::weak_ptr<FlowController> flow = active;
        active->setOnCompleted(completed);
        if (mode == "shutdown") {
            cancelled = endpoint.launch(arguments, status);
            cancelled->cancel();
            endpoint.launch(arguments, status)->setOnCompleted(completed);
        } else if (mode == "unavailable") {
            ::signal(SIGCHLD, SIG_IGN);
        }
        core::SNodeC::init(3, args);
        if (mode == "queue-clear") {
            core::EventLoop::instance().getEventMultiplexer().clearEventQueue();
            core::SNodeC::free();
        } else {
            test.expectEqual(0, core::SNodeC::start(), "event loop");
        }
        test.expectTrue(reaped(), "host remains alive with no waitable or running direct child");
        if (mode == "destroy") {
            test.expectTrue(flow.expired(), "the orphan reaper released the last reference to the flow");
        } else {
            active->setOnCompleted(completed);
        }
        if (cancelled) {
            cancelled->setOnCompleted(completed);
        }
        test.expectEqual(mode == "shutdown" || mode == "observer-shutdown" || mode == "queue-clear" ? 0 : 1,
                         completions,
                         "once-only delivery with STOPPING cutoff");
        test.expectEqual(mode == "shutdown" ? 2 : mode == "queue-clear" ? 0 : 1, statuses, "one status for each executed attempt");
        if (mode == "final-output" || mode == "large-output") {
            test.expectTrue(received == std::string(mode == "final-output" ? 4096 : 60 * 1024, 'x') && eof == 1,
                            "all bytes and EOF delivered");
            if (mode == "final-output") {
                test.expectTrue(reapedWithUnreadOutput, "pidfd reap dispatched before the last read");
            }
        } else if (mode == "descendant") {
            test.expectTrue(received == "leader\ndescendant\n" && eof == 1, "descendant remains the peer after the direct child is reaped");
        } else if (mode == "reply-after-eof") {
            test.expectTrue(received == "reply" && eof == 1, "read the final reply after stdin EOF");
        } else if (mode == "half-close") {
            test.expectEqual(1, eof, "child received protocol data sent after read EOF");
        }
    }

} // namespace

int main(int argc, char* argv[]) {
    int result = 1;
    if (argc == 3 && std::string_view(argv[1]) == "child") {
        mode = argv[2];
        result = child();
    } else if (argc == 2) {
        mode = argv[1];
        core::EventLoop::instance();
        if (observerError() != 0 && !denyObservation()) {
            std::perror("Skipping observer failure test: cannot install seccomp filter");
            result = tests::support::cTestSkipReturnCode;
        } else {
            using Endpoint = net::stdio::stream::Client<Factory>;
            if (mode == "activation-failure") {
                run<core::socket::stream::stdio::Client<FailedWriter, Endpoint::Config, Factory>>(argv[0]);
            } else {
                run<Endpoint>(argv[0]);
            }
            result = test.processResult();
        }
    }
    return result;
}
