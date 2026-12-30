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

#include "core/SNodeC.h"
#include "core/eventreceiver/WriteEventReceiver.h"
#include "core/file/FileReader.h"
#include "core/pipe/Pipe.h"
#include "core/pipe/PipeSource.h"
#include "core/socket/stream/SocketContext.h"
#include "core/socket/stream/stdio/SocketConnection.h"
#include "core/socket/stream/stdio/SocketConnection.hpp"
#include "core/timer/Timer.h"
#include "log/SemanticLogger.h"
#include "net/config/ConfigAddressReverse.h"
#include "net/config/ConfigConnection.h"
#include "net/config/ConfigInstance.h"
#include "net/stdio/SocketAddress.h"
#include "net/stdio/config/ConfigAddress.h"
#include "net/stdio/phy/stream/PhysicalSocket.h"
#include "support/TestResult.h"

#include <cstddef>
#include <functional>
#include <memory>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cerrno>
#include <chrono>
#include <dlfcn.h>
#include <fcntl.h>
#include <string>
#include <sys/epoll.h>
#include <unistd.h>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {

    tests::support::TestResult result;
    std::string mode;
    std::string reply;
    int disconnected = 0;
    int writeError = 0;
    int reads = 0;
    int output = -1;
    int input = -1;
    int reused = -1;

    bool failResume = false;

    class SharedWriter final : public core::eventreceiver::WriteEventReceiver {
    public:
        SharedWriter()
            : WriteEventReceiver("shared writer",
                                 logger::LogScope{logger::LogOrigin::Framework,
                                                  logger::LogBoundary::System,
                                                  "core.eventreceiver",
                                                  "handover",
                                                  logger::LogRole::Unknown,
                                                  {}},
                                 TIMEOUT::DISABLE) {
        }

        using WriteEventReceiver::disable;
        using WriteEventReceiver::enable;

    private:
        void writeEvent() override {
        }

        void unobservedEvent() override {
        }
    };

    class Config
        : public net::config::ConfigInstance
        , public net::config::ConfigConnection
        , public net::stdio::config::ConfigAddress
        , public net::config::ConfigAddressReverse<net::stdio::SocketAddress> {
    public:
        using Local = net::stdio::config::ConfigAddress;
        using Remote = net::config::ConfigAddressReverse<net::stdio::SocketAddress>;

        Config()
            : ConfigInstance("stdio", Role::CLIENT)
            , ConfigConnection(this)
            , Local(this)
            , Remote(static_cast<net::config::ConfigInstance*>(this)) {
            Instance::forceUnrequired();
            setReadTimeout(0)->setWriteTimeout(0)->setReadBlockSize(2)->setWriteBlockSize(3)->setTerminateTimeout(0.3);
        }
    };

    using Physical = net::stdio::phy::stream::PhysicalSocket;
    using Connection = core::socket::stream::stdio::SocketConnection<Physical, Config>;

    class Context : public core::socket::stream::SocketContext {
    public:
        Context(core::socket::stream::SocketConnection* connection, bool initiator)
            : SocketContext(connection)
            , initiator(initiator) {
        }

    private:
        void onConnected() override {
            if (mode == "timeout") {
                getSocketConnection()->setReadTimeout(0.05);
            } else if (mode == "receive" || mode == "transmit" || mode == "blocked") {
                getSocketConnection()->setReadTimeout(0.08);
                getSocketConnection()->setWriteTimeout(0.04);
                if (mode == "blocked") {
                    sendToPeer("blocked");
                }
            } else if (mode == "resume" || mode == "resume-shutdown" || mode == "handover") {
                failResume = mode != "handover";
                const bool accepted = sendToPeer("abc");
                result.expectEqual(0, writeError, "send returns before onWriteError runs");
                result.expectEqual(0, disconnected, "send returns before disconnection");
                if (mode != "handover") {
                    result.expectTrue(static_cast<Connection*>(getSocketConnection())->isActive(), "send returns before hard close");
                    result.expectTrue(!sendToPeer("second"), "a pending registration error rejects another send");
                }
                if (mode == "resume-shutdown") {
                    shutdownWrite();
                    auto* source = core::file::FileReader::open("/dev/null");
                    result.expectTrue(source != nullptr && !streamToPeer(source), "failed writer rejects a new stream after shutdown");
                    if (source != nullptr) {
                        source->stop();
                    }
                }
                result.expectTrue(accepted == (mode == "handover"), "write acceptance follows registration");
                result.expectEqual(mode == "handover" ? 3 : 0, static_cast<int>(getTotalQueued()), "rejected bytes are never queued");
            } else if (initiator) {
                sendToPeer("alpha\n");
                sendToPeer("beta\n");
                shutdownWrite();
            }
        }

        void onDisconnected() override {
        }

        bool onSignal([[maybe_unused]] int signal) override {
            return true;
        }

        std::size_t onReceivedFromPeer() override {
            char chunk[2];
            const auto length = readFromPeer(chunk, sizeof(chunk));
            received.append(chunk, length);
            ++reads;
            if (initiator) {
                reply = received;
            }

            return length;
        }

        void onReadError(int error) override {
            if (!initiator && error == 0) {
                if (mode == "pipes") {
                    result.expectTrue(::fcntl(output, F_GETFD) < 0 && ::fcntl(input, F_GETFD) >= 0, "output EOF with input still active");
                    reused = ::fcntl(getSocketConnection()->getFd(), F_DUPFD_CLOEXEC, output);
                    result.expectEqual(output, reused, "released output number can be reused immediately");
                }

                sendToPeer(received);
            }

            SocketContext::onReadError(error);
        }

        void onWriteError(int error) override {
            result.expectEqual(0, writeError, "write error delivered only once");
            writeError = error;
            getSocketConnection()->closeWithError(EPROTO);
            result.expectTrue(::fcntl(output, F_GETFD) >= 0, "disable retains output until publisher release");
        }

        bool initiator;
        std::string received;
    };

} // namespace

