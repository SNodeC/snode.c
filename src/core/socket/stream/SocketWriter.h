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

#ifndef CORE_SOCKET_STREAM_SOCKETWRITER_H
#define CORE_SOCKET_STREAM_SOCKETWRITER_H

#include "core/eventreceiver/WriteEventReceiver.h"

namespace logger {
    struct LogScope;
}

namespace core::pipe {
    class Source;
}

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "utils/Timeval.h"

#include <cstddef>
#include <functional>
#include <string>
#include <sys/types.h>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream {

    class SocketWriter : public core::eventreceiver::WriteEventReceiver {
    public:
        SocketWriter() = delete;

    protected:
        SocketWriter(const std::string& name,
                     logger::LogScope logScope,
                     const std::function<void(int)>& onStatus,
                     const utils::Timeval& timeout,
                     std::size_t blockSize,
                     const utils::Timeval& terminateTimeout,
                     std::size_t maximumWriteQueueBytes,
                     std::size_t writeQueueHighWatermark,
                     std::size_t writeQueueLowWatermark);

        std::size_t getTotalSent() const;
        std::size_t getTotalQueued() const;

    private:
        bool readinessIsActivity() const final {
            return false;
        }
        void releasedEvent() final;
        virtual void onWriteReleased();

        void doWrite();
        utils::Timeval getTimeout(const utils::Timeval& currentTime) const final;

        virtual void onWritten(const utils::Timeval& currentTime) {
            triggered(currentTime);
        }

        virtual bool onSignal(int sigNum) = 0;
        virtual void doWriteShutdown(const std::function<void()>& onShutdown) = 0;

    protected:
        void writeEvent() override;
        virtual ssize_t write(const char* chunk, std::size_t chunkLen);
        virtual void onDrain() = 0;

        void setBlockSize(std::size_t writeBlockSize);

        bool sendToPeer(const char* chunk, std::size_t chunkLen);
        bool streamToPeer(core::pipe::Source* source);
        void streamEof();

        void shutdownWrite(const std::function<void()>& onShutdown);

        void blockWriteActivation();
        void unblockWriteActivation();
        bool isWriteActivationBlocked() const;

        bool markShutdown = false;

    private:
        void suspendSourceAtHighWatermark();
        void resumeSourceAtLowWatermark();
        void updateEffectiveHighWatermark();
        std::size_t queuedBytes() const;

        std::function<void(int)> onStatus;

    protected:
        std::function<void()> onShutdown;

        // Unsent bytes form the suffix of this storage; its prefix may already be sent.
        // The unsent length is getTotalQueued() - getTotalSent().
        std::vector<char> writePuffer;

        bool shutdownInProgress = false;
        bool writeActivationBlocked = false;

    private:
        core::pipe::Source* source = nullptr;

        std::size_t blockSize = 0;

        const std::size_t maximumWriteQueueBytes = 0;
        const std::size_t configuredWriteQueueHighWatermark = 0;
        const std::size_t writeQueueLowWatermark = 0;
        std::size_t effectiveWriteQueueHighWatermark = 0;
        bool sourceSuspended = false;
        bool drainPending = false;

        std::size_t totalQueued = 0;
        std::size_t totalSent = 0;

    protected:
        utils::Timeval terminateTimeout;
    };

} // namespace core::socket::stream

#endif // CORE_SOCKET_STREAM_SOCKETWRITER_H
