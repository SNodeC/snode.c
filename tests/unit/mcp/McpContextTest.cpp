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

// IWYU pragma: no_include <nlohmann/detail/json_ref.hpp>

#include "core/SNodeC.h"
#include "mcp/Protocol.h"
#include "mcp/Types.h"
#include "mcp/server/Reply.h"
#include "mcp/server/Request.h"
#include "mcp/server/Results.h"
#include "mcp/server/Server.h"
#include "mcp/server/detail/Server.h"
#include "tests/support/DispatchTick.h"
#include "tests/support/TestResult.h"
#include "utils/Timeval.h"

#include <cmath>
#include <initializer_list>
#include <map>
#include <memory>
#include <stdint.h>
#include <string>
#include <utility>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <limits>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <stdexcept>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

using namespace mcp::server;

int main(int argc, char* argv[]) {
    const auto objectSchema = nlohmann::ordered_json::parse(R"json(
{
    "type": "object"
}
)json");
    tests::support::TestResult test;
    core::SNodeC::init(argc, argv);
    Server server("context", "test-version");
    const std::string clock = "org.example/clock";
    const std::string tick = "notifications/org.example/clock/tick";
    server.extension({detail::ProtocolEra::PerRequest20260728, clock, {tick}}, Json::object())
        ->extension({detail::ProtocolEra::Initialization20251125, clock, {tick}}, Json::object());
    server.extension({detail::ProtocolEra::Initialization20251125,
                      "lab/bell",
                      {"notifications/lab/bell", "notifications/alarm"},
                      mcp::Extension::Policy::ServerOnly},
                     Json::object());
    std::vector<Server::NotificationSender> senders;
    bool grant = true;
    server
        .onNotificationChannel([&](const auto&, const auto&, auto send) {
            senders.push_back(std::move(send));
        })
        ->setExtensionAccess([&](const auto&, const auto&) {
            return grant;
        });
    std::shared_ptr<ToolReply> pending;
    std::optional<RequestContext> context;
    std::vector<CancelReason> cancelled;
    std::vector<Json> messages;
    bool stopOnCancel = false;
    server.tool({"work", {}, objectSchema}, [&](const ToolCall& call, const auto& reply) {
        context = call.context;
        pending = reply;
        call.context.onCancel([](CancelReason) {
            throw std::runtime_error("observer failure must not hide the next observer");
        });
        call.context.onCancel([&](CancelReason reason) {
            cancelled.push_back(reason);
            if (stopOnCancel) {
                core::SNodeC::stop();
            }
        });
        reply->progress({1, 2, "half"});
        reply->progress({1, 2, "duplicate"});
        reply->progress({0, 2, "backwards"});
        reply->progress({-1, {}, "negative"});
        reply->progress({std::numeric_limits<double>::infinity(), {}, "infinite"});
        reply->progress({2, 1, "invalid total"});
        if (call.arguments.value("finish", false)) {
            test.expectTrue(reply->result(ToolResult::text("done")) ==
                                (call.arguments.value("overdue", false) ? Completion::Inactive : Completion::Accepted),
                            "completion reports the winning terminal transition");
        }
    });
    const auto dispatch = [&](Json token, bool finish = false, int timeout = 30000) {
        Json params{
            {"name", "work"},
            {"arguments", {{"finish", finish}, {"overdue", timeout == 0}}},
            {"_meta",
             {{detail::versionKey, detail::protocolVersion2026}, {detail::capabilitiesKey, {{"extensions", {{clock, Json::object()}}}}}}}};
        if (token != "absent") {
            params["_meta"]["progressToken"] = std::move(token);
        }

        return detail::Access::registry(server).dispatch(
            {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", params}},
            detail::ProtocolEra::PerRequest20260728,
            [&](const Json& message, bool) {
                messages.push_back(message);
                return true;
            },
            utils::Timeval(static_cast<double>(timeout) / 1000.0));
    };
    {
        auto operation = dispatch("absent");
        test.expectTrue(context->getClientExtension(clock) && !context->getClientExtension("org.example/other"), "per-request settings");
        for (const auto& method : {"notifications/resources/updated",
                                   "notifications/org.example/other",
                                   "notifications/clock",
                                   "notifications/org.example/clock/",
                                   "notifications/org.example/clock//tick",
                                   "tools/call"}) {
            test.expectTrue(!context->notifyExtension(method, Json::object()), "invalid, unsupported and framework methods rejected");
        }
        test.expectTrue(!context->notifyExtension(tick, Json::array()) &&
                            !context->notifyExtension(tick, {{"_meta", {{detail::subscriptionKey, 1}}}}) &&
                            !context->notifyExtension(tick, {{"bytes", std::string(1048576, 'x')}}) && messages.empty(),
                        "payload and byte limits");
        test.expectTrue(context->notifyExtension(tick, {{"n", 1}}) && messages.size() == 1 && messages[0]["method"] == tick &&
                            !messages[0].contains("id"),
                        "live modern request receives notification");
        pending->result(ToolResult::text("done"));
        test.expectTrue(!context->notifyExtension(tick, Json::object()), "modern completion revokes authority");
    }
    {
        std::vector<Json> first, second;
        const auto open = [&](std::vector<Json>& events, bool optIn = true) {
            auto channel = std::make_shared<detail::Channel>();
            channel->output = [&events](const Json& message) {
                events.push_back(message);
            };
            auto& registry = detail::Access::registry(server);
            const Json params{{"clientInfo", {{"name", "client"}, {"version", "1"}}},
                              {"protocolVersion", "2025-11-25"},
                              {"capabilities", optIn ? Json{{"experimental", {{clock, Json::object()}}}} : Json::object()}};
            registry.dispatch(
                {{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", params}},
                detail::ProtocolEra::Initialization20251125,
                [](const Json&, bool) {
                    return true;
                },
                utils::Timeval(30),
                {},
                channel,
                128,
                256);
            const auto count = senders.size();
            registry.notification(channel, "notifications/initialized", Json::object());
            registry.notification(channel, "notifications/initialized", Json::object());
            test.expectTrue(senders.size() == count + 1 && senders.back()("notifications/alarm", {{"n", 5}}) && events.size() == 1 &&
                                events[0]["params"]["n"] == 5,
                            "one sender before the first tool call");
            events.clear();
            detail::Access::registry(server).dispatch(
                {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", {{"name", "work"}}}},
                detail::ProtocolEra::Initialization20251125,
                [](const Json&, bool) {
                    return true;
                },
                utils::Timeval(30),
                {},
                channel);
            pending->result(ToolResult::text("ready"));
            return channel;
        };
        auto left = open(first);
        const auto retained = *context;
        auto right = open(second, false);
        test.expectTrue(!context->getClientExtension("lab/bell") && !context->notifyExtension(tick, Json::object()) &&
                            !context->notifyExtension("notifications/lab/bell/other", Json::object()),
                        "server-only does not imply peer settings, bilateral support or prefix ownership");
        test.expectTrue(context->notifyExtension("notifications/lab/bell", {{"n", 1}}) &&
                            context->notifyExtension("notifications/alarm", {{"n", 2}}) && second.size() == 2 &&
                            second.front()["method"] == "notifications/lab/bell" && first.empty(),
                        "two exact experimental methods for a single recipient");
        second.clear();
        test.expectTrue(retained.notifyExtension(tick, {{"n", 1}}) && first.size() == 1 && second.empty(),
                        "legacy delivery scoped to originating channel");
        grant = false;
        test.expectTrue(senders.size() == 2 && !senders.front()(tick, Json::object()) &&
                            !context->notifyExtension("notifications/alarm", Json::object()),
                        "live grants checked on both paths");
        grant = true;
        const auto copy = senders.back();
        test.expectTrue(!copy(tick, Json::object()) && copy("notifications/alarm", Json::object()) && second.size() == 1 &&
                            first.size() == 1,
                        "copied sender preserves opt-in and recipient");
        const auto writer = right->output;
        right->output = {};
        test.expectTrue(!copy("notifications/alarm", Json::object()), "writer detached");
        test.expectTrue(!context->notifyExtension("notifications/alarm", Json::object()), "detached server-only delivery refused");
        test.expectTrue(!context->notifyExtension(tick, Json::object()), "no detached delivery");
        right->output = writer;
        ++right->binding;
        detail::Access::registry(server).ready(right);
        test.expectTrue(!copy("notifications/alarm", Json::object()) && !context->notifyExtension("notifications/alarm", Json::object()) &&
                            senders.back()("notifications/alarm", Json::object()),
                        "replacement writer cannot revive a previous sender");
        test.expectTrue(!senders.back()("notifications/alarm", {{"data", std::string(256, 'x')}}), "channel output limit");
        context.reset();
        pending.reset();
        right.reset();
        test.expectTrue(!senders.back()("notifications/alarm", Json::object()), "sender does not keep writer alive");
        detail::Access::registry(server).endChannel(left);
        test.expectTrue(!senders.front()(tick, Json::object()), "terminated sender");
        test.expectTrue(!retained.notifyExtension(tick, Json::object()), "shutdown revokes retained authority");
    }
    for (const Json& token : Json::array({"token", 0, -9, INT64_MAX})) {
        messages.clear();
        auto state = dispatch(token, true);
        test.expectTrue(context->getProgressToken().has_value() && !context->getPrincipal(),
                        "context exposes token and anonymous identity");
        test.expectTrue(messages.size() == 2 && messages.front()["method"] == "notifications/progress" &&
                            messages.front()["params"]["progressToken"] == token &&
                            messages.front()["params"]["progressToken"].type() == token.type(),
                        "progress preserves JSON token type");
        test.expectTrue(messages.back()["result"]["content"][0]["text"] == "done", "completion follows progress");
        state->cancel();
        context->onCancel([&](CancelReason reason) {
            cancelled.push_back(reason);
        });
        test.expectTrue(cancelled.empty(), "successful completion never calls cancellation observers");
        test.expectTrue(pending->result(ToolResult::text("late")) == Completion::Inactive, "late completion rejected");
        pending->progress({2, 2, "late"});
        test.expectTrue(messages.size() == 2, "no late progress or duplicate completion");
    }

    for (const Json& token : Json::array({nullptr, 1.5, true, Json::object(), UINT64_MAX})) {
        messages.clear();
        dispatch(token);
        test.expectTrue(messages.size() == 1 && messages[0]["error"]["code"] == -32602, "non-token values rejected before handler");
    }

    for (CancelReason reason : {CancelReason::Client, CancelReason::Disconnected, CancelReason::Shutdown}) {
        messages.clear();
        auto state = dispatch("absent");
        test.expectTrue(!context->getProgressToken() && messages.empty(), "absent token sends no progress");
        const auto before = cancelled.size();
        state->cancel(reason);
        state->cancel(reason);
        test.expectTrue(!context->notifyExtension(tick, Json::object()), "cancel revokes authority");
        test.expectTrue(cancelled.size() == before + 1 && cancelled.back() == reason, "one cancellation despite repeated teardown");
        int delivered = 0;
        context->onCancel([&](CancelReason late) {
            ++delivered;
            test.expectTrue(late == reason, "late observer receives original reason");
        });
        test.expectEqual(0, delivered, "late observer waits for registration to return");
        tests::support::dispatchTick();
        test.expectEqual(1, delivered, "late observer runs once");
        context->onCancel([&](CancelReason) {
            ++delivered;
        });
        test.expectTrue(messages.size() == 1 && messages[0].is_null(), "transport cancellation has no protocol error frame");
        test.expectTrue(pending->error(ErrorCode::InternalError, "late") == Completion::Inactive, "late error rejected");
        std::weak_ptr<detail::Response> weak = state;
        pending.reset();
        context.reset();
        state.reset();
        tests::support::dispatchTick();
        test.expectEqual(1, delivered, "released request suppresses queued observer");
        test.expectTrue(weak.expired(), "timer and observers do not keep request state alive");
    }

    messages.clear();
    auto overdue = dispatch("overdue", true, 0);
    test.expectTrue(messages.size() == 1 && messages.back()["result"]["isError"] == true,
                    "overdue synchronous work cannot win before the timer callback");
    messages.clear();
    stopOnCancel = true;
    auto deadline = dispatch("deadline", false, 10);
    const int loopResult = core::SNodeC::start(utils::Timeval({1, 0}));
    test.expectEqual(0, loopResult, "deadline observer can stop the event loop");
    test.expectTrue(!cancelled.empty() && cancelled.back() == CancelReason::Deadline, "framework timer cancels without polling");
    test.expectTrue(messages.size() == 2 && messages.back()["result"]["isError"] == true, "deadline emits one tool error");
    test.expectTrue(pending->result(ToolResult::text("late")) == Completion::Inactive, "deadline prevents late success");

    int stoppingCalls = 0;
    context->onCancel([&](CancelReason) {
        ++stoppingCalls;
    });
    tests::support::dispatchTick();
    test.expectEqual(0, stoppingCalls, "stopping suppresses a late cancellation observer");
    return test.processResult();
}
