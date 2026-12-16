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

#include "mcp/server/http/Router.h"

#include "Log.h"
#include "core/pipe/Pipe.h"
#include "core/pipe/PipeSink.h"
#include "core/pipe/PipeSource.h"
#include "core/pipe/Source.h"
#include "core/timer/Timer.h"
#include "express/middleware/JsonMiddleware.h"
#include "jsonrpc/JsonRpc.h"
#include "jsonrpc/messages/Id.h"
#include "mcp/Protocol.h"
#include "mcp/detail/Headers.h"
#include "mcp/detail/Utilities.h"
#include "mcp/server/Config.h"
#include "mcp/server/Mcp.h"
#include "mcp/server/Types.h"
#include "mcp/server/detail/Server.h"
#include "mcp/server/http/detail/Replay.h"
#include "web/http/http_utils.h"
#include "web/http/server/SocketContext.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <exception>
#include <nlohmann/json.hpp>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core {
    struct ShutdownContext;
}

namespace mcp::server::http {

    using namespace mcp::server::detail;
    using WireReply = Access::Response;
    using WireServer = Access::Registry;

    namespace {

        enum class StreamMode { Json, Sse };

        std::string quoted(const std::string& value) {
            std::string result = "\"";
            for (const char byte : value) {
                const auto c = static_cast<unsigned char>(byte);
                if (c < 32 || c > 126) {
                    throw std::invalid_argument("Authentication parameter is not header-safe");
                }

                if (c == '"' || c == '\\') {
                    result += '\\';
                }

                result += static_cast<char>(c);
            }

            result += '"';

            return result;
        }

        std::string metadataUrl(const ProtectedResource& resource) {
            static const std::regex shape(R"((https?://[^/?#@\s]+)(/[^?#\s]*)?)");
            std::smatch parts;
            if (!std::regex_match(resource.resource, parts, shape) || resource.authorizationServers.empty()) {
                throw std::invalid_argument("Protected resource requires an absolute canonical URI and authorization server");
            }

            for (const auto& issuer : resource.authorizationServers) {
                if (!issuer.starts_with("https://") || issuer.find_first_of("\r\n\"#") != std::string::npos) {
                    throw std::invalid_argument("Authorization server must be an HTTPS issuer URI");
                }
            }

            return parts[1].str() + "/.well-known/oauth-protected-resource" + parts[2].str();
        }

        std::string
        challenge(const ProtectedResource& resource, const std::optional<std::string>& scope, const std::string& base = "Bearer") {
            std::string result = base + (base == "Bearer" ? " " : ", ") + "resource_metadata=" + quoted(metadataUrl(resource));
            if (scope) {
                result += ", scope=" + quoted(*scope);
            }

            return result;
        }

        std::string lower(std::string value) {
            std::transform(value.begin(), value.end(), value.begin(), [](char c) {
                return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            });

            return value;
        }

        bool accepts(const std::string& header, const std::string& type) {
            const auto tokens = httputils::splitCommaSeparatedTokens(header);

            return std::any_of(tokens.begin(), tokens.end(), [&type](std::string token) {
                token = httputils::str_split(token, ';').first;

                return httputils::tokenEquals(httputils::str_trimm(token), type);
            });
        }

        bool headerMatches(const std::string& header, const Json& value, bool encoded) {
            const auto decoded = encoded ? mcp::detail::decodeHeader(header) : std::optional<std::string>(header);
            return decoded && value.is_string() && *decoded == value.get_ref<const std::string&>();
        }

        bool sendJson(const std::shared_ptr<express::Response>& response, const Json& value, std::size_t limit) {
            std::string bytes;
            const bool original = Mcp::serialize(value, limit, bytes);
            bool accepted = false;
            if (bytes.size() > limit) {
                response->status(500).end();
            } else {
                const auto* context = response->getSocketContext();
                const auto queued = context->getTotalQueued();
                response->status(original ? WireServer::httpStatus(value) : 500).type("application/json").send(bytes);
                accepted = original && context->getTotalQueued() - queued >= bytes.size();
            }
            return accepted;
        }

