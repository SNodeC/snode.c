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

#ifndef CORE_SOCKET_STREAM_STDIO_ENDPOINT_HPP
#define CORE_SOCKET_STREAM_STDIO_ENDPOINT_HPP

#include "core/SNodeC.h"
#include "core/socket/Socket.hpp" // IWYU pragma: export
#include "core/socket/stream/SocketAddresses.hpp"
#include "core/socket/stream/stdio/Endpoint.h"           // IWYU pragma: export
#include "core/socket/stream/stdio/SocketConnection.hpp" // IWYU pragma: export

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cerrno>
#include <exception>
#include <memory>
#include <stdexcept>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream::stdio {
    namespace detail {
        template <typename Action, typename OnError>
        auto whileEstablishing(const std::shared_ptr<FlowController>& flow, Action action, OnError onError) {
            return [flow, action = std::move(action), onError = std::move(onError)](const auto&... args) {
                if (flow->isTerminated()) {
                    onError(ECANCELED, "Establishment cancelled");
                } else {
                    try {
                        action(args...);
                    } catch (const std::exception& error) {
                        onError(EINVAL, error.what());
                    } catch (...) {
                        onError(EINVAL, "Endpoint callback failed");
                    }
                }
            };
        }
    } // namespace detail

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::Endpoint(const std::string& name, Args&&... args)
        : Super(name)
        , sharedContext(std::make_shared<Context>(std::make_shared<Factory>(std::forward<Args>(args)...), nullptr, nullptr, nullptr, 0)) {
    }

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    template <typename Attempt>
    auto Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::queue(SocketAddress binding,
                                                                           const StatusCallback& onStatus,
                                                                           Attempt attempt) const -> FlowHandle {
        auto flow = std::make_shared<FlowController>(this->config->getInstanceName());
        flow->startFlow([endpoint = static_cast<const Facade&>(*this), binding, onStatus, attempt, flow]() mutable {
            flow->executing = true;
            if (core::SNodeC::state() != core::State::RUNNING) {
                reportError(flow, binding, onStatus, EINVAL, "Endpoint is not running");
            } else if (endpoint.config->Instance::getDisabled()) {
                onStatus(binding, core::socket::State(core::socket::State::DISABLED, __FILE__, __LINE__));
                flow->report({NoChild::Reason::Disabled});
            } else {
                detail::whileEstablishing(
                    flow,
                    [&] {
                        attempt(endpoint, flow, binding, onStatus);
                    },
                    [&](int error, const char* message) {
                        reportError(flow, binding, onStatus, error, message);
                    })();
            }
        });

        return flow;
    }

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    void Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::reportError(
        const FlowHandle& flow, const SocketAddress& binding, const StatusCallback& onStatus, int error, const std::string& message) {
        const bool cancelled = error == ECANCELED && flow->isTerminated();
        if (!cancelled) {
            onStatus(binding, core::socket::State(core::socket::State::ERROR, __FILE__, __LINE__, error, message));
        }
        if (cancelled && flow->childAwaitingReap == nullptr && std::holds_alternative<NoChild>(flow->completion->child)) {
            flow->report({NoChild::Reason::Cancelled});
        } else {
            flow->reportEstablishment(error);
        }
    }

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    void Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::establish(const FlowHandle& flow,
                                                                               const SocketAddress& binding,
                                                                               PhysicalSocket&& socket,
                                                                               const StatusCallback& onStatus) const {
        const auto ownedSocket = std::make_shared<PhysicalSocket>(std::move(socket));
        const auto onError = [flow, binding, onStatus](int error, const char* message) {
            reportError(flow, binding, onStatus, error, message);
        };
        const auto finish = [ownedSocket, config = this->config, context = sharedContext, flow, binding, onStatus](
                                const SocketAddress& localAddress, const SocketAddress& remoteAddress) {
            auto* candidate = new SocketConnection(
                std::move(*ownedSocket),
                localAddress,
                remoteAddress,
                [context](SocketConnection* ended) {
                    if (context->onDisconnect) {
                        context->onDisconnect(ended);
                    }
                },
                ++context->connections,
                config,
                flow);
            if (candidate->activate([binding, onStatus, flow](int error) {
                    reportError(flow, binding, onStatus, error, "Endpoint activation");
                })) {
                try {
                    if (context->onConnect) {
                        context->onConnect(candidate);
                    }

                    if (core::SNodeC::state() == core::State::RUNNING && candidate->isActive() && context->onConnected) {
                        context->onConnected(candidate);
                    }

                    if (core::SNodeC::state() != core::State::RUNNING || !candidate->isActive()) {
                        throw std::runtime_error("Endpoint closed during establishment");
                    }

                    auto* protocol = context->factory->create(candidate);
                    if (protocol == nullptr) {
                        throw std::runtime_error("Endpoint factory returned no context");
                    }

                    candidate->setSocketContext(protocol);
                } catch (...) {
                    candidate->close();
                    throw;
                }
                onStatus(binding, core::socket::State(core::socket::State::OK, __FILE__, __LINE__));
                flow->reportEstablishment(0);
            }
        };
        const auto resolveRemote = [ownedSocket, config = this->config, flow, finish, onError](const SocketAddress& local) {
            getRemoteSocketAddress<SocketAddress>(
                *ownedSocket, config, flow->log(), detail::whileEstablishing(flow, std::bind_front(finish, local), onError));
        };
        getLocalSocketAddress<SocketAddress>(
            *ownedSocket, this->config, flow->log(), detail::whileEstablishing(flow, resolveRemote, onError));
    }

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    void Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::setCallback(std::function<void(SocketConnection*)>& current,
                                                                                 const std::function<void(SocketConnection*)>& callback,
                                                                                 bool initialize) {
        if (initialize) {
            current = callback;
        } else {
            current = [previous = current, callback](SocketConnection* connection) {
                if (previous) {
                    previous(connection);
                }

                if (callback) {
                    callback(connection);
                }
            };
        }
    }

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    const Facade&
    Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::setOnConnect(const std::function<void(SocketConnection*)>& callback,
                                                                             bool initialize) const {
        setCallback(sharedContext->onConnect, callback, initialize);

        return static_cast<const Facade&>(*this);
    }

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    const Facade&
    Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::setOnConnected(const std::function<void(SocketConnection*)>& callback,
                                                                               bool initialize) const {
        setCallback(sharedContext->onConnected, callback, initialize);

        return static_cast<const Facade&>(*this);
    }

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    const Facade&
    Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::setOnDisconnect(const std::function<void(SocketConnection*)>& callback,
                                                                                bool initialize) const {
        setCallback(sharedContext->onDisconnect, callback, initialize);

        return static_cast<const Facade&>(*this);
    }

    template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    std::shared_ptr<Factory> Endpoint<Facade, PhysicalSocket, Config, Factory, Args...>::getSocketContextFactory() const {
        return sharedContext->factory;
    }

} // namespace core::socket::stream::stdio

#endif // CORE_SOCKET_STREAM_STDIO_ENDPOINT_HPP
