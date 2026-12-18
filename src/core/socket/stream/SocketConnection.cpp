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

#include "core/socket/stream/SocketConnection.h"

#include "core/EventReceiver.h"
#include "core/State.h"
#include "core/socket/stream/SocketContext.h"
#include "core/socket/stream/SocketContextFactory.h"
#include "net/config/ConfigInstance.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/Logger.h"

#include <ctime>
#include <iomanip>
#include <optional>
#include <sstream>
#include <utility>
#include <vector>
struct tm;

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace core::socket::stream {

    SocketConnection::SocketConnection(int fd,
                                       std::uint64_t connectionId,
                                       const std::string& instanceName,
                                       const net::config::ConfigInstance* config)
        : instanceName(instanceName)
        , connectionId(connectionId)
        , connectionName("[" + std::to_string(fd) + "]" + (!instanceName.empty() ? " " + instanceName : ""))
        , logScope(logger::LogOrigin::Framework,
                   logger::LogBoundary::Connection,
                   "core.socket.stream",
                   instanceName.empty() ? std::nullopt : std::optional<std::string>(instanceName),
                   config != nullptr ? config->getLogRole() : std::nullopt,
                   std::to_string(connectionId))
        , onlineSinceTimePoint(std::chrono::system_clock::now())
        , config(config) {
    }

    SocketConnection::~SocketConnection() {
    }

    void SocketConnection::recordDisconnectError(int errnum) {
        if (disconnectError == 0) {
            disconnectError = errnum;
        }
    }

    void SocketConnection::closeWithError(int errnum) {
        recordDisconnectError(errnum);
        close();
    }

    int SocketConnection::getDisconnectError() const noexcept {
        return disconnectError;
    }

    void SocketConnection::setSocketContext(const std::shared_ptr<SocketContextFactory>& socketContextFactory) {
        SocketContext* socketContext = socketContextFactory->create(this);

        if (socketContext != nullptr) {
            log().debug("SocketContext created successful");
            setSocketContext(socketContext);
        } else {
            log().error("SocketContext failed to create");
            close();
        }
    }

    void SocketConnection::setSocketContext(SocketContext* socketContext) {
        if (this->socketContext == nullptr) {
            this->socketContext = socketContext;

            socketContext->attach();
        } else if (newSocketContext != socketContext) {
            log().debug("SocketContext: switch");
            if (newSocketContext != nullptr) {
                alive.reset();
                delete newSocketContext;
            }
            newSocketContext = socketContext == this->socketContext ? nullptr : socketContext;
        }
    }

    void SocketConnection::setSocketContext(SocketContext* selected, const std::function<void()>& onComplete) {
        if (selected != nullptr) {
            setSocketContext(selected);
        }
        if (!alive) {
            alive = std::make_shared<bool>(true);
        }
        const std::weak_ptr owner(alive);
        core::EventReceiver::atNextTick(owner, [this, owner, selected, onComplete] {
            // A route may finish outside a read callback, with no more bytes forthcoming.
            if (selected != nullptr && newSocketContext == selected) {
                finishContextSwitch();
            }
            // Attaching the new context can invoke application code that stops the loop or releases the connection.
            if (!owner.expired() && (selected == nullptr || socketContext == selected) && core::eventLoopState() != core::State::STOPPING) {
                onComplete();
            }
        });
    }

    void SocketConnection::finishContextSwitch() {
        if (newSocketContext != nullptr) {
            socketContext->detach(SocketContext::DetachReason::ContextSwitch);
            socketContext = std::exchange(newSocketContext, nullptr);
            socketContext->attach();
            log().debug("SocketConnection: switch completed");
        }
    }

    bool SocketConnection::sendToPeer(const std::string& data) {
        return sendToPeer(data.data(), data.size());
    }

    bool SocketConnection::sentToPeer(const std::vector<uint8_t>& data) {
        return sendToPeer(reinterpret_cast<const char*>(data.data()), data.size());
    }

    bool SocketConnection::sentToPeer(const std::vector<char>& data) {
        return sendToPeer(data.data(), data.size());
    }

    const std::string& SocketConnection::getInstanceName() const {
        return instanceName;
    }

    const std::string& SocketConnection::getConnectionName() const {
        return connectionName;
    }

    std::uint64_t SocketConnection::getConnectionId() const noexcept {
        return connectionId;
    }

    logger::BoundaryLogger SocketConnection::log() const {
        // The sink-taking overload remains available for tests and custom
        // capture. Before freeze this remains dynamic; after freeze it reuses
        // the cached semantic threshold.
        if (logger::LogManager::isFrozen()) {
            const unsigned long generation = logger::LogManager::generation();
            if (!cachedLog_ || cachedLogGeneration_ != generation) {
                cachedLogGeneration_ = generation;
                cachedLog_.emplace(logScope.logger(logger::Logger::semanticSink()));
            }

            return *cachedLog_;
        }

        return logScope.logger(logger::Logger::semanticSink());
    }

    logger::BoundaryLogger
    SocketConnection::log(logger::BoundaryLogger::Sink sink, logger::LogLevel threshold, logger::BoundaryLogger::Clock clock) const {
        return logScope.logger(std::move(sink), threshold, std::move(clock));
    }

    SocketContext* SocketConnection::getSocketContext() const {
        return socketContext;
    }

    std::string SocketConnection::getOnlineSince() const {
        return timePointToString(onlineSinceTimePoint);
    }

    std::string SocketConnection::getOnlineDuration() const {
        return durationToString(onlineSinceTimePoint);
    }

    const net::config::ConfigInstance* SocketConnection::getConfigInstance() const {
        return config;
    }

    std::string SocketConnection::timePointToString(const std::chrono::time_point<std::chrono::system_clock>& timePoint) {
        const std::time_t time = std::chrono::system_clock::to_time_t(timePoint);
        const std::tm* tm_ptr = std::gmtime(&time);

        char buffer[100];
        std::string onlineSince = "Formatting error";

        // Format: "2025-02-02 14:30:00"
        if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", tm_ptr) > 0) {
            onlineSince = std::string(buffer) + " UTC";
        }

        return onlineSince;
    }

    std::string SocketConnection::durationToString(const std::chrono::time_point<std::chrono::system_clock>& bevore,
                                                   const std::chrono::time_point<std::chrono::system_clock>& later) {
        using seconds_duration_type = std::chrono::duration<std::chrono::seconds::rep>::rep;

        const seconds_duration_type totalSeconds = std::chrono::duration_cast<std::chrono::seconds>(later - bevore).count();

        // Compute days, hours, minutes, and seconds
        const seconds_duration_type days = totalSeconds / 86400; // 86400 seconds in a day
        seconds_duration_type remainder = totalSeconds % 86400;
        const seconds_duration_type hours = remainder / 3600;
        remainder = remainder % 3600;
        const seconds_duration_type minutes = remainder / 60;
        const seconds_duration_type seconds = remainder % 60;

        // Format the components into a string using stringstream
        std::ostringstream oss;
        if (days > 0) {
            oss << days << " day" << (days == 1 ? "" : "s") << ", ";
        }

        oss << std::setw(2) << std::setfill('0') << hours << ":" << std::setw(2) << std::setfill('0') << minutes << ":" << std::setw(2)
            << std::setfill('0') << seconds;

        return std::move(oss).str();
    }

} // namespace core::socket::stream
