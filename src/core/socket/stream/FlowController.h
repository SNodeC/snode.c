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

#ifndef CORE_SOCKET_STREAM_FLOWCONTROLLER_H
#define CORE_SOCKET_STREAM_FLOWCONTROLLER_H

#include "log/LogScopeOwner.h"

namespace core::timer {
    class Timer;
}

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "core/socket/State.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream {

    namespace detail {
        template <typename Address>
        std::shared_ptr<const Address> resolutionInput(const Address& supplied) {
            std::shared_ptr<const Address> input;
            if constexpr (requires { supplied.isResolved(); }) {
                input = std::make_shared<const Address>(supplied);
            }
            return input;
        }
    } // namespace detail

    template <typename ConcreteFlowController>
    class FlowController {
    public:
        FlowController(const std::string& instanceName, logger::LogRole role);

        FlowController(const FlowController&) = delete;
        FlowController& operator=(const FlowController&) = delete;

        FlowController(FlowController&&) = delete;
        FlowController& operator=(FlowController&&) = delete;

        virtual ~FlowController();

        std::string getInstanceName() const;

        uint64_t getId() const;

        bool terminateFlow();
        bool isTerminated() const;

        void stopRetry();
        bool isRetryEnabled() const;
        std::uint64_t getRetryCount() const noexcept;

        ConcreteFlowController* setOnFlowRetry(const std::function<void(ConcreteFlowController*)>& callback);
        ConcreteFlowController* setOnFlowCompleted(const std::function<void(uint64_t, const std::string&)>& callback);
        ConcreteFlowController* setOnFlowTerminated(const std::function<void(ConcreteFlowController*)>& callback);

        void startFlow(const std::function<void()>& callback);

        template <typename Address, std::size_t Count, typename Ready, typename Failed>
        void resolveAddresses(std::array<Address, Count> inputs, Ready ready, Failed failed) {
            struct Pending {
                std::array<Address, Count> answers;
                std::size_t remaining = Count;
                Ready ready;
                Failed failed;
            };
            // DNS keeps the continuation alive even when the caller discards the flow handle.
            // Termination releases that ownership immediately, invalidating every sibling delivery.
            auto lifetime = std::make_shared<std::shared_ptr<Pending>>(
                std::make_shared<Pending>(Pending{{}, Count, std::move(ready), std::move(failed)}));
            std::weak_ptr<Pending> token = *lifetime;
            cancelResolution = [weak = std::weak_ptr(lifetime)] {
                if (auto retained = weak.lock()) {
                    retained->reset();
                }
            };
            for (std::size_t i = 0; i < Count; ++i) {
                auto complete = [lifetime, token, i](Address address, core::socket::State state) {
                    if (auto operation = token.lock()) {
                        if (state != core::socket::State::OK) {
                            lifetime->reset();
                            operation->failed(address, state);
                        } else {
                            operation->answers[i] = std::move(address);
                            if (--operation->remaining == 0) {
                                lifetime->reset();
                                operation->ready(std::move(operation->answers));
                            }
                        }
                    }
                };
                if (inputs[i].isResolved()) {
                    complete(std::move(inputs[i]), core::socket::State(core::socket::State::OK, __FILE__, __LINE__, 0, {}));
                } else {
                    inputs[i].resolve(std::move(complete));
                }
            }
        }

    protected:
        bool dispatchRetry();
        void armRetryTimer(double timeoutSeconds, const std::function<void()>& dispatcher);
        void cancelRetryTimer();

        logger::BoundaryLogger log() const;

        virtual void terminateAsyncSubFlow() = 0;

    private:
        uint64_t id{idCounter++};
        static uint64_t idCounter;
        void notifyFlowTerminated();

        std::uint64_t retryCount{0};

        bool retryEnabled{true};
        bool terminated{false};
        std::function<void()> cancelResolution;

        std::string observedInstanceName;
        logger::LogScopeOwner logScope;

        std::unique_ptr<core::timer::Timer> retryTimer;

        std::function<void(ConcreteFlowController*)> onFlowRetryCallback;
        std::function<void(ConcreteFlowController*)> onFlowTerminatedCallback;
        std::function<void(uint64_t, const std::string&)> onFlowCompletedCallback;
    };

} // namespace core::socket::stream

#endif // CORE_SOCKET_STREAM_FLOWCONTROLLER_H
