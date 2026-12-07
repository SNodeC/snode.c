// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later

#include "core/EventReceiver.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "net/in6/stream/legacy/SocketClient.h"
#include "net/in6/stream/legacy/SocketServer.h"
#include "tests/support/NetworkTest.h"

#include <netdb.h>
#include <string>
#include <string_view>

namespace {

    template <typename Server, typename Client>
    void checkConnectionAddresses(
        tests::support::TestResult& result, const char* loopback, bool serverLocalLookup, bool serverRemoteLookup, bool clientLookup) {
        tests::support::Session serverSession;
        tests::support::Session clientSession;
        Server server("listener", serverSession);
        Client client("client", clientSession);
        server.getConfig()->Instance::forceUnrequired();
        client.getConfig()->Instance::forceUnrequired();

        int checked = 0;
        bool accepted = false;
        bool connected = false;
        char loopbackName[NI_MAXHOST]{};
        const auto check = [&](auto* connection, bool localLookup, bool remoteLookup, const std::string& side) {
            result.expectTrue(connection->getLocalAddress().getHost() == loopback && connection->getRemoteAddress().getHost() == loopback,
                              side + " starts with numeric addresses");
            core::EventReceiver::atNextTick([&, connection, localLookup, remoteLookup, side] {
                result.expectTrue(connection->getLocalAddress().getHost() == (localLookup ? loopbackName : loopback),
                                  side + " connection reports expected local host");
                result.expectTrue(connection->getRemoteAddress().getHost() == (remoteLookup ? loopbackName : loopback),
                                  side + " connection reports expected remote host");
                if (++checked == 2) {
                    core::SNodeC::stop();
                }
            });
        };
        server.setOnConnected([&](auto* connection) {
            accepted = true;
            check(connection, serverLocalLookup, serverRemoteLookup, "accepted");
        });
        client.setOnConnected([&](auto* connection) {
            connected = true;
            check(connection, clientLookup, clientLookup, "outgoing");
        });

        server.listen(typename Server::SocketAddress(loopback, 0), [&](auto bound, const core::socket::State& state) {
            if (state == core::socket::State::OK) {
                if (serverLocalLookup || serverRemoteLookup || clientLookup) {
                    result.expectEqual(
                        0,
                        ::getnameinfo(
                            &bound.getSockAddr(), bound.getSockAddrLen(), loopbackName, sizeof(loopbackName), nullptr, 0, NI_NAMEREQD),
                        "loopback has a local host name");
                }
                client.connect(bound, [&](const auto&, const core::socket::State& connectState) {
                    if (connectState != core::socket::State::OK) {
                        result.expectTrue(false, "client connects to loopback listener");
                        core::SNodeC::stop();
                    }
                });
            } else {
                result.expectTrue(false, "server listens on loopback");
                core::SNodeC::stop();
            }
        });
        result.expectEqual(0, core::SNodeC::start(), "event loop exits successfully");
        result.expectTrue(accepted && connected, "both connection callbacks ran");
        core::SNodeC::free();
    }

} // namespace

int main(int argc, char* argv[]) {
    tests::support::TestResult result;
    if (argc >= 5) {
        const bool ipv6 = std::string_view(argv[1]) == "ipv6";
        const bool serverLocalLookup = std::string_view(argv[2]) == "true";
        const bool serverRemoteLookup = std::string_view(argv[3]) == "true";
        const bool clientLookup = std::string_view(argv[4]) == "true";
        argv[4] = argv[0];
        core::SNodeC::init(argc - 4, argv + 4);
        using tests::support::Factory;
        using tests::support::Session;
        if (ipv6) {
            using namespace net::in6::stream::legacy;
            checkConnectionAddresses<SocketServer<Factory, Session&>, SocketClient<Factory, Session&>>(
                result, "::1", serverLocalLookup, serverRemoteLookup, clientLookup);
        } else {
            using namespace net::in::stream::legacy;
            checkConnectionAddresses<SocketServer<Factory, Session&>, SocketClient<Factory, Session&>>(
                result, "127.0.0.1", serverLocalLookup, serverRemoteLookup, clientLookup);
        }
    } else {
        result.expectTrue(false, "expected address family and server and client lookup expectations");
    }
    return result.processResult();
}
