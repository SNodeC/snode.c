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

#ifndef CORE_SOCKET_STREAM_STDIO_SERVER_H
#define CORE_SOCKET_STREAM_STDIO_SERVER_H

#include "core/socket/stream/stdio/Endpoint.hpp" // IWYU pragma: export

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <optional>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream::stdio {

    /// Establishment role: attaches to an already established connection on inherited descriptors. Exactly one connection;
    /// no accept loop. The protocol role is independent.
    template <typename PhysicalSocket, typename ConfigT, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    class Server : public Endpoint<Server<PhysicalSocket, ConfigT, Factory, Args...>, PhysicalSocket, ConfigT, Factory, Args...> {
        using Super = Endpoint<Server<PhysicalSocket, ConfigT, Factory, Args...>, PhysicalSocket, ConfigT, Factory, Args...>;

    public:
        using typename Super::FlowHandle;
        using typename Super::SocketAddress;
        using typename Super::StatusCallback;

        explicit Server(const std::string& name, Args&&... args)
            : Super(name, std::forward<Args>(args)...) {
        }

        FlowHandle attach(const StatusCallback& onStatus) const {
            return queueAttachment(std::nullopt, onStatus);
        }

        FlowHandle attach(const SocketAddress& address, const StatusCallback& onStatus) const {
            return queueAttachment(address, onStatus);
        }

        FlowHandle attach(int inputFd, int outputFd, const StatusCallback& onStatus) const {
            return attach(SocketAddress(inputFd, outputFd), onStatus);
        }

    private:
        FlowHandle queueAttachment(const std::optional<SocketAddress>& address, const StatusCallback& onStatus) const {
            return this->queue(
                address.value_or(SocketAddress{}),
                onStatus,
                [configured =
                     !address](const Server& endpoint, const FlowHandle& flow, SocketAddress& binding, const StatusCallback& status) {
                    const auto resolved = detail::whileEstablishing(
                        flow,
                        [endpoint, flow, status](const auto& addresses, const core::socket::State& state) {
                            const auto& address = addresses.front();
                            if (state == core::socket::State::OK) {
                                endpoint.establish(
                                    flow, address, PhysicalSocket(address, endpoint.config->Local::getDescriptorOwnership()), status);
                            } else {
                                endpoint.reportError(flow, address, status, EINVAL, state.what());
                            }
                        },
                        [flow, binding, status](int error, const char* message) {
                            Super::reportError(flow, binding, status, error, message);
                        });
                    if (configured) {
                        endpoint.config->Local::getSocketAddress(resolved);
                    } else {
                        binding.resolve(resolved);
                    }
                });
        }
    };

} // namespace core::socket::stream::stdio

#endif // CORE_SOCKET_STREAM_STDIO_SERVER_H
