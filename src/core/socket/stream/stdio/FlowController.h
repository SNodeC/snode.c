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

#ifndef CORE_SOCKET_STREAM_STDIO_FLOWCONTROLLER_H
#define CORE_SOCKET_STREAM_STDIO_FLOWCONTROLLER_H

#include "core/socket/stream/FlowController.h" // IWYU pragma: export

// IWYU pragma: no_include "core/socket/stream/FlowController.hpp"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>

namespace core::socket::stream {
    class SocketContextFactory;
    namespace stdio {
        template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
            requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
        class Endpoint; // IWYU pragma: keep

        template <typename PhysicalSocket, typename Config>
        class SocketConnection; // IWYU pragma: keep
    } // namespace stdio
} // namespace core::socket::stream

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream::stdio {

    class Launcher;

    struct Exited {
        int rawWaitStatus;
    };

    struct StatusUnavailable {
        int error;
    };

    struct NoChild {
        enum class Reason { Cancelled, Disabled, DescriptorOnly, SetupError };

        Reason reason;
        int error = 0;
    };

    struct Completion {
        std::variant<NoChild, Exited, StatusUnavailable> child;
        int establishmentError = 0;
    };

    class FlowController final : public core::socket::stream::FlowController<stdio::FlowController> {
    public:
        using Super = core::socket::stream::FlowController<stdio::FlowController>;
        using CompletionCallback = std::function<void(const Completion&)>;

        explicit FlowController(const std::string& instanceName);

        /// Cancel before dispatch. An executed attempt owns its stream until teardown.
        void cancel();

        /// Request graceful write shutdown, or cancel if still queued.
        void stop();

        /// Receive the attempt result once, including when registered after completion and before shutdown.
        void setOnCompleted(const CompletionCallback& callback);

    private:
        friend class Launcher;

        void terminateAsyncSubFlow() override;

        void report(NoChild outcome);
        void reportEstablishment(int error);
        void connectionReleased();
        void complete();
        bool isComplete() const;

        bool executing = false;
        std::function<void()> shutdownWrite;
        bool establishmentReported = false;
        bool awaitingConnectionRelease = false;
        Launcher* childAwaitingReap = nullptr;
        std::shared_ptr<bool> alive = std::make_shared<bool>(true);
        Completion completion{NoChild{NoChild::Reason::DescriptorOnly}};
        CompletionCallback onCompleted;

        template <typename Facade, typename PhysicalSocket, typename Config, typename Factory, typename... Args>
            requires std::is_base_of_v<core::socket::stream::SocketContextFactory, Factory>
        friend class Endpoint;

        template <typename PhysicalSocket, typename Config>
        friend class SocketConnection;
    };

} // namespace core::socket::stream::stdio

extern template class core::socket::stream::FlowController<core::socket::stream::stdio::FlowController>;

#endif // CORE_SOCKET_STREAM_STDIO_FLOWCONTROLLER_H
