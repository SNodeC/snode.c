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

#ifndef CORE_SOCKET_STREAM_STDIO_PARENTENDPOINT_H
#define CORE_SOCKET_STREAM_STDIO_PARENTENDPOINT_H

#include "core/file/File.h"
#include "core/socket/stream/stdio/Endpoint.hpp" // IWYU pragma: export
#include "core/socket/stream/stdio/Launcher.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cerrno>
#include <utility>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream::stdio {

    /// Parent and child describe the process relationship. The protocol role is independent.
    /// Launch a program and connect its stdin/stdout to the stream.
    template <typename PhysicalSocket, typename ConfigT, typename Factory, typename... Args>
        requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
    class ParentEndpoint
        : public Endpoint<ParentEndpoint<PhysicalSocket, ConfigT, Factory, Args...>, PhysicalSocket, ConfigT, Factory, Args...> {
        using Super = Endpoint<ParentEndpoint<PhysicalSocket, ConfigT, Factory, Args...>, PhysicalSocket, ConfigT, Factory, Args...>;

    public:
        using typename Super::FlowHandle;
        using typename Super::SocketAddress;
        using typename Super::StatusCallback;

        explicit ParentEndpoint(const std::string& name, Args&&... args)
            : Super(name, std::forward<Args>(args)...) {
        }

        FlowHandle launch(const StatusCallback& onStatus) const {
            return this->queue(
                {},
                onStatus,
                [](const ParentEndpoint& endpoint, const FlowHandle& flow, SocketAddress& binding, const StatusCallback& status) {
                    const std::string command = endpoint.config->Remote::getExec();
                    if (command.empty()) {
                        Super::reportError(flow, binding, status, EINVAL, "No program specified");
                    } else {
                        core::file::File input;
                        core::file::File output;
                        const int error = Launcher::launch(command,
                                                           flow,
                                                           endpoint.config->Remote::getTermTimeout(),
                                                           endpoint.config->Remote::getKillTimeout(),
                                                           input,
                                                           output);
                        if (error != 0) {
                            Super::reportError(flow, binding, status, error, "Program launch");
                        } else {
                            PhysicalSocket socket(input, output);
                            binding = socket.getBindAddress();
                            endpoint.establish(flow, binding, std::move(socket), status);
                        }
                    }
                });
        }

        /// Set the program default. Startup parsing restores operator values. While running, the new default
        /// takes effect immediately. Each queued launch resolves the effective command at dispatch.
        FlowHandle launch(const std::vector<std::string>& argv, const StatusCallback& onStatus) const {
            this->config->Remote::setExec(argv);

            return launch(onStatus);
        }
    };

} // namespace core::socket::stream::stdio

#endif // CORE_SOCKET_STREAM_STDIO_PARENTENDPOINT_H
