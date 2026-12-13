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
#include "mcp/server/Results.h"
#include "mcp/server/Server.h"
#include "mcp/server/detail/Server.h"
#include "tests/support/TestResult.h"

#include <cmath>
#include <map>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <initializer_list>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

using namespace mcp::server;

int main(int argc, char* argv[]) {
    const auto objectSchema = nlohmann::ordered_json::parse(R"json(
{
    "type": "object"
}
)json");
    core::SNodeC::init(argc, argv);
    tests::support::TestResult test;
    Server server("results", "test-version");
    ToolResult next = ToolResult::text("header bytes\n");
    server.tool({"value", {}, objectSchema}, [&next](const auto&, const auto& reply) {
        reply->result(next);
    });
    Json response;
    const auto call = [&](bool legacy) {
        Json params{{"name", "value"}};
        if (!legacy) {
            params["_meta"] = {{detail::versionKey, detail::protocolVersion2026}, {detail::capabilitiesKey, Json::object()}};
        }

        detail::Access::registry(server).dispatch({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", params}},
                                                  legacy ? detail::ProtocolEra::Initialization20251125
                                                         : detail::ProtocolEra::PerRequest20260728,
                                                  [&response](const Json& value, bool) {
                                                      response = value;
                                                      return true;
                                                  });
    };
    for (bool legacy : {false, true}) {
        call(legacy);
        test.expectTrue(response["result"]["content"][0]["text"] == "header bytes\n", "exact text bytes");
        test.expectTrue(!response["result"].contains("structuredContent"), "text has no structured content");
        for (const Json& value : Json::array({Json{{"text", "same bytes"}}, Json::array({1, "two"}), 42, "text", nullptr})) {
            next = ToolResult::json(value);
            call(legacy);
            test.expectTrue(response["result"]["content"][0]["text"] == value.dump(), "JSON text comes from same value");
            test.expectTrue(response["result"].contains("structuredContent") == (!legacy || value.is_object()),
                            "non-object JSON encoding follows protocol era");
            if (!legacy || value.is_object()) {
                test.expectTrue(response["result"]["structuredContent"] == value, "JSON wire type preserved");
            }
        }

        next = ToolResult::toolError("failure");
        call(legacy);
        test.expectTrue(response["result"]["isError"] == true && response["result"]["content"][0]["text"] == "failure",
                        "tool failure is not a JSON-RPC error");
        next = ToolResult::text("header bytes\n");
    }

    const Annotations annotations{{Role::User, Role::Assistant}, 0.5, "2026-11-21T00:00:00Z"};
    next = ToolResult::content({TextContent{"text", annotations},
                                ImageContent{"aW1hZ2U=", "image/png", {}},
                                AudioContent{"YXVkaW8=", "audio/wav", {}},
                                ResourceLink{"test://link", "link", "description", "text/plain", 4, {}},
                                EmbeddedResource{TextResource{"test://text", "text/plain", "resource"}, {}},
                                EmbeddedResource{BlobResource{"test://blob", "application/octet-stream", "AA=="}, {}}});
    call(false);
    const Json& blocks = response["result"]["content"];
    test.expectTrue(blocks.size() == 6 && blocks[0]["annotations"]["audience"] == Json::array({"user", "assistant"}) &&
                        blocks[0]["annotations"]["priority"] == 0.5 && blocks[0]["annotations"].contains("lastModified"),
                    "mixed content preserves annotations");
    test.expectTrue(blocks[1]["type"] == "image" && blocks[1]["data"] == "aW1hZ2U=" && blocks[2]["type"] == "audio" &&
                        blocks[3]["type"] == "resource_link" && blocks[3]["size"] == 4 && blocks[4]["resource"]["text"] == "resource" &&
                        blocks[5]["resource"]["blob"] == "AA==",
                    "all tool content kinds encoded");
    Server schema("schema", "test-version");
    schema.tool({"value", {}, objectSchema, nlohmann::ordered_json::parse(R"json(
{
    "type": "integer"
}
)json")},
                [](const auto&, const auto& reply) {
                    reply->result(ToolResult::json("wrong type"));
                });
    detail::Access::registry(schema).dispatch({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/call"}, {"params", {{"name", "value"}}}},
                                              detail::ProtocolEra::Initialization20251125,
                                              [&response](const Json& value, bool) {
                                                  response = value;
                                                  return true;
                                              });
    test.expectTrue(response["result"]["isError"] == true, "legacy validates canonical value before content-only encoding");
    const Json referenceSchema = nlohmann::ordered_json::parse(R"json(
{
    "type": "object",
    "$defs": {
        "word": {
            "type": "string",
            "pattern": "^\\p{Letter}+$"
        }
    },
    "properties": {
        "word": {
            "$ref": "#/$defs/word"
        }
    },
    "required": [
        "word"
    ],
    "unevaluatedProperties": false
}
)json");
    Server references("references", "test-version");
    Json output = {{"word", "π"}};
    mcp::Completion outcome = mcp::Completion::Inactive;
    int calls = 0;
    references.tool({"reference", {}, referenceSchema, std::optional<Json>(referenceSchema)},
                    [&output, &calls, &outcome](const auto&, const auto& reply) {
                        ++calls;
                        outcome = reply->result(ToolResult::json(output));
                    });
    for (bool legacy : {false, true}) {
        for (bool validInput : {true, false}) {
            for (bool validOutput : {true, false}) {
                output["word"] = validOutput ? "π" : "123";
                Json params{{"name", "reference"}, {"arguments", {{"word", validInput ? "π" : "123"}}}};
                if (!legacy) {
                    params["_meta"] = {{detail::versionKey, detail::protocolVersion2026}, {detail::capabilitiesKey, Json::object()}};
                }

                const int before = calls;
                detail::Access::registry(references)
                    .dispatch({{"jsonrpc", "2.0"}, {"id", 3}, {"method", "tools/call"}, {"params", params}},
                              legacy ? detail::ProtocolEra::Initialization20251125 : detail::ProtocolEra::PerRequest20260728,
                              [&response](const Json& value, bool) {
                                  response = value;
                                  return true;
                              });
                test.expectTrue(calls == before + (validInput ? 1 : 0), "reference validation runs before the handler in both eras");
                test.expectTrue(response.contains("result") && response["result"].value("isError", false) == !(validInput && validOutput),
                                "input and structured output validation report tool errors in both eras");
                if (validInput) {
                    test.expectTrue(outcome == (validOutput ? mcp::Completion::Accepted : mcp::Completion::Rejected),
                                    "a schema error is a terminal substitution, not acceptance of the original result");
                }
                if (validInput && validOutput) {
                    test.expectTrue(response["result"]["structuredContent"] == output, "validated structured output is preserved");
                }
            }
        }
    }

    for (const bool deferred : {false, true}) {
        Server refusing("refusal", "1");
        std::shared_ptr<ToolReply> waiting;
        int terminals = 0;
        refusing.tool({"consume", {}, objectSchema}, [&](const auto&, const auto& reply) {
            waiting = reply;
            if (!deferred) {
                outcome = reply->result(ToolResult::text("value"));
            }
        });
        detail::Access::registry(refusing).dispatch(
            {{"jsonrpc", "2.0"}, {"id", "long-id"}, {"method", "tools/call"}, {"params", {{"name", "consume"}}}},
            detail::ProtocolEra::Initialization20251125,
            [&](const Json& value, bool terminal) {
                test.expectTrue(terminal && value.at("id") == "long-id" && value.contains("result"), "complete terminal envelope");
                ++terminals;
                return false;
            });
        if (deferred) {
            outcome = waiting->result(ToolResult::text("value"));
        }
        test.expectTrue(outcome == mcp::Completion::Rejected && waiting->result(ToolResult::text("again")) == mcp::Completion::Inactive &&
                            terminals == 1,
                        "local refusal is terminal for immediate and deferred replies");
    }
    core::SNodeC::free();

    return test.processResult();
}
