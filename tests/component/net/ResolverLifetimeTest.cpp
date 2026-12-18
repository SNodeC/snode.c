// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/SNodeC.h"
#include "core/socket/stream/SocketContext.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "support/TestResult.h"
#include "tests/support/NetworkTest.h"

#include <dlfcn.h>
#include <iostream>
#include <utility>

namespace {
    bool flowStopped = false;
    int lateStreamSockets = 0;
} // namespace

extern "C" int socket(int domain, int type, int protocol) noexcept {
    const static auto real = reinterpret_cast<decltype(&socket)>(dlsym(RTLD_NEXT, "socket"));
    if (flowStopped && (domain == AF_INET || domain == AF_INET6) && (type & ~(SOCK_CLOEXEC | SOCK_NONBLOCK)) == SOCK_STREAM) {
        ++lateStreamSockets;
    }
    return real(domain, type, protocol);
}

int main(int, char** argv) {
    using namespace net::in::stream::legacy;
    using namespace tests::support;
    using Address = net::in::SocketAddress;

    const std::string mode(argv[1]);
    core::SNodeC::init(1, argv);
    TestResult result;
    Session commands, pending;
    SocketServer<Factory, Session&> control("control", commands);
    SocketServer<Factory, Session&> listener("pending-listener", pending);
    SocketClient<Factory, Session&> client("pending-client", pending);
    control.getConfig()->Instance::forceUnrequired();
    listener.getConfig()->Instance::forceUnrequired();
    client.getConfig()->Instance::forceUnrequired();
    listener.getConfig()->Remote::setReverseLookup(true);

    int late = 0;
    int barriers = 0;
    decltype(listener)::FlowHandle listenFlow;
    decltype(client)::FlowHandle connectFlow;
    listener.setOnConnected([&](auto*) {
        ++late;
    });
    commands.onData = [&](auto* context) {
        const auto command = std::exchange(commands.received, {});
        if (command == "Q") {
            core::SNodeC::stop();
        } else if (command == "B") {
            if (listenFlow) {
                listenFlow->terminateFlow();
            }
            if (connectFlow) {
                connectFlow->terminateFlow();
            }
            flowStopped = true;
            Address("barrier.test.").resolve([&, context](const auto&, const auto& state) {
                result.expectTrue(state == core::socket::State::OK, "independent DNS lookup delivers");
                ++barriers;
                context->sendToPeer("B");
            });
        }
    };
    control.listen(Address("127.0.0.1", 0), [&](const auto& bound, const auto& state) {
        result.expectTrue(state == core::socket::State::OK, "control listener available");
        std::cout << "CONTROL " << bound.getPort() << std::endl;
        if (mode == "cancel-ptr") {
            listenFlow = listener.listen(Address("127.0.0.1", 0), [&](const auto& target, const auto& listening) {
                result.expectTrue(listening == core::socket::State::OK, "target listener available");
                std::cout << "TARGET " << target.getPort() << std::endl;
            });
        } else if (mode == "cancel-listen") {
            listenFlow = listener.listen(Address("held.test.", 0), [&](const auto&, const auto&) {
                ++late;
            });
        } else {
            connectFlow = client.connect(Address("held.test.", bound.getPort()), [&](const auto&, const auto&) {
                ++late;
            });
        }
    });
    core::SNodeC::start();
    result.expectEqual(0, lateStreamSockets, "a stopped flow never opens a transport socket after DNS");
    result.expectEqual(0, late, "cancelled lookup never establishes a connection or calls onStatus");
    result.expectEqual(mode == "shutdown" ? 0 : 1, barriers, "event loop serves the independent lookup");
    return result.processResult();
}