        void fail(const std::shared_ptr<express::Response>& response,
                  const Json& request,
                  ProtocolEra era,
                  int code,
                  const std::string& text,
                  std::size_t limit) {
            const Json id = request.is_object() ? request.value("id", Json()) : Json();
            WireReply(
                jsonrpc::messages::isValidId(id) ? id : Json(),
                era,
                CachePolicy::None,
                [response, limit](const Json& value, bool) {
                    return sendJson(response, value, limit);
                },
                utils::Timeval(30))
                .error(code, text);
        }

        constexpr auto sseFraming = sizeof("event: message\ndata: \n\n") - 1;

        struct Operation
            : core::pipe::Source
            , std::enable_shared_from_this<Operation> {
            Server& server;
            Config& config;
            Json request;
            std::optional<Principal> principal;
            std::shared_ptr<express::Response> response;
            std::shared_ptr<Operation> owner;
            std::shared_ptr<WireReply> reply;
            std::shared_ptr<Channel> channel;
            core::timer::Timer timer;
            std::unique_ptr<detail::Replay> replay;
            bool started = false;
            std::string queue;
            ProtocolEra era;
            StreamMode mode;
            bool paused = false;
            bool ended = false;
            bool closed = false;

            Operation(Server& server,
                      Config& config,
                      Json request,
                      std::shared_ptr<express::Response> response,
                      ProtocolEra era,
                      StreamMode mode,
                      std::optional<Principal> principal)
                : server(server)
                , config(config)
                , request(std::move(request))
                , principal(std::move(principal))
                , response(std::move(response))
                , era(era)
                , mode(mode) {
            }

            ~Operation() override;

            bool isOpen() override {
                return !closed;
            }

            void suspend() override {
                paused = true;
            }

            void resume() override {
                paused = false;
                pump();
            }

            void stop() override {
                auto keep = shared_from_this();
                if (!closed) {
                    closed = true;
                    timer.cancel();
                    if (!replay && reply && reply->task.expired()) {
                        reply->cancel(CancelReason::Disconnected);
                    }

                    if (!replay && request.is_null() && channel) {
                        channel->resources.clear();
                        channel->output = {};
                    }

                    queue.clear();
                    response.reset();
                    owner.reset();
                }
            }

            void abandon() {
                replay.reset();
                if (reply && reply->task.expired()) {
                    reply->cancel(CancelReason::Disconnected);
                }
                if (request.is_null() && channel) {
                    channel->resources.clear();
                    channel->output = {};
                }
            }

            bool reattach(const std::shared_ptr<express::Response>& target, const std::string& id) {
                bool accepted = false;
                if (closed && replay) {
                    const auto missed = replay->after(id);
                    if (missed && missed->size() <= config.getMaximumOutputBytes()) {
                        response = target;
                        queue = *missed;
                        closed = false;
                        paused = false;
                        owner = shared_from_this();
                        accepted = true;
                        target->status(200)
                            .set("Content-Type", "text/event-stream")
                            .set("Cache-Control", "no-cache")
                            .set("X-Accel-Buffering", "no");
                        if (!target->pipe(this)) {
                            stop();
                        }
                    }
                }
                return accepted;
            }

            bool feed(const Json& value, bool terminal) {
                const bool live = !closed && response->isConnected();
                bool accepted = false;
                if (live || replay) {
                    ended = terminal;
                    if (mode == StreamMode::Sse && !value.is_null()) {
                        const auto limit = config.getMaximumOutputBytes();
                        const auto budget = limit - sseFraming - (replay ? replay->nextId().size() + sizeof("id: \n") - 1 : 0);
                        std::string bytes;
                        const bool original = Mcp::serialize(value, budget, bytes);
                        if (bytes.size() > budget) {
                            if (live) {
                                error(EMSGSIZE);
                            }
                        } else {
                            const auto wire = replay ? replay->append(bytes) : "event: message\ndata: " + bytes + "\n\n";
                            if (live && wire.size() <= limit - std::min(queue.size(), limit)) {
                                queue += wire;
                                accepted = original;
                            } else {
                                accepted = original && replay && !replay->expired();
                                if (live) {
                                    snode::log::framework("mcp.server", snode::log::Boundary::Context).error()
                                        << "HTTP output limit exceeded";
                                    error(ENOBUFS);
                                }
                            }
                        }
                    } else if (mode == StreamMode::Json && terminal) {
                        accepted = !value.is_null() && sendJson(response, value, config.getMaximumOutputBytes());
                        stop();
                    }
                }
                return accepted;
            }

            void pump() {
                auto keep = shared_from_this();
                std::size_t chunks = 0;
                while (!closed && !paused && !queue.empty() && chunks < 4) {
                    const std::string chunk = queue.substr(0, 16384);
                    queue.erase(0, chunk.size());
                    static_cast<void>(send(chunk.data(), chunk.size()));
                    ++chunks;
                }

                if (!closed && ended && queue.empty()) {
                    eof();
                }
            }

            void shutdown() {
                if (!closed && (reply || request.is_null())) {
                    if (reply) {
                        reply->cancel(CancelReason::Shutdown);
                    } else {
                        ended = true;
                    }
                    if (mode == StreamMode::Sse) {
                        pump();
                    } else {
                        stop();
                    }
                }
            }

            void start() override {
                const std::weak_ptr<Operation> weak = shared_from_this();
                if (!started && request.is_null()) {
                    started = true;
                    channel->output = [weak](const Json& value) {
                        if (const auto current = weak.lock()) {
                            if (value.is_null()) {
                                current->ended = true;
                            } else {
                                current->feed(value, false);
                            }
                        }
                    };
                    queue = replay ? replay->append("") : ": connected\n\n";
                    ++channel->binding;
                    Access::registry(server).ready(channel);
                } else if (!started) {
                    started = true;
                    if (replay) {
                        queue = replay->append("");
                    }
                    reply = Access::registry(server).dispatch(
                        request,
                        era,
                        [weak](const Json& value, bool terminal) {
                            const auto current = weak.lock();
                            return current && current->feed(value, terminal);
                        },
                        config.getDeadline(),
                        principal,
                        channel,
                        config.getPageSize(),
                        mode == StreamMode::Sse || era == ProtocolEra::Initialization20251125
                            ? std::min(config.getMaximumMessageBytes(), config.getMaximumOutputBytes() - sseFraming)
                            : 0,
                        config.getMaximumMessageBytes());
                }
                if (mode == StreamMode::Sse) {
                    pump();
                    if (!closed) {
                        timer = core::timer::Timer::intervalTimer(
                            [weak] {
                                if (const auto current = weak.lock()) {
                                    current->pump();
                                }
                            },
                            utils::Timeval(0.005));
                    }
                } else if (!closed) {
                    response->getSocketContext()->setOnRequestAborted([weak] {
                        if (const auto current = weak.lock()) {
                            current->stop();
                        }
                    });
                }
            }
        };

