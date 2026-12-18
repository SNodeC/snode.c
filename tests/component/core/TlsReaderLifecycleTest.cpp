// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "net/in/stream/tls/SocketServer.h"
#include "net/in/stream/tls/SocketClient.h"
#include "core/SNodeC.h"
#include "core/socket/stream/SocketContext.h"
#include "support/NetworkTest.h"
#include "support/SemanticLogCapture.h"
#include "support/TestResult.h"

#include <cerrno>
#include <cstddef>
#include <dlfcn.h>
#include <map>
#include <nlohmann/json.hpp>
#include <openssl/bio.h>
#if __has_include(<openssl/prov_ssl.h>)
#include <openssl/prov_ssl.h>
#endif
#include <openssl/ssl.h>
#include <openssl/types.h>
#include <optional>
#include <poll.h>
#include <vector>

namespace {
    int serverFd = -1;
    int initialHandshakeReads = 0;
    bool handshakeComplete = false;
    bool observingQueuedRead = false;
    int queuedReads = 0;
    bool blockRead = false;
    bool awaitingWrite = false;
    int retriedReads = 0;
    int extraHandshakes = 0;
    bool wantWrite = false;
    int fullServerShutdowns = 0;

    SSL* renegotiatingReader = nullptr;
    bool renegotiationReadPending = false;
    bool bufferedAfterRetry = false;

    long delayHandshakeWrite(BIO* bio, int operation, const char*, std::size_t, int, long, int status, std::size_t*) {
        long result = status;
        if (operation == BIO_CB_WRITE) {
            BIO_set_callback_ex(bio, nullptr);
            BIO_set_retry_write(bio);
            errno = EAGAIN;
            result = -1;
        }
        return result;
    }

    struct RenegotiationRead {
        tests::support::Session client, peer;
        net::in::stream::tls::SocketServer<tests::support::Factory, tests::support::Session&> server{"renegotiation-server", peer};
        net::in::stream::tls::SocketClient<tests::support::Factory, tests::support::Session&> endpoint{"renegotiation-client", client};
        SSL* clientSsl = nullptr;
        SSL* peerSsl = nullptr;
        const std::string record = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
        bool sent = false;

        RenegotiationRead() {
            using tests::support::require;
            server.getConfig()->Instance::forceUnrequired();
            endpoint.getConfig()->Instance::forceUnrequired();
            endpoint.getConfig()->setCaCertAcceptUnknown();
            endpoint.getConfig()->setReadBlockSize(2);
            auto* serverCtx = server.getConfig()->getSslCtx();
            require(tests::support::installCertificate(serverCtx), "renegotiation certificate");
            for (auto* ctx : {serverCtx, endpoint.getConfig()->getSslCtx()}) {
                require(SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) == 1 && SSL_CTX_set_max_proto_version(ctx, TLS1_2_VERSION) == 1,
                        "use TLS 1.2 for renegotiation");
            }
            endpoint.setOnConnected([this](auto* connection) {
                clientSsl = connection->getSSL();
            });
            server.setOnConnected([this](auto* connection) {
                peerSsl = connection->getSSL();
            });
            server.listen({"127.0.0.1", 0}, [this](const auto& bound, auto state) {
                require(state == core::socket::State::OK, "listen on loopback");
                endpoint.connect(bound, [](const auto&, auto status) {
                    require(status == core::socket::State::OK, "connect on loopback");
                });
            });
        }

        void send() {
            using tests::support::require;
            if (!sent && client.context && peer.context) {
                require(SSL_get_secure_renegotiation_support(clientSsl) && SSL_renegotiate(peerSsl) == 1, "request secure renegotiation");
                renegotiatingReader = clientSsl;
                BIO_set_callback_ex(SSL_get_wbio(clientSsl), delayHandshakeWrite);
                require(SSL_do_handshake(peerSsl) == 1, "peer sends HelloRequest");
                require(SSL_write(peerSsl, record.data(), static_cast<int>(record.size())) == static_cast<int>(record.size()),
                        "peer sends a single application record");
                sent = true;
            }
        }

        bool complete() const {
            return sent && client.context && client.received == record && SSL_total_renegotiations(clientSsl) > 0 &&
                   SSL_is_init_finished(clientSsl) && !SSL_renegotiate_pending(clientSsl);
        }
    };
} // namespace

extern "C" int SSL_do_handshake(SSL* ssl) {
    static const auto real = reinterpret_cast<decltype(&SSL_do_handshake)>(dlsym(RTLD_NEXT, "SSL_do_handshake"));
    if (awaitingWrite && SSL_get_fd(ssl) == serverFd) {
        ++extraHandshakes;
    }
    return real(ssl);
}

