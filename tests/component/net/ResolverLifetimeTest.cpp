// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "tests/support/NetworkTest.h"

#include <iostream>

int main(int, char** argv) {
    using namespace net::in::stream::legacy;
    using namespace tests::support;
    using State = core::socket::State;
    const std::string mode(argv[1]);
    core::SNodeC::init(1, argv);
    TestResult result;
    Session session;
    SocketServer<Factory, Session&> server("lifetime-server", session);
    SocketClient<Factory, Session&> client("lifetime-client", session);
    server.getConfig()->Instance::forceUnrequired();
    client.getConfig()->Instance::forceUnrequired();
    server.getConfig()->Remote::setReverseLookup(mode != "cancel-flow");
    decltype(server)::SocketConnection* observed = nullptr;
    server.setOnDisconnect([&](auto* connection) {
        if (connection == observed) {
            observed = nullptr;
        }
        std::cout << "CLOSED" << std::endl;
    });
    using Address = net::in::SocketAddress;
    decltype(client)::FlowHandle flow;
    int late = 0;
    int barriers = 0;
    if (mode == "timeout-ptr") {
        server.setOnConnected([&](auto* connection) {
            observed = connection;
            connection->getRemoteAddress().resolve([&](auto address, auto state) {
                result.expectTrue(state == State::ERROR && address.getHost() == "127.0.0.2",
                                  "explicit PTR timeout preserves numeric address");
                if (observed) {
                    result.expectTrue(observed->getRemoteAddress().getHost() == "127.0.0.2",
                                      "automatic PTR timeout leaves the live address usable");
                    ++barriers;
                    observed->sendToPeer("T", 1);
                }
            });
        });
    }
    session.onData = [&](auto* context) {
        const auto command = std::exchange(session.received, {});
        if (command == "Q") {
            Address("127.0.0.1").resolve([&](auto, auto) {
                ++late;
            });
            core::SNodeC::stop();
        } else if (command == "B") {
            if (flow) {
                flow->terminateFlow();
            }
            Address("barrier.test.").resolve([&, context](auto, auto state) {
                result.expectTrue(state == State::OK, "independent answer delivered after late reply");
                ++barriers;
                context->sendToPeer("B");
            });
        }
    };
    server.listen(Address("127.0.0.1", 0), [&](const auto& bound, auto state) {
        result.expectTrue(state == State::OK, "control connection listens");
        std::cout << "PORT " << bound.getPort() << std::endl;
        if (mode == "shutdown" || mode == "cancel-flow") {
            flow = client.connect(Address("held.test.", bound.getPort()), [&](const auto&, auto) {
                ++late;
            });
        }
    });
    core::SNodeC::start();
    result.expectEqual(0, late, "no status or queued callback after cancellation or shutdown");
    result.expectEqual(mode == "shutdown" ? 0 : 1, barriers, "independent operation completes during cancellation");
    return result.processResult();
}