        Operation::~Operation() = default;

        struct State : std::enable_shared_from_this<State> {
            Server& server;
            Config& config;
            core::pipe::Pipe lifecycle{"mcp.http"};
            core::pipe::PipeSink* reader = nullptr;
            core::pipe::PipeSource* writer = nullptr;
            std::vector<std::weak_ptr<Operation>> operations;
            bool stopping = false;
            RouterOptions options;

            struct Session {
                std::shared_ptr<Channel> channel;
                utils::Timeval touched;
            };

            std::map<std::string, Session> sessions;
            std::map<std::string, std::shared_ptr<Operation>> replayStreams;
            core::timer::Timer replayTimer;

            void retain(const std::shared_ptr<Operation>& operation) {
                cleanReplay();
                // Replay stores serialized events, which cannot be reauthorized after a grant changes.
                const bool protectedStream =
                    Access::registry(server).resourceAccess &&
                    (operation->request.is_null() || operation->request.value("method", Json()) == "resources/read");
                const bool extensionStream =
                    operation->request.is_null() && operation->channel && Access::registry(server).experimental(*operation->channel);
                if (!protectedStream && !extensionStream && options.replay.maximumEvents > 0 &&
                    operation->era == ProtocolEra::Initialization20251125 && operation->mode == StreamMode::Sse &&
                    replayStreams.size() < options.replay.maximumStreams) {
                    operation->replay = std::make_unique<detail::Replay>(options.replay);
                    replayStreams.emplace(operation->replay->streamId(), operation);
                }
            }

