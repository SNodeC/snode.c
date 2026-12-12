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

#pragma once
#include "jsonrpc/JsonRpc.h"
#include "jsonrpc/messages/Id.h"
#include "mcp/ClientInputs.h" // IWYU pragma: export
#include "mcp/Protocol.h"
#include "mcp/Results.h" // IWYU pragma: export
#include "mcp/Types.h"
#include "utils/Timeval.h"
#ifndef DOXYGEN_SHOULD_SKIP_THIS
#include <cstdint>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <variant>
#include <vector>
#endif
namespace jsonrpc::messages {
    struct Error;
    struct Notification;
    struct Request;
    struct Result;
} // namespace jsonrpc::messages

namespace mcp::client {
    namespace detail {
        struct InputState;
    }

    /// Once-only input reply; retain to answer later. Destruction/timeout declines.
    class ElicitationReply final {
    public:
        ~ElicitationReply();
        ElicitationReply(const ElicitationReply&) = delete;
        ElicitationReply& operator=(const ElicitationReply&) = delete;
        Completion result(InputResponse response);
        /// Opaque legacy URL identifier; absent for forms and modern URL continuations.
        std::optional<std::string> getElicitationId() const;
        std::optional<std::string> getTaskId() const;
        bool taskStatus(TaskState status, const std::string& message = {});
        void progress(Progress progress);
        void onCancel(std::function<void()> callback);

    private:
        friend class Mcp;
        explicit ElicitationReply(std::shared_ptr<detail::InputState> state);
        std::shared_ptr<detail::InputState> state;
    };

    /// Once-only sampling/roots reply; retain for asynchronous, application-approved work.
    /// Destruction/timeout fails the input; cancellation/disconnect invalidates the handle.
    class ClientReply final {
    public:
        ~ClientReply();
        ClientReply(const ClientReply&) = delete;
        ClientReply& operator=(const ClientReply&) = delete;
        Completion result(SamplingResult result);
        std::optional<std::string> getTaskId() const;
        bool taskStatus(TaskState status, const std::string& message = {});
        void progress(Progress progress);
        Completion result(RootsResult result);
        Completion error(ErrorCode code, std::string message, Json data = nullptr);
        void onCancel(std::function<void()> callback);

    private:
        friend class Mcp;
        explicit ClientReply(std::shared_ptr<detail::InputState> state);
        std::shared_ptr<detail::InputState> state;
    };

    enum class Negotiation { Auto, Modern, Legacy };

    struct Options {
        Implementation implementation{"snodec-client", "1"};
        Negotiation negotiation = Negotiation::Auto;
        bool followPagination = true;
        bool pollTasks = true;
        utils::Timeval elicitationTimeout = utils::Timeval(30);
    };

    struct RequestOptions {
        utils::Timeval timeout = utils::Timeval(30);
        std::optional<ProgressToken> progressToken{};
        bool task = false;
        std::uint64_t ttlMs = 60000;
    };

    using mcp::PromptsListResult;
    using mcp::ResourcesListResult;
    using mcp::ResourceTemplatesListResult;
    using mcp::TaskInfo;
    using mcp::TaskState;
    using mcp::ToolsListResult;

    /// Symmetric JSON-RPC engine with intrinsic MCP negotiation and typed, safe hooks.
    class Mcp : public jsonrpc::JsonRpc {
    public:
        using Super = jsonrpc::JsonRpc;
        explicit Mcp(Options options = {}, const std::string& connectionName = "mcp.client");
        ~Mcp() override;
        void onConnected() override;
        void onDisconnected() override;
        bool onSignal(int signal) override;
        ProtocolEra getProtocolEra() const;
        const Json& getServerCapabilities() const;
        /// Complete negotiated description, including identity, instructions and metadata.
        const Json& getServerDescription() const;
        void disconnect();
        /// Legacy notification only; modern roots are carried by each input continuation.
        Completion notifyRootsChanged();
        jsonrpc::messages::Id listTools();
        jsonrpc::messages::Id listResources();
        jsonrpc::messages::Id listResourceTemplates();
        jsonrpc::messages::Id listPrompts();
        jsonrpc::messages::Id callTool(const std::string& name, Json arguments = Json::object(), RequestOptions options = {});
        jsonrpc::messages::Id readResource(const std::string& uri, RequestOptions options = {});
        jsonrpc::messages::Id getPrompt(const std::string& name, Json arguments = Json::object(), RequestOptions options = {});
        jsonrpc::messages::Id complete(Json reference, const std::string& name, const std::string& value, Json arguments = Json::object());
        jsonrpc::messages::Id subscribe(const std::string& uri);
        jsonrpc::messages::Id unsubscribe(const std::string& uri);
        jsonrpc::messages::Id listen(Json notifications);
        jsonrpc::messages::Id setLoggingLevel(LogLevel level);
        jsonrpc::messages::Id getTask(const std::string& id);
        jsonrpc::messages::Id getTaskResult(const std::string& id);
        jsonrpc::messages::Id listTasks(const std::optional<std::string>& cursor = {});
        jsonrpc::messages::Id cancelTask(const std::string& id);
        jsonrpc::messages::Id updateTask(const std::string& id, Json inputResponses);
        void cancel(const jsonrpc::messages::Id& id, const std::string& reason = {});
        /// Future extensions use the same metadata and correlation, then onOtherResult.
        jsonrpc::messages::Id request(const std::string& method, Json params = Json::object(), RequestOptions options = {});

