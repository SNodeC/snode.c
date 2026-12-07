// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#ifndef CORE_SOCKET_STREAM_SOCKETADDRESSES_HPP
#define CORE_SOCKET_STREAM_SOCKETADDRESSES_HPP

#include "core/socket/State.h"
#include "log/SemanticLogger.h"

#include <cerrno>
#include <functional>

namespace core::socket::stream {

    template <typename SocketAddress, typename PhysicalSocket, typename Config>
    void getLocalSocketAddress(PhysicalSocket& physicalSocket,
                               Config& config,
                               const logger::BoundaryLogger& log,
                               const std::function<void(const SocketAddress&)>& onResolved) {
        typename SocketAddress::SockAddr localSockAddr{};
        typename SocketAddress::SockLen localSockAddrLen = sizeof(localSockAddr);

        if (physicalSocket.getSockName(localSockAddr, localSockAddrLen) == 0) {
            config->Local::getSocketAddress(
                localSockAddr, localSockAddrLen, [log, onResolved](const SocketAddress& address, const core::socket::State& state) {
                    if (state != core::socket::State::OK) {
                        log.warn("PeerAddress (local): {}", state.what());
                    }
                    onResolved(address);
                });
        } else {
            const int errnum = errno;
            log.sysError(logger::LogLevel::Warn, errnum, "PeerAddress (local) not retrievable");
            onResolved(SocketAddress{});
        }
    }

    template <typename SocketAddress, typename PhysicalSocket, typename Config>
    void getRemoteSocketAddress(PhysicalSocket& physicalSocket,
                                Config& config,
                                const logger::BoundaryLogger& log,
                                const std::function<void(const SocketAddress&)>& onResolved) {
        typename SocketAddress::SockAddr remoteSockAddr{};
        typename SocketAddress::SockLen remoteSockAddrLen = sizeof(remoteSockAddr);

        if (physicalSocket.getPeerName(remoteSockAddr, remoteSockAddrLen) == 0) {
            config->Remote::getSocketAddress(
                remoteSockAddr, remoteSockAddrLen, [log, onResolved](const SocketAddress& address, const core::socket::State& state) {
                    if (state != core::socket::State::OK) {
                        log.warn("PeerAddress (remote): {}", state.what());
                    }
                    onResolved(address);
                });
        } else {
            const int errnum = errno;
            log.sysError(logger::LogLevel::Warn, errnum, "PeerAddress (remote) not retrievable");
            onResolved(SocketAddress{});
        }
    }

} // namespace core::socket::stream

#endif // CORE_SOCKET_STREAM_SOCKETADDRESSES_HPP