            void cleanReplay() {
                std::vector<std::shared_ptr<Operation>> expired;
                std::erase_if(replayStreams, [&expired](const auto& entry) {
                    const auto& operation = entry.second;
                    operation->replay->prune();
                    const bool remove =
                        operation->closed && (operation->replay->expired() || !operation->channel || !operation->channel->active);
                    if (remove) {
                        expired.push_back(operation);
                    }
                    return remove;
                });
                for (const auto& operation : expired) {
                    operation->abandon();
                }
            }

            void resumeReplay(const std::shared_ptr<express::Request>& req,
                              const std::shared_ptr<express::Response>& res,
                              const std::shared_ptr<Channel>& channel,
                              const std::optional<Principal>& principal) {
                cleanReplay();
                const std::string id = req->get("Last-Event-ID");
                const auto separator = id.find('.');
                const auto found = replayStreams.find(id.substr(0, separator));
                if (id.size() > 128 || separator == std::string::npos || found == replayStreams.end() ||
                    found->second->channel != channel || found->second->principal.has_value() != principal.has_value() ||
                    (principal && found->second->principal->subject != principal->subject)) {
                    res->status(410).end();
                } else if (!found->second->closed) {
                    res->status(409).end();
                } else if (!found->second->reattach(res, id)) {
                    res->status(410).end();
                }
            }

            State(Server& server, Config& config, RouterOptions options)
                : server(server)
                , config(config)
                , options(std::move(options)) {
            }

            void endSession(const std::shared_ptr<Channel>& channel) {
                if (channel->output) {
                    channel->output(nullptr);
                }

                Access::registry(server).endChannel(channel);
                for (const auto& weak : operations) {
                    if (const auto current = weak.lock(); current && current->channel == channel) {
                        current->shutdown();
                    }
                }
            }

            std::shared_ptr<Channel> findSession(const std::shared_ptr<express::Request>& req) {
                const auto now = utils::Timeval::currentTime();
                std::erase_if(sessions, [this, &now](const auto& item) {
                    if (item.second.channel->active && item.second.touched + utils::Timeval(1800) < now) {
                        endSession(item.second.channel);
                    }
                    return !item.second.channel->active;
                });
                std::shared_ptr<Channel> result;
                const auto found = sessions.find(req->get("Mcp-Session-Id"));
                if (found != sessions.end() && found->second.channel->credential == req->get("Authorization")) {
                    const auto& channel = found->second.channel;
                    req->getAttribute<Authorized>([&](const auto& auth) {
                        if (channel->principal.has_value() == auth.principal.has_value() &&
                            (!auth.principal || (channel->principal->subject == auth.principal->subject &&
                                                 channel->principal->claims == auth.principal->claims))) {
                            found->second.touched = now;
                            result = channel;
                        }
                    });
                    if (!result) {
                        endSession(channel);
                    }
                }

                return result;
            }

            std::shared_ptr<Channel> newSession(const std::shared_ptr<express::Request>& req,
                                                const std::shared_ptr<express::Response>& res) {
                static_cast<void>(findSession(req));
                std::shared_ptr<Channel> result;
                if (sessions.size() < 64) {
                    const std::string token = mcp::detail::randomToken();
                    result = std::make_shared<Channel>();
                    result->credential = req->get("Authorization");
                    result->resourceSubscriptions = options.legacySubscriptions == LegacySubscriptions::Enabled;
                    sessions.emplace(token, Session{result, utils::Timeval::currentTime()});
                    res->set("Mcp-Session-Id", token);
                }

                return result;
            }