extern "C" int epoll_ctl(int epfd, int operation, int fd, epoll_event* event) noexcept {
    static const auto real = reinterpret_cast<decltype(&epoll_ctl)>(dlsym(RTLD_NEXT, "epoll_ctl"));
    int status = -1;
    if (failResume && fd == output && operation == EPOLL_CTL_MOD && (event->events & EPOLLOUT) != 0) {
        failResume = false;
        errno = ENOSPC;
    } else {
        status = real(epfd, operation, fd, event);
    }
    return status;
}

static void testStdio(const std::shared_ptr<Config>& config, bool measure) {
    int handles[4]{};
    int alias = -1;
    if (mode == "duplex") {
        result.expectEqual(0, ::socketpair(AF_UNIX, SOCK_STREAM, 0, handles), "create duplex pair");
        handles[2] = handles[1];
        handles[3] = handles[0];
        alias = ::dup(handles[0]);
    } else {
        result.expectEqual(0, ::pipe(handles), "reply pipe");
        result.expectEqual(0, ::pipe(handles + 2), "request pipe");
    }

    input = handles[0];
    output = handles[3];
    const bool paired = mode == "pipes" || mode == "duplex";
    const bool registration = mode == "resume" || mode == "resume-shutdown" || mode == "handover";
    const bool activity = mode == "receive" || mode == "transmit" || mode == "blocked";
    const auto onDisconnect = [paired, registration, activity](Connection* connection) {
        result.expectTrue(connection->getSocketContext() == nullptr, "callback follows context destruction");
        const int expected = registration ? ENOSPC : mode == "epipe" ? EPIPE : (mode == "timeout" || activity) ? ETIMEDOUT : 0;
        if (registration) {
            result.expectEqual(ENOSPC, writeError, "writer notified before teardown");
            result.expectEqual(0, static_cast<int>(connection->getTotalSent()), "failed watch never sends");
        }
        result.expectEqual(expected, connection->getDisconnectError(), "first terminal error survives teardown");
        if (++disconnected == (paired ? 2 : 1)) {
            core::SNodeC::stop();
        }
    };

    if (mode == "epipe") {
        ::close(handles[2]);
        ::close(handles[1]);
    }

    const net::stdio::SocketAddress parentLocal(input, output);
    auto* parent = new Connection(Physical(parentLocal), parentLocal, {}, onDisconnect, 1, config);
    const bool parentActive = parent->activate();
    result.expectTrue(parentActive, "activate initiator");
    SharedWriter writer;
    if (parentActive) {
        result.expectTrue(!parent->activate() && errno == EALREADY, "duplicate activation preserves the existing connection");
        if (mode == "blocked") {
            std::string block(4096, 'x');
            while (::write(output, block.data(), block.size()) > 0) {
            }
            result.expectEqual(EAGAIN, errno, "output pipe filled");
        }
        parent->setSocketContext(new Context(parent, true));
        if (mode == "handover") {
            result.expectTrue(writer.enable(output), "temporary writer takes over");
            failResume = true;
            writer.disable();
        }
        if (activity) {
            for (int i = 1; i <= 6; ++i) {
                core::timer::Timer::singleshotTimer(
                    [&, parent] {
                        if (disconnected == 0) {
                            if (mode == "transmit") {
                                parent->sendToPeer("x");
                            } else {
                                result.expectEqual(1, static_cast<int>(::write(handles[1], "y", 1)), "input arrives");
                            }
                        }
                    },
                    i * 0.02);
            }
        }
    }

    if (paired) {
        const net::stdio::SocketAddress childLocal(handles[2], handles[1]);
        auto* child = new Connection(Physical(childLocal), childLocal, {}, onDisconnect, 2, config);
        const bool childActive = child->activate();
        result.expectTrue(childActive, "activate EOF-driven filter");
        if (childActive) {
            child->setSocketContext(new Context(child, false));
            char byte;
            result.expectTrue(::read(handles[2], &byte, 1) < 0 && errno == EAGAIN, "no synchronous write before start");
        }
    }

    result.expectEqual(0, writeError, "no write error until loop dispatch");
    const auto started = std::chrono::steady_clock::now();
    result.expectEqual(0, core::SNodeC::start(), "normal loop result, including EPIPE");
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    result.expectEqual(paired ? 2 : 1, disconnected, "all connections released");
    if (activity) {
        if (mode == "blocked") {
            result.expectTrue(reads > 0 && elapsed < 0.12, "incoming data cannot refresh a stalled write");
        } else {
            result.expectTrue(elapsed > 0.17, "traffic refreshes read inactivity while idle writer has no deadline");
        }
    }
    if (mode == "timeout" || mode == "terminate" || registration || activity) {
        ::close(handles[1]);
        ::close(handles[2]);
    } else {
        result.expectTrue(mode == "epipe" ? writeError == EPIPE : reply == "alpha\nbeta\n" && reads > 2,
                          "exact fragmented/coalesced duplex bytes or EPIPE");
    }
    if (measure && mode != "terminate" && !activity) {
        result.expectTrue(elapsed < 0.25, "completion precedes the 0.3 second terminate timeout");
    }
    if (alias >= 0) {
        result.expectTrue((::fcntl(alias, F_GETFL) & O_NONBLOCK) == 0, "shared description flags restored");
        ::close(alias);
    }

    if (reused >= 0) {
        result.expectTrue(::fcntl(reused, F_GETFD) >= 0, "teardown did not close reused number");
        ::close(reused);
    }
}

