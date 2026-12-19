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
#include "core/socket/stream/SocketContextFactory.h"
#include "core/timer/Timer.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "net/in/stream/tls/SocketClient.h"
#include "net/in/stream/tls/SocketServer.h"
#include "support/TestResult.h"

#include <compare>
#include <netinet/in.h>
#include <sys/select.h>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <dlfcn.h>
#include <fcntl.h>
#include <functional>
#include <iostream>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <unistd.h>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {

    std::string mode;
    int targetFd = -1;
    int closed = 0;
    int injections = 0;
    int contexts = 0;
    int emptyAccepts = 0;
    std::chrono::steady_clock::time_point exhaustedAt;
    std::chrono::steady_clock::duration pauseDuration{};
    std::function<void()> finishActivation;

    bool readerAdded = false;

    bool serverCase() {
        return mode.find("accept") != std::string::npos;
    }

    class Factory : public core::socket::stream::SocketContextFactory {
    public:
        core::socket::stream::SocketContext* create([[maybe_unused]] core::socket::stream::SocketConnection* connection) override {
            ++contexts;

            return nullptr;
        }
    };

} // namespace

// The existing AddressResolutionPolicyTest uses this libc interposition seam.
extern "C" int epoll_ctl(int epfd, int op, int fd, epoll_event* event) noexcept {
    static const auto real = reinterpret_cast<decltype(&epoll_ctl)>(dlsym(RTLD_NEXT, "epoll_ctl"));
    int result = 0;
    const bool second = mode.ends_with("second");
    if (fd == targetFd && op == EPOLL_CTL_ADD && event != nullptr && injections == 0 &&
        ((mode.ends_with("first") && (event->events & EPOLLIN) != 0) || (second && readerAdded && (event->events & EPOLLOUT) != 0))) {
        ++injections;
        errno = ENOSPC;
        result = -1;
    } else {
        result = real(epfd, op, fd, event);
        if (fd == targetFd && result == 0 && event != nullptr && op == EPOLL_CTL_ADD && (event->events & EPOLLIN) != 0) {
            readerAdded = true;
        }
    }

    return result;
}

extern "C" int accept4(int fd, sockaddr* address, socklen_t* length, int flags) {
    static const auto real = reinterpret_cast<decltype(&accept4)>(dlsym(RTLD_NEXT, "accept4"));
    int result = -1;
    if (mode.ends_with("accept-exhausted") || (mode.ends_with("accept-recovery") && injections == 0)) {
        exhaustedAt = std::chrono::steady_clock::now();
        ++injections;
        if (injections == 1 && mode.ends_with("accept-exhausted")) {
            // Leave the pending client readable long enough to detect an immediate retry.
            core::timer::Timer::singleshotTimer(finishActivation, 0.03);
        }
        errno = EMFILE;
    } else {
        result = real(fd, address, length, flags);
        if (result >= 0 && mode.ends_with("accept-recovery")) {
            pauseDuration = std::chrono::steady_clock::now() - exhaustedAt;
        }
    }
    if (serverCase() && result >= 0) {
        targetFd = result;
    } else if (serverCase() && errno == EAGAIN) {
        ++emptyAccepts;
    }

    return result;
}

extern "C" int connect(int fd, const sockaddr* address, socklen_t length) {
    static const auto real = reinterpret_cast<decltype(&connect)>(dlsym(RTLD_NEXT, "connect"));
    int result = real(fd, address, length);
    if (!serverCase() && address->sa_family == AF_INET) {
        targetFd = fd;
        if (result == 0 || errno == EINPROGRESS) {
            result = mode.find("immediate") != std::string::npos ? 0 : -1;
            errno = result == 0 ? 0 : EINPROGRESS;
        }
    }

    return result;
}

