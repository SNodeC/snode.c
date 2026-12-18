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

#include "Log.h"
#include "core/State.h"
#include "core/socket/stream/SocketAcceptor.h"
#include "core/socket/stream/SocketAddresses.hpp"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "utils/PreserveErrno.h"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <string>
#include <utility>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace core::socket::stream {

    template <typename PhysicalSocketServer,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketServerT> typename SocketConnection>
    SocketAcceptor<PhysicalSocketServer, Config, SocketConnection>::SocketAcceptor(
        const std::function<void(SocketConnection*)>& onConnect,
        const std::function<void(SocketConnection*)>& onConnected,
        const std::function<void(SocketConnection*)>& onDisconnect,
        const std::function<void(core::eventreceiver::AcceptEventReceiver*)>& onInitState,
        const std::function<void(const SocketAddress&, core::socket::State)>& onStatus,
        const std::function<std::uint64_t()>& allocateConnectionId,
        const std::shared_ptr<Config>& config,
        const std::function<bool()>& isFlowTerminated)
        : core::eventreceiver::AcceptEventReceiver(config->getInstanceName() + " SocketAcceptor", 0)
        , onConnect(onConnect)
        , onConnected(onConnected)
        , onDisconnect(onDisconnect)
        , isFlowTerminated(isFlowTerminated)
        , onInitState(onInitState)
        , onStatus(onStatus)
        , allocateConnectionId(allocateConnectionId)
        , logScope(makeLogScope(config->getInstanceName()))
        , config(config) {
    }

    template <typename PhysicalSocketServer,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketServerT> typename SocketConnection>
    SocketAcceptor<PhysicalSocketServer, Config, SocketConnection>::SocketAcceptor(const SocketAcceptor& socketAcceptor)
        : core::eventreceiver::AcceptEventReceiver(socketAcceptor.config->getInstanceName() + " SocketAcceptor", 0)
        , localAddresses(socketAcceptor.localAddresses)
        , addressIndex(socketAcceptor.addressIndex)
        , onConnect(socketAcceptor.onConnect)
        , onConnected(socketAcceptor.onConnected)
        , onDisconnect(socketAcceptor.onDisconnect)
        , isFlowTerminated(socketAcceptor.isFlowTerminated)
        , onInitState(socketAcceptor.onInitState)
        , onStatus(socketAcceptor.onStatus)
        , allocateConnectionId(socketAcceptor.allocateConnectionId)
        , logScope(socketAcceptor.logScope)
        , config(socketAcceptor.config) {
    }

    template <typename PhysicalSocketServer,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketServerT> typename SocketConnection>
    SocketAcceptor<PhysicalSocketServer, Config, SocketConnection>::~SocketAcceptor() {
    }

    template <typename PhysicalSocketServer,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketServerT> typename SocketConnection>
    void SocketAcceptor<PhysicalSocketServer, Config, SocketConnection>::init() {
        auto owner = holdForLookup();
        if (config->getDisabled()) {
            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug() << config->getInstanceName() << ": disabled";
            onStatus({}, core::socket::STATE_DISABLED);
        } else {
            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                << config->getInstanceName() << " Listen: starting";
            const auto listen = [this, owner, alive = std::weak_ptr(acceptedSockets)](const std::vector<SocketAddress>& addresses,
                                                                                      core::socket::State state) {
                if (!alive.expired() && !isFlowTerminated() && core::eventLoopState() != core::State::STOPPING) {
                    if (state == core::socket::State::OK) {
                        if (!localAddresses) {
                            localAddresses = std::make_shared<const std::vector<SocketAddress>>(addresses);
                        }
                        auto local = (*localAddresses)[addressIndex];
                        bool bindSucceeded = false;
                        if (physicalServerSocket.open(config->getSocketOptions(), PhysicalServerSocket::Flags::NONBLOCK) < 0) {
                            const int errnum = errno;
                            snode::log::framework("core.socket", snode::log::Boundary::Connection)
                                    .systemError(snode::log::Level::Error, errnum)
                                << config->getInstanceName() << " open " << local.toString();

                            switch (errnum) {
                                case EMFILE:
                                case ENFILE:
                                case ENOBUFS:
                                case ENOMEM:
                                    state = core::socket::STATE_ERROR;
                                    break;
                                default:
                                    state = core::socket::STATE_FATAL;
                                    break;
                            }
                        } else {
                            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                << config->getInstanceName() << " open " << local.toString() << ": success";

                            if (physicalServerSocket.bind(local) < 0) {
                                const int errnum = errno;
                                snode::log::framework("core.socket", snode::log::Boundary::Connection)
                                        .systemError(snode::log::Level::Error, errnum)
                                    << config->getInstanceName() << " bind " << local.toString();

                                switch (errnum) {
                                    case EADDRINUSE:

                                        state = core::socket::STATE_ERROR;
                                        break;
                                    default:

                                        state = core::socket::STATE_FATAL;
                                        break;
                                }
                            } else {
                                bindSucceeded = true;

                                const std::string configuredAddressString = local.toString();
                                const std::string effectiveBindAddressString = physicalServerSocket.getBindAddress().toString();

                                snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                    << config->getInstanceName() << " bind " << configuredAddressString
                                    << (configuredAddressString == effectiveBindAddressString
                                            ? ""
                                            : " (effective: " + effectiveBindAddressString + ")")
                                    << ": success";

                                if (physicalServerSocket.listen(config->getBacklog()) < 0) {
                                    const int errnum = errno;
                                    snode::log::framework("core.socket", snode::log::Boundary::Connection)
                                            .systemError(snode::log::Level::Error, errnum)
                                        << config->getInstanceName() << " listen " << physicalServerSocket.getBindAddress().toString();

                                    switch (errnum) {
                                        case EADDRINUSE:
                                            state = core::socket::STATE_ERROR;
                                            break;
                                        default:
                                            state = core::socket::STATE_FATAL;
                                            break;
                                    }
                                } else {
                                    snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                        << config->getInstanceName() << " listen " << physicalServerSocket.getBindAddress().toString()
                                        << ": success";

                                    if (enable(physicalServerSocket.getFd())) {
                                        snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                            << config->getInstanceName() << " enable " << physicalServerSocket.getBindAddress().toString()
                                            << ": success";
                                        log().info("listener started");
                                    } else {
                                        snode::log::framework("core.socket", snode::log::Boundary::Connection).error()
                                            << config->getInstanceName() << " enable " << physicalServerSocket.getBindAddress().toString()
                                            << ": failed. No valid descriptor created";

                                        state = core::socket::STATE(core::socket::STATE_FATAL, ECANCELED, "SocketAcceptor not enabled");
                                    }
                                }
                            }
                        }

                        if (getRegisteredFd() < 0) {
                            log().debug("listener start failed");
                        }

                        SocketAddress currentLocalAddress = bindSucceeded ? physicalServerSocket.getBindAddress() : local;
                        if (addressIndex + 1 < localAddresses->size()) {
                            ++addressIndex;
                            onStatus(currentLocalAddress, (state | core::socket::State::NO_RETRY));

                            snode::log::framework("core.socket", snode::log::Boundary::Connection).info()
                                << config->getInstanceName()
                                << ": Using next SocketAddress: " << (*localAddresses)[addressIndex].toString();

                            useNextSocketAddress();
                        } else {
                            onStatus(currentLocalAddress, state);
                        }
                        if (isEnabled()) {
                            onInitState(this);
                            setTimeout(config->getAcceptTimeout());
                        }
                    } else {
                        log().error("{}", state.what());
                        log().debug("listener start failed");
                        onStatus({}, state);
                    }
                }
            };
            if (localAddresses) {
                listen(*localAddresses, core::socket::STATE_OK);
            } else {
                config->Local::getSocketAddress(listen);
            }
        }
    }

    template <typename PhysicalSocketServer,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketServerT> typename SocketConnection>
    void SocketAcceptor<PhysicalSocketServer, Config, SocketConnection>::acceptEvent() {
        if (isEnabled()) {
            int acceptsPerTick = config->getAcceptsPerTick();

            do {
                PhysicalServerSocket connectedPhysicalSocket(physicalServerSocket.accept4(PhysicalServerSocket::Flags::NONBLOCK),
                                                             physicalServerSocket.getBindAddress());
                const int errnum = errno;

                if (connectedPhysicalSocket.isValid()) {
                    const std::uint64_t connectionId = allocateConnectionId();
                    const auto accepted = acceptedSockets->emplace(acceptedSockets->end(), std::move(connectedPhysicalSocket));
                    const std::weak_ptr pending = acceptedSockets;
                    getLocalSocketAddress<SocketAddress>(
                        *accepted, config, log(), [this, pending, accepted, connectionId](const SocketAddress& local) {
                            if (!pending.expired() && isEnabled() && core::eventLoopState() != core::State::STOPPING) {
                                getRemoteSocketAddress<SocketAddress>(
                                    *accepted, config, log(), [this, pending, accepted, connectionId, local](const SocketAddress& remote) {
                                        if (!pending.expired() && isEnabled() && core::eventLoopState() != core::State::STOPPING) {
                                            SocketConnection* socketConnection = new SocketConnection(
                                                std::move(*accepted), local, remote, onDisconnect, connectionId, config);
                                            acceptedSockets->erase(accepted);

                                            const bool active = socketConnection->activate();
                                            const int activationError = errno;
                                            if (active) {
                                                socketConnection->log().info("transport connected");

                                                snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                                    << config->getInstanceName() << " accept "
                                                    << physicalServerSocket.getBindAddress().toString() << ": success";
                                                snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                                    << "  " << socketConnection->getRemoteAddress().toString() << " -> "
                                                    << socketConnection->getLocalAddress().toString();

                                                onConnect(socketConnection);
                                                onConnected(socketConnection);
                                            } else {
                                                snode::log::framework("core.socket", snode::log::Boundary::Connection)
                                                        .systemError(snode::log::Level::Warning, activationError)
                                                    << config->getInstanceName() << " connection activation failed";
                                            }
                                        }
                                    });
                            }
                        });
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    acceptsPerTick = 0;
                } else if (errno != EINTR) {
                    const int errnum = errno;
                    if (errnum == EMFILE || errnum == ENFILE) {
                        suspend();
                        setTimeout(1);
                    }
                    snode::log::framework("core.socket", snode::log::Boundary::Connection).systemError(snode::log::Level::Warning, errnum)
                        << config->getInstanceName() << " accept " << physicalServerSocket.getBindAddress().toString();
                }
            } while (--acceptsPerTick > 0 && isEnabled() && !isSuspended());
        }
    }

    template <typename PhysicalSocketServer,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketServerT> typename SocketConnection>
    void SocketAcceptor<PhysicalSocketServer, Config, SocketConnection>::unobservedEvent() {
        if (getRegisteredFd() >= 0) {
            log().info("listener stopped");
        }
        destruct();
    }

    template <typename PhysicalSocketServer,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketServerT> typename SocketConnection>
    void SocketAcceptor<PhysicalSocketServer, Config, SocketConnection>::destruct() {
        if (!config->getDisabled()) {
            onInitState(this);
        }

        delete this;
    }

} // namespace core::socket::stream
