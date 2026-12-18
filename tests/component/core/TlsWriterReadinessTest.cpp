// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/socket/stream/SocketContext.h"
#include "net/in/stream/tls/SocketServer.h"
#include "support/NetworkTest.h"
#include "support/TestResult.h"

#include <cstddef>
#include <dlfcn.h>
#include <openssl/ssl.h>
#include <openssl/types.h>
#include <string_view>

namespace {
    int serverFd = -1;
    bool blockFirstWrite = false;
    bool waiting = false;
    bool reportWantRead = false;
    bool suppliedInput = false;
    int earlyRetries = 0;
    int handshakesWhileWaiting = 0;
    int retries = 0;
    bool originalWriteRetried = false;
} // namespace

extern "C" int SSL_do_handshake(SSL* ssl) {
    static const auto real = reinterpret_cast<decltype(&SSL_do_handshake)>(dlsym(RTLD_NEXT, "SSL_do_handshake"));
    if (waiting && SSL_get_fd(ssl) == serverFd) {
        ++handshakesWhileWaiting;
    }
    return real(ssl);
}

extern "C" int SSL_write(SSL* ssl, const void* buffer, int size) {
    static const auto real = reinterpret_cast<decltype(&SSL_write)>(dlsym(RTLD_NEXT, "SSL_write"));
    int count = -1;
    if (SSL_get_fd(ssl) == serverFd && blockFirstWrite) {
        blockFirstWrite = false;
        waiting = true;
        reportWantRead = true;
    } else {
        if (SSL_get_fd(ssl) == serverFd && waiting) {
            ++retries;
            if (!suppliedInput) {
                ++earlyRetries;
            }
            originalWriteRetried = size == 3 && std::string_view(static_cast<const char*>(buffer), 3) == "abc";
            waiting = false;
        }
        count = real(ssl, buffer, size);
    }
    return count;
}

extern "C" int SSL_get_error(const SSL* ssl, int status) {
    static const auto real = reinterpret_cast<decltype(&SSL_get_error)>(dlsym(RTLD_NEXT, "SSL_get_error"));
    int error = SSL_ERROR_WANT_READ;
    if (reportWantRead && SSL_get_fd(ssl) == serverFd) {
        reportWantRead = false;
    } else {
        error = real(ssl, status);
    }
    return error;
}

int main(int, char** argv) {
    using namespace tests::support;
    Runtime runtime;
    TestResult result;
    Session session;
    Peer peer;
    const bool hardClose = std::string_view(argv[1]) == "close";
    const std::string extra(65536, 'x');
    std::string received;
    net::in::stream::tls::SocketServer<Factory, Session&> server("tls-writer", session);
    server.getConfig()->Instance::forceUnrequired();
    require(installCertificate(server.getConfig()->getSslCtx()), "server certificate");
    server.setOnConnect([](auto* connection) {
        serverFd = connection->getFd();
    });
    session.onData = [&](auto* context) {
        if (session.received == "start") {
            blockFirstWrite = true;
            context->sendToPeer("abc");
        }
    };
    server.listen({"127.0.0.1", 0}, [&](const auto& bound, auto state) {
        require(state == core::socket::State::OK, "listen on loopback");
        peer.connect(bound.getPort(), true);
    });
    bool started = false;
    int waitingTicks = 0;
    result.expectTrue(runUntil(
                          [&] {
                              return session.disconnected == 1;
                          },
                          [&] {
                              peer.handshake();
                              if (peer.ready && !started) {
                                  started = peer.write("start") == 5;
                              }
                              if (waiting && waitingTicks < 4 && session.context != nullptr) {
                                  if (++waitingTicks == 1) {
                                      session.context->sendToPeer(extra);
                                  }
                                  if (waitingTicks == 4) {
                                      if (hardClose) {
                                          session.context->close();
                                      } else {
                                          suppliedInput = peer.write("ready") == 5;
                                      }
                                  }
                              }
                              if (suppliedInput && session.context != nullptr) {
                                  char buffer[16384];
                                  int n = 0;
                                  while ((n = peer.read(buffer, sizeof(buffer))) > 0) {
                                      received.append(buffer, static_cast<std::size_t>(n));
                                  }
                                  if (received.size() >= 3 + extra.size() && session.received == "startready") {
                                      session.context->close();
                                  }
                              }
                          }),
                      "connection completes before deadline");
    result.expectEqual(4, waitingTicks, "the pending write waits for peer input across ticks");
    result.expectEqual(0, earlyRetries, "writability and appending to the queue do not trigger a retry");
    result.expectEqual(0, handshakesWhileWaiting, "waiting for input does not start a handshake");
    result.expectEqual(hardClose ? 0 : 1, retries, "only new readability retries the write");
    if (!hardClose) {
        result.expectTrue(originalWriteRetried, "retry uses the original bytes and length");
        result.expectTrue(received == "abc" + extra, "peer receives all queued bytes in order");
        result.expectTrue(session.received == "startready", "reader delivers the peer data exactly once");
    }
    return result.processResult();
}
