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
#include "core/timer/Timer.h"
#include "mcp/client/Mcp.h"
#include "mcp/client/SocketContextFactory.h"
#include "net/stdio/phy/stream/PhysicalSocket.h"
#include "net/stdio/stream/Client.h"
#include "net/stdio/stream/config/ConfigClient.h"
#include "tests/support/TestResult.h"

#include <nlohmann/json.hpp>
#include <stdlib.h>
#include <string_view>
#include <variant>
#include <vector>
#ifndef DOXYGEN_SHOULD_SKIP_THIS
#include <cerrno>
#include <csignal>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
namespace {
    class Protocol final : public mcp::client::Mcp {
    public:
        using Super = mcp::client::Mcp;

        explicit Protocol(bool shutdown)
            : shutdown(shutdown) {
        }

        ~Protocol() final;

        void onConnected() final {
            Super::onConnected();
            if (shutdown) {
                disconnect();
            }
        }

    private:
        bool shutdown;
    };

    Protocol::~Protocol() = default;
} // namespace

static int processLifecycle(int argc, char* argv[]) {
    tests::support::TestResult test;
    char missingPath[] = "/definitely/not/a/program";
    char* const spawnArguments[] = {missingPath, nullptr};
    pid_t probe = -1;
    const int spawnError = ::posix_spawnp(&probe, missingPath, nullptr, nullptr, spawnArguments, environ);
    int missingStatus = -spawnError;
    if (spawnError == 0) {
        test.expectTrue(::waitpid(probe, &missingStatus, 0) == probe && WIFEXITED(missingStatus) && WEXITSTATUS(missingStatus) == 127,
                        "POSIX spawn may report exec failure as child status 127");
    } else {
        test.expectTrue(spawnError == ENOENT, "POSIX spawn reports a missing executable");
    }
    unsigned exits = 0;
    bool shutdown = false;
    net::stdio::stream::Client<mcp::client::SocketContextFactory, mcp::client::SocketContextFactory::Creator> child(
        "child-lifecycle", [&shutdown]() {
            return new Protocol(shutdown);
        });
    using namespace core::socket::stream::stdio;
    child.getConfig()->Remote::setTermTimeout(.1);
    const auto onStatus = [&](const auto&, auto state) {
        test.expectTrue(state == ((exits == 0 && spawnError != 0) ? core::socket::State::ERROR : core::socket::State::OK),
                        "status reports establishment only");
    };
    std::function<void(const Completion&)> exited;
    exited = [&](const Completion& completion) {
        ++exits;
        const auto* result = std::get_if<Exited>(&completion.child);
        if (exits == 1) {
            if (spawnError != 0) {
                const auto* setup = std::get_if<NoChild>(&completion.child);
                test.expectTrue(setup && setup->reason == NoChild::Reason::SetupError && completion.establishmentError == ENOENT,
                                "missing executable has no child");
            } else {
                test.expectTrue(result && result->rawWaitStatus == missingStatus, "missing executable reports platform exit 127");
            }
            child.launch({"/bin/true"}, onStatus)->setOnCompleted(exited);
        } else if (exits == 2) {
            test.expectTrue(result && WIFEXITED(result->rawWaitStatus) && WEXITSTATUS(result->rawWaitStatus) == 0, "early EOF reaped");
            shutdown = true;
            child.launch({"/bin/sleep", "30"}, onStatus)->setOnCompleted(exited);
        } else if (exits == 3) {
            test.expectTrue(result && WIFSIGNALED(result->rawWaitStatus) && WTERMSIG(result->rawWaitStatus) == SIGTERM,
                            "protocol disconnect closes the stream and escalates to SIGTERM");
            child.setOnConnect([](auto* connection) {
                connection->close();
            });
            child
                .launch({"/bin/sleep", "30"},
                        [&](const auto&, auto state) {
                            test.expectTrue(state == core::socket::State::ERROR, "stream establishment failed after spawn");
                        })
                ->setOnCompleted(exited);
        } else {
            test.expectTrue(result && WIFSIGNALED(result->rawWaitStatus) && WTERMSIG(result->rawWaitStatus) == SIGTERM &&
                                completion.establishmentError == EINVAL,
                            "failed MCP attachment preserves the direct child status and establishment errno");
            core::SNodeC::stop();
        }
    };
    {
        const net::stdio::stream::Client<mcp::client::SocketContextFactory, mcp::client::SocketContextFactory::Creator> transient(
            "pending-child", [] {
                return new mcp::client::Mcp();
            });
        auto pending = transient.launch({"/bin/sleep", "30"}, [&](const auto&, auto) {
            test.expectTrue(false, "cancel prevents spawn");
        });
        pending->cancel();
    }
    child.launch({missingPath}, onStatus)->setOnCompleted(exited);
    core::SNodeC::init(argc, argv);
    core::timer::Timer::singleshotTimer(
        []() {
            core::SNodeC::stop();
        },
        utils::Timeval(3));
    core::SNodeC::start();
    test.expectTrue(exits == 4, "all spawn/EOF/teardown callbacks execute");
    int status = 0;
    test.expectTrue(::waitpid(-1, &status, WNOHANG) == -1 && errno == ECHILD, "no zombie or live child remains");
    return test.processResult();
}

int main(int argc, char* argv[]) {
    int result = 0;
    if (argc > 1 && std::string_view(argv[1]) == "operator") {
        tests::support::TestResult test;
        const net::stdio::stream::Client<mcp::client::SocketContextFactory, mcp::client::SocketContextFactory::Creator> client(
            "override", [] {
                return new mcp::client::Mcp();
            });
        int establishments = 0;
        int completions = 0;
        client
            .launch({"/bin/false"},
                    [&](const auto&, auto state) {
                        ++establishments;
                        test.expectTrue(state == core::socket::State::OK, "MCP launch established");
                    })
            ->setOnCompleted([&](const auto& completion) {
                ++completions;
                const auto* exited = std::get_if<core::socket::stream::stdio::Exited>(&completion.child);
                test.expectTrue(exited && WIFEXITED(exited->rawWaitStatus) && WEXITSTATUS(exited->rawWaitStatus) == 37,
                                "operator-selected program ran on the MCP instance");
            });
        argv[1] = argv[0];
        core::SNodeC::init(argc - 1, argv + 1);
        test.expectEqual(0, core::SNodeC::start(), "event loop");
        test.expectTrue(establishments == 1 && completions == 1, "MCP exposes the parent transport flow");
        result = test.processResult();
    } else {
        result = processLifecycle(argc, argv);
    }
    return result;
}
