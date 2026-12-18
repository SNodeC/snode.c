#include "core/DescriptorEventPublisher.h"
#include "core/EventLoop.h"
#include "core/EventMultiplexer.h"
#include "core/socket/stream/SocketConnection.h"
#include "net/in/stream/tls/SocketServer.h"
#include "support/TestResult.h"
#include "tests/support/NetworkTest.h"

#include <fcntl.h>
#include <openssl/ssl.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char** argv) {
    using namespace tests::support;
    const bool plaintext = argc > 1 && std::string(argv[1]) == "plaintext";
    const bool draining = argc > 1 && std::string(argv[1]) == "drain";
    const bool closeFirst = argc > 1 && std::string(argv[1]) == "close-first";
    const bool closeHandshake = argc > 1 && std::string(argv[1]) == "close-handshake";
    const bool hardClose = closeHandshake || closeFirst || (argc > 1 && std::string(argv[1]) == "shutdown-first");
    TestResult result;
    const int externalIndex = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
    require(externalIndex >= 0, "external SSL data slot");
    Runtime runtime;
    Session state;
    Peer peer;
    net::in::stream::tls::SocketServer<Factory, Session&> server("transport-server", state);
    server.getConfig()->Instance::forceUnrequired();
    server.getConfig()->setNoCloseNotifyIsEOF(plaintext);
    server.setOnConnected([&](auto* connection) {
        result.expectTrue(SSL_get_ex_data(connection->getSSL(), externalIndex) == nullptr, "application SSL slot remains unused");
    });
    auto& mux = core::EventLoop::instance().getEventMultiplexer();
    auto& readers = mux.getDescriptorEventPublisher(core::EventMultiplexer::RD);
    auto& writers = mux.getDescriptorEventPublisher(core::EventMultiplexer::WR);
    int readCount = 0, writeCount = 0, disconnects = 0;
    int acceptedFd = -1, reused = -1;
    core::socket::stream::SocketConnection* pending = nullptr;
    if (hardClose) {
        server.setOnConnect([&](auto* connection) {
            readCount = readers.getObservedEventReceiverCount();
            writeCount = writers.getObservedEventReceiverCount();
            pending = connection;
            acceptedFd = connection->getFd();
        });
        server.setOnDisconnect([&](auto* connection) {
            pending = nullptr;
            ++disconnects;
            result.expectEqual(0, connection->getDisconnectError(), "hard close preserves the local close reason");
        });
        state.onData = [&](auto* context) {
            if (closeFirst) {
                context->close();
                context->shutdownWrite();
            } else {
                context->shutdownWrite();
                context->close();
            }
        };
    }
    if (draining) {
        server.getConfig()->Connection::setReadBlockSize(1024);
        state.onData = [&](auto* context) {
            context->shutdownWrite();
            result.expectEqual(8192, peer.write(std::string(8192, 'x')), "peer data exceeds the handoff limit");
        };
        server.setOnDisconnect([&](auto* connection) {
            result.expectEqual(0, connection->getDisconnectError(), "discarded data does not fail TLS shutdown");
        });
    }
    require(installCertificate(server.getConfig()->getSslCtx()), "certificate");
    server.listen(net::in::SocketAddress("127.0.0.1", 0), [&](const auto& addr, auto status) {
        require(status == core::socket::State::OK, "listen");
        peer.connect(addr.getPort(), !closeHandshake);
    });
    bool sent = false, shutdown = false, rawSent = false;
    result.expectTrue(runUntil(
                          [&] {
                              bool done = plaintext ? state.received == "tls-raw" : state.disconnected == 1;
                              if (hardClose) {
                                  done = disconnects == 1;
                                  if (done) {
                                      result.expectEqual(
                                          readCount - 1, readers.getObservedEventReceiverCount(), "hard close releases the TLS read watch");
                                      result.expectEqual(writeCount - 1,
                                                         writers.getObservedEventReceiverCount(),
                                                         "hard close releases the TLS write watch");
                                      reused = ::fcntl(peer.fd, F_DUPFD_CLOEXEC, acceptedFd);
                                      result.expectEqual(acceptedFd, reused, "the accepted descriptor is immediately reusable");
                                      char data[4096];
                                      if (peer.ssl != nullptr) {
                                          const int received = peer.read(data, sizeof(data));
                                          const int error = SSL_get_error(peer.ssl, received);
                                          result.expectTrue(closeFirst ? error == SSL_ERROR_SSL || error == SSL_ERROR_SYSCALL
                                                                       : error == SSL_ERROR_ZERO_RETURN,
                                                            "only a shutdown started before close sends close_notify");
                                      }
                                      result.expectEqual(0, ::recv(peer.fd, data, sizeof(data), 0), "the peer sees EOF without replying");
                                  }
                              }
                              return done;
                          },
                          [&] {
                              if (closeHandshake) {
                                  if (pending != nullptr) {
                                      pending->close();
                                  }
                              } else {
                                  peer.handshake();
                              }
                              if (!closeHandshake && peer.ready && !sent) {
                                  sent = peer.write("tls") == 3;
                              }
                              if (!hardClose && sent && peer.ssl && !shutdown && (!draining || !state.received.empty())) {
                                  shutdown = SSL_shutdown(peer.ssl) == 1;
                              }
                              if (plaintext && shutdown && !rawSent) {
                                  SSL_free(peer.ssl);
                                  peer.ssl = nullptr;
                                  rawSent = peer.write("-raw") == 4;
                              }
                          }),
                      "TLS shutdown reaches the configured public outcome");
    if (reused >= 0) {
        result.expectTrue(::close(reused) == 0, "delayed helper cleanup preserves the new owner");
    }
    result.expectEqual(closeHandshake ? 0 : 1, state.connected, "only completed handshakes start a session");
    result.expectTrue(state.received == (closeHandshake ? "" : plaintext ? "tls-raw" : "tls"), "no lost, duplicate or reordered bytes");
    result.expectEqual(0, state.errors, "orderly close_notify is not an error");
    return result.processResult();
}
