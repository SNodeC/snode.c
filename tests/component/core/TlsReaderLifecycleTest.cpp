// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/EventLoop.h"
#include "core/EventReceiver.h"
#include "net/in/stream/tls/SocketServer.h"
#include "support/NetworkTest.h"
#include "support/SemanticLogCapture.h"

#include <cerrno>
#include <dlfcn.h>
#include <iostream>

namespace {
    int serverFd = -1;
    int initialHandshakeReads = 0;
    bool handshakeComplete = false;
    bool observingQueuedRead = false;
    int queuedReads = 0;
    int queuedReadResult = 0;
    int queuedReadError = SSL_ERROR_NONE;
    unsigned long queuedReadTick = 0;
    int fullServerShutdowns = 0;
} // namespace

// Observe the real OpenSSL calls on the server fd without altering their results.
extern "C" int SSL_read(SSL* ssl, void* buffer, int size) {
    static const auto real = reinterpret_cast<decltype(&SSL_read)>(dlsym(RTLD_NEXT, "SSL_read"));
    const int count = real(ssl, buffer, size);
    const int savedErrno = errno;
    if (SSL_get_fd(ssl) == serverFd) {
        if (!handshakeComplete) {
            ++initialHandshakeReads;
        }
        if (observingQueuedRead) {
            ++queuedReads;
            queuedReadResult = count;
            errno = savedErrno;
            queuedReadError = SSL_get_error(ssl, count);
            queuedReadTick = core::EventLoop::getTickCounter();
        }
    }
    errno = savedErrno;
    return count;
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
    const bool activeShutdown = scenario == "shutdown-during-read";
    SemanticLogCapture capture("snodec-tls-reader-" + scenario);
    capture.initCore("TlsReaderLifecycleTest");
    TestResult result;
    Session session;
    Peer peer;
    net::in::stream::tls::SocketServer<Factory, Session&> server("tls-reader", session);
    server.getConfig()->Instance::forceUnrequired();
    server.getConfig()->setNoCloseNotifyIsEOF(false);
    require(installCertificate(server.getConfig()->getSslCtx()), "server certificate");
    server.setOnConnect([](auto* connection) {
        serverFd = connection->getFd();
    });
    server.setOnConnected([](auto*) {
        handshakeComplete = true;
    });

    bool permitPeerShutdown = false;
    bool peerShutdownComplete = false;
    unsigned long shutdownTick = 0;
    session.onData = [&](auto* context) {
        if (fatal) {
            peer.close();
        } else if (activeShutdown) {
            // doRead() queued its next read before delivering this application record.
            shutdownTick = core::EventLoop::getTickCounter();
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
    const bool finished = runUntil(
        [&] {
            return session.disconnected == 1 && (fatal || peerShutdownComplete);
        },
        [&] {
            peer.handshake();
            if (peer.ready && !sent) {
                sent = peer.write("shutdown-trigger") == 16;
            }
            if (permitPeerShutdown && !peerShutdownComplete) {
                peerShutdownComplete = SSL_shutdown(peer.ssl) == 1;
            }
        });
    result.expectTrue(finished, "connection completes before the test deadline");
    result.expectTrue(session.received == "shutdown-trigger", "application data delivered exactly once");
    result.expectEqual(1, session.disconnected, "one disconnect");
    result.expectEqual(fatal ? 1 : 0, session.errors, "fatal read is the only application error");
    if (!fatal) {
        result.expectEqual(1, fullServerShutdowns, "the server completed the two-way TLS shutdown");
    }
    if (activeShutdown) {
        std::cout << "Observation: server SSL_read calls during initial handshake=" << initialHandshakeReads
                  << "; shutdown requested in tick " << shutdownTick << "; before peer reply: SSL_read calls=" << queuedReads
                  << ", tick=" << queuedReadTick << ", result=" << queuedReadResult << ", SSL_get_error=" << queuedReadError
                  << " (WANT_READ=" << SSL_ERROR_WANT_READ << "); completed server shutdowns=" << fullServerShutdowns << '\n';
    }

    core::SNodeC::free();
    const auto records = capture.finish();
    result.expectEqual(fatal ? 1 : 0,
                       capture.count(records, "core.socket.context", "tls-reader", "SocketContext: onReadError"),
                       "application onReadError called exactly once for the fatal error");
    if (!activeShutdown) {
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
