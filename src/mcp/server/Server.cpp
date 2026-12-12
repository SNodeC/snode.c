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

#include "mcp/server/Server.h"

#include "Log.h"
#include "core/EventReceiver.h"
#include "core/timer/Timer.h"
#include "jsonrpc/messages/Id.h"
#include "jsonrpc/messages/Notification.h"
#include "jsonrpc/messages/Request.h"
#include "jsonrpc/messages/Result.h"
#include "mcp/Protocol.h"
#include "mcp/Schema.h"
#include "mcp/Types.h"
#include "mcp/detail/ClientInputs.h"
#include "mcp/detail/Headers.h"
#include "mcp/detail/Serialization.h"
#include "mcp/detail/Tasks.h"
#include "mcp/server/Mcp.h"
#include "mcp/server/Reply.h"
#include "mcp/server/Request.h"
#include "mcp/server/Results.h"
#include "mcp/server/Types.h"
#include "mcp/server/detail/Server.h"
#include "mcp/server/detail/UriTemplate.h"
#include "utils/base64.h"

#include <cmath>
#include <compare>
#include <cstddef>
#include <exception>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

// IWYU pragma: no_include <nlohmann/detail/iterators/iter_impl.hpp>
// IWYU pragma: no_include <nlohmann/detail/iterators/iteration_proxy.hpp>
// IWYU pragma: no_include <nlohmann/detail/json_ref.hpp>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace mcp::server {

    using namespace detail;
    using mcp::detail::display;
    using mcp::detail::encode;
    using mcp::detail::metadata;

    namespace {
        void registrationMetadata(Json& value, const Json& meta, RegistrationKind kind, const std::string& identifier) {
            try {
                metadata(value, meta);
            } catch (const std::invalid_argument& error) {
                throw RegistrationError(kind, identifier, "_meta", error.what());
            }
        }

        Json registrationAnnotations(const Annotations& annotations, RegistrationKind kind, const std::string& identifier) {
            Json value;
            try {
                value = encode(annotations);
            } catch (const std::invalid_argument& error) {
                throw RegistrationError(kind, identifier, "annotations", error.what());
            }

            return value;
        }

    } // namespace

    namespace {

        class InputValidationError final : public std::invalid_argument {
        public:
            using std::invalid_argument::invalid_argument;
            ~InputValidationError() final;
        };

        InputValidationError::~InputValidationError() = default;

    } // namespace

    detail::Response::Response(Json id, ProtocolEra era, CachePolicy cachePolicy, Output output, const utils::Timeval& timeout)
        : cachePolicy(cachePolicy) {
        this->id = jsonrpc::messages::isValidId(id) ? std::move(id) : Json();
        this->era = era;
        this->output = std::move(output);
        deadline = utils::Timeval::currentTime() + timeout;
    }

    detail::Response::~Response() {
        timer.cancel();
    }

    std::shared_ptr<const void> detail::Response::session() const {
        return channel.lock();
    }

    void detail::Response::sendTaskMessage(const Json& message) {
        if (message.value("method", "") == "notifications/tasks/status") {
            if (const auto current = channel.lock(); current && current->active && current->output) {
                current->output(message);
            }
        } else if (protocol) {
            protocol->sendTaskMessage(message);
        }
    }

    void detail::Response::armDeadline() {
        auto previous = std::move(timer);
        previous.cancel();
        timer = core::timer::Timer::singleshotTimer(
            [weak = weak_from_this()] {
                if (const auto current = weak.lock(); current && !current->done && !current->subscription) {
                    if (utils::Timeval::currentTime() < current->deadline) {
                        current->armDeadline();
                    } else {
                        current->cancel(CancelReason::Deadline);
                    }
                }
            },
            std::max(utils::Timeval(), deadline - utils::Timeval::currentTime()));
    }

    void detail::Response::restoreWorkDeadline() {
        if (remainingWork) {
            deadline = utils::Timeval::currentTime() + *remainingWork;
            remainingWork.reset();
            armDeadline();
        }
    }

    void detail::Response::expire() {
        if (!done && utils::Timeval::currentTime() >= deadline && !subscription) {
            cancel(CancelReason::Deadline);
        }
    }

    Completion detail::Response::result(Json value) {
        Completion completion = Completion::Inactive;
        const auto keep = weak_from_this().lock();
        if (!cancellation) {
            expire();
        }

        if (!done) {
            std::string validationError;
            if (value.value("resultType", Json()) != "input_required" && !outputSchema.is_null() &&
                value.value("isError", Json()) != true &&
                (!value.contains("structuredContent") ||
                 !Access::Registry::validate(outputSchema, value["structuredContent"], validationError))) {
                value = {{"isError", true}, {"content", {{{"type", "text"}, {"text", "Tool output failed its registered schema"}}}}};
            }

            if (era == ProtocolEra::Initialization20251125 && value.contains("structuredContent") &&
                !value["structuredContent"].is_object()) {
                value.erase("structuredContent");
            }

            if (era == ProtocolEra::PerRequest20260728) {
                if (!value.contains("resultType")) {
                    value["resultType"] = "complete";
                }
                if (cachePolicy == CachePolicy::Private && value["resultType"] == "complete") {
                    if (!value.contains("ttlMs")) {
                        value["ttlMs"] = 0;
                        value["cacheScope"] = "private";
                    }
                }
            }

            if (era == ProtocolEra::PerRequest20260728 && !serverInfo.is_null()) {
                value["_meta"]["io.modelcontextprotocol/serverInfo"] = serverInfo;
            }

            if (const auto current = channel.lock()) {
                current->forget(*this);
            }

            done = true;
            completion = Completion::Accepted;
            if (task.expired()) {
                timer.cancel();
            }
            clientProgress.clear();
            observers.clear();
            output(jsonrpc::messages::Result{id, std::move(value)}.toJson(), true);
        }

        return completion;
    }

    Completion detail::Response::inputRequired(ClientInputRequired input) {
        return inputRequired(std::move(input), std::nullopt);
    }

    Completion detail::Response::inputRequired(ClientInputRequired input, std::optional<std::chrono::milliseconds> legacyInputTimeout) {
        Json requests = Json::object();
        for (const auto& [key, request] : input.requests) {
            requests[key] = mcp::detail::encodeInput(request);
        }
        return requestsRequired(std::move(requests), std::move(input.requestState), legacyInputTimeout);
    }

    Completion detail::Response::requestsRequired(Json requests, std::optional<std::string> state) {
        return requestsRequired(std::move(requests), std::move(state), std::nullopt);
    }

    Completion detail::Response::requestsRequired(Json requests,
                                                  std::optional<std::string> state,
                                                  std::optional<std::chrono::milliseconds> legacyInputTimeout) {
        Completion completion = Completion::Inactive;
        const auto keep = weak_from_this().lock();
        expire();
        if (!done) {
            if (legacyInputTimeout &&
                (*legacyInputTimeout <= std::chrono::milliseconds::zero() || *legacyInputTimeout > std::chrono::hours(24))) {
                completion = error(-32603, "Client input timeout must be between 1 and 86400000 milliseconds");
            } else if (!requests.is_object() || requests.size() > 16 || (requests.empty() && !state) || (state && state->size() > 16384)) {
                completion = error(-32603, "Invalid continuation size or missing input/state");
            } else {
                Json value{{"resultType", "input_required"}};
                Json missing = Json::object();
                bool valid = true;
                for (const auto& [key, request] : requests.items()) {
                    valid = valid && !key.empty() && key.size() <= 256;
                    const Json encoded = request;
                    const std::string method = request.value("method", "");
                    const Json params = request.value("params", Json::object());
                    if (method == "sampling/createMessage" || method == "elicitation/create" || method == "roots/list") {
                        missing.merge_patch(mcp::detail::missingInputCapabilities(encoded, clientCapabilities));
                        if (params.contains("task")) {
                            const std::string category = method == "sampling/createMessage" ? "sampling" : "elicitation";
                            const std::string operation = category == "sampling" ? "createMessage" : "create";
                            const Json tasks = clientCapabilities.value("tasks", Json::object()).value("requests", Json::object());
                            valid =
                                valid && era == ProtocolEra::Initialization20251125 && method != "roots/list" && params["task"].is_object();
                            if (!tasks.contains(category) || !tasks[category].contains(operation)) {
                                missing["tasks"]["requests"][category][operation] = Json::object();
                            }
                        }
                    } else {
                        valid = valid && era == ProtocolEra::Initialization20251125 &&
                                (method == "ping" || method == "tasks/get" || method == "tasks/list" || method == "tasks/result" ||
                                 method == "tasks/cancel");
                        if (method.starts_with("tasks/")) {
                            const Json support = clientCapabilities.value("tasks", Json());
                            if (!support.is_object()) {
                                missing["tasks"] = Json::object();
                            } else if (method == "tasks/list" && !support.value("list", Json()).is_object()) {
                                missing["tasks"]["list"] = Json::object();
                            } else if (method == "tasks/cancel" && !support.value("cancel", Json()).is_object()) {
                                missing["tasks"]["cancel"] = Json::object();
                            }
                        }
                    }
                    value["inputRequests"][key] = encoded;
                }

                if (!missing.empty()) {
                    if (era == ProtocolEra::Initialization20251125 && toolRequest) {
                        completion =
                            result({{"isError", true},
                                    {"content", {{{"type", "text"}, {"text", "Client does not support the requested input capability"}}}}});
                    } else {
                        completion = error(era == ProtocolEra::PerRequest20260728 ? -32021 : -32602,
                                           "Missing required client capability",
                                           {{"requiredCapabilities", std::move(missing)}});
                    }
                } else if (!valid) {
                    completion = error(-32603, "Malformed client input request");
                } else {
                    if (state && era == ProtocolEra::PerRequest20260728) {
                        value["requestState"] = std::move(*state);
                    }

                    if (const auto record = task.lock(); record && era == ProtocolEra::PerRequest20260728) {
                        if (const auto store = record->store.lock()) {
                            store->input(record, value);
                            completion = Completion::Accepted;
                        }
                    } else if (era == ProtocolEra::PerRequest20260728) {
                        completion = result(std::move(value));
                    } else if (const auto current = channel.lock(); current && current->active && resume && !requests.empty()) {
                        const bool waiting = std::any_of(current->inputs.begin(), current->inputs.end(), [this](const auto& item) {
                            const auto owner = item.second.response.lock();
                            return owner.get() == this;
                        });
                        if (waiting || current->inputs.size() + requests.size() > 1024 ||
                            current->nextInput > UINT64_MAX - requests.size()) {
                            completion = error(-32603, "Client input already pending or capacity exceeded");
                        } else {
                            if (const auto record = task.lock()) {
                                if (const auto store = record->store.lock()) {
                                    store->input(record, value);
                                }
                            } else if (legacyInputTimeout) {
                                const auto now = utils::Timeval::currentTime();
                                remainingWork = std::max(utils::Timeval(), deadline - now);
                                const utils::Timeval requestedWait(std::chrono::duration<double>(*legacyInputTimeout).count());
                                deadline = now + std::max(*remainingWork, requestedWait);
                                armDeadline();
                            }
                            clientRequests = value["inputRequests"];
                            inputResponses.clear();
                            clientInputResponses.clear();
                            requestState = std::move(state);
                            std::vector<Json> messages;
                            for (auto& [key, request] : value["inputRequests"].items()) {
                                const Json requestId = "snodec.elicitation." + std::to_string(++current->nextInput);
                                if (const auto record = task.lock();
                                    record && !request.at("method").get_ref<const std::string&>().starts_with("tasks/")) {
                                    request["params"]["_meta"]["io.modelcontextprotocol/related-task"] = {
                                        {"taskId", record->state["taskId"]}};
                                }
                                if (request["method"] == "elicitation/create" && request["params"].value("mode", "form") == "url") {
                                    request["params"]["elicitationId"] = requestId;
                                }

                                if (auto progress = clientProgress.find(key); progress != clientProgress.end()) {
                                    progress->second.token = requestId;
                                    progress->second.latest.reset();
                                    request["params"]["_meta"]["progressToken"] = requestId;
                                }
                                clientRequests[key] = request;
                                current->inputs.emplace(requestId.dump(), Channel::Input{keep, key});
                                messages.push_back(jsonrpc::messages::Request{
                                    requestId, request["method"].get<std::string>(), std::optional<Json>(std::move(request["params"]))}
                                                       .toJson());
                            }

                            completion = Completion::Accepted;
                            for (const auto& message : messages) {
                                if (!done) {
                                    output(message, false);
                                }
                            }
                        }
                    } else {
                        completion = error(-32602, "Legacy client input requires a live initialized channel and input requests");
                    }
                }
            }
        }

        return completion;
    }

    Completion detail::Response::error(int code, const std::string& message, Json data) {
        Completion completion = Completion::Inactive;
        const auto keep = weak_from_this().lock();
        if (!cancellation) {
            expire();
        }

        if (!done) {
            Json response = Mcp::errorResponse(id, era, code, message, std::move(data));

            if (const auto current = channel.lock()) {
                current->forget(*this);
            }

            done = true;
            completion = Completion::Accepted;
            if (task.expired()) {
                timer.cancel();
            }
            clientProgress.clear();
            observers.clear();
            output(response, true);
        }

        return completion;
    }

    void detail::Response::notify(const std::string& method, Json params) {
        if (!done) {
            if (subscription) {
                params["_meta"][subscriptionKey] = id;
            }
            if (const auto record = task.lock(); record && era == ProtocolEra::Initialization20251125) {
                params["_meta"]["io.modelcontextprotocol/related-task"] = {{"taskId", record->state["taskId"]}};
            }

            output(jsonrpc::messages::Notification{method, std::optional<Json>(std::move(params))}.toJson(), false);
        }
    }

    void detail::Response::listen(Json filter) {
        subscription = true;
        notifications = std::move(filter);
        notify("notifications/subscriptions/acknowledged", {{"notifications", notifications}});
    }

    static void deliverCancellation(const RequestContext::OnCancel& callback, CancelReason reason) {
        try {
            callback(reason);
        } catch (...) {
            snode::log::framework("mcp.server", snode::log::Boundary::Application).error() << "cancel observer failed";
        }
    }

    void detail::Response::observe(RequestContext::OnCancel callback) {
        if (callback) {
            if (cancellation) {
                core::EventReceiver::atNextTick(weak_from_this(), [callback = std::move(callback), reason = *cancellation] {
                    deliverCancellation(callback, reason);
                });
            } else if (!done) {
                observers.push_back(std::move(callback));
            }
        }
    }

    void detail::Response::cancel(CancelReason reason) {
        const auto keep = weak_from_this().lock();
        if (!done) {
            cancellation = reason;
            auto callbacks = std::move(observers);
            if (reason == CancelReason::Deadline) {
                const char* message = remainingWork ? "Client input timed out" : "Request deadline exceeded";
                if (toolRequest) {
                    result({{"isError", true}, {"content", {{{"type", "text"}, {"text", message}}}}});
                } else {
                    error(-32603, message);
                }
            } else if (reason == CancelReason::Shutdown && subscription && closure == SubscriptionClosure::Complete) {
                result({{"_meta", {{subscriptionKey, id}}}});
            } else {
                if (reason == CancelReason::Shutdown && subscription) {
                    notify("notifications/cancelled", {{"requestId", id}, {"reason", "subscription closed"}});
                }

                if (const auto current = channel.lock()) {
                    current->forget(*this);
                }

                done = true;
                clientProgress.clear();
                if (task.expired()) {
                    timer.cancel();
                }
                output(nullptr, true);
            }

            for (auto& callback : callbacks) {
                deliverCancellation(callback, reason);
            }
        }
    }

    bool Server::Impl::checkSchema(const Json& schema, std::string& error) {
        return Schema::check(schema, error);
    }

    bool Server::Impl::validate(const Json& schema, const Json& value, std::string& error) {
        return Schema::validate(schema, value, error);
    }

    Json Server::Impl::toolInputSchema(const std::string& name) const {
        const auto found = entries.find(std::to_string(static_cast<int>(Kind::Tool)) + ":" + name);
        return found == entries.end() ? Json() : found->second.description.at("inputSchema");
    }

    void Server::Impl::add(RegistrationKind kind, Json description, Handler handler) {
        const std::string keyName = kind == Kind::Resource ? "uri" : kind == Kind::ResourceTemplate ? "uriTemplate" : "name";
        const std::string identifier = description.value(keyName, std::string());
        const std::string key = std::to_string(static_cast<int>(kind)) + ":" + identifier;
        const auto reject = [&](const std::string& field, const std::string& reason) {
            return RegistrationError(kind, identifier, field, reason);
        };
        if (identifier.empty() || description.value("name", std::string()).empty()) {
            throw reject(identifier.empty() ? keyName : "name", "must not be empty");
        } else if (!std::visit(
                       [](const auto& callback) {
                           return static_cast<bool>(callback);
                       },
                       handler)) {
            throw reject("handler", "must be callable");
        } else if (entries.size() >= 128 || entries.contains(key)) {
            throw reject(keyName, entries.contains(key) ? "duplicate registration" : "128-registration limit exceeded");
        }

        if (kind == Kind::Tool) {
            std::string error;
            if (description.contains("annotations") && !description["annotations"].is_object()) {
                throw reject("annotations", "must be an object");
            }

            const Json& input = description["inputSchema"];
            if (!input.is_object() || input.value("type", Json()) != "object" || !checkSchema(input, error)) {
                throw reject("inputSchema", error.empty() ? "supported object schema required" : error);
            }

            if (!mcp::detail::headerParameters(input)) {
                throw reject("inputSchema", "invalid x-mcp-header annotation");
            }
            if (description.contains("outputSchema") && !checkSchema(description["outputSchema"], error)) {
                throw reject("outputSchema", error.empty() ? "supported schema required" : error);
            }
        } else if (kind == Kind::Prompt) {
            std::set<std::string> names;
            for (const auto& argument : description["arguments"]) {
                const std::string name = argument["name"];
                if (name.empty() || !names.insert(name).second) {
                    throw reject("arguments.name", "must be nonempty and unique");
                }
            }
        }

        std::optional<UriTemplate> matcher;
        if (kind == Kind::ResourceTemplate) {
            try {
                matcher.emplace(identifier);
                std::set<std::string> seen;
                const auto& names = matcher->getVariables();
                for (const auto& variable : std::get<std::shared_ptr<ResourceTemplate>>(handler)->getDefinition().variables) {
                    if (!seen.insert(variable.name).second || std::find(names.begin(), names.end(), variable.name) == names.end()) {
                        throw std::invalid_argument("completer variable must be unique and present in template");
                    }
                }
            } catch (const std::invalid_argument& error) {
                throw reject("uriTemplate", error.what());
            }
        }

        entries.emplace(key, Entry{kind, std::move(description), std::move(handler), std::move(matcher)});
        if (kind == Kind::ResourceTemplate) {
            templates.push_back(key);
        }
        changed(kind);
    }

    Server::Impl::~Impl() {
        changeTimer.cancel();
        tasks->shutdown();
    }

    void Server::Impl::attach() {
        attached = true;
    }

    bool Server::Impl::remove(RegistrationKind kind, const std::string& identifier) {
        const std::string key = std::to_string(static_cast<int>(kind)) + ":" + identifier;
        const bool removed = entries.erase(key) != 0;
        if (removed) {
            std::erase(templates, key);
            changed(kind);
        }
        return removed;
    }

    Server* Server::extension(Extension contract, Json settings) {
        if (impl->attached) {
            throw std::logic_error("Extensions must be declared before transport attachment");
        }
        if (!settings.is_object()) {
            throw std::invalid_argument("Invalid extension settings");
        }
        static_cast<void>(settings.dump());
        auto& declarations = *impl->extensions;
        mcp::detail::addExtension(declarations.contracts, std::move(contract));
        const auto& declared = declarations.contracts.back();
        declarations.capabilities[mcp::detail::extensionField(declared.era)][declared.identifier] = std::move(settings);
        return this;
    }

    Server* Server::onNotificationChannel(NotificationReady ready) {
        if (impl->attached) {
            throw std::logic_error("Notification callback must be configured before transport attachment");
        }
        impl->onReady = std::move(ready);
        return this;
    }

    Server* Server::setExtensionAccess(ExtensionAccess access) {
        if (impl->attached) {
            throw std::logic_error("Extension access must be configured before transport attachment");
        }
        impl->extensions->access = std::move(access);
        return this;
    }

    Server* Server::setResourceAccess(ResourceAccess access) {
        if (impl->attached) {
            throw std::logic_error("Resource access must be configured before transport attachment");
        }
        impl->resourceAccess = std::move(access);
        return this;
    }

    bool Server::Impl::allowed(const std::optional<Principal>& principal, const std::string& uri) const {
        bool authorized = !resourceAccess;
        if (resourceAccess) {
            try {
                authorized = resourceAccess(principal, uri);
            } catch (...) {
                snode::log::framework("mcp.server", snode::log::Boundary::Application).error() << "Resource access check failed";
            }
        }
        return authorized;
    }

    Server* Server::setTasksPerRequestor(std::size_t maximum) {
        if (maximum == 0 || maximum > 128) {
            throw std::invalid_argument("Tasks per requestor must be in 1..128");
        }
        impl->tasks->perRequestor = maximum;
        return this;
    }

    Server* Server::setMaximumTaskTtlMs(std::uint64_t milliseconds) {
        if (milliseconds == 0 || milliseconds > 86400000) {
            throw std::invalid_argument("Maximum task TTL must be in 1..86400000 milliseconds");
        }
        impl->tasks->maximumTtlMs = milliseconds;
        return this;
    }

    bool Server::remove(RegistrationKind kind, const std::string& identifier) {
        return impl->remove(kind, identifier);
    }

    void Server::Impl::changed(RegistrationKind kind) {
        ++revision;
        if (attached && !(resourceAccess && (kind == Kind::Resource || kind == Kind::ResourceTemplate))) {
            const bool schedule = changes.empty();
            changes.insert(kind == Kind::ResourceTemplate ? Kind::Resource : kind);
            if (schedule) {
                changeTimer = core::timer::Timer::singleshotTimer(
                    [this] {
                        flushChanges();
                    },
                    utils::Timeval(0));
            }
        }
    }

    void Server::Impl::flushChanges() {
        // Detach the running receiver before callbacks can schedule the next turn.
        const auto running = std::move(changeTimer);
        const auto pending = std::exchange(changes, {});
        // Snapshot membership across callbacks without extending any recipient's lifetime.
        const auto streams = subscriptions;
        const auto clients = channels;
        for (const auto kind : pending) {
            const std::string category = kind == Kind::Tool ? "tools" : kind == Kind::Prompt ? "prompts" : "resources";
            const std::string filter = category + "ListChanged";
            const std::string method = "notifications/" + category + "/list_changed";
            for (const auto& weak : streams) {
                if (const auto stream = weak.lock(); stream && !stream->done && stream->notifications.value(filter, false)) {
                    stream->notify(method, Json::object());
                }
            }
            for (const auto& weak : clients) {
                if (const auto client = weak.lock(); client && client->active && client->output) {
                    client->output(jsonrpc::messages::Notification{method}.toJson());
                }
            }
        }
    }

    Json Server::Impl::capabilities() const {
        Json result{{"logging", Json::object()},
                    {"tools", {{"listChanged", true}}},
                    {"resources", {{"listChanged", !resourceAccess}}},
                    {"prompts", {{"listChanged", true}}}};
        for (const auto& [key, entry] : entries) {
            static_cast<void>(key);
            if (entry.kind == Kind::Prompt) {
                for (const auto& argument : std::get<std::shared_ptr<Prompt>>(entry.handler)->getDefinition().arguments) {
                    if (argument.complete) {
                        result["completions"] = Json::object();
                    }
                }
            } else if (entry.kind == Kind::ResourceTemplate) {
                for (const auto& variable : std::get<std::shared_ptr<ResourceTemplate>>(entry.handler)->getDefinition().variables) {
                    if (variable.complete) {
                        result["completions"] = Json::object();
                    }
                }
            }
        }

        return result;
    }

    const Server::Impl::Entry* Server::Impl::resolveResource(const std::string& uri, std::map<std::string, std::string>& variables) const {
        const Entry* result = nullptr;
        const auto exact = entries.find(std::to_string(static_cast<int>(Kind::Resource)) + ":" + uri);
        if (exact != entries.end()) {
            result = &exact->second;
        } else {
            for (auto candidate = templates.begin(); candidate != templates.end() && result == nullptr; ++candidate) {
                const auto& entry = entries.at(*candidate);
                if (auto matched = entry.matcher->match(uri)) {
                    result = &entry;
                    variables = std::move(*matched);
                }
            }
        }

        return result;
    }

    std::shared_ptr<detail::Access::Response> Server::Impl::dispatchRequest(const jsonrpc::messages::Request& request,
                                                                            ProtocolEra era,
                                                                            detail::Access::Response::Output output,
                                                                            const utils::Timeval& timeout,
                                                                            std::optional<Principal> principal,
                                                                            std::shared_ptr<detail::Channel> channel,
                                                                            Mcp* protocol,
                                                                            std::size_t pageSize,
                                                                            std::size_t notificationLimit) const {
        const Json& id = request.id;
        const std::string& method = request.method;
        auto reply = std::make_shared<detail::Access::Response>(
            id,
            era,
            method == "server/discover" || method.ends_with("/list") || method == "resources/read" ? CachePolicy::Private
                                                                                                   : CachePolicy::None,
            std::move(output),
            timeout);
        reply->protocol = protocol;
        reply->extensions = extensions;
        reply->notificationLimit = notificationLimit;
        reply->toolRequest = method == "tools/call";
        reply->serverInfo = serverInfo;
        reply->closure = channel && era == ProtocolEra::PerRequest20260728 ? SubscriptionClosure::Cancel : SubscriptionClosure::Complete;
        reply->principal = std::move(principal);
        reply->channel = channel;
        reply->binding = channel ? channel->binding : 0;
        if (era == ProtocolEra::Initialization20251125 || method != "subscriptions/listen") {
            reply->armDeadline();
        }

        try {
            const Json params = request.params.value_or(Json::object());
            const Json meta = params.value("_meta", Json::object());
            const Json version = meta.is_object() ? meta.value(versionKey, Json()) : Json();
            reply->clientCapabilities = era == ProtocolEra::Initialization20251125 && channel ? channel->capabilities
                                        : meta.is_object()                                    ? meta.value(capabilitiesKey, Json::object())
                                                                                              : Json::object();
            const Json logLevel = meta.is_object() ? meta.value("io.modelcontextprotocol/logLevel", Json()) : Json();
            const auto threshold = logLevel.is_string() ? parseLoggingLevel(logLevel.get<std::string>()) : std::nullopt;
            if (era == ProtocolEra::PerRequest20260728 && threshold) {
                reply->logging.emplace();
                reply->logging->threshold = *threshold;
            }
            const Json retry = params.value("inputResponses", Json::object());
            bool validRetry =
                retry.is_object() && retry.size() <= 16 &&
                (era == ProtocolEra::PerRequest20260728 || (!params.contains("inputResponses") && !params.contains("requestState"))) &&
                (!params.contains("requestState") ||
                 (params["requestState"].is_string() && params["requestState"].get_ref<const std::string&>().size() <= 16384));
            for (auto input = retry.begin(); input != retry.end() && validRetry; ++input) {
                validRetry = reply->acceptInput(input.key(), input.value());
            }

            if (validRetry && params.contains("requestState")) {
                reply->requestState = params["requestState"].get<std::string>();
            }

            const Json client = params.value("clientInfo", Json());
            const Json token = meta.is_object() ? meta.value("progressToken", Json()) : Json();
            const bool validToken = !meta.is_object() || !meta.contains("progressToken") || mcp::detail::validProgressToken(token);
            if (token.is_string()) {
                reply->progressToken = token.get<std::string>();
            } else if (validToken && !token.is_null()) {
                reply->progressToken = token.get<std::int64_t>();
            }

            if (era == ProtocolEra::PerRequest20260728 &&
                (!meta.is_object() || !version.is_string() || !meta.contains(capabilitiesKey) || !meta[capabilitiesKey].is_object())) {
                reply->error(-32602, "Missing or malformed per-request metadata");
            } else if (era == ProtocolEra::PerRequest20260728 && meta.contains("io.modelcontextprotocol/logLevel") && !threshold) {
                reply->error(-32602, "Invalid request logging level");
            } else if (!validRetry) {
                reply->error(-32602, "Malformed retry input or state");
            } else if (!validToken) {
                reply->error(-32602, "Progress token must be a string or signed integer");
            } else if (era == ProtocolEra::PerRequest20260728 && version != protocolVersion2026) {
                reply->error(-32022,
                             "Unsupported protocol version",
                             {{"supported", {protocolVersion2026, protocolVersion2025}}, {"requested", version}});

            } else if (era == ProtocolEra::Initialization20251125 && method == "initialize" &&
                       (!params.value("protocolVersion", Json()).is_string() || !params.value("capabilities", Json()).is_object() ||
                        !client.is_object() || !client.value("name", Json()).is_string() || !client.value("version", Json()).is_string())) {
                reply->error(-32602, "Malformed initialize parameters");
            } else if ((era == ProtocolEra::PerRequest20260728 && method == "server/discover") ||
                       (era == ProtocolEra::Initialization20251125 && method == "initialize")) {
                if (era == ProtocolEra::Initialization20251125 && channel) {
                    std::erase_if(channels, [](const auto& weak) {
                        return weak.expired();
                    });
                    if (std::none_of(channels.begin(), channels.end(), [&channel](const auto& weak) {
                            return weak.lock() == channel;
                        })) {
                        if (channels.size() >= 1024) {
                            throw std::runtime_error("Notification channel capacity exceeded");
                        }
                        channels.push_back(channel);
                    }
                    channel->principal = reply->principal;
                    channel->capabilities = params["capabilities"];
                    channel->initialized = false;
                    channel->extensions = extensions;
                    channel->notificationLimit = notificationLimit;
                    ++channel->binding;
                }

                Json advertised = capabilities();
                const auto field = mcp::detail::extensionField(era);
                if (extensions->capabilities.contains(field)) {
                    advertised[field] = extensions->capabilities.at(field);
                }
                if (advertised.contains("resources") &&
                    (era == ProtocolEra::PerRequest20260728 || (channel && channel->resourceSubscriptions))) {
                    advertised["resources"]["subscribe"] = true;
                }

                if (era == ProtocolEra::Initialization20251125 && channel) {
                    advertised["logging"] = Json::object();
                }
                if (era == ProtocolEra::Initialization20251125 && channel) {
                    advertised["tasks"] = {{"list", Json::object()}, {"cancel", Json::object()}};
                    for (const auto& [key, entry] : entries) {
                        static_cast<void>(key);
                        if (entry.kind == Kind::Tool && entry.description.contains("execution")) {
                            advertised["tasks"]["requests"]["tools"]["call"] = Json::object();
                        }
                    }
                } else if (era == ProtocolEra::PerRequest20260728) {
                    advertised["extensions"]["io.modelcontextprotocol/tasks"] = Json::object();
                }
                Json value{{"capabilities", std::move(advertised)}};
                if (era == ProtocolEra::Initialization20251125) {
                    value["protocolVersion"] = protocolVersion2025;
                    value["serverInfo"] = serverInfo;
                } else {
                    value["supportedVersions"] = {protocolVersion2026, protocolVersion2025};
                    value["_meta"]["io.modelcontextprotocol/serverInfo"] = serverInfo;
                }

                if (!instructions.empty()) {
                    value["instructions"] = instructions;
                }

                reply->result(std::move(value));
            } else if (era == ProtocolEra::Initialization20251125 && method == "logging/setLevel") {
                const auto name = params.value("level", Json());
                const auto level = name.is_string() ? parseLoggingLevel(name.get<std::string>()) : std::nullopt;
                if (!level) {
                    reply->error(-32602, "Invalid logging level");
                } else if (!channel || !channel->active) {
                    reply->error(-32601, "Transport has no legacy notification channel");
                } else {
                    channel->logging.threshold = *level;
                    reply->result(Json::object());
                }
            } else if (era == ProtocolEra::Initialization20251125 && method == "ping") {
                reply->result(Json::object());
            } else if (era == ProtocolEra::PerRequest20260728 && method == "subscriptions/listen") {
                if (params.contains("notifications") && !params["notifications"].is_object()) {
                    reply->error(-32602, "Invalid subscription filter");
                } else {
                    const Json filter = params.value("notifications", Json::object());
                    const Json uris = filter.value("resourceSubscriptions", Json::array());
                    const Json taskIds = filter.value("taskIds", Json::array());
                    bool valid = uris.is_array() && uris.size() <= 128 && taskIds.is_array() && taskIds.size() <= 128;
                    for (const auto& id : taskIds) {
                        valid = valid && id.is_string() && id.get_ref<const std::string&>().size() <= 128;
                    }
                    for (const auto& uri : uris) {
                        valid = valid && uri.is_string() && uri.get_ref<const std::string&>().size() <= 16384;
                    }

                    for (const std::string name : {"toolsListChanged", "promptsListChanged", "resourcesListChanged"}) {
                        valid = valid && (!filter.contains(name) || filter[name].is_boolean());
                    }

                    std::erase_if(subscriptions, [](const auto& weak) {
                        const auto current = weak.lock();
                        return !current || current->done;
                    });
                    if (filter.contains("taskIds") && !detail::Tasks::negotiated(reply->clientCapabilities)) {
                        reply->error(-32021,
                                     "Missing required client capability",
                                     {{"requiredCapabilities", {{"extensions", {{"io.modelcontextprotocol/tasks", Json::object()}}}}}});
                    } else if (!valid) {
                        reply->error(-32602, "Malformed resource subscription filter or 128-entry limit exceeded");
                    } else if (subscriptions.size() >= 1024) {
                        reply->error(-32603, "Subscription capacity exceeded");
                    } else {
                        subscriptions.push_back(reply);
                        Json honored = Json::object();
                        for (const std::string name : {"toolsListChanged", "promptsListChanged", "resourcesListChanged"}) {
                            if (filter.value(name, false) && !(resourceAccess && name == "resourcesListChanged")) {
                                honored[name] = true;
                            }
                        }
                        for (const auto& uri : uris) {
                            std::map<std::string, std::string> variables;
                            const auto& name = uri.get_ref<const std::string&>();
                            if (!resourceAccess || (allowed(reply->principal, name) && resolveResource(name, variables))) {
                                honored["resourceSubscriptions"].push_back(uri);
                            }
                        }
                        if (!taskIds.empty()) {
                            honored["taskIds"] = taskIds;
                        }

                        reply->listen(std::move(honored));
                    }
                }
            } else if (era == ProtocolEra::Initialization20251125 &&
                       (method == "resources/subscribe" || method == "resources/unsubscribe")) {
                const auto uri = params.value("uri", Json());
                std::map<std::string, std::string> variables;
                if (!channel || !channel->active || !channel->resourceSubscriptions) {
                    reply->error(-32601, "Transport has no legacy notification channel");
                } else if (!uri.is_string() || uri.get_ref<const std::string&>().size() > 16384) {
                    reply->error(-32602, "Invalid resource subscription URI");
                } else if (method == "resources/unsubscribe") {
                    channel->resources.erase(uri.get<std::string>());
                    reply->result(Json::object());
                } else if (!allowed(reply->principal, uri.get<std::string>()) || !resolveResource(uri.get<std::string>(), variables)) {
                    reply->error(-32002, "Unknown resource subscription URI");
                } else if (channel->resources.size() >= 128 && !channel->resources.contains(uri.get<std::string>())) {
                    reply->error(-32602, "128-resource subscription limit exceeded");
                } else {
                    std::erase_if(channels, [](const auto& weak) {
                        return weak.expired();
                    });
                    const bool registered = std::any_of(channels.begin(), channels.end(), [&channel](const auto& weak) {
                        return weak.lock() == channel;
                    });
                    if (!registered && channels.size() >= 1024) {
                        reply->error(-32603, "Subscription capacity exceeded");
                    } else {
                        if (!registered) {
                            channels.push_back(channel);
                        }

                        channel->resources.insert(uri.get<std::string>());
                        reply->result(Json::object());
                    }
                }
            } else if (tasks->dispatch(method, params, reply, pageSize)) {
                // The task store owns task lifecycle and result retention.
            } else if (method == "completion/complete") {
                const auto now = utils::Timeval::currentTime();
                if (completionReset < now) {
                    completionReset = now + utils::Timeval(1);
                    completionCount = 0;
                }

                if (!capabilities().contains("completions")) {
                    reply->error(-32601, "Completion capability not supported");
                } else if (++completionCount > 128) {
                    reply->error(-32000, "Completion rate limit exceeded");
                } else {
                    const Json reference = params.value("ref", Json());
                    const Json argument = params.value("argument", Json());
                    const Json context = params.value("context", Json::object());
                    const Json arguments = context.is_object() ? context.value("arguments", Json::object()) : Json();
                    if (!reference.is_object() || !argument.is_object() || !argument.value("name", Json()).is_string() ||
                        !argument.value("value", Json()).is_string() || !arguments.is_object() ||
                        !std::all_of(arguments.begin(), arguments.end(), [](const Json& item) {
                            return item.is_string();
                        })) {
                        reply->error(-32602, "Malformed completion parameters");
                    } else {
                        CompletionHandler complete;
                        bool found = false;
                        const auto referenceType = reference.value("type", Json());
                        const auto identifier = reference.value(referenceType == "ref/prompt" ? "name" : "uri", Json());
                        if (identifier.is_string() && (referenceType == "ref/prompt" || referenceType == "ref/resource")) {
                            const auto kind = referenceType == "ref/prompt" ? Kind::Prompt : Kind::ResourceTemplate;
                            auto entry = entries.find(std::to_string(static_cast<int>(kind)) + ":" + identifier.get<std::string>());
                            if (entry == entries.end() && kind == Kind::ResourceTemplate) {
                                std::map<std::string, std::string> variables;
                                const auto* matched = resolveResource(identifier.get<std::string>(), variables);
                                if (matched && matched->kind == Kind::ResourceTemplate) {
                                    entry = entries.find(std::to_string(static_cast<int>(kind)) + ":" +
                                                         matched->description["uriTemplate"].get<std::string>());
                                }
                            }
                            if (entry != entries.end() &&
                                (kind != Kind::ResourceTemplate ||
                                 (allowed(reply->principal, identifier.get<std::string>()) &&
                                  allowed(reply->principal, entry->second.description["uriTemplate"].get<std::string>())))) {
                                found = true;
                                if (kind == Kind::Prompt) {
                                    for (const auto& candidate :
                                         std::get<std::shared_ptr<Prompt>>(entry->second.handler)->getDefinition().arguments) {
                                        if (candidate.name == argument["name"].get<std::string>()) {
                                            complete = candidate.complete;
                                        }
                                    }
                                } else {
                                    for (const auto& candidate :
                                         std::get<std::shared_ptr<ResourceTemplate>>(entry->second.handler)->getDefinition().variables) {
                                        if (candidate.name == argument["name"].get<std::string>()) {
                                            complete = candidate.complete;
                                        }
                                    }
                                }
                            }
                        }

                        if (!found) {
                            reply->error(-32602, "Unknown completion reference");
                        } else if (complete) {
                            complete(CompletionRequest{Access::context(reply),
                                                       argument["name"],
                                                       argument["value"],
                                                       arguments.get<std::map<std::string, std::string>>()},
                                     Access::wrap<CompletionResult>(reply));
                        } else {
                            Access::wrap<CompletionResult>(reply)->result(CompletionResult{});
                        }
                    }
                }
            } else if (method == "resources/templates/list") {
                Json list = Json::array();
                for (const auto& [key, entry] : entries) {
                    static_cast<void>(key);
                    if (entry.kind == Kind::ResourceTemplate &&
                        allowed(reply->principal, entry.description["uriTemplate"].get_ref<const std::string&>())) {
                        list.push_back(entry.description);
                    }
                }
                reply->result(paginate(method, params, list, "resourceTemplates", pageSize));
            } else if (method == "tools/list" || method == "resources/list" || method == "prompts/list") {
                const Kind kind = method == "tools/list" ? Kind::Tool : method == "resources/list" ? Kind::Resource : Kind::Prompt;
                Json list = Json::array();
                for (const auto& [key, entry] : entries) {
                    static_cast<void>(key);
                    if (entry.kind == kind &&
                        (kind != Kind::Resource || allowed(reply->principal, entry.description["uri"].get_ref<const std::string&>()))) {
                        Json description = entry.description;
                        if (era == ProtocolEra::PerRequest20260728) {
                            description.erase("execution");
                        }
                        if (era == ProtocolEra::Initialization20251125 && kind == Kind::Tool && description.contains("outputSchema") &&
                            (!description["outputSchema"].is_object() || description["outputSchema"].value("type", Json()) != "object")) {
                            description.erase("outputSchema");
                        }

                        list.push_back(std::move(description));
                    }
                }

                reply->result(paginate(method, params, list, method.substr(0, method.find('/')), pageSize));
            } else if (method == "tools/call" || method == "resources/read" || method == "prompts/get") {
                const Kind kind = method == "tools/call" ? Kind::Tool : method == "resources/read" ? Kind::Resource : Kind::Prompt;
                const std::string argument = kind == Kind::Resource ? "uri" : "name";
                if (!params.contains(argument) || !params[argument].is_string()) {
                    reply->error(-32602, "Missing name or uri");
                } else {
                    const auto exact = entries.find(std::to_string(static_cast<int>(kind)) + ":" + params[argument].get<std::string>());
                    std::map<std::string, std::string> variables;
                    const Entry* entry = kind == Kind::Resource   ? (allowed(reply->principal, params["uri"].get_ref<const std::string&>())
                                                                         ? resolveResource(params["uri"].get<std::string>(), variables)
                                                                         : nullptr)
                                         : exact == entries.end() ? nullptr
                                                                  : &exact->second;
                    const Json arguments = params.value("arguments", Json::object());
                    std::string error;
                    if (entry == nullptr || !arguments.is_object() ||
                        (kind == Kind::Prompt && !std::all_of(arguments.begin(), arguments.end(), [](const Json& value) {
                             return value.is_string();
                         }))) {
                        reply->error(era == ProtocolEra::Initialization20251125 && kind == Kind::Resource && entry == nullptr ? -32002
                                                                                                                              : -32602,
                                     "Unknown registration or malformed arguments");
                    } else if (kind == Kind::Tool && !validate(entry->description["inputSchema"], arguments, error)) {
                        reply->result({{"isError", true}, {"content", {{{"type", "text"}, {"text", error}}}}});
                    } else {
                        if (kind == Kind::Prompt) {
                            for (const auto& argument : entry->description["arguments"]) {
                                if (argument.value("required", false) && !arguments.contains(argument["name"].get<std::string>())) {
                                    reply->error(-32602, "Missing required prompt argument: " + argument["name"].get<std::string>());
                                }
                            }
                        }

                        if (entry->description.contains("outputSchema")) {
                            reply->outputSchema = entry->description["outputSchema"];
                        }

                        const std::weak_ptr<Response> weak = reply;
                        reply->resume = [weak,
                                         kind,
                                         handler = entry->handler,
                                         arguments,
                                         uri = kind == Kind::Resource ? params["uri"].get<std::string>() : std::string(),
                                         variables] {
                            if (const auto current = weak.lock(); current && !current->done) {
                                try {
                                    if (kind == Kind::Tool) {
                                        std::get<std::shared_ptr<Tool>>(handler)->call(ToolCall{Access::context(current), arguments},
                                                                                       Access::wrap<ToolResult>(current));
                                    } else if (kind == Kind::Resource) {
                                        const ResourceRead input{Access::context(current), uri, variables};
                                        if (const auto* resource = std::get_if<std::shared_ptr<Resource>>(&handler)) {
                                            (*resource)->read(input, Access::wrap<ResourceResult>(current));
                                        } else {
                                            std::get<std::shared_ptr<ResourceTemplate>>(handler)->read(
                                                input, Access::wrap<ResourceResult>(current));
                                        }
                                    } else {
                                        std::get<std::shared_ptr<Prompt>>(handler)->get(
                                            PromptGet{Access::context(current), arguments.get<std::map<std::string, std::string>>()},
                                            Access::wrap<PromptResult>(current));
                                    }
                                } catch (const InputValidationError& error) {
                                    current->error(-32602, error.what());
                                } catch (...) {
                                    snode::log::framework("mcp.server", snode::log::Boundary::Application).error() << "handler failed";
                                    current->error(-32603, "Internal error");
                                }
                            }
                        };
                        if (kind == Kind::Tool) {
                            const auto support = std::get<std::shared_ptr<Tool>>(entry->handler)->getDefinition().taskSupport;
                            const std::weak_ptr<detail::Tasks> store = tasks;
                            reply->startTask = [weak, store, support, augmented = params.contains("task")](TaskOptions options) {
                                Completion accepted = Completion::Inactive;
                                if (const auto current = weak.lock()) {
                                    if (support == TaskSupport::Forbidden) {
                                        current->error(-32601, "Task execution forbidden for this tool");
                                    } else if (current->era == ProtocolEra::PerRequest20260728 || augmented) {
                                        if (const auto owner = store.lock()) {
                                            accepted = owner->begin(current, options);
                                        }
                                    }
                                }
                                return accepted;
                            };
                            if (era == ProtocolEra::Initialization20251125 &&
                                (params.contains("task") || support == TaskSupport::Required)) {
                                const auto metadata = params.value("task", Json());
                                const auto ttl = metadata.is_object() ? metadata.value("ttl", Json(std::uint64_t(60000))) : Json();
                                if (support == TaskSupport::Forbidden || !params.contains("task")) {
                                    reply->error(-32601, "Tool task augmentation is forbidden or required");
                                } else if (!metadata.is_object() || !ttl.is_number_integer() || ttl <= 0) {
                                    reply->error(-32602, "Invalid task metadata");
                                } else {
                                    reply->startTask(TaskOptions{ttl.get<std::uint64_t>(), 1000});
                                }
                            } else if (era == ProtocolEra::PerRequest20260728 && support == TaskSupport::Required) {
                                reply->startTask(TaskOptions{});
                            }
                        }
                        if (!reply->done) {
                            const auto invoke = reply->resume;
                            invoke();
                        }
                    }
                }
            } else {
                reply->error(-32601, "Method not found");
            }
        } catch (const InputValidationError& error) {
            reply->error(-32602, error.what());
        } catch (...) {
            snode::log::framework("mcp.server", snode::log::Boundary::Application).error() << "dispatch failed";
            reply->error(-32603, "Internal error");
        }
        reply->expire();

        return reply;
    }

    Json Server::Impl::paginate(
        const std::string& method, const Json& params, const Json& list, const std::string& field, std::size_t pageSize) const {
        std::size_t offset = 0;
        if (pageSize == 0 || pageSize > 128) {
            throw InputValidationError("Invalid page size");
        }
        if (params.contains("cursor")) {
            const auto& cursor = params["cursor"];
            if (!cursor.is_string() || cursor.get_ref<const std::string&>().size() > 1024) {
                throw InputValidationError("Invalid cursor");
            }
            const Json decoded = Json::parse(base64::base64_decode(cursor.get<std::string>()), nullptr, false);
            if (!decoded.is_array() || decoded.size() != 5 || decoded[0] != 1 || decoded[1] != revision || decoded[2] != method ||
                decoded[3] != pageSize || !decoded[4].is_number_unsigned() || decoded[4] == 0 || decoded[4] >= list.size() ||
                decoded[4].get<std::uint64_t>() % pageSize != 0) {
                throw InputValidationError("Invalid or expired cursor; restart listing");
            }
            offset = decoded[4].get<std::size_t>();
        }
        Json page = Json::array();
        const auto end = std::min(list.size(), offset + pageSize);
        for (auto index = offset; index < end; ++index) {
            page.push_back(list[index]);
        }
        Json result{{field, std::move(page)}};
        if (end < list.size()) {
            const std::string cursor = Json::array({1, revision, method, pageSize, end}).dump();
            result["nextCursor"] = base64::base64_encode(reinterpret_cast<const unsigned char*>(cursor.data()), cursor.size());
        }
        return result;
    }

    Json detail::LogStream::message(LogLevel level, Json data, const std::string& logger) {
        Json value;
        const auto now = utils::Timeval::currentTime();
        if (reset <= now) {
            reset = now + utils::Timeval(1);
            count = 0;
        }
        const std::string name = loggingLevelName(level);
        if (!name.empty() && level >= threshold && count < 128 && logger.size() <= 128 && !data.is_discarded() &&
            data.dump().size() <= 16384) {
            ++count;
            Json params{{"level", name}, {"data", std::move(data)}};
            if (!logger.empty()) {
                params["logger"] = logger;
            }
            value = jsonrpc::messages::Notification{"notifications/message", std::optional<Json>(std::move(params))}.toJson();
        }
        return value;
    }

    bool detail::Channel::log(LogLevel level, Json data, const std::string& logger) {
        bool accepted = false;
        if (active && output) {
            const auto message = logging.message(level, std::move(data), logger);
            if (!message.is_null()) {
                accepted = true;
                output(message);
            }
        }
        return accepted;
    }

    void Server::Impl::log(LogLevel level, const Json& data, const std::string& logger) {
        const auto clients = channels;
        for (const auto& weak : clients) {
            if (const auto client = weak.lock()) {
                client->log(level, data, logger);
            }
        }
    }

    Server* Server::log(LogLevel level, Json data, const std::string& logger) {
        impl->log(level, data, logger);
        return this;
    }

    bool Server::Impl::experimental(const detail::Channel& channel) const {
        return std::ranges::any_of(extensions->contracts, [&](const Extension& contract) {
            return contract.era == ProtocolEra::Initialization20251125 && mcp::detail::supports(contract, channel.capabilities);
        });
    }

    void Server::Impl::notification(const std::shared_ptr<Channel>& channel, const std::string& method, const Json& params) const {
        if (method == "notifications/initialized" && !channel->initialized && !channel->extensions.expired()) {
            channel->initialized = true;
            ready(channel);
        } else if (method == "notifications/progress") {
            channel->progress(params);
        } else if (method == "notifications/roots/list_changed") {
            channel->rootsChanged();
        }
    }

    void Server::Impl::ready(const std::shared_ptr<Channel>& channel) const {
        if (onReady && channel->initialized && channel->active && channel->output && experimental(*channel)) {
            const auto send = [weak = std::weak_ptr(channel), binding = channel->binding](const std::string& method, Json params) {
                const auto recipient = weak.lock();
                return recipient && recipient->notifyExtension(binding, method, std::move(params));
            };
            try {
                onReady(channel->principal, channel->capabilities, send);
            } catch (...) {
                snode::log::framework("mcp.server", snode::log::Boundary::Application).error() << "Notification callback failed";
            }
        }
    }

    const Json* RequestContext::getClientExtension(const std::string& identifier) const {
        const auto declarations = impl->extensions.lock();
        return declarations && mcp::detail::extensionSettings(impl->era, declarations->capabilities, identifier)
                   ? mcp::detail::extensionSettings(impl->era, impl->clientCapabilities, identifier)
                   : nullptr;
    }

    Json detail::Extensions::message(ProtocolEra era,
                                     const Json& client,
                                     const std::optional<Principal>& principal,
                                     std::size_t limit,
                                     const std::string& method,
                                     Json params) const {
        Json value;
        if (limit && params.is_object() && !params.contains("_meta") && mcp::detail::permits(contracts, era, client, method)) {
            try {
                if (!access || access(principal, method)) {
                    auto notification = jsonrpc::messages::Notification{method, std::optional<Json>(std::move(params))}.toJson();
                    if (notification.dump().size() <= limit) {
                        value = std::move(notification);
                    }
                }
            } catch (...) {
                // Invalid JSON and failed authorization checks cannot enter the transport.
            }
        }
        return value;
    }

    bool detail::Channel::notifyExtension(std::uint64_t writer, const std::string& method, Json params) const {
        bool submitted = false;
        if (const auto declarations = extensions.lock(); declarations && initialized && active && output && binding == writer) {
            const auto value = declarations->message(
                ProtocolEra::Initialization20251125, capabilities, principal, notificationLimit, method, std::move(params));
            if (!value.is_null() && active && output && binding == writer) {
                const auto send = output;
                send(value);
                submitted = active && output && binding == writer;
            }
        }
        return submitted;
    }

    bool RequestContext::notifyExtension(const std::string& method, Json params) const {
        const auto request = impl;
        request->expire();
        const auto channel = request->channel.lock();
        bool submitted = false;
        if (!request->cancellation && !request->subscription && request->task.expired()) {
            if (request->era == ProtocolEra::Initialization20251125) {
                submitted = channel && channel->notifyExtension(request->binding, method, std::move(params));
            } else if (const auto declarations = request->extensions.lock();
                       declarations && !request->done && (!channel || channel->active)) {
                const auto value = declarations->message(
                    request->era, request->clientCapabilities, request->principal, request->notificationLimit, method, std::move(params));
                if (!value.is_null() && !request->done && (!channel || channel->active)) {
                    request->output(value, false);
                    submitted = !request->cancellation && (!channel || channel->active);
                }
            }
        }
        return submitted;
    }

    bool RequestContext::log(LogLevel level, Json data, const std::string& logger) const {
        bool accepted = false;
        if (impl->era == ProtocolEra::Initialization20251125 && !impl->done) {
            if (const auto current = impl->channel.lock()) {
                accepted = current->log(level, std::move(data), logger);
            }
        } else if (impl->era == ProtocolEra::PerRequest20260728 && !impl->done && !impl->subscription && impl->task.expired() &&
                   impl->logging) {
            const auto message = impl->logging->message(level, std::move(data), logger);
            if (!message.is_null()) {
                accepted = true;
                impl->output(message, false);
            }
        }
        return accepted;
    }

    Server* Server::resourceUpdated(const std::string& uri) {
        impl->resourceUpdated(uri);

        return this;
    }

    void Server::Impl::resourceUpdated(const std::string& uri) {
        std::map<std::string, std::string> variables;
        if (!resourceAccess || resolveResource(uri, variables)) {
            const auto streams = subscriptions;
            const auto clients = channels;
            for (const auto& weak : streams) {
                if (const auto request = weak.lock(); request && !request->done) {
                    const auto filter = request->notifications.value("resourceSubscriptions", Json::array());
                    if (std::find(filter.begin(), filter.end(), Json(uri)) != filter.end() && allowed(request->principal, uri)) {
                        request->notify("notifications/resources/updated", {{"uri", uri}});
                    }
                }
            }
            for (const auto& weak : clients) {
                if (const auto client = weak.lock();
                    client && client->active && client->output && client->resources.contains(uri) && allowed(client->principal, uri)) {
                    client->output(
                        jsonrpc::messages::Notification{"notifications/resources/updated", std::optional<Json>(Json{{"uri", uri}})}
                            .toJson());
                }
            }
        }
    }

    int Server::Impl::httpStatus(const Json& message) {
        int status = 200;
        if (message.contains("error")) {
            const int code = message["error"]["code"].get<int>();
            status = code == -32000 ? 429 : code == -32601 ? 404 : code == -32603 ? 500 : 400;
        }

        return status;
    }

    template <class Result>
    Reply<Result>::Reply(std::shared_ptr<detail::Response> impl)
        : impl(std::move(impl)) {
    }

    template <class Result>
    Completion Reply<Result>::result(Result result) {
        Json value;
        if constexpr (std::is_same_v<Result, ToolResult>) {
            value = result.toJson();
        } else if constexpr (std::is_same_v<Result, ResourceResult>) {
            value["contents"] = Json::array();
            for (const auto& resource : result.contents) {
                value["contents"].push_back(encode(resource));
            }
        } else if constexpr (std::is_same_v<Result, CompletionResult>) {
            const auto count = result.values.size();
            if (count > 100) {
                result.values.resize(100);
                result.hasMore = true;
            }

            value = {{"completion", {{"values", std::move(result.values)}, {"hasMore", result.hasMore}}}};
            if (result.total) {
                value["completion"]["total"] = std::max(*result.total, count);
            }
        } else {
            value = {{"messages", Json::array()}};
            if (result.description) {
                value["description"] = *result.description;
            }

            for (const auto& message : result.messages) {
                value["messages"].push_back(
                    {{"role", message.role == Role::User ? "user" : "assistant"}, {"content", encode(message.content)}});
            }
        }

        if constexpr (!std::is_same_v<Result, ToolResult>) {
            metadata(value, result.meta);
        }

        if constexpr (std::is_same_v<Result, ResourceResult>) {
            if (result.cache && impl->era == ProtocolEra::PerRequest20260728) {
                value["ttlMs"] = result.cache->ttlMs;
                value["cacheScope"] = result.cache->scope == CacheScope::Public ? "public" : "private";
            }
        }

        return impl->result(std::move(value));
    }

    template <class Result>
    Completion Reply<Result>::inputRequired(InputRequired input)
        requires(!std::is_same_v<Result, CompletionResult>)
    {
        return inputRequired(std::move(input), std::nullopt);
    }

    template <class Result>
    Completion Reply<Result>::inputRequired(InputRequired input, std::optional<std::chrono::milliseconds> legacyInputTimeout)
        requires(!std::is_same_v<Result, CompletionResult>)
    {
        ClientInputRequired mixed{{}, std::move(input.requestState)};
        for (auto& [key, item] : input.requests) {
            std::visit(
                [&](auto& value) {
                    mixed.requests.emplace(key, std::move(value));
                },
                item);
        }
        return clientInputRequired(std::move(mixed), legacyInputTimeout);
    }

    template <class Result>
    Completion Reply<Result>::clientInputRequired(ClientInputRequired input)
        requires(!std::is_same_v<Result, CompletionResult>)
    {
        return clientInputRequired(std::move(input), std::nullopt);
    }

    template <class Result>
    Completion Reply<Result>::clientInputRequired(ClientInputRequired input, std::optional<std::chrono::milliseconds> legacyInputTimeout)
        requires(!std::is_same_v<Result, CompletionResult>)
    {
        return impl->inputRequired(std::move(input), legacyInputTimeout);
    }

    template <class Result>
    Completion Reply<Result>::clientRequestsRequired(Json requests, std::optional<std::string> state)
        requires(!std::is_same_v<Result, CompletionResult>)
    {
        return impl->requestsRequired(std::move(requests), std::move(state));
    }

    template <class Result>
    Completion Reply<Result>::error(ErrorCode code, std::string message, Json data) {
        return impl->error(static_cast<int>(code), message, std::move(data));
    }

    template <class Result>
    bool Reply<Result>::taskStatus(TaskState state, const std::string& message)
        requires(std::is_same_v<Result, ToolResult>)
    {
        return impl->taskStatus(state, message);
    }

    template <class Result>
    Completion Reply<Result>::startTask(TaskOptions options)
        requires(std::is_same_v<Result, ToolResult>)
    {
        return !impl->task.expired() ? Completion::Accepted : impl->startTask ? impl->startTask(options) : Completion::Inactive;
    }

    std::optional<std::string> RequestContext::getTaskId() const {
        return impl->taskId();
    }

    template <class Result>
    void Reply<Result>::progress(Progress progress) {
        const auto request = impl;
        request->expire();
        if ((request->task.expired() || request->era == ProtocolEra::Initialization20251125) && request->progressToken && !request->done &&
            mcp::detail::validProgress(progress, request->lastProgress)) {
            request->lastProgress = progress.value;
            Json params = mcp::detail::encodeProgress(progress,
                                                      std::visit(
                                                          [](const auto& token) {
                                                              return Json(token);
                                                          },
                                                          *request->progressToken));

            request->notify("notifications/progress", std::move(params));
        }
    }

    RequestContext::RequestContext(std::shared_ptr<detail::Response> impl)
        : impl(std::move(impl)) {
    }

    ProtocolEra RequestContext::getProtocolEra() const {
        return impl->era;
    }

    const std::optional<Principal>& RequestContext::getPrincipal() const {
        return impl->principal;
    }

    const std::optional<ProgressToken>& RequestContext::getProgressToken() const {
        return impl->progressToken;
    }

    const std::map<std::string, InputResponse>& RequestContext::getInputResponses() const {
        return impl->inputResponses;
    }

    const InputResponse* RequestContext::getInputResponse(const std::string& key, const Json& requestedSchema) const {
        const InputResponse* result = nullptr;
        const auto found = impl->inputResponses.find(key);
        if (found != impl->inputResponses.end()) {
            std::string error;
            if (found->second.action == ElicitationAction::Accept &&
                (!Access::Registry::checkSchema(requestedSchema, error) ||
                 !Access::Registry::validate(requestedSchema, found->second.content, error))) {
                throw InputValidationError("Invalid elicitation response " + key + ": " + error);
            }

            result = &found->second;
        }

        return result;
    }

    bool detail::Response::acceptInput(const std::string& key, const Json& value) {
        bool valid = false;
        if (value.is_object()) {
            if (value.contains("action")) {
                valid = mcp::detail::validInputResult({{"method", "elicitation/create"}}, value);
                if (valid) {
                    const auto& action = value["action"];
                    inputResponses[key] = InputResponse{action == "accept"    ? ElicitationAction::Accept
                                                        : action == "decline" ? ElicitationAction::Decline
                                                                              : ElicitationAction::Cancel,
                                                        value.value("content", Json())};
                }
            } else {
                try {
                    if (value.contains("roots")) {
                        static_cast<void>(RootsResult(value));
                    } else {
                        static_cast<void>(SamplingResult(value));
                    }
                    valid = true;
                } catch (const std::exception&) {
                    valid = false;
                }
                if (valid) {
                    clientInputResponses[key] = value;
                }
            }
        }
        return valid;
    }

    bool RequestContext::trackClientProgress(const std::string& key, std::function<void(const Progress&)> observer) const {
        const bool accepted = !impl->done && impl->era == ProtocolEra::Initialization20251125 && !key.empty() && key.size() <= 256 &&
                              (impl->clientProgress.contains(key) || impl->clientProgress.size() < 16);
        if (accepted) {
            impl->clientProgress[key].observer = std::move(observer);
        }
        return accepted;
    }

    std::optional<Progress> RequestContext::getClientProgress(const std::string& key) const {
        const auto found = impl->clientProgress.find(key);
        return found == impl->clientProgress.end() ? std::nullopt : found->second.latest;
    }

    const Json* RequestContext::getClientResponse(const std::string& key) const {
        const auto found = impl->clientInputResponses.find(key);
        return found == impl->clientInputResponses.end() ? nullptr : &found->second;
    }

    std::optional<std::string> RequestContext::getElicitationId(const std::string& key) const {
        std::optional<std::string> result;
        if (impl->clientRequests.contains(key)) {
            const auto& request = impl->clientRequests.at(key);
            if (request.at("method") == "elicitation/create" && request.at("params").contains("elicitationId")) {
                result = request.at("params").at("elicitationId").get<std::string>();
            }
        }
        return result;
    }

    bool RequestContext::notifyElicitationComplete(const std::string& id) const {
        const auto channel = impl->channel.lock();
        const bool origin = !impl->done && impl->task.expired() && impl->output;
        const bool active = impl->era == ProtocolEra::Initialization20251125 && channel && channel->active && (origin || channel->output) &&
                            !id.empty() && id.size() <= 256;
        if (active) {
            Json params{{"elicitationId", id}};
            if (origin) {
                impl->notify("notifications/elicitation/complete", std::move(params));
            } else {
                if (const auto task = impl->task.lock()) {
                    params["_meta"]["io.modelcontextprotocol/related-task"] = {{"taskId", task->state.at("taskId")}};
                }
                channel->output(
                    jsonrpc::messages::Notification{"notifications/elicitation/complete", std::optional<Json>(std::move(params))}.toJson());
            }
        }
        return active;
    }

    std::optional<SamplingResult> RequestContext::getSamplingResponse(const std::string& key, const SamplingRequest& request) const {
        std::optional<SamplingResult> result;
        const auto found = impl->clientInputResponses.find(key);
        if (found != impl->clientInputResponses.end()) {
            if (!mcp::detail::validInputResult(mcp::detail::encodeInput(request), found->second)) {
                throw InputValidationError("Invalid sampling response " + key);
            }
            result.emplace(found->second);
        }
        return result;
    }

    std::optional<RootsResult> RequestContext::getRootsResponse(const std::string& key) const {
        std::optional<RootsResult> result;
        const auto found = impl->clientInputResponses.find(key);
        if (found != impl->clientInputResponses.end()) {
            if (!mcp::detail::validInputResult({{"method", "roots/list"}}, found->second)) {
                throw InputValidationError("Invalid roots response " + key);
            }
            result.emplace(found->second);
        }
        return result;
    }

    bool RequestContext::onRootsChanged(std::function<void()> callback) const {
        const auto channel = impl->channel.lock();
        const Json roots = channel ? channel->capabilities.value("roots", Json()) : Json();
        const bool accepted = impl->era == ProtocolEra::Initialization20251125 && channel && channel->active && roots.is_object() &&
                              roots.value("listChanged", Json()) == true;
        if (accepted) {
            channel->onRootsChanged = std::move(callback);
        }
        return accepted;
    }

    const std::optional<std::string>& RequestContext::getRequestState() const {
        return impl->requestState;
    }

    void RequestContext::onCancel(OnCancel callback) const {
        impl->observe(std::move(callback));
    }
    template class Reply<CompletionResult>;
    template class Reply<ToolResult>;
    template class Reply<ResourceResult>;
    template class Reply<PromptResult>;

    namespace {

        struct FunctionTool final : Tool {
            Server::ToolHandler handler;

            FunctionTool(ToolDefinition definition, Server::ToolHandler handler)
                : Tool(std::move(definition))
                , handler(std::move(handler)) {
                if (!this->handler) {
                    throw RegistrationError(RegistrationKind::Tool, getDefinition().name, "handler", "must be callable");
                }
            }

            void call(const ToolCall& request, const std::shared_ptr<ToolReply>& reply) override {
                handler(request, reply);
            }
        };

        struct FunctionResource final : Resource {
            Server::ResourceHandler handler;

            FunctionResource(ResourceDefinition definition, Server::ResourceHandler handler)
                : Resource(std::move(definition))
                , handler(std::move(handler)) {
                if (!this->handler) {
                    throw RegistrationError(RegistrationKind::Resource, getDefinition().uri, "handler", "must be callable");
                }
            }

            void read(const ResourceRead& request, const std::shared_ptr<ResourceReply>& reply) override {
                handler(request, reply);
            }
        };

        struct FunctionPrompt final : Prompt {
            Server::PromptHandler handler;

            FunctionPrompt(PromptDefinition definition, Server::PromptHandler handler)
                : Prompt(std::move(definition))
                , handler(std::move(handler)) {
                if (!this->handler) {
                    throw RegistrationError(RegistrationKind::Prompt, getDefinition().name, "handler", "must be callable");
                }
            }

            void get(const PromptGet& request, const std::shared_ptr<PromptReply>& reply) override {
                handler(request, reply);
            }
        };

    } // namespace

    ResourceTemplate::ResourceTemplate(ResourceTemplateDefinition definition)
        : definition(std::move(definition)) {
    }

    ResourceTemplate::~ResourceTemplate() = default;

    const ResourceTemplateDefinition& ResourceTemplate::getDefinition() const {
        return definition;
    }

    Server* Server::resourceTemplate(ResourceTemplateDefinition definition, ResourceHandler handler) {
        struct FunctionTemplate final : ResourceTemplate {
            ResourceHandler handler;

            FunctionTemplate(ResourceTemplateDefinition definition, ResourceHandler handler)
                : ResourceTemplate(std::move(definition))
                , handler(std::move(handler)) {
                if (!this->handler) {
                    throw RegistrationError(RegistrationKind::ResourceTemplate, getDefinition().uriTemplate, "handler", "must be callable");
                }
            }

            void read(const ResourceRead& request, const std::shared_ptr<ResourceReply>& reply) override {
                handler(request, reply);
            }
        };

        return resourceTemplate(std::make_shared<FunctionTemplate>(std::move(definition), std::move(handler)));
    }

    Server* Server::resourceTemplate(std::shared_ptr<ResourceTemplate> handler) {
        std::optional<ResourceTemplateDefinition> emptyDefinition;
        const auto& definition = handler ? handler->getDefinition() : emptyDefinition.emplace();
        Json description{{"uriTemplate", definition.uriTemplate},
                         {"name", definition.name},
                         {"description", definition.description},
                         {"mimeType", definition.mimeType}};
        display(description, definition.title, definition.icons);
        registrationMetadata(description, definition.meta, RegistrationKind::ResourceTemplate, definition.uriTemplate);

        const auto annotations =
            registrationAnnotations(definition.annotations, RegistrationKind::ResourceTemplate, definition.uriTemplate);
        if (!annotations.empty()) {
            description["annotations"] = annotations;
        }

        impl->add(RegistrationKind::ResourceTemplate, std::move(description), std::move(handler));

        return this;
    }

    Tool::Tool(ToolDefinition definition)
        : definition(std::move(definition)) {
    }

    Tool::~Tool() = default;

    const ToolDefinition& Tool::getDefinition() const {
        return definition;
    }

    Resource::Resource(ResourceDefinition definition)
        : definition(std::move(definition)) {
    }

    Resource::~Resource() = default;

    const ResourceDefinition& Resource::getDefinition() const {
        return definition;
    }

    Prompt::Prompt(PromptDefinition definition)
        : definition(std::move(definition)) {
    }

    Prompt::~Prompt() = default;

    const PromptDefinition& Prompt::getDefinition() const {
        return definition;
    }

    RegistrationError::RegistrationError(RegistrationKind kind, std::string identifier, std::string field, std::string reason)
        : std::invalid_argument(std::string(kind == RegistrationKind::Tool               ? "tool "
                                            : kind == RegistrationKind::ResourceTemplate ? "resource template "
                                            : kind == RegistrationKind::Resource         ? "resource "
                                                                                         : "prompt ") +
                                (identifier.empty() ? "<unnamed>" : identifier) + ": " + field + ": registration rejected: " + reason) {
    }

    RegistrationError::~RegistrationError() = default;

    Server::Server(std::string name, std::string version, std::string instructions)
        : Server(Implementation{std::move(name), std::move(version)}, std::move(instructions)) {
    }

    Server::Server(Implementation implementation, std::string instructions)
        : impl(std::make_unique<Impl>()) {
        impl->serverInfo = mcp::detail::implementation(implementation);

        impl->instructions = std::move(instructions);
    }

    Server::~Server() = default;

    Server* Server::tool(ToolDefinition definition, ToolHandler handler) {
        return tool(std::make_shared<FunctionTool>(std::move(definition), std::move(handler)));
    }

    Server* Server::tool(std::shared_ptr<Tool> handler) {
        std::optional<ToolDefinition> emptyDefinition;
        const auto& definition = handler ? handler->getDefinition() : emptyDefinition.emplace();
        Json description{{"name", definition.name}, {"description", definition.description}, {"inputSchema", definition.inputSchema}};
        if (definition.outputSchema) {
            description["outputSchema"] = *definition.outputSchema;
        }

        display(description, definition.title, definition.icons);
        registrationMetadata(description, definition.meta, RegistrationKind::Tool, definition.name);

        if (definition.taskSupport != TaskSupport::Forbidden) {
            description["execution"]["taskSupport"] = definition.taskSupport == TaskSupport::Required ? "required" : "optional";
        }
        if (!definition.annotations.is_null()) {
            description["annotations"] = definition.annotations;
        }

        impl->add(RegistrationKind::Tool, std::move(description), std::move(handler));

        return this;
    }

    Server* Server::resource(ResourceDefinition definition, ResourceHandler handler) {
        return resource(std::make_shared<FunctionResource>(std::move(definition), std::move(handler)));
    }

    Server* Server::resource(std::shared_ptr<Resource> handler) {
        std::optional<ResourceDefinition> emptyDefinition;
        const auto& definition = handler ? handler->getDefinition() : emptyDefinition.emplace();
        Json description{
            {"uri", definition.uri}, {"name", definition.name}, {"description", definition.description}, {"mimeType", definition.mimeType}};
        display(description, definition.title, definition.icons);
        registrationMetadata(description, definition.meta, RegistrationKind::Resource, definition.uri);

        const auto annotations = registrationAnnotations(definition.annotations, RegistrationKind::Resource, definition.uri);
        if (!annotations.empty()) {
            description["annotations"] = annotations;
        }

        if (definition.size) {
            description["size"] = *definition.size;
        }

        impl->add(RegistrationKind::Resource, std::move(description), std::move(handler));

        return this;
    }

    Server* Server::prompt(PromptDefinition definition, PromptHandler handler) {
        return prompt(std::make_shared<FunctionPrompt>(std::move(definition), std::move(handler)));
    }

    Server* Server::prompt(std::shared_ptr<Prompt> handler) {
        std::optional<PromptDefinition> emptyDefinition;
        const auto& definition = handler ? handler->getDefinition() : emptyDefinition.emplace();
        Json description{{"name", definition.name}, {"description", definition.description}, {"arguments", Json::array()}};
        for (const auto& argument : definition.arguments) {
            description["arguments"].push_back({{"name", argument.name},
                                                {"description", argument.description},
                                                {"required", argument.requirement == Requirement::Required}});
            if (argument.title) {
                description["arguments"].back()["title"] = *argument.title;
            }
        }

        display(description, definition.title, definition.icons);
        registrationMetadata(description, definition.meta, RegistrationKind::Prompt, definition.name);

        impl->add(RegistrationKind::Prompt, std::move(description), std::move(handler));

        return this;
    }

    detail::Access::Registry& detail::Access::registry(const Server& server) {
        return *server.impl;
    }

} // namespace mcp::server
