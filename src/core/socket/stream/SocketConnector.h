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

#ifndef CORE_SOCKET_STREAM_SOCKETCONNECTOR_H
#define CORE_SOCKET_STREAM_SOCKETCONNECTOR_H

#include "core/eventreceiver/ConnectEventReceiver.h" // IWYU pragma: export
#include "core/socket/State.h"
#include "log/LogScopeOwner.h"
#include "log/Logger.h"

namespace core::socket::stream {
    class SocketContextFactory;
}

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream {

    template <typename PhysicalSocketClientT,
              typename ConfigT,
              template <typename PhysicalSocketClient, typename Config> typename SocketConnectionT>
    class SocketConnector : protected core::eventreceiver::ConnectEventReceiver {
    private:
        using PhysicalClientSocket = PhysicalSocketClientT;

    protected:
        using Config = ConfigT;
        using SocketAddress = typename PhysicalClientSocket::SocketAddress;
        using SocketConnection = SocketConnectionT<PhysicalClientSocket, Config>;

    public:
        SocketConnector(
            const std::function<void(SocketConnection*)>& onConnect,
            const std::function<void(SocketConnection*)>& onConnected,
            const std::function<void(SocketConnection*)>& onDisconnect,
            const std::function<void(core::eventreceiver::ConnectEventReceiver*)>& onInitState,
            const std::function<void(const SocketAddress&, core::socket::State)>& onStatus,
            const std::function<std::uint64_t()>& allocateConnectionId,
            const std::shared_ptr<Config>& config,
            const std::function<bool()>& isFlowTerminated = [] {
                return false;
            });

        SocketConnector(const SocketConnector& socketConnector);

        ~SocketConnector() override;

        virtual void init();

        logger::BoundaryLogger log() const {
            // Round 6 backend-backed default semantic logger.
            // Migration 02 keeps SocketConnector production logging on this object-owned semantic scope.
            // The sink-taking overload remains available for tests and custom capture.
            // Production default logger uses the frozen startup semantic policy as its local threshold.
            return logScope.logger(logger::Logger::semanticSink());
        }

        logger::BoundaryLogger log(logger::BoundaryLogger::Sink sink,
                                   logger::LogLevel threshold = logger::LogLevel::Trace,
                                   logger::BoundaryLogger::Clock clock = {}) const {
            return logScope.logger(std::move(sink), threshold, std::move(clock));
        }

    protected:
        virtual void useNextSocketAddress() = 0;

        std::shared_ptr<SocketConnector> holdForLookup() {
            observed();
            return std::shared_ptr<SocketConnector>(this, [alive = std::weak_ptr(resolvingPeer)](SocketConnector* requester) {
                if (!alive.expired()) {
                    requester->unObserved();
                }
            });
        }

    private:
        static core::socket::State connectErrorState(int errnum);

        void startAttempt();
        void finishAttempt(const char* outcome);
        void finishAttempt(const char* outcome, const SocketAddress& socketAddress, core::socket::State state);

        void connectEvent() final;
        void establishConnection();

        std::shared_ptr<bool> resolvingPeer = std::make_shared<bool>(false);

        void unobservedEvent() final;
        void connectTimeout() final;

    protected:
        void destruct() final;

    private:
        PhysicalClientSocket physicalClientSocket;
        std::shared_ptr<const std::vector<SocketAddress>> remoteAddresses;
        std::size_t addressIndex = 0;

    protected:
        std::function<void(SocketConnection*)> onConnect;
        std::function<void(SocketConnection*)> onConnected;
        std::function<void(SocketConnection*)> onDisconnect;
        std::function<bool()> isFlowTerminated;
        std::function<void(core::eventreceiver::ConnectEventReceiver*)> onInitState;

        std::function<void(const SocketAddress&, core::socket::State)> onStatus;
        std::function<std::uint64_t()> allocateConnectionId;

        static logger::LogScopeOwner makeLogScope(const std::string& instanceName) {
            return logger::LogScopeOwner(logger::LogOrigin::Framework,
                                         logger::LogBoundary::Instance,
                                         "core.socket.stream",
                                         instanceName.empty() ? std::nullopt : std::optional<std::string>(instanceName),
                                         logger::LogRole::Client,
                                         std::nullopt);
        }

        logger::LogScopeOwner logScope;
        std::shared_ptr<Config> config = nullptr;
        bool attemptActive{false};
    };

} // namespace core::socket::stream

#endif // CORE_SOCKET_STREAM_SOCKETCONNECTOR_H
