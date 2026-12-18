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
#include "core/socket/stream/SocketAddresses.hpp"
#include "core/socket/stream/SocketConnector.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "utils/PreserveErrno.h"

#include <cstdint>
#include <iomanip>
#include <string>
#include <utility>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace core::socket::stream {

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    SocketConnector<PhysicalSocketClient, Config, SocketConnection>::SocketConnector(
        const std::function<void(SocketConnection*)>& onConnect,
        const std::function<void(SocketConnection*)>& onConnected,
        const std::function<void(SocketConnection*)>& onDisconnect,
        const std::function<void(core::eventreceiver::ConnectEventReceiver*)>& onInitState,
        const std::function<void(const SocketAddress&, core::socket::State)>& onStatus,
        const std::function<std::uint64_t()>& allocateConnectionId,
        const std::shared_ptr<Config>& config,
        const std::function<bool()>& isFlowTerminated)
        : core::eventreceiver::ConnectEventReceiver(config->getInstanceName() + " SocketConnector", 0)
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

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    SocketConnector<PhysicalSocketClient, Config, SocketConnection>::~SocketConnector() {
        finishAttempt("connection attempt cancelled");
        onInitState(this);
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    bool SocketConnector<PhysicalSocketClient, Config, SocketConnection>::init(SocketAddress local, const SocketAddress& remote) {
        startAttempt();
        remoteAddress = remote;
        auto logger = snode::log::framework("core.socket", snode::log::Boundary::Connection);
        if (physicalClientSocket.open(config->getSocketOptions(), PhysicalClientSocket::Flags::NONBLOCK) < 0) {
            const int error = errno;
            logger.systemError(snode::log::Level::Debug, error) << config->getInstanceName() << " open " << local.toString();
            finishAttempt("connection attempt failed", remote, connectErrorState(error));
        } else {
            logger.trace() << config->getInstanceName() << " open " << local.toString() << ": success";
            if (physicalClientSocket.bind(local) < 0) {
                const int error = errno;
                logger.systemError(snode::log::Level::Debug, error) << config->getInstanceName() << " bind " << local.toString();
                finishAttempt("connection attempt failed", remote, connectErrorState(error));
            } else {
                const std::string configured = local.toString();
                const std::string effective = physicalClientSocket.getBindAddress().toString();
                logger.trace() << config->getInstanceName() << " bind " << configured
                               << (configured == effective ? "" : " (effective: " + effective + ")") << ": success";

                const int result = physicalClientSocket.connect(remoteAddress);
                const int error = errno;
                if (result < 0 && !PhysicalClientSocket::connectInProgress(error)) {
                    logger.systemError(snode::log::Level::Debug, error) << config->getInstanceName() << " connect " << remote.toString();
                    finishAttempt("connection attempt failed", remote, connectErrorState(error));
                } else {
                    logger.trace() << config->getInstanceName() << " connect " << remote.toString() << ": success";
                    if (result == 0) {
                        establishConnection();
                    } else if (enable(physicalClientSocket.getFd())) {
                        logger.debug() << config->getInstanceName() << " enable " << remote.toString(false) << ": success";
                        setTimeout(config->getConnectTimeout());
                    } else {
                        const int registrationError = errno;
                        logger.error() << config->getInstanceName() << " enable " << remote.toString()
                                       << ": failed. No valid descriptor created";
                        finishAttempt("connection attempt failed", remote, connectErrorState(registrationError));
                    }
                }
            }
        }
        if (isEnabled()) {
            onInitState(this);
        }
        return getRegisteredFd() >= 0;
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::connectEvent() {
        int error = 0;
        if (physicalClientSocket.getSockError(error) != 0) {
            const int errnum = errno;
            snode::log::framework("core.socket", snode::log::Boundary::Connection).systemError(snode::log::Level::Debug, errnum)
                << config->getInstanceName() << " getsockopt syscall error: '" << remoteAddress.toString() << "'";
            disable();
            finishAttempt("connection attempt failed", remoteAddress, connectErrorState(errnum));
        } else if (error == 0) {
            establishConnection();
        } else if (PhysicalClientSocket::connectInProgress(error)) {
            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                << config->getInstanceName() << " connect " << remoteAddress.toString() << ": in progress:";
        } else {
            snode::log::framework("core.socket", snode::log::Boundary::Connection).systemError(snode::log::Level::Debug, error)
                << config->getInstanceName() << " connect '" << remoteAddress.toString() << "'";
            disable();
            finishAttempt("connection attempt failed", remoteAddress, connectErrorState(error));
        }
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::establishConnection() {
        if (isEnabled()) {
            suspend();
            setTimeout(TIMEOUT::DISABLE);
        }
        *resolvingPeer = true;
        const std::weak_ptr pending = resolvingPeer;
        getLocalSocketAddress<SocketAddress>(physicalClientSocket, config, log(), [this, pending](const SocketAddress& local) {
            if (!pending.expired() && !isFlowTerminated() && core::eventLoopState() != core::State::STOPPING &&
                (getRegisteredFd() < 0 || isEnabled())) {
                getRemoteSocketAddress<SocketAddress>(
                    physicalClientSocket, config, log(), [this, pending, local](const SocketAddress& remote) {
                        if (!pending.expired() && !isFlowTerminated() && core::eventLoopState() != core::State::STOPPING &&
                            (getRegisteredFd() < 0 || isEnabled())) {
                            *resolvingPeer = false;
                            SocketConnection* socketConnection = new SocketConnection(
                                std::move(physicalClientSocket), local, remote, onDisconnect, allocateConnectionId(), config);

                            const bool active = socketConnection->activate();
                            const int activationError = errno;
                            if (active) {
                                snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                    << config->getInstanceName() << " connect " << remoteAddress.toString() << ": success";
                                snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                    << "  " << socketConnection->getLocalAddress().toString() << " -> "
                                    << socketConnection->getRemoteAddress().toString();

                                finishAttempt("connection attempt succeeded", remoteAddress, core::socket::STATE_OK);

                                socketConnection->log().info("transport connected");

                                onConnect(socketConnection);
                                onConnected(socketConnection);
                            } else {
                                finishAttempt("connection attempt failed", remoteAddress, connectErrorState(activationError));
                            }

                            if (isEnabled()) {
                                disable();
                            }
                        }
                    });
            }
        });
        if (*resolvingPeer && getRegisteredFd() < 0) {
            if (enable(physicalClientSocket.getFd())) {
                suspend();
            } else {
                finishAttempt("connection attempt failed", remoteAddress, connectErrorState(errno));
            }
        }
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::unobservedEvent() {
        destruct();
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::connectTimeout() {
        snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
            << config->getInstanceName() << " connect timeout '" << remoteAddress.toString() << "'";
        core::eventreceiver::ConnectEventReceiver::connectTimeout();
        finishAttempt("connection attempt timed out", remoteAddress, connectErrorState(ETIMEDOUT));
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    core::socket::State SocketConnector<PhysicalSocketClient, Config, SocketConnection>::connectErrorState(int errnum) {
        const utils::PreserveErrno preserveErrno(errnum);
        int state = core::socket::State::FATAL;
        switch (errnum) {
            case ENOMEM:
            case ENOBUFS:
            case EMFILE:
            case ENFILE:
            case EADDRINUSE:
            case EADDRNOTAVAIL:
            case ECONNREFUSED:
            case ENETUNREACH:
            case ENOENT:
            case EHOSTDOWN:
            case EHOSTUNREACH:
            case ETIMEDOUT:
                state = core::socket::State::ERROR;
                break;
            default:
                break;
        }
        return core::socket::State(state, __FILE__, __LINE__);
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::destruct() {
        delete this;
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::startAttempt() {
        if (!attemptActive) {
            attemptActive = true;
            log().debug("connection attempt started");
        }
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::finishAttempt(const char* outcome) {
        if (std::exchange(attemptActive, false)) {
            log().debug(outcome);
        }
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::finishAttempt(const char* outcome,
                                                                                        const SocketAddress& socketAddress,
                                                                                        core::socket::State state) {
        if (std::exchange(attemptActive, false)) {
            log().debug(outcome);
            onStatus(socketAddress, state);
        }
    }

} // namespace core::socket::stream