// The peer stays silent until the read blocked on output gets retried.
extern "C" int SSL_read(SSL* ssl, void* buffer, int size) {
    static const auto real = reinterpret_cast<decltype(&SSL_read)>(dlsym(RTLD_NEXT, "SSL_read"));
    int count = -1;
    if (blockRead && SSL_get_fd(ssl) == serverFd) {
        blockRead = false;
        awaitingWrite = true;
        wantWrite = true;
    } else {
        if (awaitingWrite && SSL_get_fd(ssl) == serverFd) {
            awaitingWrite = false;
            ++retriedReads;
        }
        count = real(ssl, buffer, size);
    }
    const int savedErrno = errno;
    if (ssl == renegotiatingReader) {
        if (renegotiationReadPending && count > 0 && SSL_pending(ssl) > 0) {
            pollfd watch{SSL_get_fd(ssl), POLLIN, 0};
            bufferedAfterRetry = bufferedAfterRetry || ::poll(&watch, 1, 0) == 0;
        }
        renegotiationReadPending = count <= 0 && SSL_get_error(ssl, count) == SSL_ERROR_WANT_WRITE;
    }
    if (SSL_get_fd(ssl) == serverFd) {
        if (!handshakeComplete) {
            ++initialHandshakeReads;
        }
        if (observingQueuedRead) {
            ++queuedReads;
        }
    }
    errno = savedErrno;
    return count;
}

extern "C" int SSL_get_error(const SSL* ssl, int status) {
    static const auto real = reinterpret_cast<decltype(&SSL_get_error)>(dlsym(RTLD_NEXT, "SSL_get_error"));
    int error = SSL_ERROR_WANT_WRITE;
    if (wantWrite && SSL_get_fd(ssl) == serverFd) {
        wantWrite = false;
    } else {
        error = real(ssl, status);
    }
    return error;
}

extern "C" int SSL_shutdown(SSL* ssl) {
    static const auto real = reinterpret_cast<decltype(&SSL_shutdown)>(dlsym(RTLD_NEXT, "SSL_shutdown"));
    const int status = real(ssl);
    const int savedErrno = errno;
    if (status == 1 && SSL_get_fd(ssl) == serverFd) {
        ++fullServerShutdowns;
    }
    errno = savedErrno;
    return status;
}

