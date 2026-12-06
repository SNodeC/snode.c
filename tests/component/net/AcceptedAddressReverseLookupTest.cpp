// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later

#include "net/in/stream/legacy/SocketServer.h"
#include "net/in6/stream/legacy/SocketServer.h"
#include "tests/support/NetworkTest.h"

#include <netdb.h>
#include <string_view>

namespace {

    template <typename Server>
    void checkAcceptedAddresses(tests::support::TestResult& result, const char* loopback, bool localLookup, bool remoteLookup) {
        tests::support::Session session;
        Server server("listener", session);
        server.getConfig()->Instance::forceUnrequired();

        bool accepted = false;
        char loopbackName[NI_MAXHOST]{};
        server.setOnConnected([&](auto* connection) {
            accepted = true;
            result.expectTrue(connection->getLocalAddress().getHost() == (localLookup ? loopbackName : loopback),
                              "accepted connection reports expected local host");
            result.expectTrue(connection->getRemoteAddress().getHost() == (remoteLookup ? loopbackName : loopback),
                              "accepted connection reports expected remote host");
            core::SNodeC::stop();
        });

        server.listen(typename Server::SocketAddress(loopback, 0), [&](auto bound, const core::socket::State& state) {
            if (state == core::socket::State::OK) {
                const sockaddr& address = bound.getSockAddr();
                if (localLookup || remoteLookup) {
                    result.expectEqual(
                        0,
                        ::getnameinfo(&address, bound.getSockAddrLen(), loopbackName, sizeof(loopbackName), nullptr, 0, NI_NAMEREQD),
                        "loopback has a local host name");
                }
                const int peer = ::socket(address.sa_family, SOCK_STREAM, 0);
                if (::connect(peer, &address, bound.getSockAddrLen()) != 0) {
                    result.expectTrue(false, "client connects to loopback listener");
                    core::SNodeC::stop();
                }
                if (peer >= 0) {
                    ::close(peer);
                }
            } else {
                result.expectTrue(false, "server listens on loopback");
                core::SNodeC::stop();
            }
        });
        result.expectEqual(0, core::SNodeC::start(), "event loop exits successfully");
        result.expectTrue(accepted, "server accepted the connection");
        core::SNodeC::free();
    }

} // namespace

int main(int argc, char* argv[]) {
    tests::support::TestResult result;
    if (argc >= 4) {
        const bool ipv6 = std::string_view(argv[1]) == "ipv6";
        const bool localLookup = std::string_view(argv[2]) == "true";
        const bool remoteLookup = std::string_view(argv[3]) == "true";
        argv[3] = argv[0];
        core::SNodeC::init(argc - 3, argv + 3);
        if (ipv6) {
            checkAcceptedAddresses<net::in6::stream::legacy::SocketServer<tests::support::Factory, tests::support::Session&>>(
                result, "::1", localLookup, remoteLookup);
        } else {
            checkAcceptedAddresses<net::in::stream::legacy::SocketServer<tests::support::Factory, tests::support::Session&>>(
                result, "127.0.0.1", localLookup, remoteLookup);
        }
    } else {
        result.expectTrue(false, "expected address family and local and remote lookup expectations");
    }
    return result.processResult();
}