            void legacy(const std::shared_ptr<express::Request>& req, const std::shared_ptr<express::Response>& res) {
                const auto channel = findSession(req);
                std::optional<Principal> principal;
                req->getAttribute<Authorized>([&principal](const auto& authorized) {
                    principal = authorized.principal;
                });
                if (!channel) {
                    res->status(req->get("Mcp-Session-Id").empty() ? 400 : 404).end();
                } else if (req->method == "GET" && !req->get("Last-Event-ID").empty()) {
                    if (!accepts(lower(req->get("Accept")), "text/event-stream")) {
                        res->status(406).end();
                    } else {
                        resumeReplay(req, res, channel, principal);
                    }
                } else if (req->method == "DELETE") {
                    endSession(channel);
                    res->status(204).end();
                } else if (!accepts(lower(req->get("Accept")), "text/event-stream")) {
                    res->status(406).end();
                } else if (channel->output || stopping) {
                    res->status(409).end();
                } else {
                    auto operation = std::make_shared<Operation>(
                        server, config, nullptr, res, ProtocolEra::Initialization20251125, StreamMode::Sse, principal);
                    operation->owner = operation;
                    operation->channel = channel;
                    retain(operation);
                    operations.push_back(operation);
                    res->status(200).set("Content-Type", "text/event-stream").set("Cache-Control", "no-cache");
                    if (!res->pipe(operation.get())) {
                        operation->stop();
                    }
                }
            }

            ~State() {
                replayTimer.cancel();
                for (const auto& [id, operation] : replayStreams) {
                    static_cast<void>(id);
                    operation->abandon();
                }
                if (reader) {
                    reader->close();
                }

                if (writer) {
                    writer->close();
                }
            }

            void shutdown() {
                if (!stopping) {
                    stopping = true;
                    replayTimer.cancel();
                    for (const auto& [id, session] : sessions) {
                        static_cast<void>(id);
                        Access::registry(server).endChannel(session.channel);
                    }
                    sessions.clear();
                    for (const auto& weak : operations) {
                        if (const auto operation = weak.lock()) {
                            operation->shutdown();
                        }
                    }

                    replayStreams.clear();
                    if (reader) {
                        reader->close();
                    }

                    if (writer) {
                        writer->close();
                    }
                }
            }

            void observe() {
                const std::weak_ptr<State> weak = shared_from_this();
                replayTimer = core::timer::Timer::intervalTimer(
                    [weak] {
                        if (const auto state = weak.lock()) {
                            state->cleanReplay();
                        }
                    },
                    utils::Timeval(1));
                reader = lifecycle.releaseReadAsSink(1, utils::Timeval(0));
                writer = lifecycle.releaseWriteAsSource(1, utils::Timeval(0));
                if (!reader || !writer) {
                    throw std::runtime_error("MCP HTTP lifecycle registration failed");
                }

                reader->setOnClosed([weak] {
                    if (const auto state = weak.lock()) {
                        state->reader = nullptr;
                    }
                });
                writer->setOnClosed([weak] {
                    if (const auto state = weak.lock()) {
                        state->writer = nullptr;
                    }
                });
                reader->setOnShutdown([weak](const core::ShutdownContext&) {
                    if (const auto state = weak.lock()) {
                        state->shutdown();
                    }
                });
                writer->setOnShutdown([weak](const core::ShutdownContext&) {
                    if (const auto state = weak.lock()) {
                        state->shutdown();
                    }
                });
            }
        };

    } // namespace