int main(int, char** argv) {
    using namespace tests::support;
    const std::string scenario(argv[1]);
    const bool fatal = scenario == "fatal-read";
    const bool retryRead = scenario == "read-wants-write";
    const bool blockedClose = scenario == "blocked-close";
    const bool blocked = blockedClose || scenario == "blocked-retry";
    const bool activeShutdown = scenario == "shutdown-during-read";
    SemanticLogCapture capture("snodec-tls-reader-" + scenario);
    capture.initCore("TlsReaderLifecycleTest");
    TestResult result;
    std::optional<RenegotiationRead> renegotiation;
    if (retryRead) {
        renegotiation.emplace();
    }
    Session session;
    Peer peer;
    net::in::stream::tls::SocketServer<Factory, Session&> server("tls-reader", session);
    server.getConfig()->Instance::forceUnrequired();
    server.getConfig()->setNoCloseNotifyIsEOF(false);
    require(installCertificate(server.getConfig()->getSslCtx()), "server certificate");
    server.setOnConnect([&](auto* connection) {
        serverFd = connection->getFd();
        if (blocked) {
            const int size = 4096;
            require(::setsockopt(serverFd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) == 0, "limit the TCP send buffer");
        }
    });
    server.setOnConnected([](auto*) {
        handshakeComplete = true;
    });

    bool permitPeerShutdown = false;
    bool peerShutdownComplete = false;
    const std::string payload(blocked ? 512 * 1024 : 0, 'x');
    session.onData = [&](auto* context) {
        if (blocked) {
            if (session.received == "shutdown-trigger") {
                context->sendToPeer(payload);
            }
        } else if (retryRead) {
            blockRead = true;
        } else if (fatal) {
            peer.close();
        } else if (activeShutdown) {
            // doRead() queued its next read before delivering this application record.
            context->shutdownWrite(); // Sends close_notify and registers the shutdown helper for reading.
            observingQueuedRead = true;
            core::EventReceiver::atNextTick([&] {
                // The peer has supplied no further records: the helper cannot have read from readiness.
                observingQueuedRead = false;
                permitPeerShutdown = true;
            });
        } else {
            // Supply close_notify before the self-spanned read of the next record.
            const int sent = SSL_shutdown(peer.ssl);
            result.expectTrue(sent >= 0, "peer sends close_notify");
            permitPeerShutdown = true;
        }
    };
    server.listen(net::in::SocketAddress("127.0.0.1", 0), [&](const auto& bound, auto state) {
        require(state == core::socket::State::OK, "listen on loopback");
        peer.connect(bound.getPort(), true);
    });
    bool sent = false;
    int unwritableTicks = 0, waitingTicks = 0;
    std::size_t lastSent = 0;
    std::string received;
    const bool finished = runUntil(
        [&] {
            return session.disconnected == 1 && (fatal || blockedClose || peerShutdownComplete) &&
                   (!renegotiation || renegotiation->complete());
        },
        [&] {
            if (renegotiation) {
                renegotiation->send();
            }
            peer.handshake();
            if (peer.ready && !sent) {
                sent = peer.write("shutdown-trigger") == 16;
            }
            if (blocked && session.context != nullptr) {
                // Leave the peer unread until TCP backpressure persists beyond the delayed ACK.
                if (unwritableTicks < 12) {
                    pollfd watch{serverFd, POLLOUT, 0};
                    const auto current = session.context->getTotalSent();
                    unwritableTicks = current > 0 && current == lastSent && ::poll(&watch, 1, 0) == 0 ? unwritableTicks + 1 : 0;
                    lastSent = current;
                    if (unwritableTicks == 12) {
                        blockRead = true;
                        require(peer.write("next") == 4, "trigger a TLS read on a blocked writer");
                    }
                } else if (waitingTicks < 4 && retriedReads == 0) {
                    if (awaitingWrite) {
                        ++waitingTicks;
                    }
                } else if (blockedClose) {
                    session.context->close();
                } else {
                    char buffer[16384];
                    int count = 0;
                    while ((count = peer.read(buffer, sizeof(buffer))) > 0) {
                        received.append(buffer, static_cast<std::size_t>(count));
                    }
                    permitPeerShutdown = received.size() == payload.size() && retriedReads == 1;
                }
            }
            if (retryRead && retriedReads > 0) {
                permitPeerShutdown = true;
            }
            if (permitPeerShutdown && !peerShutdownComplete) {
                peerShutdownComplete = SSL_shutdown(peer.ssl) == 1;
            }
        });
    if (blocked) {
        result.expectEqual(4, waitingTicks, "the read stayed pending across loop iterations");
        result.expectEqual(blockedClose ? 0 : 1, retriedReads, "only new writability permits a read retry");
        result.expectTrue(blockedClose || received == payload, "the normal writer drains its original payload");
    }
    if (retryRead) {
        renegotiatingReader = nullptr;
        result.expectTrue(bufferedAfterRetry, "SSL_read retries on writability and leaves decrypted bytes without socket readiness");
        result.expectTrue(renegotiation->client.received == renegotiation->record, "the context receives the whole application record");
        result.expectEqual(1, retriedReads, "writability restarts a read without new peer data");
        result.expectEqual(0, extraHandshakes, "a blocked read does not restart the handshake");
    }
    result.expectEqual(0, initialHandshakeReads, "handshake bytes stay with the helper");
    result.expectTrue(finished, "connection completes before the test deadline");
    result.expectTrue(session.received == (scenario == "blocked-retry" ? "shutdown-triggernext" : "shutdown-trigger"),
                      "application data delivered exactly once");
    result.expectEqual(1, session.disconnected, "one disconnect");
    result.expectEqual(fatal ? 1 : 0, session.errors, "fatal read is the only application error");
    if (!fatal) {
        result.expectEqual(blockedClose ? 0 : 1, fullServerShutdowns, "only graceful closure completes the two-way TLS shutdown");
    }
    if (activeShutdown) {
        result.expectEqual(0, queuedReads, "shutdown helper owns TLS reads until the peer replies");
    }

    core::SNodeC::free();
    const auto records = capture.finish();
    result.expectEqual(fatal ? 1 : 0,
                       capture.count(records, "core.socket.context", "tls-reader", "SocketContext: onReadError"),
                       "application onReadError called exactly once for the fatal error");
    if (!activeShutdown && !blockedClose) {
        result.expectEqual(fatal ? 0 : 1,
                           capture.count(records, "core.socket.context", "tls-reader", "SocketContext: EOF received"),
                           "application receives one EOF on passive close_notify");
    }
    for (const auto& record : records) {
        const auto message = record.value("message", std::string{});
        for (const auto* warning : {"Double disable", "Resume while not enabled", "Double resume"}) {
            result.expectTrue(message.find(warning) == std::string::npos, "unexpected descriptor warning: " + message);
        }
    }
    return result.processResult();
}
