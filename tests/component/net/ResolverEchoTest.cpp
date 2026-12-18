// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/SNodeC.h"
#include "core/socket/stream/SocketContext.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "tests/support/NetworkTest.h"

#include <iostream>

int main(int argc, char** argv) {
    std::string mode(argv[1]);
    argv[1] = argv[0];
    core::SNodeC::init(argc - 1, argv + 1);
    using namespace net::in::stream::legacy;
    using namespace tests::support;
    Session echo, outbound;
    SocketServer<Factory, Session&> server("echo", echo);
    SocketClient<Factory, Session&> client("outbound", outbound);
    server.getConfig()->Instance::forceUnrequired();
    client.getConfig()->Instance::forceUnrequired();
    server.getConfig()->Remote::setReverseLookup(mode == "ptr");
    bool numericFallback = false;
    server.setOnConnected([&](auto* connection) {
        if (connection->getRemoteAddress().getHost() == "127.0.0.2") {
            numericFallback = true;
        }
    });
    echo.onData = [&](auto* context) {
        if (echo.received != "y" || numericFallback) {
            context->sendToPeer(echo.received);
        }
        echo.received.clear();
    };
    server.listen(net::in::SocketAddress("127.0.0.1", 0), [&](const auto& bound, const core::socket::State& state) {
        if (state == core::socket::State::OK) {
            std::cout << "PORT " << bound.getPort() << std::endl;
            if (mode == "a") {
                client.connect(net::in::SocketAddress("unanswered.test.", bound.getPort()), [](const auto&, const auto&) {
                });
            }
        }
    });
    return core::SNodeC::start();
}
