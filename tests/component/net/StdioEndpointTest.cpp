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
#include "core/socket/stream/stdio/DescriptorOwnership.h"
#include "log/SemanticLogger.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "net/stdio/SocketAddress.h"
#include "net/stdio/config/ConfigAddress.h"
#include "net/stdio/phy/stream/PhysicalSocket.h"
#include "net/stdio/stream/Client.h"
#include "net/stdio/stream/Server.h"
#include "net/stdio/stream/config/ConfigClient.h"
#include "net/stdio/stream/config/ConfigServer.h"
#include "support/TestResult.h"
#include "utils/Config.h"

#include <cstddef>
#include <optional>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cerrno>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <stdexcept>
#include <stdlib.h>
#include <system_error>
#include <unistd.h>
#include <variant>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {

    tests::support::TestResult test;
    std::string mode;
    std::string order;
    std::map<core::socket::stream::SocketConnection*, std::unique_ptr<int>> connectionStates;
    int statuses = 0;
    int disconnected = 0;
    int factories = 0;
    int protocols = 0;
    std::string received;

    class Context final : public core::socket::stream::SocketContext {
    public:
        explicit Context(core::socket::stream::SocketConnection* connection)
            : SocketContext(connection) {
        }

    private:
        void onConnected() override {
            ++protocols;
            order += "p";
            if (mode != "flow-stop" && !mode.starts_with("exec-")) {
                close();
            }
        }

        void onDisconnected() override {
        }

        std::size_t onReceivedFromPeer() override {
            char bytes[16];

            const auto count = readFromPeer(bytes, sizeof(bytes));
            if (mode == "flow-stop" || mode.starts_with("exec-")) {
                received.append(bytes, count);
            }
            return count;
        }

        bool onSignal([[maybe_unused]] int signal) override {
            return true;
        }
    };

    class Factory final : public core::socket::stream::SocketContextFactory {
    public:
        ~Factory() override;

        core::socket::stream::SocketContext* create(core::socket::stream::SocketConnection* connection) override {
            ++factories;
            order += "f";
            Context* context = nullptr;
            if (mode == "throw") {
                throw std::system_error(EIO, std::generic_category(), "test factory");
            } else if (mode != "null") {
                context = new Context(connection);
            }

            return context;
        }
    };

    Factory::~Factory() = default;

    class FailingPhysical : public net::stdio::phy::stream::PhysicalSocket {
    public:
        using PhysicalSocket::PhysicalSocket;

        int getReadFd() const {
            return mode == "first" ? -1 : PhysicalSocket::getReadFd();
        }

        int getWriteFd() const {
            return -1;
        }
    };

    using Endpoint = net::stdio::stream::Server<Factory>;

    void descriptorFlow(char* arguments[]) {
        using core::socket::stream::stdio::Completion;
        using core::socket::stream::stdio::NoChild;

        int first[2]{};
        int second[2]{};
        test.expectEqual(0, ::socketpair(AF_UNIX, SOCK_STREAM, 0, first), "first duplex binding");
        test.expectEqual(0, ::socketpair(AF_UNIX, SOCK_STREAM, 0, second), "second duplex binding");
        const Endpoint endpoint("descriptor-flow");
        endpoint.getConfig()->Instance::forceUnrequired();
        endpoint.setOnDisconnect([](auto* connection) {
            test.expectTrue(connection->getSocketContext() == nullptr, "protocol detached before disconnect");
            ++disconnected;
        });
        core::SNodeC::init(3, arguments);

        int completions = 0;
        const auto status = [](const auto&, auto state) {
            ++statuses;
            test.expectTrue(state == core::socket::State::OK, "connection established");
        };
        auto cancelled = endpoint.attach(first[0], first[0], status);
        cancelled->cancel();
        cancelled->setOnCompleted([&](const Completion& completion) {
            const auto* outcome = std::get_if<NoChild>(&completion.child);
            test.expectTrue(outcome && outcome->reason == NoChild::Reason::Cancelled, "cancel before dispatch");
            test.expectTrue(::fcntl(first[0], F_GETFD) >= 0, "cancel leaves supplied descriptors untouched");
            ++completions;
        });
        cancelled->cancel();
        int lateCalls = 0;
        cancelled->setOnCompleted([&lateCalls](const Completion&) {
            ++lateCalls;
        });
        test.expectTrue(completions == 0 && lateCalls == 0, "late registrations return before notification");

        {
            core::socket::stream::stdio::FlowController released("released-flow");
            released.cancel();
            released.setOnCompleted([&](const Completion&) {
                ++lateCalls;
            });
        }
        const auto expectReleased = [&](const Completion& completion, int fd) {
            const auto* outcome = std::get_if<NoChild>(&completion.child);
            test.expectTrue(outcome && outcome->reason == NoChild::Reason::DescriptorOnly, "descriptor-only completion");
            test.expectTrue(::fcntl(fd, F_GETFD) == -1 && errno == EBADF, "TAKE descriptor released before completion");
            test.expectTrue(statuses == disconnected && protocols == disconnected, "status and final disconnect precede completion");
            ++completions;
        };
        endpoint.attach(first[0], first[0], status)->setOnCompleted([&](const Completion& completion) {
            expectReleased(completion, first[0]);
            endpoint.attach(net::stdio::SocketAddress(second[0], second[0]), status)->setOnCompleted([&](const Completion& next) {
                expectReleased(next, second[0]);
                cancelled->setOnCompleted([&](const Completion&) {
                    ++lateCalls;
                });
                core::SNodeC::stop();
            });
        });
        test.expectEqual(0, core::SNodeC::start(), "restart from completion with discarded handles");
        test.expectEqual(2, statuses, "cancel reports no status and each executed attempt reports once");
        test.expectEqual(1, lateCalls, "each late registration receives the stored completion once");
        test.expectEqual(3, completions, "cancel and both streams each complete once");
        ::close(first[1]);
        ::close(second[1]);
    }

    void stopDuringResolution(char* arguments[]) {
        using namespace core::socket::stream::stdio;
        int peers[2]{};
        test.expectEqual(0, ::socketpair(AF_UNIX, SOCK_STREAM, 0, peers), "duplex peers");
        const Endpoint server("pending-attach");
        const net::stdio::stream::Client<Factory> client("pending-launch");
        server.getConfig()->Instance::forceUnrequired();
        client.getConfig()->Instance::forceUnrequired();
        core::SNodeC::init(3, arguments);
        const auto status = [](const auto&, auto) {
            ++statuses;
        };
        int attachedCompletions = 0;
        int childCompletions = 0;
        const auto attaching = server.attach(peers[0], peers[0], status);
        const auto launching = client.launch({"/bin/cat"}, status);
        attaching->setOnCompleted([&](const Completion& completion) {
            const auto* outcome = std::get_if<NoChild>(&completion.child);
            test.expectTrue(outcome && outcome->reason == NoChild::Reason::Cancelled, "stopped attachment reports cancellation");
            ++attachedCompletions;
        });
        launching->setOnCompleted([&](const Completion& completion) {
            test.expectTrue(std::holds_alternative<Exited>(completion.child), "stopped launch retains the real child wait status");
            ++childCompletions;
        });
        core::EventReceiver::atNextTick([attaching, launching] {
            attaching->stop();
            launching->stop();
        });
        test.expectEqual(0, core::SNodeC::start(), "pending attachment and launch drain");
        test.expectEqual(0, statuses, "stopped resolutions do not establish or notify");
        test.expectEqual(0, factories, "stopped resolutions never call the factory");
        test.expectEqual(1, attachedCompletions, "stopped attachment completes exactly once");
        test.expectEqual(1, childCompletions, "stopped launch completes exactly once");
        test.expectTrue(::fcntl(peers[0], F_GETFD) >= 0, "uncommitted TAKE descriptor remains with caller");
        ::close(peers[0]);
        ::close(peers[1]);
    }

    void stopDescriptorFlow(char* arguments[]) {
        int peers[2]{};
        test.expectEqual(0, ::socketpair(AF_UNIX, SOCK_STREAM, 0, peers), "duplex peers");
        const Endpoint endpoint("flow-stop");
        endpoint.getConfig()->Instance::forceUnrequired();
        core::SNodeC::init(3, arguments);

        Endpoint::FlowHandle flow;
        int terminations = 0;
        int completions = 0;
        const std::string finalReply = "reply after EOF";
        flow = endpoint.attach(peers[0], peers[0], [&](const auto&, auto state) {
            test.expectTrue(state == core::socket::State::OK, "established before stop");
            flow->cancel();
            test.expectTrue(!flow->isTerminated(), "cancel only affects queued attempts");
            flow->stop();
            flow->stop();
            test.expectTrue(flow->isTerminated() && terminations == 1, "stop uses the shared flow termination hook once");
            char byte;
            test.expectEqual(ssize_t{0}, ::recv(peers[1], &byte, 1, MSG_DONTWAIT), "peer observes write shutdown");
            test.expectEqual(
                static_cast<ssize_t>(finalReply.size()), ::write(peers[1], finalReply.data(), finalReply.size()), "final reply");
            test.expectEqual(0, ::shutdown(peers[1], SHUT_WR), "peer finishes its reply");
        });
        flow->setOnFlowTerminated([&](auto*) {
            ++terminations;
        });
        flow->setOnCompleted([&](const auto&) {
            ++completions;
            test.expectTrue(received == finalReply, "reader delivers peer reply after flow stop");
            flow.reset();
            core::SNodeC::stop();
        });
        test.expectEqual(0, core::SNodeC::start(), "graceful flow stop");
        test.expectEqual(1, completions, "one completion after the final reply");
        ::close(peers[1]);
    }

    void launchProgram(int argc, char* argv[]) {
        const net::stdio::stream::Client<Factory> endpoint("peer");
        const auto config = endpoint.getConfig();
        test.expectTrue(config->getLogRole() == logger::LogRole::Client, "program launch has the client establishment role");
        const std::string expected = argv[2];
        const int expectedExit = std::stoi(argv[3]);
        argv[3] = argv[0];
        if (mode == "exec-post-init") {
            core::SNodeC::init(argc - 3, argv + 3);
        }

        const bool resetting = mode == "exec-reset-before" || mode == "exec-reset-running";
        const bool invalidProgram = resetting || mode == "exec-invalid-argument";
        int completions = 0;
        const auto status = [&](const auto&, core::socket::State state) {
            ++statuses;
            test.expectTrue(config->Remote::getExec() == expected, "effective --exec at dispatch");
            test.expectTrue(state == (invalidProgram ? core::socket::State::ERROR : core::socket::State::OK),
                            "launch establishment status");
            if (resetting) {
                test.expectTrue(state.what().find("No program specified") != std::string::npos, "cleared program reports missing program");
            }
            if (mode == "exec-write") {
                std::cout << utils::Config::configRoot.configToStr();
            } else if (mode == "exec-options") {
                test.expectTrue(config->Remote::getTermTimeout() == 3 && config->Remote::getKillTimeout() == 5, "remote timeouts");
            }
        };
        const auto completed = [&](const core::socket::stream::stdio::Completion& result) {
            using namespace core::socket::stream::stdio;
            if (invalidProgram) {
                const auto* outcome = std::get_if<NoChild>(&result.child);
                test.expectTrue(outcome && outcome->reason == NoChild::Reason::SetupError && result.establishmentError == EINVAL,
                                "invalid program has no child");
            } else {
                const auto* child = std::get_if<Exited>(&result.child);
                test.expectTrue(child && WIFEXITED(child->rawWaitStatus) && WEXITSTATUS(child->rawWaitStatus) == expectedExit,
                                "each flow reports the program that actually ran");
                if (mode == "exec-decode") {
                    std::cout << received;
                }
            }
            ++completions;
        };
        const auto reset = [&] {
            endpoint.launch({"a"}, status)->cancel();
            config->Remote::setExec({});
            test.expectTrue(config->Remote::getExec().empty(), "clearing argv discards the old program default");
            endpoint.launch(status)->setOnCompleted(completed);
        };
        if (mode == "exec-inspect") {
            core::EventReceiver::atNextTick([&] {
                test.expectTrue(config->Remote::getExec() == expected, "CLI11 scalar bracket spelling");
            });
        } else if (mode == "exec-reset-before") {
            config->Instance::forceUnrequired();
            reset();
        } else if (mode == "exec-reset-running") {
            core::EventReceiver::atNextTick(reset);
        } else if (mode == "exec-runtime") {
            core::EventReceiver::atNextTick([&] {
                test.expectTrue(config->Remote::getExec() == "operator", "CLI is effective before the running setter");
                endpoint.launch({"runtime"}, status)->setOnCompleted(completed);
            });
        } else if (mode == "exec-queued") {
            endpoint.launch({"a"}, status)->setOnCompleted(completed);
            endpoint.launch({"b"}, status)->setOnCompleted(completed);
        } else if (mode == "exec-startup" || mode == "exec-post-init") {
            endpoint.launch({"application"}, status)->setOnCompleted(completed);
        } else if (mode == "exec-empty") {
            config->Remote::setExec({"cleared"});
            endpoint.launch({}, status)->setOnCompleted(completed);
        } else {
            endpoint.launch(status)->setOnCompleted(completed);
        }

        if (mode == "exec-decode") {
            core::EventReceiver::atNextTick([] {
                test.expectEqual(0, protocols, "launched child awaits deferred local and remote addresses");
                test.expectEqual(0, statuses, "launch reports success after address delivery");
            });
        }
        if (mode != "exec-post-init") {
            core::SNodeC::init(argc - 3, argv + 3);
        }
        test.expectEqual(0, core::SNodeC::start(), "endpoint loop");
        test.expectEqual(mode == "exec-queued" ? 2 : mode == "exec-inspect" ? 0 : 1, statuses, "one status per attempt");
        test.expectEqual(statuses, completions, "one completion per status");
        test.expectEqual(invalidProgram ? 0 : statuses, protocols, "each established launch gets its own protocol");
    }

} // namespace

