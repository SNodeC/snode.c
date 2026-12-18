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

// IWYU pragma: friend ".*\.(cpp|hpp)"

#include "core/EventReceiver.h"
#include "core/socket/stream/FlowController.h"
#include "core/timer/Timer.h"
#include "log/Logger.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <optional>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace core::socket::stream {

    template <typename ConcreteFlowController>
    uint64_t FlowController<ConcreteFlowController>::idCounter = 0;

    template <typename ConcreteFlowController>
    FlowController<ConcreteFlowController>::FlowController(const std::string& instanceName, logger::LogRole role)
        : observedInstanceName(instanceName)
        , logScope(logger::LogOrigin::Framework,
                   logger::LogBoundary::Instance,
                   "core.socket.stream",
                   instanceName.empty() ? std::nullopt : std::optional<std::string>(instanceName),
                   role)
        , onFlowRetryCallback([](FlowController*) {
        })
        , onFlowTerminatedCallback([](FlowController*) {
        }) {
    }

    template <typename ConcreteFlowController>
    FlowController<ConcreteFlowController>::~FlowController() {
        if (onFlowCompletedCallback) {
            onFlowCompletedCallback(id, observedInstanceName);
        }
    }

    template <typename ConcreteFlowController>
    logger::BoundaryLogger FlowController<ConcreteFlowController>::log() const {
        return logScope.logger(logger::Logger::semanticSink());
    }

    template <typename ConcreteFlowController>
    std::string FlowController<ConcreteFlowController>::getInstanceName() const {
        return observedInstanceName;
    }

    template <typename ConcreteFlowController>
    uint64_t FlowController<ConcreteFlowController>::getId() const {
        return id;
    }

    template <typename ConcreteFlowController>
    bool FlowController<ConcreteFlowController>::terminateFlow() {
        bool success = false;

        if (!terminated) {
            terminated = true;
            retryEnabled = false;
            cancelRetryTimer();

            terminateAsyncSubFlow();
            notifyFlowTerminated();

            success = true;
        }

        return success;
    }

    template <typename ConcreteFlowController>
    bool FlowController<ConcreteFlowController>::isTerminated() const {
        return terminated;
    }

    template <typename ConcreteFlowController>
    void FlowController<ConcreteFlowController>::stopRetry() {
        retryEnabled = false;
        cancelRetryTimer();
    }

    template <typename ConcreteFlowController>
    bool FlowController<ConcreteFlowController>::isRetryEnabled() const {
        return retryEnabled;
    }

    template <typename ConcreteFlowController>
    std::uint64_t FlowController<ConcreteFlowController>::getRetryCount() const noexcept {
        return retryCount;
    }

    template <typename ConcreteFlowController>
    ConcreteFlowController*
    FlowController<ConcreteFlowController>::setOnFlowRetry(const std::function<void(ConcreteFlowController*)>& callback) {
        const std::function<void(ConcreteFlowController*)> oldCallback = onFlowRetryCallback;
        onFlowRetryCallback = [oldCallback, callback](ConcreteFlowController* flowController) {
            oldCallback(flowController);
            callback(flowController);
        };

        return dynamic_cast<ConcreteFlowController*>(this);
    }

    template <typename ConcreteFlowController>
    ConcreteFlowController*
    FlowController<ConcreteFlowController>::setOnFlowCompleted(const std::function<void(uint64_t, const std::string&)>& callback) {
        const auto previous = onFlowCompletedCallback;
        onFlowCompletedCallback = [previous, callback](uint64_t id, const std::string& instanceName) {
            if (previous) {
                previous(id, instanceName);
            }
            callback(id, instanceName);
        };

        return dynamic_cast<ConcreteFlowController*>(this);
    }

    template <typename ConcreteFlowController>
    ConcreteFlowController*
    FlowController<ConcreteFlowController>::setOnFlowTerminated(const std::function<void(ConcreteFlowController*)>& callback) {
        const std::function<void(ConcreteFlowController*)> oldCallback = onFlowTerminatedCallback;
        onFlowTerminatedCallback = [oldCallback, callback](ConcreteFlowController* flowController) {
            oldCallback(flowController);
            callback(flowController);
        };

        return dynamic_cast<ConcreteFlowController*>(this);
    }

    template <typename ConcreteFlowController>
    void FlowController<ConcreteFlowController>::startFlow(const std::function<void()>& callback) {
        core::EventReceiver::atNextTick([this, callback] {
            if (!terminated) {
                callback();
            }
        });
    }

    template <typename ConcreteFlowController>
    bool FlowController<ConcreteFlowController>::hasPendingRetry() const {
        return !retryTimer.empty();
    }

    template <typename ConcreteFlowController>
    bool FlowController<ConcreteFlowController>::dispatchRetry() {
        log().debug("retry dispatched");
        ++retryCount;
        onFlowRetryCallback(dynamic_cast<ConcreteFlowController*>(this));
        return !terminated && retryEnabled;
    }

    template <typename ConcreteFlowController>
    void FlowController<ConcreteFlowController>::armRetryTimer(double timeoutSeconds, const std::function<void()>& dispatcher) {
        if (retryEnabled) {
            log().debug("retry scheduled");
            const auto timer = retryTimer.emplace(retryTimer.end());
            *timer = core::timer::Timer::singleshotTimer(
                [this, timer, dispatcher] {
                    retryTimer.erase(timer);
                    dispatcher();
                },
                timeoutSeconds);
        }
    }

    template <typename ConcreteFlowController>
    void FlowController<ConcreteFlowController>::cancelRetryTimer() {
        for (auto& timer : retryTimer) {
            log().debug("retry cancelled");
            timer.cancel();
        }
        retryTimer.clear();
    }

    template <typename ConcreteFlowController>
    void FlowController<ConcreteFlowController>::notifyFlowTerminated() {
        onFlowTerminatedCallback(dynamic_cast<ConcreteFlowController*>(this));
    }

} // namespace core::socket::stream
