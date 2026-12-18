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

#ifndef CORE_SOCKET_STREAM_SOCKETCLIENT_H
#define CORE_SOCKET_STREAM_SOCKETCLIENT_H

#include "Log.h"
#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "core/socket/Socket.h"                      // IWYU pragma: export
#include "core/socket/State.h"                       // IWYU pragma: export
#include "core/socket/stream/ClientFlowController.h" // IWYU pragma: export
#include "core/timer/Timer.h"
#include "log/LogScopeOwner.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/Logger.h"
#include "utils/Random.h"

#include <algorithm>
#include <cstdint>
#include <functional> // IWYU pragma: export
#include <memory>
#include <optional>
#include <type_traits> // IWYU pragma: export
#include <utility>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream {

    /** Sequence diagram showing how a connect to a peer is performed.
    @startuml
    !include core/socket/stream/pu/SocketClient.pu
    @enduml
    */
    template <typename SocketConnectorT, typename SocketContextFactoryT, typename... Args>
        requires std::is_base_of_v<core::eventreceiver::ConnectEventReceiver, SocketConnectorT> &&
                 std::is_base_of_v<core::socket::stream::SocketContextFactory, SocketContextFactoryT>
    class SocketClient : public core::socket::Socket<typename SocketConnectorT::Config> {
    private:
        using SocketConnector = SocketConnectorT;
        using SocketContextFactory = SocketContextFactoryT;

        using Super = core::socket::Socket<typename SocketConnector::Config>;

    public:
        using SocketConnection = typename SocketConnector::SocketConnection;
        using SocketAddress = typename SocketConnector::SocketAddress;
        using Config = typename SocketConnector::Config;
        using FlowHandle = std::shared_ptr<ClientFlowController>;

    private:
        struct Context {
            Context(const std::shared_ptr<SocketContextFactory>& socketContextFactory,
                    const std::function<void(SocketConnection*)>& onConnect,
                    const std::function<void(SocketConnection*)>& onConnected,
                    const std::function<void(SocketConnection*)>& onDisconnect)
                : socketContextFactory(socketContextFactory)
                , onConnect(onConnect)
                , onConnected(onConnected)
                , onDisconnect(onDisconnect) {
            }

            std::uint64_t allocateConnectionId() noexcept {
                return ++connectionsCreated;
            }

            std::uint64_t connectionsCreated{0};
            std::shared_ptr<SocketContextFactory> socketContextFactory;
            std::function<void(SocketConnection*)> onConnect;
            std::function<void(SocketConnection*)> onConnected;
            std::function<void(SocketConnection*)> onDisconnect;
        };

    public:
        SocketClient(const std::string& name,
                     const std::function<void(SocketConnection*)>& onConnect,
                     const std::function<void(SocketConnection*)>& onConnected,
                     const std::function<void(SocketConnection*)>& onDisconnect,
                     Args&&... args)
            : Super(name)
            , logScope(makeLogScope(name))
            , sharedContext(std::make_shared<Context>(
                  std::make_shared<SocketContextFactory>(std::forward<Args>(args)...),
                  [onConnect, log = this->log()](SocketConnection* socketConnection) { // onConnect
                      log.debug("Connection {} connecting", socketConnection->getConnectionId());

                      log.debug("Local: {}", socketConnection->getLocalAddress().toString());
                      log.debug("Peer: {}", socketConnection->getRemoteAddress().toString());

                      if (onConnect) {
                          onConnect(socketConnection);
                      }
                  },
                  [onConnected, log = this->log()](SocketConnection* socketConnection) { // onConnected
                      log.debug("Connection {} connected", socketConnection->getConnectionId());

                      log.debug("Local: {}", socketConnection->getLocalAddress().toString());
                      log.debug("Peer: {}", socketConnection->getRemoteAddress().toString());

                      if (onConnected) {
                          onConnected(socketConnection);
                      }
                  },
                  [onDisconnect, log = this->log()](SocketConnection* socketConnection) { // onDisconnect
                      log.debug("Connection {} disconnected", socketConnection->getConnectionId());

                      log.debug("Local: {}", socketConnection->getLocalAddress().toString());
                      log.debug("Peer: {}", socketConnection->getRemoteAddress().toString());

                      log.debug("Online Since: {}", socketConnection->getOnlineSince());
                      log.debug("Online Duration: {}", socketConnection->getOnlineDuration());

                      log.debug("Total Queued: {}", socketConnection->getTotalQueued());
                      log.debug("Total Sent: {}", socketConnection->getTotalSent());
                      log.debug("Write Delta: {}", socketConnection->getTotalQueued() - socketConnection->getTotalSent());
                      log.debug("Total Read: {}", socketConnection->getTotalRead());
                      log.debug("Total Processed: {}", socketConnection->getTotalProcessed());
                      log.debug("Read Delta: {}", socketConnection->getTotalRead() - socketConnection->getTotalProcessed());

                      if (onDisconnect) {
                          onDisconnect(socketConnection);
                      }
                  })) {
        }

        SocketClient(const std::function<void(SocketConnection*)>& onConnect,
                     const std::function<void(SocketConnection*)>& onConnected,
                     const std::function<void(SocketConnection*)>& onDisconnect,
                     Args&&... args)
            : SocketClient("", onConnect, onConnected, onDisconnect, std::forward<Args>(args)...) {
        }

        SocketClient(const std::string& name, Args&&... args)
            : SocketClient(name, {}, {}, {}, std::forward<Args>(args)...) {
        }

        explicit SocketClient(Args&&... args)
            : SocketClient("", std::forward<Args>(args)...) {
        }

    private:
        struct Addresses {
            FlowHandle flow;
            std::function<void(const SocketAddress&, core::socket::State)> onStatus;
            SocketAddress local;
            std::vector<SocketAddress> remote;
            std::vector<SocketAddress> failed;
            bool all = false;
            std::size_t requested = 0;
            std::size_t connected = 0;
            std::size_t pending = 0;

            void finishIfIdle() const {
                if (connected == 0 && pending == 0 && !flow->hasPendingRetry() && flow->reconnectTimer.empty()) {
                    flow->terminateFlow();
                }
            }

            bool active() const {
                return !flow->isTerminated() && core::eventLoopState() == core::State::RUNNING;
            }
        };

        void realConnect(const std::shared_ptr<Addresses>& addresses, unsigned int tries, double retryTimeoutScale) const {
            addresses->flow->startFlow([*this, addresses, tries, retryTimeoutScale] {
                if (this->config->Instance::getParent() == nullptr && this->config->Instance::getRequired()) {
                    log().critical("required");
                } else if (addresses->active()) {
                    log().debug("Initiating connect");
                    if (this->config->getDisabled()) {
                        snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                            << this->config->getInstanceName() << ": disabled";
                        addresses->onStatus({}, core::socket::State(core::socket::State::DISABLED, __FILE__, __LINE__));
                    } else {
                        snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                            << this->config->getInstanceName() << " Connect: starting";
                        this->config->Local::getSocketAddress([*this, addresses, tries, retryTimeoutScale](
                                                                  const std::vector<SocketAddress>& local, core::socket::State state) {
                            if (addresses->active()) {
                                if (state == core::socket::State::OK) {
                                    addresses->local = local.front();
                                    resolveRemote(addresses, tries, retryTimeoutScale);
                                } else {
                                    resolutionFailed(addresses, state, tries, retryTimeoutScale);
                                }
                            }
                        });
                    }
                }
            });
        }

        void resolveRemote(const std::shared_ptr<Addresses>& addresses, unsigned int tries, double retryTimeoutScale) const {
            this->config->Remote::getSocketAddress(
                [*this, addresses, tries, retryTimeoutScale](const std::vector<SocketAddress>& remote, core::socket::State state) {
                    if (addresses->active()) {
                        if (state == core::socket::State::OK) {
                            addresses->remote = remote;
                            addresses->requested = remote.size();
                            addresses->all = this->config->getConnectAll();
                            const std::size_t count = addresses->all ? remote.size() : 1;
                            addresses->pending = count;
                            for (std::size_t i = 0; i < count && addresses->active(); ++i) {
                                connectAddress(addresses, i, tries, retryTimeoutScale);
                            }
                        } else {
                            resolutionFailed(addresses, state, tries, retryTimeoutScale);
                        }
                    }
                });
        }

        void resolutionFailed(const std::shared_ptr<Addresses>& addresses,
                              core::socket::State state,
                              unsigned int tries,
                              double retryTimeoutScale) const {
            log().debug("connection attempt started");
            log().error("{}", state.what());
            log().debug("connection attempt failed");
            addresses->onStatus({}, state);
            if (addresses->active()) {
                if (state == core::socket::State::ERROR || (state == core::socket::State::FATAL && this->config->getRetryOnFatal())) {
                    retryConnect(addresses, tries, retryTimeoutScale, &SocketClient::realConnect);
                } else {
                    addresses->flow->terminateFlow();
                }
            }
        }

        void
        connectAddress(const std::shared_ptr<Addresses>& addresses, std::size_t index, unsigned int tries, double retryTimeoutScale) const {
            auto connector = std::make_unique<SocketConnector>(
                sharedContext->socketContextFactory,
                sharedContext->onConnect,
                sharedContext->onConnected,
                [*this, addresses, index](SocketConnection* connection) {
                    sharedContext->onDisconnect(connection);
                    if (addresses->active()) {
                        disconnected(addresses, index);
                    }
                },
                [flow = addresses->flow](auto* receiver) {
                    flow->observeConnectEventReceiver(receiver);
                },
                [*this, addresses, index, tries, retryTimeoutScale](const SocketAddress& address, core::socket::State state) {
                    --addresses->pending;
                    const bool allowRetry = (state & core::socket::State::NO_RETRY) == 0;
                    state &= ~core::socket::State::NO_RETRY;
                    if (state == core::socket::State::OK) {
                        ++addresses->connected;
                    }
                    state.successfulCount = addresses->connected;
                    state.requestedCount = addresses->requested;
                    addresses->onStatus(address, state);
                    if (allowRetry && addresses->active()) {
                        if (state == core::socket::State::OK) {
                            addresses->failed.clear();
                        } else {
                            failedAddress(addresses, index, state, tries, retryTimeoutScale);
                        }
                    }
                },
                [context = sharedContext] {
                    return context->allocateConnectionId();
                },
                this->config,
                [flow = addresses->flow] {
                    return flow->isTerminated();
                });
            if (connector->init(addresses->local, addresses->remote[index])) {
                connector.release();
            }
        }

        void failedAddress(const std::shared_ptr<Addresses>& addresses,
                           std::size_t index,
                           const core::socket::State& state,
                           unsigned int tries,
                           double retryTimeoutScale) const {
            const auto retryAddress = [&](std::size_t candidate) {
                retryConnect(addresses,
                             tries,
                             retryTimeoutScale,
                             [candidate](const SocketClient& client, const auto& attempt, unsigned int nextTry, double scale) {
                                 ++attempt->pending;
                                 client.connectAddress(attempt, candidate, nextTry, scale);
                             });
            };
            const bool retryable =
                state == core::socket::State::ERROR || (state == core::socket::State::FATAL && this->config->getRetryOnFatal());
            if (addresses->all) {
                if (retryable) {
                    retryAddress(index);
                } else {
                    addresses->finishIfIdle();
                }
            } else {
                if (retryable) {
                    addresses->failed.push_back(addresses->remote[index]);
                }
                if (++index < addresses->remote.size()) {
                    ++addresses->pending;
                    addresses->flow->startFlow([*this, addresses, index, tries, retryTimeoutScale] {
                        if (addresses->active()) {
                            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                << this->config->getInstanceName() << " using next SocketAddress: " << addresses->remote[index].toString();
                            connectAddress(addresses, index, tries, retryTimeoutScale);
                        }
                    });
                } else if (!addresses->failed.empty()) {
                    addresses->remote = std::exchange(addresses->failed, {});
                    retryAddress(0);
                } else {
                    addresses->finishIfIdle();
                }
            }
        }

        template <typename Retry>
        void retryConnect(const std::shared_ptr<Addresses>& addresses, unsigned int tries, double retryTimeoutScale, Retry retry) const {
            const auto& config = this->config;
            const auto& flow = addresses->flow;
            if (config->getRetry() && flow->isRetryEnabled() && (config->getRetryTries() == 0 || tries < config->getRetryTries())) {
                double relativeRetryTimeout = config->getRetryTimeout() * retryTimeoutScale;
                if (const double limit = config->getRetryLimit(); limit > 0) {
                    relativeRetryTimeout = std::min(relativeRetryTimeout, limit);
                }
                relativeRetryTimeout -=
                    utils::Random::getInRange(-config->getRetryJitter(), config->getRetryJitter()) * relativeRetryTimeout / 100.;
                log().trace("Retry connect in {} seconds", relativeRetryTimeout);
                flow->armRetryTimer(relativeRetryTimeout, [*this, addresses, tries, retryTimeoutScale, retry] {
                    if (!this->config->getRetry()) {
                        addresses->flow->cancelRetryTimer();
                        log().trace("Retry connect disabled during wait");
                    } else if (addresses->flow->dispatchRetry() && addresses->active()) {
                        const double scale = retryTimeoutScale * this->config->getRetryBase();
                        std::invoke(retry, *this, addresses, tries + 1, scale);
                    }
                });
            } else {
                addresses->finishIfIdle();
            }
        }

        void disconnected(const std::shared_ptr<Addresses>& addresses, std::size_t index) const {
            const auto& flow = addresses->flow;
            --addresses->connected;
            if (this->config->getReconnect() && flow->isReconnectEnabled()) {
                const double relativeReconnectTimeout = this->config->getReconnectTime();
                log().trace("Reconnect in {} seconds", relativeReconnectTimeout);
                flow->armReconnectTimer(relativeReconnectTimeout, [*this, addresses, index] {
                    if (!this->config->getReconnect()) {
                        addresses->flow->cancelReconnectTimer();
                        log().trace("Reconnect disabled during wait");
                    } else if (addresses->flow->dispatchReconnect() && addresses->active()) {
                        if (addresses->all) {
                            ++addresses->pending;
                            connectAddress(addresses, index, 0, 1);
                        } else {
                            realConnect(addresses, 0, 1);
                        }
                    }
                });
            } else {
                addresses->finishIfIdle();
            }
        }

    public:
        // Every explicit call starts an independent flow. Runtime callbacks retain
        // it even when the caller discards this optional control handle.
        FlowHandle connect(const std::function<void(const SocketAddress&, core::socket::State)>& onStatus) const {
            auto flow = std::make_shared<ClientFlowController>(this->config->getInstanceName());
            flow->setOnFlowTerminated([context = sharedContext, log = this->log()](ClientFlowController* finished) {
                log.info("Flow terminated: endpoint-connections={} retries={} reconnects={} flow={}",
                         context->connectionsCreated,
                         finished->getRetryCount(),
                         finished->getReconnectCount(),
                         finished->getId());
            });
            auto addresses = std::make_shared<Addresses>();
            addresses->flow = flow;
            addresses->onStatus = onStatus;
            realConnect(addresses, 0, 1);
            return flow;
        }

        FlowHandle connect(const SocketAddress& remoteAddress,
                           const std::function<void(const SocketAddress&, core::socket::State)>& onStatus) const {
            Super::config->Remote::setSocketAddress(remoteAddress);

            return connect(onStatus);
        }

        FlowHandle connect(const SocketAddress& remoteAddress,
                           const SocketAddress& localAddress,
                           const std::function<void(const SocketAddress&, core::socket::State)>& onStatus) const {
            Super::config->Local::setSocketAddress(localAddress);

            return connect(remoteAddress, onStatus);
        }

        logger::BoundaryLogger log() const {
            // Round 6 backend-backed default semantic logger.
            // The sink-taking overload remains available for tests and custom capture.
            // Production default logger uses the frozen startup semantic policy as its local threshold.
            return logScope.logger(logger::Logger::semanticSink());
        }

        logger::BoundaryLogger log(logger::BoundaryLogger::Sink sink,
                                   logger::LogLevel threshold = logger::LogLevel::Trace,
                                   logger::BoundaryLogger::Clock clock = {}) const {
            return logScope.logger(std::move(sink), threshold, std::move(clock));
        }

        std::function<void(SocketConnection*)>& getOnConnect() {
            return sharedContext->onConnect;
        }

        const SocketClient& setOnConnect(const std::function<void(SocketConnection*)>& onConnect, bool initialize = false) const {
            sharedContext->onConnect =
                initialize ? onConnect : [oldOnConnect = sharedContext->onConnect, onConnect](SocketConnection* socketConnection) {
                    oldOnConnect(socketConnection);
                    onConnect(socketConnection);
                };

            return *this;
        }

        std::function<void(SocketConnection*)>& getOnConnected() const {
            return sharedContext->onConnected;
        }

        const SocketClient& setOnConnected(const std::function<void(SocketConnection*)>& onConnected, bool initialize = false) const {
            sharedContext->onConnected =
                initialize ? onConnected : [oldOnConnected = sharedContext->onConnected, onConnected](SocketConnection* socketConnection) {
                    oldOnConnected(socketConnection);
                    onConnected(socketConnection);
                };

            return *this;
        }

        std::function<void(SocketConnection*)>& getOnDisconnect() const {
            return sharedContext->onDisconnect;
        }

        const SocketClient& setOnDisconnect(const std::function<void(SocketConnection*)>& onDisconnect, bool initialize = false) const {
            sharedContext->onDisconnect =
                initialize ? onDisconnect
                           : [oldOnDisconnect = sharedContext->onDisconnect, onDisconnect](SocketConnection* socketConnection) {
                                 oldOnDisconnect(socketConnection);
                                 onDisconnect(socketConnection);
                             };

            return *this;
        }

        std::shared_ptr<SocketContextFactory> getSocketContextFactory() const {
            return sharedContext->socketContextFactory;
        }

    private:
        static logger::LogScopeOwner makeLogScope(const std::string& instanceName) {
            return logger::LogScopeOwner(logger::LogOrigin::Framework,
                                         logger::LogBoundary::Instance,
                                         "core.socket.stream",
                                         instanceName.empty() ? std::nullopt : std::optional<std::string>(instanceName),
                                         logger::LogRole::Client,
                                         std::nullopt);
        }

        logger::LogScopeOwner logScope;
        std::shared_ptr<Context> sharedContext;
    };

    template <typename SocketClient, typename... Args>
    SocketClient Client(const std::string& instanceName,
                        const std::function<void(typename SocketClient::Config*)>& configurator,
                        Args&&... socketContextFactoryArgs) {
        const SocketClient socketClient(instanceName, std::forward<Args>(socketContextFactoryArgs)...);

        configurator(socketClient.getConfig());

        return socketClient;
    }

    template <
        typename SocketClient,
        typename... Args,
        typename = std::enable_if_t<not std::is_invocable_v<std::tuple_element_t<0, std::tuple<Args...>>, typename SocketClient::Config*>>>
    SocketClient Client(const std::string& instanceName, Args&&... socketContextFactoryArgs) {
        return SocketClient(instanceName, std::forward<Args>(socketContextFactoryArgs)...);
    }

} // namespace core::socket::stream

#endif // CORE_SOCKET_STREAM_SOCKETCLIENT_H