    Router::Router(Server& server, Config& config, Authorize authorize, RouterOptions options)
        : protectedResource(options.protectedResource) {
        if (options.replay.maximumEvents > 4096 || options.replay.maximumBytes < 1024 || options.replay.maximumBytes > 16777216 ||
            options.replay.retentionMs == 0 || options.replay.retentionMs > 300000 || options.replay.maximumStreams == 0 ||
            options.replay.maximumStreams > 1024) {
            throw std::invalid_argument("Invalid SSE replay limits");
        }
        if (protectedResource) {
            static_cast<void>(metadataUrl(*protectedResource));
        }

        auto state = std::make_shared<State>(server, config, std::move(options));
        state->observe();
        Access::registry(server).attach();
        use("/", [state, authorize](const auto& req, const auto& res, auto& next) {
            const std::string origin = req->get("Origin");
            const auto& allowed = state->config.getAllowedOrigins();
            std::string contentType = httputils::str_split(lower(req->get("Content-Type")), ';').first;
            httputils::str_trimm(contentType);
            static const std::regex originShape(R"(https?://([A-Za-z0-9.-]+|\[[0-9A-Fa-f:]+\])(:[0-9]{1,5})?)");
            if (req->headers.contains("Origin") && (origin.size() > 256 || !std::regex_match(origin, originShape) ||
                                                    std::find(allowed.begin(), allowed.end(), origin) == allowed.end())) {
                res->status(403).end();
            } else {
                std::optional<Authorization> authorization;
                try {
                    authorization = authorize ? authorize(req) : Authorized{};
                    if (const auto* denied = std::get_if<Unauthorized>(&*authorization);
                        denied && ((!state->options.protectedResource && denied->wwwAuthenticate.empty()) ||
                                   !std::all_of(denied->wwwAuthenticate.begin(), denied->wwwAuthenticate.end(), [](unsigned char c) {
                                       return c >= 32 && c <= 126;
                                   }))) {
                        throw std::invalid_argument("Invalid authentication challenge");
                    }

                    if (const auto* denied = std::get_if<Unauthorized>(&*authorization); denied && denied->scope) {
                        static_cast<void>(quoted(*denied->scope));
                    }

                    if (const auto* denied = std::get_if<InsufficientScope>(&*authorization)) {
                        static_cast<void>(quoted(denied->scope));
                    }
                } catch (...) {
                    authorization.reset();
                    snode::log::framework("mcp.server", snode::log::Boundary::Application).error() << "HTTP authorization callback failed";
                    res->status(500).end();
                }
                if (authorization) {
                    if (const auto* denied = std::get_if<Unauthorized>(&*authorization)) {
                        // Only the matching credential can invalidate its former session.
                        if (!req->get("Authorization").empty() && !req->get("Mcp-Session-Id").empty()) {
                            static_cast<void>(state->findSession(req));
                        }
                        std::string header = denied->wwwAuthenticate;
                        if (state->options.protectedResource) {
                            header = challenge(
                                *state->options.protectedResource, denied->scope, header.starts_with("Bearer") ? header : "Bearer");
                        }

                        res->status(401).set("WWW-Authenticate", header).end();
                    } else if (const auto* denied = std::get_if<InsufficientScope>(&*authorization)) {
                        std::string header = "Bearer error=\"insufficient_scope\", scope=" + quoted(denied->scope);
                        if (state->options.protectedResource) {
                            header += ", resource_metadata=" + quoted(metadataUrl(*state->options.protectedResource));
                        }

                        res->status(403).set("WWW-Authenticate", header).end();
                    } else if (std::holds_alternative<Forbidden>(*authorization)) {
                        res->status(403).end();
                    } else if (req->method != "POST") {
                        req->template setAttribute<Authorized>(std::get<Authorized>(*authorization));
                        if ((state->options.legacySubscriptions == LegacySubscriptions::Enabled || !req->get("Last-Event-ID").empty()) &&
                            req->get("MCP-Protocol-Version") == protocolVersion2025 && (req->method == "GET" || req->method == "DELETE")) {
                            state->legacy(req, res);
                        } else {
                            res->status(405).set("Allow", "POST").end();
                        }
                    } else if (contentType != "application/json") {
                        res->status(415).end();
                    } else if (req->body.size() > state->config.getMaximumMessageBytes()) {
                        res->status(413).end();
                    } else {
                        req->template setAttribute<Authorized>(std::get<Authorized>(*authorization));
                        next();
                    }
                }
            }
        });
        use("/", express::middleware::JsonMiddleware());
        post("/", [state](const auto& req, const auto& res) {
            const ProtocolEra headerEra = req->get("MCP-Protocol-Version") == protocolVersion2025 ? ProtocolEra::Initialization20251125
                                                                                                  : ProtocolEra::PerRequest20260728;
            const auto limit = state->config.getMaximumOutputBytes();
            if (!req->template hasAttribute<Json>()) {
                fail(res, nullptr, headerEra, -32700, "Parse error", limit);
            } else {
                Json request;
                req->template getAttribute<Json>([&request](const Json& body) {
                    request = body;
                });
                if (jsonrpc::JsonRpc::isResponse(request)) {
                    const auto channel = state->findSession(req);
                    const bool accepted = headerEra == ProtocolEra::Initialization20251125 && channel && channel->respond(request);
                    if (accepted) {
                        res->status(202).end();
                    } else {
                        fail(res, request, headerEra, -32600, "Invalid Request", limit);
                    }
                } else if (!Mcp::validRequest(request)) {
                    fail(res, request, headerEra, -32600, "Invalid Request", limit);
                } else {
                    const Json params = request.value("params", Json::object());
                    const Json meta = params.value("_meta", Json::object());
                    const bool modernMeta = meta.is_object() && (meta.contains(versionKey) || meta.contains(capabilitiesKey));
                    const Json& method = request["method"];
                    const ProtocolEra era = !modernMeta && (headerEra == ProtocolEra::Initialization20251125 ||
                                                            (req->get("MCP-Protocol-Version").empty() && method == "initialize"))
                                                ? ProtocolEra::Initialization20251125
                                                : ProtocolEra::PerRequest20260728;
                    const std::string accept = lower(req->get("Accept"));
                    const Json version = meta.is_object() ? meta.value(versionKey, Json()) : Json();
                    const bool taskMethod = method == "tasks/get" || method == "tasks/update" || method == "tasks/cancel";
                    const bool needsName = method == "tools/call" || method == "prompts/get" || method == "resources/read" || taskMethod;
                    const Json name = params.value(method == "resources/read" ? "uri" : taskMethod ? "taskId" : "name", Json());
                    bool customHeadersMatch = true;
                    if (era == ProtocolEra::PerRequest20260728 && method == "tools/call" && name.is_string()) {
                        const Json schema = Access::registry(state->server).toolInputSchema(name.get<std::string>());
                        if (const auto annotations = mcp::detail::headerParameters(schema); annotations && schema.is_object()) {
                            try {
                                const auto expected =
                                    mcp::detail::parameterHeaders(*annotations, params.value("arguments", Json::object()));
                                for (const auto& [path, suffix] : *annotations) {
                                    static_cast<void>(path);
                                    const std::string field = "Mcp-Param-" + suffix;
                                    const auto found = expected.find(field);
                                    customHeadersMatch =
                                        customHeadersMatch && (found == expected.end() ? !req->headers.contains(field)
                                                                                       : mcp::detail::decodeHeader(req->get(field)) ==
                                                                                             mcp::detail::decodeHeader(found->second));
                                }
                            } catch (const std::exception&) {
                                customHeadersMatch = false;
                            }
                        }
                    }
                    const bool notification = !request.contains("id");
                    if (!accepts(accept, "application/json") || !accepts(accept, "text/event-stream")) {
                        res->status(406).end();
                    } else if (era == ProtocolEra::PerRequest20260728 && !notification &&
                               (!customHeadersMatch || req->get("MCP-Protocol-Version").empty() ||
                                (version.is_string() && !headerMatches(req->get("MCP-Protocol-Version"), version, false)) ||
                                !headerMatches(req->get("Mcp-Method"), method, false) ||
                                (needsName && !headerMatches(req->get("Mcp-Name"), name, true)))) {
                        fail(res, request, ProtocolEra::PerRequest20260728, -32020, "Header mismatch", limit);
                    } else if (notification) {
                        if (era == ProtocolEra::Initialization20251125 && method == "notifications/cancelled") {
                            const auto channel = state->findSession(req);
                            for (const auto& weak : state->operations) {
                                if (const auto current = weak.lock(); current && channel && current->channel == channel && current->reply &&
                                                                      current->reply->id == params.value("requestId", Json())) {
                                    current->reply->cancel();
                                }
                            }
                        }

                        if (era == ProtocolEra::Initialization20251125) {
                            if (const auto channel = state->findSession(req)) {
                                Access::registry(state->server).notification(channel, method.get_ref<const std::string&>(), params);
                            }
                        }
                        res->status(202).end();
                    } else {
                        std::erase_if(state->operations, [](const auto& weak) {
                            return weak.expired();
                        });
                        const auto activeOperations =
                            std::count_if(state->operations.begin(), state->operations.end(), [](const auto& weak) {
                                const auto operation = weak.lock();
                                return operation && !operation->closed;
                            });
                        if (state->stopping || activeOperations >= 64) {
                            res->status(429).end();
                        } else {
                            const auto channel = era == ProtocolEra::Initialization20251125 ? state->findSession(req) : nullptr;
                            const bool elicit = channel && needsName &&
                                                (channel->capabilities.contains("elicitation") ||
                                                 channel->capabilities.contains("sampling") || channel->capabilities.contains("roots"));
                            const StreamMode mode =
                                elicit || (era == ProtocolEra::PerRequest20260728 &&
                                           (method == "subscriptions/listen" || (method == "tools/call" && req->httpMinor >= 1)))
                                    ? StreamMode::Sse
                                    : StreamMode::Json;
                            std::optional<Principal> principal;
                            req->template getAttribute<Authorized>([&principal](const Authorized& authorization) {
                                principal = authorization.principal;
                            });
                            auto operation =
                                std::make_shared<Operation>(state->server, state->config, request, res, era, mode, std::move(principal));
                            if (era == ProtocolEra::Initialization20251125) {
                                operation->channel = method == "initialize" && params.contains("capabilities") &&
                                                             params.contains("clientInfo") && params.contains("protocolVersion")
                                                         ? state->newSession(req, res)
                                                         : channel;
                            }

                            state->retain(operation);
                            operation->owner = operation;
                            state->operations.push_back(operation);
                            if (mode == StreamMode::Sse) {
                                res->status(200)
                                    .set("Content-Type", "text/event-stream")
                                    .set("Cache-Control", "no-cache")
                                    .set("X-Accel-Buffering", "no");
                                if (!res->pipe(operation.get())) {
                                    operation->stop();
                                }
                            } else {
                                operation->start();
                            }
                        }
                    }
                }
            }
        });
    }

    const Router& Router::mountMetadata(const express::Router& root) const {
        if (protectedResource) {
            const auto& resource = *protectedResource;
            const std::string url = metadataUrl(resource);
            const auto start = url.find('/', url.find("://") + 3);
            const std::string path = url.substr(start);
            Json metadata{{"resource", resource.resource},
                          {"authorization_servers", resource.authorizationServers},
                          {"bearer_methods_supported", {"header"}}};
            if (!resource.scopesSupported.empty()) {
                metadata["scopes_supported"] = resource.scopesSupported;
            }

            if (resource.resourceName) {
                metadata["resource_name"] = *resource.resourceName;
            }

            if (resource.documentation) {
                metadata["resource_documentation"] = *resource.documentation;
            }

            const auto respond = [metadata](const auto&, const auto& response) {
                response->json(metadata);
            };
            root.get(path, respond);
            if (path != "/.well-known/oauth-protected-resource") {
                root.get("/.well-known/oauth-protected-resource", respond);
            }
        }

        return *this;
    }

} // namespace mcp::server::http
