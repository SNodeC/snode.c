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

    template <typename PhysicalSocketServer,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketServerT> typename SocketConnection>
    SocketConnector<PhysicalSocketServer, Config, SocketConnection>::SocketConnector(const SocketConnector& socketConnector)
        : core::eventreceiver::ConnectEventReceiver(socketConnector.config->getInstanceName() + " SocketConnector", 0)
        , remoteAddresses(socketConnector.remoteAddresses)
        , addressIndex(socketConnector.addressIndex)
        , onConnect(socketConnector.onConnect)
        , onConnected(socketConnector.onConnected)
        , onDisconnect(socketConnector.onDisconnect)
        , isFlowTerminated(socketConnector.isFlowTerminated)
        , onInitState(socketConnector.onInitState)
        , onStatus(socketConnector.onStatus)
        , allocateConnectionId(socketConnector.allocateConnectionId)
        , logScope(socketConnector.logScope)
        , config(socketConnector.config)
        , attemptActive(false) {
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    SocketConnector<PhysicalSocketClient, Config, SocketConnection>::~SocketConnector() {
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::init() {
        auto owner = holdForLookup();
        if (config->getDisabled()) {
            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug() << config->getInstanceName() << ": disabled";
            onStatus({}, core::socket::STATE_DISABLED);
        } else {
            startAttempt();
            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                << config->getInstanceName() << " Connect: starting";
            config->Local::getSocketAddress([this, owner, alive = std::weak_ptr(resolvingPeer)](
                                                const std::vector<SocketAddress>& localAddresses, core::socket::State localState) {
                if (!alive.expired() && !isFlowTerminated() && core::eventLoopState() != core::State::STOPPING) {
                    if (localState == core::socket::State::OK) {
                        auto connect = [this, owner, alive, configuredLocalAddress = localAddresses.front()](
                                           const std::vector<SocketAddress>& addresses, core::socket::State state) mutable {
                            if (!alive.expired() && !isFlowTerminated() && core::eventLoopState() != core::State::STOPPING) {
                                if (state == core::socket::State::OK) {
                                    if (!remoteAddresses) {
                                        remoteAddresses = std::make_shared<const std::vector<SocketAddress>>(addresses);
                                    }
                                    auto remote = (*remoteAddresses)[addressIndex];
                                    if (physicalClientSocket.open(config->getSocketOptions(), PhysicalClientSocket::Flags::NONBLOCK) < 0) {
                                        const int errnum = errno;
                                        snode::log::framework("core.socket", snode::log::Boundary::Connection)
                                                .systemError(snode::log::Level::Debug, errnum)
                                            << config->getInstanceName() << " open " << configuredLocalAddress.toString();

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

                                        finishAttempt("connection attempt failed", configuredLocalAddress, state);
                                    } else {
                                        snode::log::framework("core.socket", snode::log::Boundary::Connection).trace()
                                            << config->getInstanceName() << " open " << configuredLocalAddress.toString() << ": success";

                                        if (physicalClientSocket.bind(configuredLocalAddress) < 0) {
                                            const int errnum = errno;
                                            snode::log::framework("core.socket", snode::log::Boundary::Connection)
                                                    .systemError(snode::log::Level::Debug, errnum)
                                                << config->getInstanceName() << " bind " << configuredLocalAddress.toString();

                                            switch (errnum) {
                                                case EADDRINUSE:
                                                    state = core::socket::STATE_ERROR;
                                                    break;
                                                default:
                                                    state = core::socket::STATE_FATAL;
                                                    break;
                                            }

                                            finishAttempt("connection attempt failed", configuredLocalAddress, state);
                                        } else {
                                            const std::string configuredLocalAddressString = configuredLocalAddress.toString();
                                            const std::string effectiveBindAddressString = physicalClientSocket.getBindAddress().toString();

                                            snode::log::framework("core.socket", snode::log::Boundary::Connection).trace()
                                                << config->getInstanceName() << " bind " << configuredLocalAddressString
                                                << (configuredLocalAddressString == effectiveBindAddressString
                                                        ? ""
                                                        : " (effective: " + effectiveBindAddressString + ")")
                                                << ": success";

                                            const int connectResult = physicalClientSocket.connect(remote);
                                            const int errnum = errno;
                                            if (connectResult < 0 && !PhysicalClientSocket::connectInProgress(errnum)) {
                                                snode::log::framework("core.socket", snode::log::Boundary::Connection)
                                                        .systemError(snode::log::Level::Debug, errnum)
                                                    << config->getInstanceName() << " connect " << remote.toString();
                                                state = connectErrorState(errnum);

                                                if (addressIndex + 1 < remoteAddresses->size()) {
                                                    ++addressIndex;
                                                    finishAttempt(
                                                        "connection attempt failed", remote, state | core::socket::State::NO_RETRY);

                                                    snode::log::framework("core.socket", snode::log::Boundary::Connection).info()
                                                        << config->getInstanceName()
                                                        << ": Using next SocketAddress: " << (*remoteAddresses)[addressIndex].toString();

                                                    useNextSocketAddress();
                                                } else {
                                                    finishAttempt("connection attempt failed", remote, state);
                                                }
                                            } else {
                                                snode::log::framework("core.socket", snode::log::Boundary::Connection).trace()
                                                    << config->getInstanceName() << " connect " << remote.toString() << ": success";

                                                if (PhysicalClientSocket::connectInProgress(errnum)) {
                                                    if (enable(physicalClientSocket.getFd())) {
                                                        snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                                            << config->getInstanceName() << " enable " << remote.toString(false)
                                                            << ": success";
                                                    } else {
                                                        snode::log::framework("core.socket", snode::log::Boundary::Connection).error()
                                                            << config->getInstanceName() << " enable " << remote.toString()
                                                            << ": failed. No valid descriptor created";

                                                        state = core::socket::STATE(
                                                            core::socket::STATE_FATAL, ECANCELED, "SocketConnector not enabled");

                                                        finishAttempt("connection attempt failed", remote, state);
                                                    }
                                                } else {
                                                    establishConnection();
                                                }
                                            }
                                        }
                                    }
                                    if (isEnabled()) {
                                        onInitState(this);
                                        if (!*resolvingPeer) {
                                            setTimeout(config->getConnectTimeout());
                                        }
                                    }
                                } else {
                                    log().error("{}", state.what());
                                    finishAttempt("connection attempt failed", {}, state);
                                }
                            }
                        };
                        if (remoteAddresses) {
                            connect(*remoteAddresses, core::socket::STATE_OK);
                        } else {
                            config->Remote::getSocketAddress(connect);
                        }
                    } else {
                        log().error("{}", localState.what());
                        finishAttempt("connection attempt failed", {}, localState);
                    }
                }
            });
        }
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::connectEvent() {
        const auto& remote = (*remoteAddresses)[addressIndex];
        int cErrno = 0;

        if (isEnabled() && physicalClientSocket.getSockError(cErrno) == 0) { //  == 0->return valid : < 0->getsockopt failed
            const utils::PreserveErrno pe(cErrno);                           // errno = cErrno
            const int errnum = cErrno;

            if (errnum == 0) {
                establishConnection();
            } else if (PhysicalClientSocket::connectInProgress(errnum)) {
                snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                    << config->getInstanceName() << " connect " << remote.toString() << ": in progress:";
            } else {
                core::socket::State state = connectErrorState(errnum);

                if (addressIndex + 1 < remoteAddresses->size()) {
                    ++addressIndex;
                    snode::log::framework("core.socket", snode::log::Boundary::Connection).systemError(snode::log::Level::Debug, errnum)
                        << config->getInstanceName() << " connect '" << (*remoteAddresses)[addressIndex].toString();

                    finishAttempt("connection attempt failed", remote, state | core::socket::State::NO_RETRY);

                    snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                        << config->getInstanceName() << " using next SocketAddress: " << config->Remote::getSocketAddress().toString();

                    useNextSocketAddress();

                    disable();
                } else {
                    snode::log::framework("core.socket", snode::log::Boundary::Connection).systemError(snode::log::Level::Debug, errnum)
                        << config->getInstanceName() << " connect " << remote.toString();

                    finishAttempt("connection attempt failed", remote, state);

                    disable();
                }
            }
        } else {
            const int errnum = errno;
            snode::log::framework("core.socket", snode::log::Boundary::Connection).systemError(snode::log::Level::Debug, errnum)
                << config->getInstanceName() << " getsockopt syscall error: '" << remote.toString() << "'";

            finishAttempt("connection attempt failed", remote, core::socket::STATE_FATAL);
            disable();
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
            if (!pending.expired() && core::eventLoopState() != core::State::STOPPING && (getRegisteredFd() < 0 || isEnabled())) {
                getRemoteSocketAddress<SocketAddress>(
                    physicalClientSocket, config, log(), [this, pending, local](const SocketAddress& remote) {
                        if (!pending.expired() && core::eventLoopState() != core::State::STOPPING &&
                            (getRegisteredFd() < 0 || isEnabled())) {
                            *resolvingPeer = false;
                            SocketConnection* socketConnection = new SocketConnection(
                                std::move(physicalClientSocket), local, remote, onDisconnect, allocateConnectionId(), config);

                            const bool active = socketConnection->activate();
                            const int activationError = errno;
                            if (active) {
                                snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                    << config->getInstanceName() << " connect " << (*remoteAddresses)[addressIndex].toString()
                                    << ": success";
                                snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                                    << "  " << socketConnection->getLocalAddress().toString() << " -> "
                                    << socketConnection->getRemoteAddress().toString();

                                finishAttempt("connection attempt succeeded", (*remoteAddresses)[addressIndex], core::socket::STATE_OK);

                                socketConnection->log().info("transport connected");

                                onConnect(socketConnection);
                                onConnected(socketConnection);
                            } else {
                                finishAttempt(
                                    "connection attempt failed", (*remoteAddresses)[addressIndex], connectErrorState(activationError));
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
                finishAttempt("connection attempt failed", (*remoteAddresses)[addressIndex], connectErrorState(errno));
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
        const auto& remote = (*remoteAddresses)[addressIndex];
        snode::log::framework("core.socket", snode::log::Boundary::Connection).trace()
            << config->getInstanceName() << " connect timeout " << remote.toString();

        if (addressIndex + 1 < remoteAddresses->size()) {
            ++addressIndex;
            finishAttempt("connection attempt timed out");
            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                << config->getInstanceName() << " using next SocketAddress: '" << config->Remote::getSocketAddress().toString() << "'";

            useNextSocketAddress();
        } else {
            snode::log::framework("core.socket", snode::log::Boundary::Connection).debug()
                << config->getInstanceName() << " connect timeout '" << remote.toString() << "'";
            errno = ETIMEDOUT;

            finishAttempt("connection attempt timed out", remote, core::socket::STATE_ERROR);
        }

        core::eventreceiver::ConnectEventReceiver::connectTimeout();
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    core::socket::State SocketConnector<PhysicalSocketClient, Config, SocketConnection>::connectErrorState(int errnum) {
        const utils::PreserveErrno preserveErrno(errnum);
        switch (errnum) {
            case EADDRINUSE:
            case EADDRNOTAVAIL:
            case ECONNREFUSED:
            case ENETUNREACH:
            case ENOENT:
            case EHOSTDOWN:
            case EHOSTUNREACH:
            case ETIMEDOUT:
                return core::socket::STATE_ERROR;
            default:
                return core::socket::STATE_FATAL;
        }
    }

    template <typename PhysicalSocketClient,
              typename Config,
              template <typename ConfigT, typename PhysicalSocketClientT> typename SocketConnection>
    void SocketConnector<PhysicalSocketClient, Config, SocketConnection>::destruct() {
        finishAttempt("connection attempt cancelled");

        if (!config->getDisabled()) {
            onInitState(this);
        }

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
