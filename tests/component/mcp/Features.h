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

#ifndef TESTS_COMPONENT_MCP_FEATURES_H
#define TESTS_COMPONENT_MCP_FEATURES_H

#include "core/timer/Timer.h"
#include "mcp/server/Server.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <memory>
#include <nlohmann/json.hpp>
#include <string>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace tests::mcp {

    inline void registerFeatures(::mcp::server::Server& server, bool push) {
        using namespace ::mcp::server;
        server
            .extension({::mcp::ProtocolEra::Initialization20251125, "org.example/clock", {"notifications/org.example/clock/tick"}},
                       {{"unit", "ms"}})
            ->extension({::mcp::ProtocolEra::PerRequest20260728, "org.example/clock", {"notifications/org.example/clock/tick"}},
                        {{"unit", "s"}});
        if (push) {
            server
                .extension({::mcp::ProtocolEra::Initialization20251125,
                            "lab/bell",
                            {"notifications/lab/bell"},
                            ::mcp::Extension::Policy::ServerOnly},
                           Json::object())
                ->setExtensionAccess([](const auto& principal, const auto&) {
                    return !principal || principal->subject == "fixture-user";
                })
                ->onNotificationChannel([](const auto&, const auto&, auto send) {
                    core::timer::Timer::singleshotTimer(
                        [send] {
                            send("notifications/lab/bell", {{"n", 4}});
                        },
                        utils::Timeval(0.01));
                });
        }
        const auto current = std::make_shared<std::string>("first");
        const Json schema = nlohmann::ordered_json::parse(R"json(
{
    "type": "object"
}
)json");
        server.tool({"tick", {}, schema}, [](const auto& call, const auto& reply) {
            const auto& principal = call.context.getPrincipal();
            const auto* settings = call.context.getClientExtension("org.example/clock");
            const bool enabled = (!principal || principal->subject == "fixture-user") && settings && settings->value("ticks", false);
            const bool legacy = call.context.getProtocolEra() == ::mcp::ProtocolEra::Initialization20251125;
            if (legacy && enabled) {
                reply->result(ToolResult::text("ready"));
            }
            Json payload{{"n", 7}};
            if (call.arguments.value("large", false)) {
                payload["padding"] = std::string(4096, 'x');
            }
            const bool sent = enabled && call.context.notifyExtension("notifications/org.example/clock/tick", std::move(payload));
            if (!legacy || !enabled) {
                reply->result(ToolResult::text(sent ? "sent" : "off"));
            }
        });
        const CompletionHandler complete = [](const auto& request, const auto& reply) {
            reply->result(CompletionResult{{request.value + "-completed"}, 1, false});
        };
        server.resource({"test://updates", "updates"}, [current](const auto& request, const auto& reply) {
            reply->result(ResourceResult{{TextResource{request.uri, "text/plain", *current}}});
        });
        server.resourceTemplate({"test://headers/{+path}", "headers", {}, "text/plain", {}, {{"path", complete}}},
                                [](const auto& request, const auto& reply) {
                                    reply->result(ResourceResult{{TextResource{request.uri, "text/plain", request.variables.at("path")}}});
                                });
        server.prompt({"complete", {}, {{"value", {}, Requirement::Optional, complete}}}, [](const auto&, const auto& reply) {
            reply->result(PromptResult{});
        });
        server.tool({"update", {}, schema}, [&server, current](const auto&, const auto& reply) {
            *current = "changed";
            server.resourceUpdated("test://updates");
            reply->result(ToolResult::text(*current));
        });
        const Json form{{"type", "object"}, {"properties", {{"label", {{"type", "string"}}}}}};
        server.resource({"test://ask", "ask"}, [form](const auto& request, const auto& reply) {
            if (request.context.getInputResponses().empty()) {
                reply->inputRequired(InputRequired{{{"choice", FormInput{"Label", form}}}, "resource-state"});
            } else {
                reply->result(ResourceResult{{TextResource{request.uri, "text/plain", *request.context.getRequestState()}}});
            }
        });
        server.prompt({"ask"}, [form](const auto& request, const auto& reply) {
            if (request.context.getInputResponses().empty()) {
                reply->inputRequired(InputRequired{{{"choice", FormInput{"Label", form}}}, "prompt-state"});
            } else {
                reply->result(PromptResult{{}, {PromptMessage{Role::User, TextContent{*request.context.getRequestState()}}}});
            }
        });
        const Json headerSchema{
            {"type", "object"},
            {"properties",
             {{"nested", {{"type", "object"}, {"properties", {{"region", {{"type", "string"}, {"x-mcp-header", "Region"}}}}}}}}}};
        server.tool({"headers", {}, headerSchema}, [](const auto& call, const auto& reply) {
            reply->result(ToolResult::text(call.arguments.at("nested").at("region")));
        });
        ToolDefinition background{"background", {}, schema};
        background.taskSupport = TaskSupport::Optional;
        server.tool(background, [](const auto& call, const auto& reply) {
            reply->startTask(TaskOptions{call.arguments.value("ttl", std::uint64_t(5000)), 10});
            if (!call.arguments.value("waitForCancel", false)) {
                core::timer::Timer::singleshotTimer(
                    [reply]() {
                        reply->result(ToolResult::text("background complete"));
                    },
                    utils::Timeval(0.05));
            }
        });
        server.tool({"mutate", {}, schema}, [&server, schema](const auto& call, const auto& reply) {
            for (unsigned index = 0; index < 3; ++index) {
                server.tool({"ephemeral", {}, schema}, [](const auto&, const auto& answer) {
                    answer->result(ToolResult::text("temporary"));
                });
                server.resource({"test://ephemeral", "ephemeral"}, [](const auto&, const auto& answer) {
                    answer->result(ResourceResult{});
                });
                server.prompt({"ephemeral"}, [](const auto&, const auto& answer) {
                    answer->result(PromptResult{});
                });
                server.remove(RegistrationKind::Tool, "ephemeral");
                server.remove(RegistrationKind::Resource, "test://ephemeral");
                server.remove(RegistrationKind::Prompt, "ephemeral");
            }
            server.resourceUpdated("test://updates");
            call.context.log(LogLevel::Info, "fixture log", "fixture");
            reply->result(ToolResult::text("mutated"));
        });
        server.tool({"ask", {}, schema}, [](const auto& request, const auto& reply) {
            if (request.context.getInputResponses().empty()) {
                InputRequired input{{{"choice", UrlInput{"Choose", "https://example.com/choice"}}}, "opaque"};
                if (request.arguments.value("mode", std::string()) == "form") {
                    input.requests["choice"] = FormInput{"Label", {{"type", "object"}, {"properties", {{"label", {{"type", "string"}}}}}}};
                }

                reply->inputRequired(std::move(input));
            } else {
                reply->result(ToolResult::text(*request.context.getRequestState()));
            }
        });
    }

} // namespace tests::mcp

#endif // TESTS_COMPONENT_MCP_FEATURES_H
