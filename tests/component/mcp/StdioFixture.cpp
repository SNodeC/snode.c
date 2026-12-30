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

#include "Features.h"
#include "Log.h"
#include "Stdio.h"
#include "core/SNodeC.h"
#include "core/file/File.h"
#include "core/timer/Timer.h"
#include "mcp/Types.h"
#include "mcp/server/Config.h"
#include "mcp/server/Reply.h"
#include "mcp/server/Results.h"
#include "mcp/server/Server.h"
#include "mcp/server/SocketContextFactory.h"
#include "net/config/ConfigConnection.h"
#include "net/config/ConfigSection.h"
#include "net/stdio/SocketAddress.h"
#include "net/stdio/phy/stream/PhysicalSocket.h"
#include "net/stdio/stream/Server.h"
#include "net/stdio/stream/config/ConfigServer.h"
#include "utils/Config.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <dlfcn.h>
#include <exception>
#include <fstream>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <unistd.h>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

using mcp::server::ToolResult;

namespace {
    std::atomic<int> injectedFd{-1};
    int injectedError = EAGAIN;
} // namespace

// Report one write error after the protocol writer has been armed.
extern "C" ssize_t write(int fd, const void* bytes, std::size_t size) {
    static const auto real = reinterpret_cast<decltype(&::write)>(dlsym(RTLD_NEXT, "write"));
    int expected = fd;
    ssize_t result = -1;
    if (fd >= 0 && injectedFd.compare_exchange_strong(expected, -1)) {
        errno = injectedError;
    } else {
        result = real(fd, bytes, size);
    }
    return result;
}

int main(int argc, char* argv[]) {
    const auto objectSchema = nlohmann::ordered_json::parse(R"json(
{
    "type": "object"
}
)json");
    auto* config = utils::Config::configRoot.newSubCommand<mcp::server::Config>();
    auto* push = config->addOption("--fixture-push", "Exercise notification readiness", "enabled", unsigned{0}, CLI::Range(0, 1));
    config->addOption("--fixture-schema",
                      "Test registration failure",
                      "kind",
                      std::string("valid"),
                      CLI::IsMember({"valid", "invalid", "throw", "throw-int", "stop"}));
    config->addOption("--fixture-reparse-config", "Bootstrap reparse fixture", "path", std::string(""), CLI::Validator());
    std::shared_ptr<mcp::server::ToolReply> pending;
    mcp::server::Server server("stdio-fixture", "test-version");
    int result = 1;
    int failure = 0;
    core::file::File output;
    const auto* error = std::getenv("SNODEC_TEST_STDIO_WRITE_ERRNO");
    const bool injectWriteError = error != nullptr || std::getenv("SNODEC_TEST_STDIO_WRITE_EAGAIN") != nullptr;
    const net::stdio::stream::Server<::mcp::server::SocketContextFactory, ::mcp::server::Server&, ::mcp::server::Config&> endpoint(
        "mcp-stdio", server, *config);
    endpoint.getConfig()->Instance::forceUnrequired();
    endpoint.getConfig()->Connection::setReadTimeout(0)->setWriteTimeout(0)->setMaximumWriteQueueBytes(1);
    try {
        const auto address = apps::mcp::configureStdio(endpoint, output, failure);
        if (injectWriteError) {
            injectedError = error != nullptr ? std::atoi(error) : EAGAIN;
            injectedFd = output.getFd();
        }
        endpoint.setOnDisconnect([](auto* connection) {
            if (connection->getDisconnectError() != 0) {
                std::cerr << "disconnect errno=" + std::to_string(connection->getDisconnectError()) + "\n";
            }
        });
        core::SNodeC::init(argc, argv);
        if (failure == 0) {
            server.tool({"echo", {}, objectSchema}, [](const auto& call, const auto& reply) {
                const auto& args = call.arguments;
                if (reply->result(ToolResult::text(args.dump())) == mcp::Completion::Rejected) {
                    std::cerr << "echo rejected" << std::endl;
                }
            });
            server.tool({"delay", {}, objectSchema}, [config, &pending](const auto& call, const auto& reply) {
                if (call.arguments.value("hold", false)) {
                    pending = reply;
                } else if (call.arguments.value("release", false)) {
                    const bool cancelled = pending && pending->result(ToolResult::content({})) == mcp::Completion::Inactive;
                    pending.reset();
                    reply->result(ToolResult::text(cancelled ? "inactive" : "not cancelled"));
                } else {
                    core::timer::Timer::singleshotTimer(
                        [reply, config] {
                            if (config->getOption("--fixture-schema")->as<std::string>() == "stop") {
                                core::SNodeC::stop();
                            } else {
                                reply->result(ToolResult::content({}));
                            }
                        },
                        utils::Timeval(0.2));
                }
            });
            if (config->getOption("--fixture-schema")->as<std::string>() == "invalid") {
                server.tool({"bad", {}, nlohmann::ordered_json::parse(R"json(
{
    "type": "object",
    "$ref": "unsupported"
}
)json")},
                            [](const auto&, const auto&) {
                            });
            }

            if (config->getOption("--fixture-schema")->as<std::string>() == "throw") {
                throw std::runtime_error("fixture ready failed");
            }

            if (config->getOption("--fixture-schema")->as<std::string>() == "throw-int") {
                throw 42;
            }

            tests::mcp::registerFeatures(server, push->as<unsigned>() != 0);
            snode::log::application("mcp.fixture").info() << "MCP fixture ready";
            if (!utils::Config::configRoot.getOption("--quiet")->as<bool>()) {
                std::cout << "fixture direct stdout diagnostic" << std::endl;
            }
            const auto path = config->getOption("--fixture-reparse-config")->as<std::string>();
            if (!path.empty()) {
                std::ofstream changed(path);
                changed << "daemonize=true\n";
            }

            endpoint.attach(address, [&failure](const auto&, auto state) {
                if (state != core::socket::State::OK) {
                    failure = 1;
                    core::SNodeC::stop();
                }
            });
            const int loop = core::SNodeC::start();
            result = loop != 0 ? loop : failure;
        } else {
            core::SNodeC::free();
        }
    } catch (const std::exception& error) {
        snode::log::application("mcp.fixture").error() << error.what();
        core::SNodeC::free();
    } catch (...) {
        snode::log::application("mcp.fixture").error() << "MCP fixture failed";
        core::SNodeC::free();
    }

    if (injectWriteError && injectedFd.load() >= 0) {
        result = 1;
    }

    return result;
}
