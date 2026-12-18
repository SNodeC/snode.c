// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/socket/stream/SocketContext.h"
#include "net/in/stream/tls/SocketClient.h"
#include "net/in/stream/tls/SocketServer.h"
#include "support/NetworkTest.h"
#include "support/TestResult.h"

#include <cerrno>
#include <cstddef>
#include <dlfcn.h>
#if __has_include(<openssl/prov_ssl.h>)
#include <openssl/prov_ssl.h>
#endif
#include <openssl/ssl.h>
#include <openssl/ssl3.h>
#include <string_view>

namespace {
    SSL* failWrite = nullptr;
    SSL* reportWantRead = nullptr;
    bool injected = false;
    bool refused = false;

    void observeAlert(int sending, int, int type, const void* data, std::size_t length, SSL*, void*) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        if (!sending && type == SSL3_RT_ALERT && length == 2 && bytes[0] == SSL3_AL_WARNING && bytes[1] == SSL_AD_NO_RENEGOTIATION) {
            refused = true;
        }
    }
} // namespace

extern "C" int SSL_write(SSL* ssl, const void* data, int length) {
    static const auto real = reinterpret_cast<decltype(&SSL_write)>(dlsym(RTLD_NEXT, "SSL_write"));
    int count = -1;
    if (ssl == failWrite) {
        failWrite = nullptr;
        reportWantRead = ssl;
        injected = true;
    } else {
        count = real(ssl, data, length);
    }
    return count;
}

extern "C" int SSL_get_error(const SSL* ssl, int status) {
    static const auto real = reinterpret_cast<decltype(&SSL_get_error)>(dlsym(RTLD_NEXT, "SSL_get_error"));
    int error = SSL_ERROR_WANT_READ;
    if (ssl == reportWantRead) {
        reportWantRead = nullptr;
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
    if (std::string_view(argv[1]) == "hello-request") {
        net::in::stream::tls::SocketClient<Factory, Session&> client("tls-client", session);
        client.getConfig()->Instance::forceUnrequired();
        client.getConfig()->setCaCertAcceptUnknown();
        session.onData = [&](auto* context) {
            if (session.received == "question") {
                context->sendToPeer("answer");
            }
        };
        client.connect({"127.0.0.1", static_cast<unsigned short>(std::stoul(argv[2]))}, [](const auto&, auto state) {
            require(state == core::socket::State::OK, "connect to the TLS 1.2 peer");
        });
        result.expectTrue(runUntil([&] {
                              return session.received == "questionconfirmed";
                          }),
                          "receive the peer's confirmation after refusal");
        result.expectEqual(0, session.errors, "no client protocol error");
    } else {
        const bool fatalWrite = std::string_view(argv[1]) == "want-read";
        Peer peer;
        net::in::stream::tls::SocketServer<Factory, Session&> server("tls-server", session);
        server.getConfig()->Instance::forceUnrequired();
        auto* ctx = server.getConfig()->getSslCtx();
        require(installCertificate(ctx), "server certificate");
        require(SSL_CTX_set_max_proto_version(ctx, TLS1_2_VERSION) == 1, "negotiate TLS 1.2");
        SSL_CTX_set_options(ctx, SSL_OP_ALLOW_CLIENT_RENEGOTIATION);
        server.setOnConnected([&](auto* connection) {
            if (fatalWrite) {
                failWrite = connection->getSSL();
            }
        });
        if (fatalWrite) {
            session.onConnect = [](auto* context) {
                context->sendToPeer("data");
            };
        }
        int disconnectError = 0;
        server.setOnDisconnect([&](auto* connection) {
            disconnectError = connection->getDisconnectError();
        });
        server.listen({"127.0.0.1", 0}, [&](const auto& bound, auto state) {
            require(state == core::socket::State::OK, "listen on loopback");
            peer.connect(bound.getPort(), true);
            SSL_set_msg_callback(peer.ssl, observeAlert);
        });
        bool requested = false;
        result.expectTrue(runUntil(
                              [&] {
                                  return fatalWrite ? session.disconnected == 1 : refused;
                              },
                              [&] {
                                  peer.handshake();
                                  if (!fatalWrite && peer.ready && session.context) {
                                      if (!requested) {
                                          require(SSL_renegotiate(peer.ssl) == 1, "client requests renegotiation");
                                          requested = true;
                                      }
                                      char byte;
                                      peer.read(&byte, 1);
                                  }
                              }),
                          "observe the TLS endpoint's decision");
        if (fatalWrite) {
            result.expectTrue(injected && reportWantRead == nullptr, "SSL_write reported WANT_READ");
            result.expectEqual(EPROTO, disconnectError, "TLS write fails with EPROTO");
        } else {
            result.expectTrue(requested && refused, "server sent warning no_renegotiation");
        }
    }
    return result.processResult();
}
