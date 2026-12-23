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

#ifndef CORE_SOCKET_STREAM_STDIO_LAUNCHER_H
#define CORE_SOCKET_STREAM_STDIO_LAUNCHER_H

#include "core/eventreceiver/ReadEventReceiver.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "utils/Timeval.h"

#include <memory>
#include <string>
#include <sys/types.h>

namespace core {
    class Descriptor;
}
#endif

namespace core::socket::stream::stdio {

    class FlowController;

    class Launcher final : private core::eventreceiver::ReadEventReceiver {
    public:
        static int launch(const std::string& command,
                          const std::shared_ptr<FlowController>& flow,
                          const utils::Timeval& termTimeout,
                          const utils::Timeval& killTimeout,
                          core::Descriptor& input,
                          core::Descriptor& output);

        ~Launcher() override;

    private:
        friend class FlowController;

        Launcher(const std::shared_ptr<FlowController>& flow, const utils::Timeval& termTimeout, const utils::Timeval& killTimeout);
        void stop();
        void readEvent() final;
        void readTimeout() final;
        void shutdownEvent(const core::ShutdownContext& context) final;
        void unobservedEvent() final;
        bool reap(bool finalAttempt = false);
        void release(double delay);
        void signalChild(int signal) const;

        std::shared_ptr<FlowController> flow;
        utils::Timeval termTimeout;
        utils::Timeval killTimeout;
        pid_t pid = -1;
        int pidFd = -1;
        int nextSignal = 0;
    };

} // namespace core::socket::stream::stdio

#endif // CORE_SOCKET_STREAM_STDIO_LAUNCHER_H