static void testPipeSource() {
    core::pipe::Pipe pipe;
    std::string events;
    if (auto* source = pipe.releaseWriteAsSource()) {
        output = source->getRegisteredFd();
        source->setOnError([&events](int error) {
            result.expectEqual(ENOSPC, error, "original reactivation error");
            events += 'E';
        });
        source->setOnClosed([&events]() {
            events += 'C';
        });

        failResume = true;
        result.expectTrue(!source->send("abc"), "failed reactivation rejects the write");
        result.expectTrue(source->getQueuedBytes() == 0, "no rejected bytes queued");
        result.expectTrue(events.empty(), "send returns before callbacks");
        if (mode == "pipe-close") {
            source->close();
        } else {
            source->eof();
        }
        result.expectTrue(events.empty(), "shutdown returns before callbacks");
        if (mode != "pipe-shutdown") {
            core::SNodeC::tick();
            result.expectTrue(events.ends_with('C'), "the next tick closes the writer");
        }
    } else {
        result.expectTrue(false, "write endpoint transfers to PipeSource");
    }
    core::SNodeC::free();
    result.expectTrue(events == (mode == "pipe-close" ? "C" : "EC"), "only an explicit abort cancels the error before closure");
}

int main(int argc, char* argv[]) {
    mode = argc > 1 ? argv[1] : "pipes";
    const bool pipe = mode == "pipe-eof" || mode == "pipe-close" || mode == "pipe-shutdown";
    auto config = pipe ? nullptr : std::make_shared<Config>();
    char file[] = "--config-file=/dev/null";
    char quiet[] = "--quiet";
    char* arguments[] = {argv[0], file, quiet};
    core::SNodeC::init(3, arguments);
    if (pipe) {
        testPipeSource();
    } else {
        testStdio(config, argc == 3 && std::string(argv[2]) == "--measure");
    }
    return result.processResult();
}
