// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "net/in/stream/tls/SocketClient.h"
#include "net/in/stream/tls/SocketServer.h"
#include "support/NetworkTest.h"
#include "support/TestResult.h"

#include <openssl/ssl.h>

namespace {
    int missingSlot = -1;
    int alert = 0;

    void observeHandshake(const SSL* ssl, int where, int value) {
        if ((where & SSL_CB_HANDSHAKE_START) != 0 && missingSlot >= 0) {
            tests::support::require(SSL_set_ex_data(const_cast<SSL*>(ssl), missingSlot, nullptr) == 1, "clear server ex-data");
        }
        if (where == SSL_CB_WRITE_ALERT) {
            alert = value & 0xff;
        }
    }
} // namespace

int main(int, char** argv) {
    using namespace tests::support;
    namespace tls = core::socket::stream::tls::detail;
    Runtime runtime;
    TestResult result;
    Session session;
    const int foreign = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
    require(foreign >= 0, "allocate foreign ex-data before the framework");
    net::in::stream::tls::SocketServer<Factory, Session&> server("tls-server", session);
    net::in::stream::tls::SocketClient<Factory, Session&> client("tls-client", session);
    server.getConfig()->Instance::forceUnrequired();
    client.getConfig()->Instance::forceUnrequired();
    client.getConfig()->setCaCertAcceptUnknown();
    auto* ctx = server.getConfig()->getSslCtx();
    require(installCertificate(ctx), "install test certificate");
    const std::string mode(argv[1]);
    if (mode == "missing-name") {
        missingSlot = tls::connectionNameIndex();
    } else if (mode == "missing-config") {
        missingSlot = tls::configIndex();
    }
    SSL_CTX_set_info_callback(ctx, observeHandshake);
    int handshakes = 0;
    const auto check = [&](auto* connection) {
        SSL* ssl = connection->getSSL();
        result.expectTrue(SSL_get_ex_data(ssl, foreign) == nullptr && SSL_set_ex_data(ssl, foreign, &result) == 1,
                          "the foreign slot is free to use");
        result.expectTrue(SSL_get_ex_data(ssl, tls::connectionNameIndex()) == &connection->getConnectionName() &&
                              SSL_get_ex_data(ssl, tls::configIndex()) == connection->getConfig(),
                          "foreign data leaves both framework slots intact");
        ++handshakes;
    };
    server.setOnConnected(check);
    client.setOnConnected(check);
    server.listen({"127.0.0.1", 0}, [&](const auto& bound, auto state) {
        require(state == core::socket::State::OK, "listen on loopback");
        client.connect(bound, [](const auto&, auto) {
        });
    });
    result.expectTrue(runUntil([&] {
                          return handshakes == 2 || alert != 0;
                      }),
                      "handshake reaches its expected outcome");
    result.expectEqual(missingSlot < 0 ? 2 : 0, handshakes, "only valid slots permit establishment");
    result.expectEqual(missingSlot < 0 ? 0 : SSL_AD_INTERNAL_ERROR, alert, "SNI rejects missing context with an internal error");
    return result.processResult();
}
