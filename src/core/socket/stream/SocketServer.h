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

#ifndef CORE_SOCKET_STREAM_SOCKETSERVERNEW_H
#define CORE_SOCKET_STREAM_SOCKETSERVERNEW_H

#include "Log.h"
#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "core/socket/Socket.h"                      // IWYU pragma: export
#include "core/socket/State.h"                       // IWYU pragma: export
#include "core/socket/stream/ServerFlowController.h" // IWYU pragma: export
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
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream {

    template <typename SocketAcceptorT, typename SocketContextFactoryT, typename... Args>
        requires std::is_base_of_v<core::eventreceiver::AcceptEventReceiver, SocketAcceptorT> &&
                 std::is_base_of_v<core::socket::stream::SocketContextFactory, SocketContextFactoryT>
    class SocketServer : public core::socket::Socket<typename SocketAcceptorT::Config> {
    private:
        using SocketAcceptor = SocketAcceptorT;
        using SocketContextFactory = SocketContextFactoryT;

        using Super = core::socket::Socket<typename SocketAcceptor::Config>;

    public:
        using SocketConnection = typename SocketAcceptor::SocketConnection;
        using SocketAddress = typename SocketAcceptor::SocketAddress;
        using Config = typename SocketAcceptor::Config;
        using FlowHandle = std::shared_ptr<ServerFlowController>;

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
        SocketServer(const std::string& name,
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

        SocketServer(const std::function<void(SocketConnection*)>& onConnect,
                     const std::function<void(SocketConnection*)>& onConnected,
                     const std::function<void(SocketConnection*)>& onDisconnect,
                     Args&&... args)
            : SocketServer("", onConnect, onConnected, onDisconnect, std::forward<Args>(args)...) {
        }

        SocketServer(const std::string& name, Args&&... args)
            : SocketServer(name, {}, {}, {}, std::forward<Args>(args)...) {
        }

        explicit SocketServer(Args&&... args)
            : SocketServer("", std::forward<Args>(args)...) {
        }

    private:
        using Status = std::function<void(const SocketAddress&, core::socket::State)>;

        void realListen(const FlowHandle& flow,
                        const Status& onStatus,
                        unsigned int tries,
                        double retryTimeoutScale,
                        const std::vector<SocketAddress>& retry = {},
                        std::size_t requested = 0) const {
            flow->startFlow([*this, flow, onStatus, tries, retryTimeoutScale, retry, requested] {
                if (this->config->Instance::getParent() == nullptr && this->config->Instance::getRequired()) {
                    log().critical("required");
                } else if (core::SNodeC::state() == core::State::RUNNING) {
                    log().debug("Initiating listen");
                    if (this->config->getDisabled()) {
                        snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                            << this->config->getInstanceName() << ": disabled";
                        onStatus({}, core::socket::State(core::socket::State::DISABLED, __FILE__, __LINE__));
                    } else if (retry.empty()) {
                        snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                            << this->config->getInstanceName() << " Listen: starting";
                        this->config->Local::getSocketAddress([*this, flow, onStatus, tries, retryTimeoutScale](
                                                                  const std::vector<SocketAddress>& addresses, core::socket::State state) {
                            if (!flow->isTerminated() && core::SNodeC::state() == core::State::RUNNING) {
                                if (state == core::socket::State::OK) {
                                    listenAddresses(flow, onStatus, tries, retryTimeoutScale, addresses, addresses.size());
                                } else {
                                    log().error("{}", state.what());
                                    log().debug("listener start failed");
                                    onStatus({}, state);
                                    if (state == core::socket::State::ERROR || this->config->getRetryOnFatal()) {
                                        retryListen(flow, onStatus, tries, retryTimeoutScale, {}, 0);
                                    } else if (!flow->isTerminated()) {
                                        flow->terminateFlow();
                                    }
                                }
                            }
                        });
                    } else {
                        listenAddresses(flow, onStatus, tries, retryTimeoutScale, retry, requested);
                    }
                }
            });
        }

        void listenAddresses(const FlowHandle& flow,
                             const Status& onStatus,
                             unsigned int tries,
                             double retryTimeoutScale,
                             const std::vector<SocketAddress>& addresses,
                             std::size_t requested) const {
            const bool all = this->config->getListenAll();
            std::vector<SocketAddress> failed;
            std::size_t successes = flow->acceptEventReceivers.size();
            for (std::size_t i = 0;
                 i < addresses.size() && (all || successes == 0) && !flow->isTerminated() && core::SNodeC::state() == core::State::RUNNING;
                 ++i) {
                if (i != 0) {
                    snode::log::framework("core.socket", snode::log::Boundary::Connection).info()
                        << this->config->getInstanceName() << ": Using next SocketAddress: " << addresses[i].toString();
                }
                auto acceptor = std::make_unique<SocketAcceptor>(
                    sharedContext->socketContextFactory,
                    sharedContext->onConnect,
                    sharedContext->onConnected,
                    sharedContext->onDisconnect,
                    [flow](auto* receiver) {
                        flow->observeAcceptEventReceiver(receiver);
                    },
                    [&](const SocketAddress& address, core::socket::State state) {
                        if (state == core::socket::State::OK) {
                            ++successes;
                        } else if (state == core::socket::State::ERROR ||
                                   (state == core::socket::State::FATAL && this->config->getRetryOnFatal())) {
                            failed.push_back(addresses[i]);
                        }
                        state &= ~core::socket::State::NO_RETRY;
                        state.successfulCount = successes;
                        state.requestedCount = requested;
                        onStatus(address, state);
                    },
                    [context = sharedContext] {
                        return context->allocateConnectionId();
                    },
                    this->config,
                    [flow] {
                        return flow->isTerminated();
                    });
                if (acceptor->init(addresses[i])) {
                    acceptor.release();
                }
            }
            if ((all || successes == 0) && !failed.empty()) {
                retryListen(flow, onStatus, tries, retryTimeoutScale, failed, requested);
            } else if (successes == 0 && !flow->isTerminated() && core::SNodeC::state() == core::State::RUNNING) {
                flow->terminateFlow();
            }
        }

        void retryListen(const FlowHandle& flow,
                         const Status& onStatus,
                         unsigned int tries,
                         double retryTimeoutScale,
                         const std::vector<SocketAddress>& failed,
                         std::size_t requested) const {
            const auto& config = this->config;
            if (!flow->isTerminated() && core::SNodeC::state() == core::State::RUNNING) {
                if (config->getRetry() && flow->isRetryEnabled() && (config->getRetryTries() == 0 || tries < config->getRetryTries())) {
                    double relativeRetryTimeout = config->getRetryTimeout() * retryTimeoutScale;
                    if (const double limit = config->getRetryLimit(); limit > 0) {
                        relativeRetryTimeout = std::min(relativeRetryTimeout, limit);
                    }
                    relativeRetryTimeout -=
                        utils::Random::getInRange(-config->getRetryJitter(), config->getRetryJitter()) * relativeRetryTimeout / 100.;
                    log().trace("Retry listen in {} seconds", relativeRetryTimeout);
                    flow->armRetryTimer(relativeRetryTimeout, [*this, flow, onStatus, tries, retryTimeoutScale, failed, requested] {
                        if (!this->config->getRetry()) {
                            flow->cancelRetryTimer();
                            log().trace("Retry listen disabled during wait");
                        } else if (flow->dispatchRetry()) {
                            realListen(flow, onStatus, tries + 1, retryTimeoutScale * this->config->getRetryBase(), failed, requested);
                        }
                    });
                } else if (flow->acceptEventReceivers.empty()) {
                    flow->terminateFlow();
                }
            }
        }

    public:
        // Every explicit call starts an independent flow. Runtime callbacks retain
        // it even when the caller discards this optional control handle.
        FlowHandle listen(const std::function<void(const SocketAddress&, core::socket::State)>& onStatus) const {
            auto flow = std::make_shared<ServerFlowController>(this->config->getInstanceName());
            flow->setOnFlowTerminated([context = sharedContext, log = this->log()](ServerFlowController* finished) {
                log.info("Flow terminated: endpoint-connections={} retries={} flow={}",
                         context->connectionsCreated,
                         finished->getRetryCount(),
                         finished->getId());
            });
            realListen(flow, onStatus, 0, 1);
            return flow;
        }

        FlowHandle listen(const SocketAddress& localAddress,
                          const std::function<void(const SocketAddress&, core::socket::State)>& onStatus) const {
            Super::config->Local::setSocketAddress(localAddress);

            return listen(onStatus);
        }

        FlowHandle listen(const SocketAddress& localAddress,
                          int backlog,
                          const std::function<void(const SocketAddress&, core::socket::State)>& onStatus) const {
            Super::config->Local::setBacklog(backlog);

            return listen(localAddress, onStatus);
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

        std::function<void(SocketConnection*)>& getOnConnect() const {
            return sharedContext->onConnect;
        }

        const SocketServer& setOnConnect(const std::function<void(SocketConnection*)>& onConnect, bool initialize = false) const {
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

        const SocketServer& setOnConnected(const std::function<void(SocketConnection*)>& onConnected, bool initialize = false) const {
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

        SocketServer& setOnDisconnect(const std::function<void(SocketConnection*)>& onDisconnect, bool initialize = false) {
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
                                         logger::LogRole::Server,
                                         std::nullopt);
        }

        logger::LogScopeOwner logScope;
        std::shared_ptr<Context> sharedContext;
    };

    template <typename SocketServer, typename... Args>
    SocketServer Server(const std::string& instanceName,
                        const std::function<void(typename SocketServer::Config*)>& configurator,
                        Args&&... socketContextFactoryArgs) {
        const SocketServer socketServer(instanceName, std::forward<Args>(socketContextFactoryArgs)...);

        configurator(socketServer.getConfig());

        return socketServer;
    }

    template <
        typename SocketServer,
        typename... Args,
        typename = std::enable_if_t<not std::is_invocable_v<std::tuple_element_t<0, std::tuple<Args...>>, typename SocketServer::Config*>>>
    SocketServer Server(const std::string& instanceName, Args&&... socketContextFactoryArgs) {
        return SocketServer(instanceName, std::forward<Args>(socketContextFactoryArgs)...);
    }

} // namespace core::socket::stream

#endif // CORE_SOCKET_STREAM_SOCKETSERVERNEW_H
