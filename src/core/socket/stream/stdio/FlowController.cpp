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

#include "core/socket/stream/stdio/FlowController.h"

#include "core/State.h"
#include "core/socket/stream/FlowController.hpp"
#include "log/SemanticLogger.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream::stdio {

    FlowController::FlowController(const std::string& instanceName)
        : Super(instanceName, logger::LogRole::Unknown) {
        stopRetry();
    }

    void FlowController::cancel() {
        if (!executing) {
            terminateFlow();
        }
    }

    void FlowController::stop() {
        terminateFlow();
    }

    void FlowController::terminateAsyncSubFlow() {
        if (shutdownWrite) {
            shutdownWrite();
        } else if (!executing) {
            if (core::eventLoopState() == core::State::STOPPING) {
                onCompleted = {};
            }
            report({NoChild::Reason::Cancelled});
        }
    }

    void FlowController::setOnCompleted(const CompletionCallback& callback) {
        if (!isTerminated() || executing || (completion && core::eventLoopState() != core::State::STOPPING)) {
            onCompleted = callback;
            complete();
        }
    }

    void FlowController::report(NoChild outcome) {
        completion = Completion{outcome, outcome.error};
        complete();
    }

    void FlowController::reportEstablishment(int error) {
        report({error == 0 ? NoChild::Reason::DescriptorOnly : NoChild::Reason::SetupError, error});
    }

    void FlowController::connectionReleased() {
        shutdownWrite = {};
        complete();
    }

    void FlowController::complete() {
        if (completion && !shutdownWrite) {
            terminateFlow();
            executing = false;
            if (completion && onCompleted) {
                const auto result = *completion;
                completion.reset();
                auto callback = std::move(onCompleted);
                callback(result);
            }
        }
    }

} // namespace core::socket::stream::stdio

template class core::socket::stream::FlowController<core::socket::stream::stdio::FlowController>;
