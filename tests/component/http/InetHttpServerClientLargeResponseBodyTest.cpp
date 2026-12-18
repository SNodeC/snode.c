#include "HttpServerClientBehaviorTest.h"
#include "core/SNodeC.h"
#include "support/TestResult.h"
#include "web/http/legacy/in/Client.h"
#include "web/http/legacy/in/Server.h"

#include <string_view>
#include <sys/socket.h>

int main(int argc, char* argv[]) {
    tests::support::TestResult testResult;
    int result = tests::support::cTestSkipReturnCode;

    if (tests::support::shouldSkipRootWithoutSNodeCGroup()) {
        tests::support::printRootWithoutSNodeCGroupSkipMessage("InetHttpServerClientLargeResponseBodyTest");
    } else {
        tests::component::http::BehaviorState state;

        const bool lateInput = argc == 2 && std::string_view(argv[1]) == "late-input";
        const auto bodySize = lateInput ? 4U * 1024U * 1024U : tests::component::http::boundedBodySize;
        state.serverBody = tests::component::http::makePatternBody(bodySize);
        core::SNodeC::init(lateInput ? 1 : argc, argv);

        using Server = web::http::legacy::in::Server;
        using Client = web::http::legacy::in::Client;

        int peer = -1;
        const Server server("ipv4-http-behavior-server", [&](const auto& request, const auto& response) {
            tests::component::http::handleLargeResponseRequest(request, response, state);
            if (lateInput) {
                constexpr std::string_view extra = "\r\nGET /late HTTP/1.1\r\nHost: localhost\r\n\r\n";
                testResult.expectTrue(::send(peer, extra.data(), extra.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(extra.size()),
                                      "extra input arrives after the response is queued");
            }
        });
        Client client(
            "ipv4-http-behavior-client",
            [&state](const auto& request) {
                tests::component::http::sendLargeResponseRequest(request, state);
            },
            [&state](const auto&) {
                ++state.httpDisconnectedCount;
            });

        tests::component::http::configureHttpBehaviorTest(server, client, state);

        if (lateInput) {
            server.getConfig()->Connection::setWriteBlockSize(1024);
            client.setOnConnected([&peer](auto* connection) {
                peer = connection->getFd();
            });
        }

        server.listen(net::in::SocketAddress("127.0.0.1", 0),
                      [&client, &state](const auto& socketAddress, core::socket::State listenState) {
                          if (listenState == core::socket::State::OK) {
                              ++state.listenOkCount;
                              const std::uint16_t effectivePort = socketAddress.getPort();
                              if (effectivePort != 0) {
                                  ++state.effectiveListenEndpointOkCount;
                                  client.connect(net::in::SocketAddress("127.0.0.1", effectivePort),
                                                 [&state](const auto&, core::socket::State connectState) {
                                                     if (connectState == core::socket::State::OK) {
                                                         ++state.clientConnectOkCount;
                                                     } else {
                                                         ++state.unexpectedStateCount;
                                                         core::SNodeC::stop();
                                                     }
                                                 });
                              } else {
                                  ++state.unexpectedStateCount;
                                  core::SNodeC::stop();
                              }
                          } else {
                              ++state.unexpectedStateCount;
                              core::SNodeC::stop();
                          }
                      });

        const int startResult = core::SNodeC::start(utils::Timeval({1, 0}));
        tests::component::http::expectBehaviorCommon(testResult, state, "large response body", startResult);
        testResult.expectEqual(1, state.serverRequestCount, "IPv4 legacy HTTP server observes one large-response request");
        testResult.expectEqual(1, state.clientResponseCount, "IPv4 legacy HTTP client observes one large-response response");
        testResult.expectTrue(state.serverUrls == std::vector<std::string>({"/large-response"}),
                              "IPv4 legacy HTTP server observes large-response target");
        testResult.expectTrue(state.clientStatuses == std::vector<std::string>({"200"}),
                              "IPv4 legacy HTTP client observes large-response status 200");
        testResult.expectEqual(1, static_cast<int>(state.clientBodies.size()), "one complete response body");
        if (!state.clientBodies.empty()) {
            testResult.expectEqual(
                static_cast<int>(bodySize), static_cast<int>(state.clientBodies.front().size()), "complete response size");
            testResult.expectTrue(state.clientBodies.front() == state.serverBody, "exact response bytes");
        }
        testResult.expectTrue(state.clientSawContentLength, "IPv4 legacy HTTP client observes expected large-response Content-Length");
        result = testResult.processResult();
        core::SNodeC::free();
    }

    return result;
}