int main(int argc, char* argv[]) {
    mode = argc > 1 ? argv[1] : "success";
    char file[] = "--config-file=/dev/null";
    char quiet[] = "--quiet";
    char* arguments[] = {argv[0], file, quiet};
    if (mode == "exec-quote") {
        const net::stdio::stream::Client<Factory> endpoint("peer");
        const auto config = endpoint.getConfig();
        config->Remote::setExec(std::vector<std::string>(argv + 2, argv + argc));
        const auto exec = config->Remote::getExec();
        for (const std::vector<std::string>& invalid :
             std::vector<std::vector<std::string>>{{"", "arg"}, {"bad", std::string("x\0y", 3)}}) {
            try {
                config->Remote::setExec(invalid);
                test.expectTrue(false, "--exec rejects invalid argv");
            } catch (const std::invalid_argument&) {
                test.expectTrue(config->Remote::getExec() == exec, "invalid argv preserves the previous default");
            }
        }
        std::cout << exec;
    } else if (mode == "exec-config") {
        const net::stdio::stream::Client<Factory> endpoint("peer");
        argv[1] = argv[0];
        core::SNodeC::init(argc - 1, argv + 1);
        test.expectEqual(2, core::SNodeC::start(), "configuration-only exit");
    } else if (mode.starts_with("exec-")) {
        launchProgram(argc, argv);
    } else if (mode == "flow") {
        descriptorFlow(arguments);
    } else if (mode == "stop-during-resolution") {
        stopDuringResolution(arguments);
    } else if (mode == "flow-stop") {
        stopDescriptorFlow(arguments);
    } else if (mode == "borrow") {
        const int saved = ::fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
        int descriptors[4] = {-1, -1, -1, -1};
        const bool pipes = ::pipe(descriptors) == 0 && ::pipe(descriptors + 2) == 0;
        test.expectTrue(saved >= 0 && pipes, "create borrowed stdin and output pipes");
        if (saved >= 0 && pipes && ::dup2(descriptors[0], STDIN_FILENO) >= 0) {
            const int inputFlags = ::fcntl(STDIN_FILENO, F_GETFL);
            const int outputFlags = ::fcntl(descriptors[3], F_GETFL);
            test.expectEqual(0, ::fcntl(STDIN_FILENO, F_SETFL, inputFlags | O_NONBLOCK | O_APPEND), "prepare borrowed input flags");
            test.expectEqual(0, ::fcntl(descriptors[3], F_SETFL, outputFlags | O_NONBLOCK), "prepare borrowed output flags");
            const int expectedFlags = ::fcntl(STDIN_FILENO, F_GETFL);
            const std::string payload = "borrowed stdin survives cleanup";
            test.expectEqual(static_cast<ssize_t>(payload.size()),
                             ::write(descriptors[1], payload.data(), payload.size()),
                             "queue data owned by the stdin borrower");
            const Endpoint endpoint("borrowed-stdin");
            endpoint.getConfig()->Instance::forceUnrequired();
            endpoint.getConfig()->Local::setDescriptorOwnership(net::stdio::config::DescriptorOwnership::BORROW);
            core::SNodeC::init(3, arguments);
            endpoint.attach(net::stdio::SocketAddress(STDIN_FILENO, descriptors[3]), [](const auto&, auto state) {
                ++statuses;
                test.expectTrue(state == core::socket::State::OK, "borrowed stdin attaches successfully");
            });
            test.expectEqual(0, core::SNodeC::start(), "borrowed connection closes without consuming input");
            test.expectEqual(1, statuses, "borrowed connection reports one attachment");
            test.expectEqual(1, protocols, "borrowed context was attached and closed");
            test.expectEqual(expectedFlags, ::fcntl(STDIN_FILENO, F_GETFL), "global cleanup preserves borrowed stdin flags");
            char received[64]{};
            const auto count = ::read(STDIN_FILENO, received, sizeof(received));
            test.expectEqual(static_cast<ssize_t>(payload.size()), count, "global cleanup preserves unread pipe bytes");
            test.expectTrue(payload == std::string(received, count > 0 ? static_cast<std::size_t>(count) : 0),
                            "stdin borrower receives its exact unread payload after teardown");
        }

        if (saved >= 0) {
            test.expectTrue(::dup2(saved, STDIN_FILENO) >= 0, "restore the test process stdin");
            ::close(saved);
        }

        for (int descriptor : descriptors) {
            if (descriptor >= 0) {
                ::close(descriptor);
            }
        }
    } else if (mode == "network") {
        net::in::stream::legacy::SocketServer<Factory> server("server");
        const net::in::stream::legacy::SocketClient<Factory> client("client");
        server.getConfig()->Instance::forceUnrequired();
        client.getConfig()->Instance::forceUnrequired();
        server.setOnDisconnect([](auto*) {
            if (++disconnected == 2) {
                core::SNodeC::stop();
            }
        });
        client.setOnDisconnect([](auto*) {
            if (++disconnected == 2) {
                core::SNodeC::stop();
            }
        });
        core::SNodeC::init(3, arguments);
        server.listen(net::in::SocketAddress("127.0.0.1", 0), [&](const auto& address, auto state) {
            test.expectTrue(state == core::socket::State::OK, "network listener");
            client.connect(address, [](const auto&, auto connected) {
                test.expectTrue(connected == core::socket::State::OK, "network connection");
            });
        });
        test.expectEqual(0, core::SNodeC::start(), "network loop");
        test.expectTrue(factories == 2 && protocols == 2 && disconnected == 2, "same original context/factory over network");
    } else {
        int handles[2]{};
        test.expectEqual(0, ::socketpair(AF_UNIX, SOCK_STREAM, 0, handles), "duplex binding");
        const int flags = ::fcntl(handles[0], F_GETFL);
        int failedCompletions = 0;
        {
            const Endpoint endpoint("endpoint");
            endpoint.getConfig()->Instance::forceUnrequired();
            test.expectTrue(endpoint.getConfig()->getLogRole() == logger::LogRole::Server,
                            "descriptor attachment has the server establishment role");
            endpoint.getConfig()->Local::setSocketAddress(net::stdio::SocketAddress(handles[0], handles[0]));
            endpoint.getConfig()->Instance::setDisabled(mode == "disabled");
            endpoint.setOnConnect([](auto* connection) {
                connectionStates.emplace(connection, std::make_unique<int>(1));
                order += "c";
                if (mode == "halt") {
                    core::SNodeC::stop();
                }
            });
            endpoint.setOnConnected([](auto* connection) {
                order += "C";
                if (mode == "close") {
                    connection->close();
                }
            });
            endpoint.setOnDisconnect([](auto* connection) {
                test.expectTrue(connectionStates.erase(connection) == 1, "disconnect releases exactly the state allocated by onConnect");
                ++disconnected;
                order += "d";
                core::SNodeC::stop();
            });
            core::SNodeC::init(3, arguments);
            const auto status = [&](const auto&, auto state) {
                ++statuses;
                order += "s";
                const bool success = mode == "success" || mode == "destroy" || mode == "stop" || mode == "retry" || mode == "first";
                test.expectTrue(state == (success              ? core::socket::State::OK
                                          : mode == "disabled" ? core::socket::State::DISABLED
                                                               : core::socket::State::ERROR),
                                "one appropriate attachment status");
                if (mode == "throw") {
                    test.expectTrue(state.what().find("test factory") != std::string::npos &&
                                        state.what().ends_with("[" + std::to_string(EINVAL) + "]"),
                                    "deferred factory exception retains its message and EINVAL");
                }
                if (!success || mode == "stop") {
                    core::SNodeC::stop();
                }
            };
            if (mode == "stopping") {
                core::EventReceiver::atNextTick([] {
                    core::SNodeC::stop();
                });
            }

            if (mode == "retry" || mode == "first") {
                using FailingEndpoint = core::socket::stream::stdio::Server<FailingPhysical, Endpoint::Config, Factory>;
                const FailingEndpoint failure("failure");
                failure.getConfig()->Instance::forceUnrequired();
                const auto failed = failure.attach(net::stdio::SocketAddress(handles[0], handles[0]), [&](const auto&, auto state) {
                    ++statuses;
                    order += "r";
                    test.expectTrue(state == core::socket::State::ERROR && disconnected == 0,
                                    "activation failure has no disconnect callback");
                    test.expectTrue(((::fcntl(handles[0], F_GETFL) & O_NONBLOCK) != 0) == (mode == "retry"),
                                    "first failure rolls back before reporting; second reports before deferred rollback");
                    endpoint.attach(status);
                });
                failed->setOnCompleted([&](const auto& completion) {
                    using core::socket::stream::stdio::NoChild;
                    const auto* outcome = std::get_if<NoChild>(&completion.child);
                    test.expectTrue(outcome && outcome->reason == NoChild::Reason::SetupError && outcome->error != 0,
                                    "activation failure preserves its error");
                    test.expectEqual(flags, ::fcntl(handles[0], F_GETFL), "completion observes destroyed provisional physical socket");
                    ++failedCompletions;
                });
            } else if (mode == "invalid") {
                endpoint.attach(net::stdio::SocketAddress(-1, -1), status);
            } else {
                endpoint.attach(status);
                if (mode == "success" || mode == "throw") {
                    core::EventReceiver::atNextTick([] {
                        test.expectEqual(0, factories, "factory awaits deferred address results");
                        test.expectEqual(0, statuses, "establishment status follows resolution");
                    });
                }
            }

            test.expectTrue(statuses == 0 && ::fcntl(handles[0], F_GETFL) == flags, "attachment is queued without touching flags");
            if (mode == "lifecycle") {
                static_cast<void>(core::SNodeC::tick());
                core::SNodeC::free();
            } else if (mode != "destroy") {
                test.expectEqual(0, core::SNodeC::start(), "endpoint loop");
            }
        }
        if (mode == "destroy") {
            test.expectEqual(0, core::SNodeC::start(), "queued state outlives facade");
        }

        if (mode == "retry" || mode == "first") {
            test.expectEqual(1, failedCompletions, "failed activation completes once");
        }

        if (mode == "halt") {
            test.expectEqual(0, factories, "shutdown from onConnect prevents protocol construction");
        }

        const bool stoppedBeforeAttach = mode == "lifecycle" || mode == "stopping";
        if (stoppedBeforeAttach) {
            test.expectTrue(statuses == 0 && order.empty(), "shutdown drops a queued attachment before any application callback");
        } else {
            test.expectEqual(mode == "retry" || mode == "first" ? 2 : 1, statuses, "exactly one completion per executed attempt");
        }
        if (mode == "success" || mode == "destroy" || mode == "stop" || mode == "retry" || mode == "first") {
            test.expectTrue(order == (mode == "retry" || mode == "first" ? "rcCfpsd" : "cCfpsd") && protocols == 1 && disconnected == 1,
                            "activation/callback/factory/status/release order");
        } else if (mode == "null" || mode == "throw" || mode == "close" || mode == "halt") {
            test.expectEqual(1, disconnected, "every onConnect is paired with onDisconnect, including establishment failures");
        } else {
            test.expectEqual(0, disconnected, "no application disconnect without onConnect");
        }

        test.expectTrue(connectionStates.empty(), "all per-connection state is released after teardown");
        if (mode == "disabled" || mode == "invalid" || stoppedBeforeAttach) {
            test.expectTrue(::fcntl(handles[0], F_GETFL) == flags && factories == 0, "rejected attachment leaves caller binding untouched");
            ::close(handles[0]);
        }

        ::close(handles[1]);
    }

    return test.processResult();
}