extern "C" int getsockopt(int fd, int level, int name, void* value, socklen_t* length) noexcept {
    static const auto real = reinterpret_cast<decltype(&getsockopt)>(dlsym(RTLD_NEXT, "getsockopt"));
    int result = -1;
    if (fd == targetFd && level == SOL_SOCKET && name == SO_ERROR && mode.ends_with("client-sockerror")) {
        ++injections;
        errno = EIO;
    } else {
        result = real(fd, level, name, value, length);
    }
    return result;
}

extern "C" int close(int fd) {
    static const auto real = reinterpret_cast<decltype(&close)>(dlsym(RTLD_NEXT, "close"));
    if (targetFd >= 0 && fd == targetFd) {
        ++closed;
        if (closed == 1) {
            core::EventReceiver::atNextTick(finishActivation);
        }
    }

    return real(fd);
}

namespace {

    template <class Endpoint>
    void run(tests::support::TestResult& result, char* program) {
        Endpoint endpoint("activation");
        endpoint.getConfig()->Instance::forceUnrequired();
        const bool recovered = mode.ends_with("accept-recovery");
        const bool exhausted = mode.ends_with("accept-exhausted") || recovered;
        const bool closeEarly = mode.ends_with("-connect");
        const bool closeReady = mode.ends_with("-connected");
        const bool sockError = mode.ends_with("client-sockerror");
        endpoint.getConfig()->setRetry(false);
        int callbacks = 0;
        int failures = 0;
        std::string failure;
        int recoveredConnections = 0;
        endpoint.setOnConnect([&](auto* connection) {
            if (recovered || closeEarly) {
                ++recoveredConnections;
                connection->close();
            }
            ++callbacks;
        });
        endpoint.setOnConnected([&](auto* connection) {
            if (closeReady) {
                connection->close();
            }
            ++callbacks;
        });
        endpoint.setOnDisconnect([&](auto*) {
            ++callbacks;
        });
        const int peer = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (!serverCase()) {
            result.expectEqual(0, ::bind(peer, reinterpret_cast<sockaddr*>(&address), sizeof(address)), "raw listener binds");
            result.expectEqual(0, ::listen(peer, 1), "raw listener listens");
            socklen_t length = sizeof(address);
            result.expectEqual(0, ::getsockname(peer, reinterpret_cast<sockaddr*>(&address), &length), "listener port");
        }

        char config[] = "--config-file=/dev/null";
        char quiet[] = "--quiet";
        char* arguments[] = {program, config, quiet};
        core::SNodeC::init(3, arguments);
        std::vector<int> held;
        typename Endpoint::FlowHandle flow;
        const auto onStatus = [&](const auto& bound, const core::socket::State& state) {
            if (serverCase() && state == core::socket::State::OK) {
                address.sin_port = htons(bound.getPort());
                if (mode == "accept-select") {
                    int fd = 0;
                    while (fd >= 0 && fd < FD_SETSIZE) {
                        fd = ::fcntl(peer, F_DUPFD_CLOEXEC, 0);
                        held.push_back(fd);
                    }

                    result.expectTrue(fd >= FD_SETSIZE, "low descriptor slots filled before real accept");
                }

                const int connected = ::connect(peer, reinterpret_cast<sockaddr*>(&address), sizeof(address));
                result.expectTrue(connected == 0 || errno == EINPROGRESS, "raw peer connects");
            } else if (state != core::socket::State::OK) {
                ++failures;
                failure = state.what();
                if (sockError) {
                    result.expectTrue(state == core::socket::State::FATAL, "status identifies the failed operation");
                    result.expectEqual(ntohs(address.sin_port), bound.getPort(), "report the affected port");
                }
            }
        };
        if constexpr (requires { endpoint.listen(onStatus); }) {
            endpoint.getConfig()->setAcceptsPerTick(8);
            flow = endpoint.listen(net::in::SocketAddress("127.0.0.1", 0), onStatus);
        } else {
            flow = endpoint.connect(net::in::SocketAddress("127.0.0.1", ntohs(address.sin_port)), onStatus);
        }

        finishActivation = [flow] {
            flow->terminateFlow();
            core::EventReceiver::atNextTick(core::SNodeC::stop);
        };
        result.expectEqual(0, core::SNodeC::start(), "event loop exits normally");
        finishActivation = {};
        if (recovered) {
            result.expectEqual(1, recoveredConnections, "same pending client is accepted with endpoint retry off");
            result.expectTrue(pauseDuration >= std::chrono::milliseconds(990), "listener waits one second before retrying");
        }
        if (recovered || closeEarly || closeReady) {
            result.expectEqual(closeReady ? 3 : 2, callbacks, "setup stops at close and notifies disconnection once");
        } else {
            result.expectEqual(0, callbacks, "no connect, connected or disconnect callback for failed activation");
        }
        result.expectEqual(0, contexts, "no context is created");
        result.expectEqual(serverCase() && (!exhausted || recovered) ? 1 : 0, emptyAccepts, "the first empty accept ends the batch");
        result.expectEqual(exhausted && !recovered ? 0 : 1, closed, "connection descriptor closed exactly once");
        result.expectEqual(serverCase() || closeEarly || closeReady ? 0 : 1, failures, "only endpoint failures reach the status callback");
        if (exhausted || sockError) {
            result.expectEqual(1, injections, "the failed operation does not spin");
            if (sockError) {
                result.expectTrue(failure.find("[" + std::to_string(EIO) + "]") != std::string::npos, "errno reaches the callback");
            }
        } else if (mode == "accept-select") {
            std::cout << "accepted fd=" << targetFd << " FD_SETSIZE=" << FD_SETSIZE << std::endl;
            result.expectTrue(targetFd >= FD_SETSIZE, "real accepted descriptor exceeds select capacity");
        } else if (!closeEarly && !closeReady) {
            result.expectEqual(1, injections, "requested first/second registration failure was exercised");
        }

        if (!serverCase() && !sockError && !closeEarly && !closeReady) {
            result.expectTrue(failure.find("[28]") != std::string::npos, "activation errno ENOSPC survives deletion and status reporting");
        }

        auto& mux = core::EventLoop::instance().getEventMultiplexer();
        result.expectEqual(
            0, mux.getDescriptorEventPublisher(core::EventMultiplexer::RD).getObservedEventReceiverCount(), "no stale reader");
        result.expectEqual(
            0, mux.getDescriptorEventPublisher(core::EventMultiplexer::WR).getObservedEventReceiverCount(), "no stale writer");
        for (int fd : held) {
            if (fd >= 0) {
                ::close(fd);
            }
        }

        ::close(peer);
    }

} // namespace

int main(int argc, char* argv[]) {
    tests::support::TestResult result;
    mode = argc > 1 ? argv[1] : "accept-second";
    bool ready = true;
    if (mode == "accept-select") {
        rlimit limit{};
        ready = ::getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_max > FD_SETSIZE + 64;
        if (ready) {
            limit.rlim_cur = limit.rlim_max;
            ready = ::setrlimit(RLIMIT_NOFILE, &limit) == 0;
        }

        std::cout << "RLIMIT_NOFILE=" << limit.rlim_cur << std::endl;
        result.expectTrue(ready, "prerequisite: RLIMIT_NOFILE raised above FD_SETSIZE");
    }

    if (ready) {
        if (mode.starts_with("tls-accept")) {
            run<net::in::stream::tls::SocketServer<Factory>>(result, argv[0]);
        } else if (mode.starts_with("tls-client")) {
            run<net::in::stream::tls::SocketClient<Factory>>(result, argv[0]);
        } else if (serverCase()) {
            run<net::in::stream::legacy::SocketServer<Factory>>(result, argv[0]);
        } else {
            run<net::in::stream::legacy::SocketClient<Factory>>(result, argv[0]);
        }
    }

    return result.processResult();
}
