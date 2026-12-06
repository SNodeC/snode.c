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
#include "HttpConfig.h"
#include "Log.h"
#include "Tools.h"
#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "core/State.h"
#include "mcp/server/Server.h"
#include "snodec-config.h"
#include "utils/Config.h"

#ifdef MCP_STDIO
#include "Stdio.h"
#include "core/file/File.h"
#include "mcp/server/SocketContextFactory.h"
#include "net/config/ConfigConnection.h"
#include "net/stdio/stream/Server.h"
#include "net/stdio/stream/config/ConfigServer.h"

namespace mcp::server {
    class Config;
}
#else
#include "express/legacy/in/WebApp.h"
#include "express/tls/in/WebApp.h"
#include "mcp/Types.h"
#include "mcp/server/http/Router.h"
#include "utils/CLI11.hpp"                    // IWYU pragma: keep - reads the explicit TLS disable option
#include "web/http/ConfigHttpParser.h"        // IWYU pragma: keep - configures both HTTP parsers
#include "web/http/server/ConfigHttpServer.h" // IWYU pragma: keep - used by both WebApp variants

#include <nlohmann/json.hpp>
// IWYU pragma: no_include <nlohmann/detail/json_ref.hpp>
#include <optional>
#endif

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <exception>
#include <string_view>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

int main(int argc, char* argv[]) {
    int result = 1;
    int failure = 0;
    mcp::server::Server registry(apps::mcp::features::implementation(SNODEC_VERSION), apps::mcp::instructions());
#ifdef MCP_STDIO
    core::file::File output;
    auto* config = utils::Config::configRoot.newSubCommand<apps::mcp::ShowcaseConfig>();
    const net::stdio::stream::Server<mcp::server::SocketContextFactory, mcp::server::Server&, mcp::server::Config&> server(
        "mcp-stdio", registry, *config);
#else
    const express::legacy::in::WebApp server("mcp-http");
    mcp::server::Server tlsRegistry(apps::mcp::features::implementation(SNODEC_VERSION), apps::mcp::instructions());
    const express::tls::in::WebApp tls("mcp-https");
#endif

    try {
#ifdef MCP_STDIO
        const auto address = apps::mcp::configureStdio(server, output, failure);
        // The MCP host owns the stream and may leave it idle between requests.
        server.getConfig()->Instance::forceUnrequired();
        server.getConfig()->Connection::setReadTimeout(0)->setWriteTimeout(0);
#else
        const auto configureHttp = [](const auto& server, bool secure) {
            if (secure) {
                server.getConfig()->Instance::setDisabled();
            }
            auto* config = server.getConfig()->net::config::ConfigInstance::template newSubCommand<apps::mcp::HttpConfig>(secure);
            auto* http = server.getConfig()->net::config::ConfigInstance::template getSubCommand<web::http::server::ConfigHttpServer>();
            http->setAllowPipelining(false)->setMaximumPendingRequests(1);
            http->getParserConfig()->setMaximumBodyBytes(1048576)->setMaximumHeaderBytes(65536)->setMaximumHeaderFields(100);
            server.getConfig()->Connection::setMaximumWriteQueueBytes(1048576);
            return config;
        };
        server.getConfig()->Local::setHost("127.0.0.1")->setPort(3337);
        tls.getConfig()->Local::setHost("127.0.0.1")->setPort(3338);
        auto* config = configureHttp(server, false);
        auto* tlsConfig = configureHttp(tls, true);
#endif
        core::SNodeC::init(argc, argv);
#ifndef MCP_STDIO
        const bool certificates = !tls.getConfig()->getCert().empty() && !tls.getConfig()->getCertKey().empty();
        if (certificates && tls.getConfig()->Instance::getOption("--disabled")->empty()) {
            tls.getConfig()->Instance::setDisabled(false);
        }
#endif
        if (failure == 0) {
            const auto registerApplication = []([[maybe_unused]] const auto& app, mcp::server::Server& registry, auto& config) {
                apps::mcp::registerDevelopment(registry, config);
                registry.setTasksPerRequestor(16)->setMaximumTaskTtlMs(60000);
                apps::mcp::features::registerContent(registry);
                apps::mcp::features::registerInteractions(registry, config.getInputTimeout());
                apps::mcp::features::registerResources(registry);
#ifndef MCP_STDIO
                using namespace mcp::server::http;
                const std::string token = config.getDemoToken();
                const std::string issuer = config.getAuthorizationServer();
                RouterOptions options;
                options.replay.maximumEvents = config.getReplayEvents();
                if (!issuer.empty()) {
                    options.protectedResource =
                        ProtectedResource{config.getResourceUri(), {issuer}, {"showcase:read", "showcase:write"}, "MCP showcase"};
                }
                const Router router(
                    registry,
                    config,
                    [token](const std::shared_ptr<express::Request>& request) -> Authorization {
                        Authorization result = Unauthorized{"Bearer realm=\"showcase\"", "showcase:read"};
                        const std::string credential = request->get("Authorization");
                        if (token.empty()) {
                            result = Authorized{};
                        } else if (credential == "Bearer " + token) {
                            result = Authorized{mcp::Principal{"showcase-user", {{"scope", "showcase:read showcase:write"}}}};
                        } else if (credential == "Bearer " + token + ":read") {
                            result = InsufficientScope{"showcase:write"};
                        } else if (credential == "Bearer " + token + ":forbidden") {
                            result = Forbidden{};
                        }
                        return result;
                    },
                    options);
                router.mountMetadata(app);
                app.use("/mcp", router);
                app.get("/showcase/approve",
                        [](const std::shared_ptr<express::Request>&, const std::shared_ptr<express::Response>& response) {
                            response->send("Demonstration only. No identity, credentials or authorization state are changed.");
                        });
#endif
            };
            const auto onStatus = [&failure](std::string_view transport) {
                return [&failure, transport](const auto& address, const auto& state) {
                    if (state == core::socket::State::OK) {
                        snode::log::application("mcp.showcase").info()
                            << "SNode.C showcase " << transport << " ready on " << address.toString();
                    } else if (state != core::socket::State::DISABLED) {
                        failure = 1;
                        snode::log::application("mcp.showcase").error() << transport << " unavailable: " << state.what();
                        core::SNodeC::stop();
                    }
                };
            };
            // Only a running loop acquires service resources. Cleanup after a rejected bootstrap also ticks.
            core::EventReceiver::atNextTick([&] {
                if (core::SNodeC::state() == core::State::RUNNING) {
                    try {
                        if (!server.getConfig()->Instance::getDisabled()) {
                            registerApplication(server, registry, *config);
                        }
#ifdef MCP_STDIO
                        server.attach(address, onStatus("stdio"));
#else
                        // Each listener advertises its own authorization, limits and registry.
                        if (certificates && !tls.getConfig()->Instance::getDisabled()) {
                            registerApplication(tls, tlsRegistry, *tlsConfig);
                        }
                        server.listen(onStatus("HTTP"));
                        if (certificates) {
                            tls.listen(onStatus("HTTPS"));
                        }
#endif
                    } catch (const std::exception& error) {
                        failure = 1;
                        snode::log::application("mcp.showcase").error() << error.what();
                        core::SNodeC::stop();
                    }
                }
            });
            const int loop = core::SNodeC::start();
            result = loop != 0 ? loop : failure;
        } else {
            core::SNodeC::free();
        }
    } catch (const std::exception& error) {
        snode::log::application("mcp.showcase").error() << error.what();
        core::SNodeC::free();
    } catch (...) {
        snode::log::application("mcp.showcase").error() << "MCP startup failed";
        core::SNodeC::free();
    }
    return result;
}
