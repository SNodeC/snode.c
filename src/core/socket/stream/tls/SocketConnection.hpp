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

#include "core/socket/stream/SocketConnection.hpp" // IWYU pragma: export
#include "core/socket/stream/tls/SocketConnection.h"
#include "core/socket/stream/tls/TLSHandshake.h"
#include "core/socket/stream/tls/TLSShutdown.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "core/EventLoop.h"
#include "core/socket/stream/tls/ssl_utils.h"
#include "log/Logger.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <memory>
#include <openssl/ssl.h>
#include <string>
#include <utility>
#include <vector>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace core::socket::stream::tls {

    template <typename PhysicalSocket, typename Config>
    SocketConnection<PhysicalSocket, Config>::SocketConnection(PhysicalSocket&& physicalSocket,
                                                               SocketAddress localPeerAddress,
                                                               SocketAddress remotePeerAddress,
                                                               const std::function<void(SocketConnection*)>& onDisconnect,
                                                               std::uint64_t connectionId,
                                                               const std::shared_ptr<Config>& config)
        : Super(
              std::move(physicalSocket),
              std::move(localPeerAddress),
              std::move(remotePeerAddress),
              [onDisconnect, this]() {
                  onDisconnect(this);
              },
              connectionId,
              config)
        , sslInitTimeout(config->getInitTimeout())
        , sslShutdownTimeout(config->getShutdownTimeout())
        , closeNotifyIsEOF(!config->getNoCloseNotifyIsEOF())
        , tlsLifecycle(std::make_shared<TlsLifecycleControl>()) {
        tlsLifecycle->owner = this;
    }

    template <typename PhysicalSocket, typename Config>
    SocketConnection<PhysicalSocket, Config>::~SocketConnection() {
        if (tlsLifecycle != nullptr) {
            tlsLifecycle->owner = nullptr;
            tlsLifecycle->releaseRequested = true;
        }
        detachSSL();
    }

    template <typename PhysicalSocket, typename Config>
    SocketConnection<PhysicalSocket, Config>::TlsLifecycleControl::~TlsLifecycleControl() {
        if (ssl != nullptr) {
            SSL_free(ssl);
            ssl = nullptr;
        }
    }

    template <typename PhysicalSocket, typename Config>
    bool SocketConnection<PhysicalSocket, Config>::isLegalTlsTransition(TlsTransportState from, TlsTransportState to) const {
        if (from == to) {
            return true;
        }
        switch (from) {
            case TlsTransportState::Plaintext:
                return to == TlsTransportState::TlsPrepared || to == TlsTransportState::Closing || to == TlsTransportState::Closed;
            case TlsTransportState::TlsPrepared:
                return to == TlsTransportState::Plaintext || to == TlsTransportState::Handshaking ||
                       to == TlsTransportState::ShutdownInProgress || to == TlsTransportState::Closing || to == TlsTransportState::Fatal;
            case TlsTransportState::Handshaking:
                return to == TlsTransportState::TlsActive || to == TlsTransportState::Fatal || to == TlsTransportState::Closing;
            case TlsTransportState::TlsActive:
                return to == TlsTransportState::Handshaking || to == TlsTransportState::ShutdownInProgress ||
                       to == TlsTransportState::Fatal || to == TlsTransportState::Plaintext || to == TlsTransportState::Closing;
            case TlsTransportState::ShutdownInProgress:
                return to == TlsTransportState::ShutdownCompleteAwaitingRelease || to == TlsTransportState::Fatal ||
                       to == TlsTransportState::Closing;
            case TlsTransportState::ShutdownCompleteAwaitingRelease:
                return to == TlsTransportState::Plaintext || to == TlsTransportState::Closing || to == TlsTransportState::Fatal;
            case TlsTransportState::Closing:
                return to == TlsTransportState::Closed || to == TlsTransportState::Fatal;
            case TlsTransportState::Fatal:
                return to == TlsTransportState::Closing || to == TlsTransportState::Closed;
            case TlsTransportState::Closed:
                return false;
        }
        return false;
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::transitionTo(TlsTransportState next) {
        assert(isLegalTlsTransition(tlsTransportState, next));
        tlsTransportState = next;
        switch (next) {
            case TlsTransportState::Plaintext:
            case TlsTransportState::TlsActive:
                SocketWriter::unblockWriteActivation();
                break;
            case TlsTransportState::TlsPrepared:
            case TlsTransportState::Handshaking:
            case TlsTransportState::ShutdownInProgress:
            case TlsTransportState::ShutdownCompleteAwaitingRelease:
            case TlsTransportState::Closing:
            case TlsTransportState::Fatal:
            case TlsTransportState::Closed:
                SocketReader::relax();
                SocketReader::readNeedsWrite = false;
                SocketWriter::blockWriteActivation();
                break;
        }
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::onTlsFatalError(int errnum) {
        tlsFatalError = true;
        transitionTo(TlsTransportState::Fatal);
        errno = errnum;
        this->closeWithError(errnum);
    }

    template <typename PhysicalSocket, typename Config>
    SSL* SocketConnection<PhysicalSocket, Config>::getSSL() const {
        return ssl;
    }

    template <typename PhysicalSocket, typename Config>
    SSL* SocketConnection<PhysicalSocket, Config>::startSSL(int fd, SSL_CTX* ctx) {
        if (ctx != nullptr) {
            if (tlsLifecycle == nullptr) {
                tlsLifecycle = std::make_shared<TlsLifecycleControl>();
                tlsLifecycle->owner = this;
            }
            releaseSSLNow();
            ssl = SSL_new(ctx);
            tlsLifecycle->ssl = ssl;
            tlsLifecycle->releaseRequested = false;

            if (ssl != nullptr) {
                const int nameIndex = detail::connectionNameIndex();
                const int configIndex = detail::configIndex();

                // Match the context default explicitly: the transport may continue in plaintext after complete TLS shutdown.
                SSL_set_read_ahead(ssl, 0);
                if (nameIndex >= 0 && configIndex >= 0 &&
                    SSL_set_ex_data(ssl, nameIndex, const_cast<std::string*>(&Super::getConnectionName())) == 1 &&
                    SSL_set_ex_data(ssl, configIndex, Super::getConfig()) == 1 && SSL_set_fd(ssl, fd) == 1 &&
                    SSL_get_read_ahead(ssl) == 0) {
                    tlsFatalError = false;
                    transitionTo(TlsTransportState::TlsPrepared);
                    SocketReader::ssl = ssl;
                    SocketWriter::ssl = ssl;
                } else {
                    tlsLifecycle->ssl = nullptr;
                    SSL_free(ssl);
                    ssl = nullptr;
                    transitionTo(TlsTransportState::Plaintext);
                }
            }
        }

        return ssl;
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::detachSSL() {
        ssl = nullptr;
        SocketReader::ssl = nullptr;
        SocketWriter::ssl = nullptr;
        SocketWriter::pendingWriteLength = 0;
        SocketWriter::writeWaitingSinceTick.reset();
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::releaseSSLNow() {
        detachSSL();
        if (tlsLifecycle != nullptr) {
            if (tlsLifecycle->ssl != nullptr) {
                SSL_free(tlsLifecycle->ssl);
                tlsLifecycle->ssl = nullptr;
            }
            tlsLifecycle->releaseRequested = false;
        }
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::stopSSL() {
        if (tlsLifecycle != nullptr) {
            tlsLifecycle->releaseRequested = true;
        }
        if (sslHandshakeInProgress != nullptr) {
            transitionTo(TlsTransportState::Closing);
            detachSSL();
        } else if (sslShutdownInProgress != nullptr) {
            tlsShutdownIntent = TlsShutdownIntent::CloseTransport;
            tlsCloseEofPending = false;
            detachSSL();
        } else {
            releaseSSLNow();
            if (tlsTransportState != TlsTransportState::Closed && tlsTransportState != TlsTransportState::Fatal &&
                tlsTransportState != TlsTransportState::Closing) {
                transitionTo(tlsTransportState == TlsTransportState::Handshaking ? TlsTransportState::Closing
                                                                                 : TlsTransportState::Plaintext);
            }
        }
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::close() {
        if (tlsTransportState != TlsTransportState::Closed) {
            transitionTo(TlsTransportState::Closing);
        }
        if (sslHandshakeInProgress != nullptr) {
            sslHandshakeInProgress->disableRegisteredReceivers();
        }
        if (sslShutdownInProgress != nullptr) {
            sslShutdownInProgress->disableRegisteredReceivers();
        }
        Super::close();
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::waitForRead() {
        if (tlsTransportState == TlsTransportState::TlsActive && SocketReader::readNeedsWrite) {
            if (SocketWriter::isEnabled()) {
                if (!SocketReader::isSuspended()) {
                    SocketReader::suspend();
                }
                if (SocketWriter::isSuspended()) {
                    SocketWriter::relax();
                    SocketWriter::resume();
                }
            } else {
                this->closeWithError(EPIPE);
            }
        } else if (tlsTransportState == TlsTransportState::Plaintext || tlsTransportState == TlsTransportState::TlsActive) {
            SocketReader::waitForRead();
        }
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::waitForWrite() {
        if (tlsTransportState == TlsTransportState::TlsActive && SocketWriter::writeWaitingSinceTick) {
            if (SocketReader::isEnabled()) {
                if (!SocketWriter::isSuspended()) {
                    SocketWriter::suspend();
                }
                SocketReader::relax();
                if (SocketReader::isSuspended()) {
                    SocketReader::resume();
                }
            } else {
                this->closeWithError(EPIPE);
            }
        } else if (tlsTransportState == TlsTransportState::Plaintext || tlsTransportState == TlsTransportState::TlsActive) {
            SocketWriter::waitForWrite();
        }
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::readEvent() {
        // A read already queued in the dispatch that stalled the write is not new readiness.
        if (SocketWriter::writeWaitingSinceTick && *SocketWriter::writeWaitingSinceTick != core::EventLoop::getTickCounter() &&
            tlsTransportState == TlsTransportState::TlsActive && SocketWriter::isEnabled()) {
            SocketWriter::writeWaitingSinceTick.reset();
            SocketWriter::writeEvent();
        }
        if (!SocketWriter::writeWaitingSinceTick && SocketReader::isEnabled()) {
            SocketReader::readEvent();
        }
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::writeEvent() {
        if (SocketReader::readNeedsWrite) {
            SocketReader::readNeedsWrite = false;
            if (SocketReader::isEnabled()) {
                SocketReader::readEvent();
            }
        }
        if (!SocketReader::readNeedsWrite && !SocketWriter::writeWaitingSinceTick && SocketWriter::isEnabled()) {
            SocketWriter::writeEvent();
        }
    }

    template <typename PhysicalSocket, typename Config>
    bool SocketConnection<PhysicalSocket, Config>::doSSLHandshake(const std::function<void()>& onSuccess,
                                                                  const std::function<void()>& onTimeout,
                                                                  const std::function<void(int)>& onStatus) {
        bool started = false;
        if (this->isActive() && ssl != nullptr && sslHandshakeInProgress == nullptr &&
            tlsTransportState != TlsTransportState::ShutdownInProgress &&
            tlsTransportState != TlsTransportState::ShutdownCompleteAwaitingRelease && tlsTransportState != TlsTransportState::Fatal &&
            tlsTransportState != TlsTransportState::Closing && tlsTransportState != TlsTransportState::Closed) {
            started = true;
            transitionTo(TlsTransportState::Handshaking);
            const std::shared_ptr<TlsLifecycleControl> lifecycle = tlsLifecycle;
            if (!SocketReader::isSuspended()) {
                SocketReader::suspend();
            }
            if (!SocketWriter::isSuspended()) {
                SocketWriter::suspend();
            }

            sslHandshakeInProgress = new TLSHandshake(
                Super::getConnectionName(),
                core::socket::stream::SocketConnection::logScope.scope(),
                lifecycle->ssl,
                [lifecycle, onSuccess]() { // onSuccess
                    auto* owner = lifecycle->owner;
                    if (owner == nullptr) {
                        return;
                    }
                    if (lifecycle->releaseRequested || owner->tlsTransportState == TlsTransportState::Closing) {
                        return;
                    }
                    owner->transitionTo(TlsTransportState::TlsActive);
                    owner->SocketReader::span();
                    onSuccess();
                },
                [lifecycle, onTimeout]() { // onTimeout
                    auto* owner = lifecycle->owner;
                    if (owner == nullptr) {
                        return;
                    }
                    owner->transitionTo(TlsTransportState::Fatal);
                    owner->closeWithError(ETIMEDOUT);
                    onTimeout();
                },
                [lifecycle, onStatus](int sslErr) { // onStatus
                    auto* owner = lifecycle->owner;
                    if (owner == nullptr) {
                        return;
                    }
                    const int error = errno != 0 ? errno : EPROTO;
                    owner->transitionTo(TlsTransportState::Fatal);
                    owner->closeWithError(error);
                    onStatus(sslErr);
                },
                sslInitTimeout,
                [lifecycle]() {
                    if (auto* owner = lifecycle->owner) {
                        owner->sslHandshakeInProgress = nullptr;
                        if (lifecycle->releaseRequested) {
                            owner->releaseSSLNow();
                        } else if (owner->isActive() && owner->tlsTransportState == TlsTransportState::TlsActive) {
                            owner->startPendingTlsShutdown();
                        }
                    }
                },
                SSL_get_fd(lifecycle->ssl));
            sslHandshakeInProgress->start();
        }

        return started;
    }

    template <typename PhysicalSocket, typename Config>
    std::size_t SocketConnection<PhysicalSocket, Config>::tlsShutdownHandoffLimit() const {
        const std::size_t readBlockSize = Super::getConfig()->getReadBlockSize();
        return readBlockSize == 0 ? 4096 : readBlockSize;
    }

    template <typename PhysicalSocket, typename Config>
    bool SocketConnection<PhysicalSocket, Config>::collectTlsShutdownApplicationData(const char* data, std::size_t size) {
        const std::size_t limit = tlsShutdownHandoffLimit();
        if (size > limit || tlsShutdownHandoffCandidate.size() > limit - size) {
            discardTlsShutdownHandoff();
            return false;
        }
        tlsShutdownHandoffCandidate.insert(tlsShutdownHandoffCandidate.end(), data, data + size);
        return true;
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::discardTlsShutdownHandoff() {
        tlsShutdownHandoffCandidate.clear();
    }

    template <typename PhysicalSocket, typename Config>
    bool SocketConnection<PhysicalSocket, Config>::commitTlsShutdownHandoff() {
        if (ssl == nullptr) {
            discardTlsShutdownHandoff();
            return false;
        }

        if (tlsShutdownHandoffCandidate.size() > tlsShutdownHandoffLimit()) {
            discardTlsShutdownHandoff();
            return false;
        }

        // FullShutdownComplete is reached only after SSL_read() has delivered all
        // peer application data and processed close_notify, followed by a
        // successful final SSL_shutdown(). SSL_has_pending() is not suitable as
        // an additional guard because it also reports buffered TLS protocol data.
        if (SSL_pending(ssl) != 0) {
            discardTlsShutdownHandoff();
            return false;
        }

        if (!tlsShutdownHandoffCandidate.empty()) {
            SocketReader::appendHandoffBytes(tlsShutdownHandoffCandidate.data(), tlsShutdownHandoffCandidate.size());
        }

        discardTlsShutdownHandoff();
        return true;
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::drainTlsShutdownCallbacks() {
        auto callbacks = std::move(tlsShutdownCompletionCallbacks);
        tlsShutdownCompletionCallbacks.clear();
        for (const auto& callback : callbacks) {
            if (callback) {
                callback();
            }
        }
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::completeTlsShutdownAfterRelease() {
        if (tlsShutdownIntent == TlsShutdownIntent::ContinuePlaintext &&
            tlsTransportState == TlsTransportState::ShutdownCompleteAwaitingRelease) {
            if (commitTlsShutdownHandoff()) {
                releaseSSLNow();
                transitionTo(TlsTransportState::Plaintext);
                if (!SocketReader::isSuspended() || SocketReader::resume()) {
                    drainTlsShutdownCallbacks();
                }
            } else {
                markTlsShutdownFailure(EPROTO);
                finalizeTlsCloseTransport(false);
            }
        } else {
            finalizeTlsCloseTransport(tlsCloseEofPending);
        }
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::finalizeTlsCloseTransport(bool reportCleanEof) {
        if (tlsCloseFinalizationInProgress) {
            return;
        }
        tlsCloseFinalizationInProgress = true;
        SocketWriter::shutdownInProgress = true;
        SocketWriter::markShutdown = false;
        discardTlsShutdownHandoff();
        transitionTo(TlsTransportState::Closing);
        releaseSSLNow();
        const std::shared_ptr<TlsLifecycleControl> lifecycle = tlsLifecycle;
        Super::doWriteShutdown([lifecycle, reportCleanEof]() {
            auto* owner = lifecycle->owner;
            if (owner == nullptr) {
                return;
            }
            owner->SocketWriter::shutdownInProgress = true;
            owner->transitionTo(TlsTransportState::Closed);
            owner->SocketConnection::close();
            auto callbacks = std::exchange(owner->tlsShutdownCompletionCallbacks, {});
            const bool emitEof = reportCleanEof && owner->getSocketContext() != nullptr;
            owner->tlsCloseEofPending = false;

            for (const auto& callback : callbacks) {
                if (callback) {
                    callback();
                }
            }

            if (emitEof) {
                auto* currentOwner = lifecycle->owner;
                if (currentOwner != nullptr) {
                    currentOwner->onReadError(0);
                }
            }
        });
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::markTlsShutdownFailure(int errnum) {
        discardTlsShutdownHandoff();
        tlsShutdownFailurePending = true;
        this->recordDisconnectError(errnum);
        tlsFatalError = true;
        errno = errnum;
        transitionTo(TlsTransportState::Fatal);
        tlsShutdownIntent = TlsShutdownIntent::CloseTransport;
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::requestTlsShutdown(TlsShutdownIntent intent, const std::function<void()>& onComplete) {
        if (tlsTransportState == TlsTransportState::Fatal || tlsTransportState == TlsTransportState::Closing ||
            tlsTransportState == TlsTransportState::Closed) {
            return;
        }
        if (onComplete) {
            tlsShutdownCompletionCallbacks.push_back(onComplete);
        }
        if (intent == TlsShutdownIntent::CloseTransport) {
            tlsShutdownIntent = TlsShutdownIntent::CloseTransport;
        } else if (tlsShutdownIntent != TlsShutdownIntent::CloseTransport) {
            tlsShutdownIntent = TlsShutdownIntent::ContinuePlaintext;
        }
        tlsShutdownPending = true;
        startPendingTlsShutdown();
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::startPendingTlsShutdown() {
        if (!tlsShutdownPending || ssl == nullptr || tlsTransportState == TlsTransportState::Fatal ||
            tlsTransportState == TlsTransportState::Closing || tlsTransportState == TlsTransportState::Closed) {
            return;
        }
        if (sslHandshakeInProgress != nullptr || sslShutdownInProgress != nullptr) {
            return;
        }

        tlsShutdownPending = false;
        discardTlsShutdownHandoff();
        transitionTo(TlsTransportState::ShutdownInProgress);
        const std::shared_ptr<TlsLifecycleControl> lifecycle = tlsLifecycle;

        if (!SocketReader::isSuspended()) {
            SocketReader::suspend();
        }

        sslShutdownInProgress = new TLSShutdown(
            Super::getConnectionName(),
            core::socket::stream::SocketConnection::logScope.scope(),
            lifecycle->ssl,
            [lifecycle](TLSShutdown::TypedSuccess) {
                if (auto* owner = lifecycle->owner) {
                    owner->transitionTo(TlsTransportState::ShutdownCompleteAwaitingRelease);
                }
            },
            [lifecycle]() {
                auto* owner = lifecycle->owner;
                if (owner == nullptr) {
                    return;
                }
                owner->markTlsShutdownFailure(ETIMEDOUT);
            },
            [lifecycle](int sslErr) {
                auto* owner = lifecycle->owner;
                if (owner == nullptr) {
                    return;
                }
                const int error = errno != 0 ? errno : EPROTO;
                ssl_log(owner->Super::log(), "SSL/TLS: Shutdown handshake failed", sslErr);
                owner->markTlsShutdownFailure(error);
            },
            sslShutdownTimeout,
            [lifecycle]() {
                if (auto* owner = lifecycle->owner) {
                    owner->sslShutdownInProgress = nullptr;
                    if (owner->isActive() && (owner->tlsShutdownFailurePending ||
                                              owner->tlsTransportState == TlsTransportState::ShutdownCompleteAwaitingRelease)) {
                        owner->completeTlsShutdownAfterRelease();
                    } else if (lifecycle->releaseRequested) {
                        owner->releaseSSLNow();
                    }
                }
            },
            SSL_get_fd(lifecycle->ssl),
            [lifecycle](const char* data, std::size_t size) {
                auto* owner = lifecycle->owner;
                return owner != nullptr && (owner->tlsShutdownIntent == TlsShutdownIntent::CloseTransport ||
                                            owner->collectTlsShutdownApplicationData(data, size));
            });
        sslShutdownInProgress->completionRequirement = TLSShutdown::CompletionRequirement::RequireFullShutdown;
        sslShutdownInProgress->start();
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::doSSLShutdown() {
        requestTlsShutdown(TlsShutdownIntent::CloseTransport);
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::onReadShutdown() {
        core::socket::stream::SocketConnection::log().debug(
            "SSL/TLS: Passive close_notify received, requesting connection-owned TLS shutdown");
        const TlsShutdownIntent intent = closeNotifyIsEOF ? TlsShutdownIntent::CloseTransport : TlsShutdownIntent::ContinuePlaintext;
        if (intent == TlsShutdownIntent::CloseTransport) {
            tlsCloseEofPending = true;
        }
        requestTlsShutdown(intent);
    }

    template <typename PhysicalSocket, typename Config>
    void SocketConnection<PhysicalSocket, Config>::doWriteShutdown(const std::function<void()>& onShutdown) {
        if (tlsFatalError || ssl == nullptr) {
            Super::doWriteShutdown(onShutdown);
        } else {
            core::socket::stream::SocketConnection::log().debug("SSL/TLS: Active send close_notify");
            requestTlsShutdown(TlsShutdownIntent::CloseTransport, onShutdown);
        }
    }

} // namespace core::socket::stream::tls
