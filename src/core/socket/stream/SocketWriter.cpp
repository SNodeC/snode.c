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

#include "core/socket/stream/SocketWriter.h"

#include "core/pipe/Source.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "core/system/socket.h"
#include "log/SemanticLogger.h"

#include <algorithm>
#include <cerrno>
#include <limits>
#include <stdexcept>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace core::socket::stream {

    SocketWriter::SocketWriter(const std::string& name,
                               logger::LogScope logScope,
                               const std::function<void(int)>& onStatus,
                               const utils::Timeval& timeout,
                               std::size_t blockSize,
                               const utils::Timeval& terminateTimeout,
                               std::size_t maximumWriteQueueBytes,
                               std::size_t writeQueueHighWatermark,
                               std::size_t writeQueueLowWatermark)
        : core::eventreceiver::WriteEventReceiver(name, logScope, timeout)
        , onStatus(onStatus)
        , blockSize(blockSize)
        , maximumWriteQueueBytes(maximumWriteQueueBytes)
        , configuredWriteQueueHighWatermark(writeQueueHighWatermark)
        , writeQueueLowWatermark(writeQueueLowWatermark)
        , terminateTimeout(terminateTimeout) {
        timeoutMode = TimeoutMode::Disarmed;
        updateEffectiveHighWatermark();

        if (writeQueueLowWatermark > effectiveWriteQueueHighWatermark) {
            throw std::invalid_argument("write queue low watermark exceeds high watermark");
        }

        if (maximumWriteQueueBytes != 0 && configuredWriteQueueHighWatermark != 0 &&
            configuredWriteQueueHighWatermark > maximumWriteQueueBytes) {
            throw std::invalid_argument("write queue high watermark exceeds maximum queue size");
        }
    }

    std::size_t SocketWriter::getTotalSent() const {
        return totalSent;
    }

    std::size_t SocketWriter::getTotalQueued() const {
        return totalQueued;
    }

    std::size_t SocketWriter::queuedBytes() const {
        return totalQueued - totalSent;
    }

    void SocketWriter::writeEvent() {
        if (writeActivationBlocked) {
            if (isEnabled() && !isSuspended()) {
                suspend();
            }

            return;
        }

        doWrite();
    }

    ssize_t SocketWriter::write(const char* chunk, std::size_t chunkLen) {
        return core::system::send(this->getRegisteredFd(), chunk, chunkLen, MSG_NOSIGNAL);
    }

    void SocketWriter::releasedEvent() {
        onWriteReleased();
    }

    void SocketWriter::onWriteReleased() {
    }

    void SocketWriter::doWrite() {
        const std::size_t queued = queuedBytes();
        if (queued != 0) {
            const std::size_t writeLen = std::min(queued, blockSize);
            const ssize_t retWrite = write(writePuffer.data() + writePuffer.size() - queued, writeLen);

            if (retWrite > 0) {
                totalSent += static_cast<std::size_t>(retWrite);
                onWritten(utils::Timeval::currentTime());
                const std::size_t remaining = queuedBytes();
                if (remaining == 0 && !shutdownInProgress) {
                    timeoutMode = TimeoutMode::Disarmed;
                }
                if (writePuffer.capacity() - remaining > remaining) {
                    writePuffer.erase(writePuffer.begin(), writePuffer.end() - static_cast<std::ptrdiff_t>(remaining));
                    writePuffer.shrink_to_fit();
                }

                if (!isSuspended()) {
                    suspend();
                }

                resumeSourceAtLowWatermark();
                span();

                if (drainPending && isEnabled() && !shutdownInProgress && !markShutdown && queuedBytes() <= writeQueueLowWatermark) {
                    drainPending = false;
                    onDrain();
                }
            } else if (retWrite == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                onStatus(retWrite == 0 ? 0 : errno);
            } else {
                waitForWrite();
            }
        } else {
            if (!isSuspended()) {
                suspend();
            }

            if (markShutdown) {
                log().trace("Write shutdown restarted");
                doWriteShutdown(onShutdown);
            } else {
                resumeSourceAtLowWatermark();
            }
        }
    }

    void SocketWriter::waitForWrite() {
        if (isEnabled() && isSuspended()) {
            resume();
        }
    }

    void SocketWriter::setBlockSize(std::size_t writeBlockSize) {
        blockSize = writeBlockSize;
        updateEffectiveHighWatermark();
    }

    bool SocketWriter::sendToPeer(const char* chunk, std::size_t chunkLen) {
        bool writable = false;

        if (shutdownInProgress || markShutdown) {
            log().warn("Send while shutdown in progress: ignoring");
        } else if (!isEnabled()) {
            log().warn("Send while not enabled");
        } else if (!registrationFailed() && (chunkLen == 0 || queuedBytes() != 0 || writeActivationBlocked || !isSuspended() || resume())) {
            if (chunkLen != 0) {
                const std::size_t queued = queuedBytes();
                if (writePuffer.size() != queued && chunkLen > writePuffer.capacity() - writePuffer.size()) {
                    writePuffer.erase(writePuffer.begin(), writePuffer.end() - static_cast<std::ptrdiff_t>(queued));
                }
                writePuffer.insert(writePuffer.end(), chunk, chunk + chunkLen);
                totalQueued += chunkLen;
                if (queued == 0) {
                    timeoutMode = TimeoutMode::Progress;
                    triggered(utils::Timeval::currentTime());
                }
                suspendSourceAtHighWatermark();
            }
            writable = queuedBytes() < effectiveWriteQueueHighWatermark;
        }

        return writable;
    }

    bool SocketWriter::streamToPeer(core::pipe::Source* source) {
        bool success = false;

        if (!shutdownInProgress && !markShutdown) {
            if (isEnabled()) {
                success = source != nullptr;

                if (success) {
                    log().trace("Stream started");
                } else {
                    log().warn("Stream source is nullptr");
                }
            } else {
                log().warn("Stream while not enabled");
            }
        } else {
            log().warn("Stream while shutdown in progress");
        }

        this->source = success ? source : nullptr;
        sourceSuspended = false;

        if (success) {
            suspendSourceAtHighWatermark();
        }

        return success;
    }

    void SocketWriter::streamEof() {
        log().trace("Stream EOF");
        this->source = nullptr;
        sourceSuspended = false;
    }

    void SocketWriter::suspendSourceAtHighWatermark() {
        if (queuedBytes() >= effectiveWriteQueueHighWatermark) {
            drainPending = true;
            if (source != nullptr && !sourceSuspended) {
                source->suspend();
                sourceSuspended = true;
            }
        }
    }

    void SocketWriter::resumeSourceAtLowWatermark() {
        if (!shutdownInProgress && !markShutdown && source != nullptr && sourceSuspended && queuedBytes() <= writeQueueLowWatermark) {
            sourceSuspended = false;
            source->resume();
        }
    }

    void SocketWriter::updateEffectiveHighWatermark() {
        const std::size_t legacyHigh =
            blockSize > (std::numeric_limits<std::size_t>::max() - 1) / 5 ? std::numeric_limits<std::size_t>::max() : blockSize * 5 + 1;

        effectiveWriteQueueHighWatermark = configuredWriteQueueHighWatermark != 0 ? configuredWriteQueueHighWatermark : legacyHigh;
        if (maximumWriteQueueBytes != 0) {
            effectiveWriteQueueHighWatermark = std::min(effectiveWriteQueueHighWatermark, maximumWriteQueueBytes);
        }
    }

    void SocketWriter::blockWriteActivation() {
        writeActivationBlocked = true;
        if (isEnabled() && !isSuspended()) {
            suspend();
        }
    }

    void SocketWriter::unblockWriteActivation() {
        writeActivationBlocked = false;
        if (isEnabled() && queuedBytes() != 0 && (!isSuspended() || resume())) {
            span();
        }
    }

    bool SocketWriter::isWriteActivationBlocked() const {
        return writeActivationBlocked;
    }

    void SocketWriter::shutdownWrite(const std::function<void()>& onShutdown) {
        if (!shutdownInProgress) {
            shutdownInProgress = true;

            SocketWriter::onShutdown = onShutdown;
            if (queuedBytes() == 0) {
                timeoutMode = TimeoutMode::Progress;
                triggered(utils::Timeval::currentTime());
                log().trace("Write shutdown started");
                doWriteShutdown(onShutdown);
            } else {
                markShutdown = true;
                log().trace("Write shutdown delayed due to queued data");
            }
        }
    }

} // namespace core::socket::stream