    protected:
        void setClientCapabilities(Json capabilities);
        using SamplingHandler = std::function<void(const std::string&, const SamplingRequest&, const std::shared_ptr<ClientReply>&)>;
        using RootsHandler = std::function<void(const std::string&, const std::shared_ptr<ClientReply>&)>;
        /// Configure before connection; handlers control consent/model access and root disclosure.
        void setSamplingHandler(SamplingHandler handler, bool tools = false, bool context = false);
        void setRootsHandler(RootsHandler handler, bool listChanged = false);
        /// Opt in to hosting legacy sampling/elicitation tasks, using the existing reply handles.
        void setClientTaskSupport(bool sampling, bool elicitation);
        /// Observe validated task descriptions, including statusMessage and extension metadata.
        void setTaskObserver(std::function<void(const Json&)> observer);
        /// Observe negotiated application notifications only. Validate untrusted params in the handler.
        void setExtensionNotificationHandler(std::vector<Extension> contracts,
                                             std::function<void(const std::string&, const Json&)> handler);
        void setElicitationCompleteHandler(std::function<void(const std::string&)> handler);
        void setNegotiation(Negotiation negotiation);
        virtual void onReady(ProtocolEra era, const Json& capabilities);
        virtual void onTools(const jsonrpc::messages::Id& id, const ToolsListResult& result);
        virtual void onResources(const jsonrpc::messages::Id& id, const ResourcesListResult& result);
        virtual void onResourceTemplates(const jsonrpc::messages::Id& id, const ResourceTemplatesListResult& result);
        virtual void onPrompts(const jsonrpc::messages::Id& id, const PromptsListResult& result);
        virtual void onToolResult(const jsonrpc::messages::Id& id, const ToolResult& result);
        virtual void onResourceResult(const jsonrpc::messages::Id& id, const ResourceResult& result);
        virtual void onPromptResult(const jsonrpc::messages::Id& id, const PromptResult& result);
        virtual void onCompletion(const jsonrpc::messages::Id& id, const CompletionResult& result);
        virtual void onToolsListChanged(const std::optional<jsonrpc::messages::Id>& subscription);
        virtual void onResourcesListChanged(const std::optional<jsonrpc::messages::Id>& subscription);
        virtual void onPromptsListChanged(const std::optional<jsonrpc::messages::Id>& subscription);
        virtual void onResourceUpdated(const std::string& uri, const std::optional<jsonrpc::messages::Id>& subscription);
        virtual void onSubscriptionAcknowledged(const jsonrpc::messages::Id& id, const Json& notifications);
        virtual void onLogMessage(const LogMessage& message);
        virtual void onTaskCreated(const jsonrpc::messages::Id& id, const TaskInfo& task);
        virtual void onTaskStatus(const TaskInfo& task);
        virtual void onTasks(const jsonrpc::messages::Id& id, const std::vector<TaskInfo>& tasks, const std::optional<std::string>& cursor);
        virtual void onElicitation(const std::string& key,
                                   const std::variant<FormInput, UrlInput>& request,
                                   const std::shared_ptr<ElicitationReply>& reply);
        virtual void onProgress(const ProgressToken& token, const Progress& progress);
        virtual void onCancelled(const jsonrpc::messages::Id& id, const std::string& reason);
        virtual void onRemoteError(const jsonrpc::messages::Error& error);
        virtual void onTimeout(const jsonrpc::messages::Id& id, const std::string& method);
        virtual void onOtherResult(const jsonrpc::messages::Id& id, const std::string& method, const Json& result);

    private:
        struct Operation;
        struct State;
        std::shared_ptr<State> state;
        void onRequest(const jsonrpc::messages::Request& request) final;
        void onNotification(const jsonrpc::messages::Notification& notification) final;
        void onResult(const jsonrpc::messages::Result& result) final;
        void onError(const jsonrpc::messages::Error& error) final;
        void onRequestTimeout(const jsonrpc::messages::Id& id) final;
        void _onRequest(const jsonrpc::messages::Request& request);
        void _onNotification(const jsonrpc::messages::Notification& notification);
        void _onResult(const jsonrpc::messages::Result& result);
        void _onError(const jsonrpc::messages::Error& error);
        void initialize();
        Json clientCapabilities() const;
        jsonrpc::messages::Id send(Operation operation);
        void complete(Operation operation, const Json& result);
        void inputs(const Json& requests, std::function<void(Json)> completion, const jsonrpc::messages::Id& origin, bool incoming = false);
        bool cancelInputs(const jsonrpc::messages::Id* origin = nullptr, bool incoming = false);
        void scheduleTask(const std::string& id);
        void taskStatus(const TaskInfo& task);
        TaskInfo parseTask(const Json& value) const;
        void submissionError(jsonrpc::messages::Error error);
        void invalid(const jsonrpc::messages::Id& id, const std::string& message);
        using Super::sendError;
        using Super::sendNotification;
        using Super::sendRequest;
        using Super::sendResult;
    };
} // namespace mcp::client
