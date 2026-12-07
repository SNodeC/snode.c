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

#include "core/Shutdown.h"
#include "core/socket/stream/SocketConnection.h"
#include "core/socket/stream/SocketContext.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/SemanticLogger.h"
#include "utils/PreserveErrno.h"
#include "utils/system/signal.h"

#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::socket::stream {

    namespace detail {

        template <typename PhysicalSocket>
        int readFd(const PhysicalSocket& physicalSocket) {
            int fd = physicalSocket.getFd();
            if constexpr (requires { physicalSocket.getReadFd(); }) {
                fd = physicalSocket.getReadFd();
            }

            return fd;
        }

        template <typename PhysicalSocket>
        int writeFd(const PhysicalSocket& physicalSocket) {
            int fd = physicalSocket.getFd();
            if constexpr (requires { physicalSocket.getWriteFd(); }) {
                fd = physicalSocket.getWriteFd();
            }

            return fd;
        }

        template <typename Config>
        std::size_t maximumWriteQueueBytes(const Config& config) {
            if constexpr (requires { config.getMaximumWriteQueueBytes(); }) {
                return config.getMaximumWriteQueueBytes();
            }

            return 0;
        }

        template <typename Config>
        std::size_t writeQueueHighWatermark(const Config& config) {
            if constexpr (requires { config.getWriteQueueHighWatermark(); }) {
                return config.getWriteQueueHighWatermark();
            }

            return 0;
        }

        template <typename Config>
        std::size_t writeQueueLowWatermark(const Config& config) {
            if constexpr (requires { config.getWriteQueueLowWatermark(); }) {
                return config.getWriteQueueLowWatermark();
            }

            return 0;
        }

    } // namespace detail

    template <typename SocketAddress, typename PhysicalSocket, typename Config>
    SocketAddress getLocalSocketAddress(PhysicalSocket& physicalSocket, Config& config, const logger::BoundaryLogger& log) {
        typename SocketAddress::SockAddr localSockAddr;
        typename SocketAddress::SockLen localSockAddrLen = sizeof(typename SocketAddress::SockAddr);

        SocketAddress localPeerAddress;
        if (physicalSocket.getSockName(localSockAddr, localSockAddrLen) == 0) {
            try {
                localPeerAddress = config->Local::getSocketAddress(localSockAddr, localSockAddrLen);
                log.trace("PeerAddress (local): {}", localPeerAddress.toString());
            } catch (const typename SocketAddress::BadSocketAddress& badSocketAddress) {
                log.warn("PeerAddress (local): {}", badSocketAddress.what());
            }
        } else {
            const int errnum = errno;
            log.sysError(logger::LogLevel::Warn, errnum, "PeerAddress (local) not retrievable");
        }

        return localPeerAddress;
    }

    template <typename SocketAddress, typename PhysicalSocket, typename Config>
    SocketAddress getRemoteSocketAddress(PhysicalSocket& physicalSocket, Config& config, const logger::BoundaryLogger& log) {
        typename SocketAddress::SockAddr remoteSockAddr;
        typename SocketAddress::SockLen remoteSockAddrLen = sizeof(typename SocketAddress::SockAddr);

        SocketAddress remotePeerAddress;
        if (physicalSocket.getPeerName(remoteSockAddr, remoteSockAddrLen) == 0) {
            try {
                remotePeerAddress = config->Remote::getSocketAddress(remoteSockAddr, remoteSockAddrLen);
                log.trace("PeerAddress (remote): {}", remotePeerAddress.toString());
            } catch (const typename SocketAddress::BadSocketAddress& badSocketAddress) {
                log.warn("PeerAddress (remote): {}", badSocketAddress.what());
            }
        } else {
            const int errnum = errno;
            log.sysError(logger::LogLevel::Warn, errnum, "PeerAddress (remote) not retrievable");
        }

        return remotePeerAddress;
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::SocketConnectionT(PhysicalSocket&& physicalSocket,
                                                                                             const std::function<void()>& onDisconnect,
                                                                                             std::uint64_t connectionId,
                                                                                             const std::shared_ptr<Config>& config)
        : SocketConnection(physicalSocket.getFd(), connectionId, config->getInstanceName(), config.get())
        , SocketReader(
              Super::getConnectionName(),
              Super::logScope.scope(),
              [this](int errnum) {
                  {
                      const utils::PreserveErrno pe(errnum);
                      if (errnum == 0) {
                          this->log().trace("OnReadError: EOF received");
                      } else {
                          this->log().sysError(logger::LogLevel::Trace, errnum, "OnReadError");
                      }
                  }

                  SocketReader::disable();

                  onReadError(errnum);
              },
              config->getReadTimeout(),
              config->getReadBlockSize(),
              config->getTerminateTimeout())
        , SocketWriter(
              Super::getConnectionName(),
              Super::logScope.scope(),
              [this](int errnum) {
                  {
                      const utils::PreserveErrno pe(errnum);
                      this->log().sysError(logger::LogLevel::Trace, errnum, "OnWriteError");
                  }

                  SocketWriter::disable();

                  onWriteError(errnum);
              },
              config->getWriteTimeout(),
              config->getWriteBlockSize(),
              config->getTerminateTimeout(),
              detail::maximumWriteQueueBytes(*config),
              detail::writeQueueHighWatermark(*config),
              detail::writeQueueLowWatermark(*config))
        , physicalSocket(std::move(physicalSocket))
        , onDisconnect(onDisconnect)
        , localAddress(getLocalSocketAddress<SocketAddress>(this->physicalSocket, config, Super::log()))
        , remoteAddress(getRemoteSocketAddress<SocketAddress>(this->physicalSocket, config, Super::log()))
        , config(config) {
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    bool SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::activate(std::function<void(int)> onFailure) {
        bool active = false;
        bool prepared = true;
        if constexpr (requires { physicalSocket.prepare(); }) {
            prepared = physicalSocket.prepare();
        }

        if (!prepared || !SocketReader::enable(detail::readFd(physicalSocket))) {
            const utils::PreserveErrno preserveErrno;
            const int error = errno;
            this->destruct();
            if (onFailure) {
                onFailure(error);
            }
        } else if (!SocketWriter::enable(detail::writeFd(physicalSocket))) {
            const utils::PreserveErrno preserveErrno;
            onDisconnect = [onFailure, error = errno] {
                if (onFailure) {
                    onFailure(error);
                }
            };
            SocketReader::disable();
        } else {
            SocketWriter::suspend();
            if constexpr (requires { physicalSocket.commit(); }) {
                physicalSocket.commit();
            }

            if constexpr (requires {
                              config->Local::getReverseLookup();
                              config->Remote::getReverseLookup();
                          }) {
                const auto resolve = [this](SocketAddress& address) {
                    if (address.isResolved()) {
                        if (!reverseLookupLifetime) {
                            reverseLookupLifetime = std::make_shared<bool>(true);
                        }
                        address.resolve([lifetime = std::weak_ptr(reverseLookupLifetime), this, &address](
                                            SocketAddress answer, const core::socket::State& state) {
                            if (!lifetime.expired() && (SocketReader::isEnabled() || SocketWriter::isEnabled()) &&
                                state == core::socket::State::OK) {
                                address = std::move(answer);
                            }
                        });
                    }
                };
                if (config->Local::getReverseLookup()) {
                    resolve(localAddress);
                }
                if (config->Remote::getReverseLookup()) {
                    resolve(remoteAddress);
                }
            }
            active = true;
        }

        return active;
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::~SocketConnectionT() {
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::onReadReleased() {
        if constexpr (requires { physicalSocket.release(PhysicalSocket::SHUT::RD); }) {
            physicalSocket.release(PhysicalSocket::SHUT::RD);
        }
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::onWriteReleased() {
        if constexpr (requires { physicalSocket.release(PhysicalSocket::SHUT::WR); }) {
            physicalSocket.release(PhysicalSocket::SHUT::WR);
        }
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::setTimeout(const utils::Timeval& timeout) {
        setReadTimeout(timeout);
        setWriteTimeout(timeout);
    }

    template <typename PhysicalSocketT, typename SocketReaderT, typename SocketWriterT, typename ConfigT>
    void SocketConnectionT<PhysicalSocketT, SocketReaderT, SocketWriterT, ConfigT>::setReadTimeout(const utils::Timeval& timeout) {
        SocketReader::setTimeout(timeout);
    }

    template <typename PhysicalSocketT, typename SocketReaderT, typename SocketWriterT, typename ConfigT>
    void SocketConnectionT<PhysicalSocketT, SocketReaderT, SocketWriterT, ConfigT>::setWriteTimeout(const utils::Timeval& timeout) {
        SocketWriter::setTimeout(timeout);
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    int SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getFd() const {
        return physicalSocket.getFd();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    const typename SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::SocketAddress&
    SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getBindAddress() const {
        return physicalSocket.getBindAddress();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    const typename SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::SocketAddress&
    SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getLocalAddress() const {
        return localAddress;
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    const typename SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::SocketAddress&
    SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getRemoteAddress() const {
        return remoteAddress;
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    std::size_t SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::readFromPeer(char* chunk, std::size_t chunkLen) {
        std::size_t ret = 0;

        if (newSocketContext == nullptr) {
            ret = SocketReader::readFromPeer(chunk, chunkLen);
        } else {
            this->log().trace("ReadFromPeer: New SocketContext != nullptr: "
                              "SocketContextSwitch still in progress");
        }

        return ret;
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    bool SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::sendToPeer(const char* chunk, std::size_t chunkLen) {
        return SocketWriter::sendToPeer(chunk, chunkLen);
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    bool SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::streamToPeer(core::pipe::Source* source) {
        return SocketWriter::streamToPeer(source);
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::streamEof() {
        SocketWriter::streamEof();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::shutdownRead() {
        this->log().trace("Shutdown (RD)");

        SocketReader::shutdownRead();

        if (physicalSocket.shutdown(PhysicalSocket::SHUT::RD) == 0) {
            this->log().debug("Shutdown (RD): success");
        } else {
            const int errnum = errno;
            this->log().sysError(logger::LogLevel::Error, errnum, "Shutdown (RD)");
        }
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::shutdownWrite() {
        if (!SocketWriter::shutdownInProgress) {
            Super::log().trace("Stop writing");

            SocketWriter::shutdownWrite([this]() {
                if (SocketWriter::isEnabled()) {
                    SocketWriter::disable();
                }
            });
        }
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::close() {
        reverseLookupLifetime.reset();
        if (SocketWriter::isEnabled()) {
            SocketWriter::disable();
        }

        if (SocketReader::isEnabled()) {
            SocketReader::disable();
        }
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    Config* SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getConfig() const {
        return config.get();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    std::size_t SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getTotalSent() const {
        return SocketWriter::getTotalSent();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    std::size_t SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getTotalQueued() const {
        return SocketWriter::getTotalQueued();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    std::size_t SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getTotalRead() const {
        return SocketReader::getTotalRead();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    std::size_t SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::getTotalProcessed() const {
        return SocketReader::getTotalProcessed();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::doWriteShutdown(const std::function<void()>& onShutdown) {
        errno = 0;

        SocketReader::setTimeout(SocketReader::terminateTimeout);
        SocketWriter::setTimeout(SocketWriter::terminateTimeout);

        Super::log().trace("Shutdown (WR)");

        if (physicalSocket.shutdown(PhysicalSocket::SHUT::WR) == 0) {
            Super::log().debug("Shutdown (WR): success");
        } else {
            const int errnum = errno;
            Super::log().sysError(logger::LogLevel::Error, errnum, "Shutdown (WR)");
        }

        onShutdown();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::shutdownEvent(const core::ShutdownContext& context) {
        if (frameworkShutdownProcessed) {
            return;
        }

        frameworkShutdownProcessed = true;

        if (Super::socketContext != nullptr) {
            Super::socketContext->onShutdown();
        }

        if (context.reason == core::ShutdownReason::Signal) {
            static_cast<void>(SocketConnectionT::onSignal(context.signal));
        }

        SocketConnectionT::shutdownWrite();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::onReceivedFromPeer(std::size_t available) {
        std::size_t consumed = socketContext->readFromPeer();

        if (available != 0 && consumed == 0) {
            this->log().trace("Data available: {} but nothing read", available);

            close();

            delete newSocketContext;
            newSocketContext = nullptr;
        } else if (newSocketContext != nullptr) {
            // Perform a pending SocketContextSwitch
            socketContext->detach(SocketContext::DetachReason::ContextSwitch);

            socketContext = newSocketContext;
            newSocketContext = nullptr;

            socketContext->attach();

            this->log().debug("SocketConnection: switch completed");
        }
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::onDrain() {
        socketContext->onDrain();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::onWriteError(int errnum) {
        socketContext->onWriteError(errnum);
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::onReadError(int errnum) {
        socketContext->onReadError(errnum);
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    bool SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::onSignal(int signum) {
        switch (signum) {
            case SIGINT:
                [[fallthrough]];
            case SIGTERM:
                [[fallthrough]];
            case SIGABRT:
                [[fallthrough]];
            case SIGHUP:
                Super::log().debug("Shutting down due to signal '{}' "
                                   "(SIG{} [{}])",
                                   utils::system::strsignal(signum),
                                   utils::system::sigabbrev_np(signum),
                                   signum);
                break;
            case SIGALRM:
                break;
        }

        return socketContext != nullptr ? socketContext->onSignal(signum) : true;
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::readTimeout() {
        this->log().warn("Read timeout");
        close();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::writeTimeout() {
        this->log().warn("Write timeout");
        close();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::unobservedEvent() {
        reverseLookupLifetime.reset();
        // Cancel a context switch that was already pending when the
        // connection entered final teardown.
        delete std::exchange(newSocketContext, nullptr);

        if (socketContext != nullptr) {
            socketContext->detach(SocketContext::DetachReason::ConnectionClose);

            // detach() destroys the active SocketContext.
            socketContext = nullptr;
        }

        // onDisconnected() may have requested another context switch while
        // the active context was still alive.
        delete std::exchange(newSocketContext, nullptr);

        onDisconnect();

        Super::log().info("transport disconnected");

        this->destruct();
    }

    template <typename PhysicalSocket, typename SocketReader, typename SocketWriter, typename Config>
    void SocketConnectionT<PhysicalSocket, SocketReader, SocketWriter, Config>::destruct() {
        delete this;
    }

} // namespace core::socket::stream
