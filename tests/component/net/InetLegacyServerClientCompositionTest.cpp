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
#include "core/socket/stream/SocketContext.h"
#include "core/socket/stream/SocketContextFactory.h"
#include "core/timer/Timer.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "support/TestResult.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cstddef>
#include <cstdlib>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {

    struct TestState {
        int serverListenOkCount = 0;
        int clientConnectOkCount = 0;
        int serverFactoryCreateCount = 0;
        int clientFactoryCreateCount = 0;
        int serverConnectedCount = 0;
        int clientConnectedCount = 0;
        int unexpectedStateCount = 0;
    };

    void stopWhenBothContextsAreConnected(TestState& testState) {
        if (testState.serverConnectedCount == 1 && testState.clientConnectedCount == 1) {
            core::SNodeC::stop();
        }
    }

    class TestServerSocketContext : public core::socket::stream::SocketContext {
    public:
        TestServerSocketContext(core::socket::stream::SocketConnection* socketConnection, TestState& testState)
            : core::socket::stream::SocketContext(socketConnection)
            , testState(testState) {
        }

    private:
        void onConnected() override {
            ++testState.serverConnectedCount;
            stopWhenBothContextsAreConnected(testState);
        }

        void onDisconnected() override {
        }

        std::size_t onReceivedFromPeer() override {
            const std::size_t processed = 0;

            return processed;
        }

        bool onSignal([[maybe_unused]] int signum) override {
            const bool signalHandled = true;

            return signalHandled;
        }

        TestState& testState;
    };

    class TestClientSocketContext : public core::socket::stream::SocketContext {
    public:
        TestClientSocketContext(core::socket::stream::SocketConnection* socketConnection, TestState& testState)
            : core::socket::stream::SocketContext(socketConnection)
            , testState(testState) {
        }

    private:
        void onConnected() override {
            ++testState.clientConnectedCount;
            stopWhenBothContextsAreConnected(testState);
        }

        void onDisconnected() override {
        }

        std::size_t onReceivedFromPeer() override {
            const std::size_t processed = 0;

            return processed;
        }

        bool onSignal([[maybe_unused]] int signum) override {
            const bool signalHandled = true;

            return signalHandled;
        }

        TestState& testState;
    };

    class TestServerSocketContextFactory : public core::socket::stream::SocketContextFactory {
    public:
        explicit TestServerSocketContextFactory(TestState& testState)
            : testState(testState) {
        }

        core::socket::stream::SocketContext* create(core::socket::stream::SocketConnection* socketConnection) override {
            ++testState.serverFactoryCreateCount;
            core::socket::stream::SocketContext* socketContext = new TestServerSocketContext(socketConnection, testState);

            return socketContext;
        }

    private:
        TestState& testState;
    };

    class TestClientSocketContextFactory : public core::socket::stream::SocketContextFactory {
    public:
        explicit TestClientSocketContextFactory(TestState& testState)
            : testState(testState) {
        }

        core::socket::stream::SocketContext* create(core::socket::stream::SocketConnection* socketConnection) override {
            ++testState.clientFactoryCreateCount;
            core::socket::stream::SocketContext* socketContext = new TestClientSocketContext(socketConnection, testState);

            return socketContext;
        }

    private:
        TestState& testState;
    };

} // namespace

int main(int argc, char* argv[]) {
    tests::support::TestResult testResult;
    int result = tests::support::cTestSkipReturnCode;

    if (tests::support::shouldSkipRootWithoutSNodeCGroup()) {
        tests::support::printRootWithoutSNodeCGroupSkipMessage("InetLegacyServerClientCompositionTest");
    } else {
        TestState testState;

        const bool manual = argc == 2 && std::string(argv[1]) == "manual";
        core::SNodeC::init(manual ? 1 : argc, argv);

        net::in::stream::legacy::SocketClient<TestClientSocketContextFactory, TestState&> socketClient("composition-client", testState);
        net::in::stream::legacy::SocketServer<TestServerSocketContextFactory, TestState&> socketServer("composition-server", testState);

        socketClient.getConfig()->Instance::forceUnrequired();
        socketServer.getConfig()->Instance::forceUnrequired();

        const auto checkInheritance = [&](auto* connection) {
            const int fd = connection->getFd();
            const int flags = fcntl(fd, F_GETFD);
            testResult.expectTrue(flags >= 0 && (flags & FD_CLOEXEC) != 0, "stream socket has close-on-exec");
            const auto path = "/proc/self/fd/" + std::to_string(fd);
            const pid_t child = fork();
            if (child == 0) {
                execl("/usr/bin/test", "test", "!", "-S", path.c_str(), nullptr);
                _exit(127);
            }
            int status = 0;
            testResult.expectTrue(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
                                  "executed child does not inherit stream socket");
        };
        socketServer.setOnConnect(checkInheritance);
        socketClient.setOnConnect(checkInheritance);

        socketServer.listen(
            net::in::SocketAddress("127.0.0.1", 0),
            [&socketClient, &testState, &testResult](const net::in::SocketAddress& socketAddress, core::socket::State state) {
                if (state == core::socket::State::OK) {
                    ++testState.serverListenOkCount;
                    testResult.expectTrue(socketAddress.getPort() != 0, "listener reports its assigned port");
                    socketClient.connect(socketAddress, [&testState](const net::in::SocketAddress&, core::socket::State connectState) {
                        if (connectState == core::socket::State::OK) {
                            ++testState.clientConnectOkCount;
                        } else {
                            ++testState.unexpectedStateCount;
                        }
                    });
                } else {
                    ++testState.unexpectedStateCount;
                }
            });

        if (manual) {
            int timerCalls = 0;
            core::timer::Timer::singleshotTimer(
                [&] {
                    ++timerCalls;
                },
                0);
            for (int tick = 0; tick < 50 && core::SNodeC::state() == core::State::INITIALIZED; ++tick) {
                core::SNodeC::tick(0.02);
            }
            testResult.expectEqual(1, timerCalls, "manual tick dispatches the timer once");
        } else {
            const int startResult = core::SNodeC::start(utils::Timeval({1, 0}));
            testResult.expectEqual(0, startResult, "event loop stops successfully after both composition contexts connect");
        }
        testResult.expectEqual(1, testState.serverListenOkCount, "IPv4 legacy server listen callback reports OK exactly once");
        testResult.expectEqual(1, testState.clientConnectOkCount, "IPv4 legacy client connect callback reports OK exactly once");
        testResult.expectEqual(1, testState.serverFactoryCreateCount, "server socket context factory creates exactly one context");
        testResult.expectEqual(1, testState.clientFactoryCreateCount, "client socket context factory creates exactly one context");
        testResult.expectEqual(1, testState.serverConnectedCount, "server socket context reaches onConnected exactly once");
        testResult.expectEqual(1, testState.clientConnectedCount, "client socket context reaches onConnected exactly once");
        testResult.expectEqual(0, testState.unexpectedStateCount, "listen and connect callbacks report no unexpected states");

        result = testResult.processResult();

        core::SNodeC::free();
    }

    return result;
}
