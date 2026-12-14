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

#include "mcp/server/SocketContext.h"

#include "Log.h"
#include "core/socket/stream/SocketConnection.h"
#include "core/socket/stream/SocketContext.h"
#include "mcp/Types.h"
#include "mcp/server/Config.h"
#include "mcp/server/Mcp.h"
#include "mcp/server/Types.h"
#include "mcp/server/detail/Server.h"

#include <map>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <algorithm>
#include <cerrno>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace mcp::server {

    SocketContext::SocketContext(core::socket::stream::SocketConnection* connection, Server& server, Config& config)
        : SocketContext(connection,
                        config,
                        new Mcp(
                            detail::Access::registry(server),
                            config.getDeadline(),
                            [this](const Json& value, bool) {
                                return !value.is_null() && writeMessage(value);
                            },
                            {},
                            {},
                            {},
                            config.getMaximumMessageBytes(),
                            config.getPageSize(),
                            std::min(config.getMaximumMessageBytes(), config.getMaximumOutputBytes() - 1))) {
    }

    SocketContext::SocketContext(core::socket::stream::SocketConnection* connection, Config& config, Mcp* protocol)
        : Super(connection, protocol)
        , config(config)
        , protocol(protocol) {
    }

    SocketContext::~SocketContext() = default;

    void SocketContext::sendMessage(const std::string& message) {
        writeMessage(protocol->wire(Json::parse(message)));
    }

    bool SocketContext::writeMessage(const Json& value) {
        auto* connection = core::socket::stream::SocketContext::getSocketConnection();
        bool accepted = false;
        if (connection->getDisconnectError() == 0) {
            const auto before = connection->getTotalQueued();
            const auto queued = before - connection->getTotalSent();
            const auto limit = config.getMaximumOutputBytes();
            std::string bytes;
            const bool original = Mcp::serialize(value, limit - 1, bytes);
            if (bytes.size() + 1 > limit - std::min(queued, limit)) {
                snode::log::framework("mcp.server", snode::log::Boundary::Context).error() << "stdio output limit exceeded";
                connection->closeWithError(bytes.size() + 1 > limit ? EMSGSIZE : ENOBUFS);
                protocol->onSignal(0);
            } else {
                Super::sendMessage(bytes);
                accepted = original && connection->getTotalQueued() != before;
            }
        }
        return accepted;
    }

} // namespace mcp::server
