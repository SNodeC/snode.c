#include "core/SNodeC.h"
#include "support/TestResult.h"
#include "web/http/legacy/in/Client.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
    struct State {
        int clientConnectFailureCount = 0, unexpectedConnectOkCount = 0, httpConnectedCount = 0, httpDisconnectedCount = 0,
            clientResponseCount = 0, parseErrorCount = 0;
    };
} // namespace

int main(int argc, char* argv[]) {
    tests::support::TestResult testResult;
    int result = tests::support::cTestSkipReturnCode;
    if (tests::support::shouldSkipRootWithoutSNodeCGroup()) {
        tests::support::printRootWithoutSNodeCGroupSkipMessage("InetHttpClientConnectFailureTest");
    } else {
        State state;

        // Keep the port bound but not listening until the refusal has been observed.
        const int reservation = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(address);
        const bool reserved = reservation >= 0 && ::bind(reservation, reinterpret_cast<sockaddr*>(&address), length) == 0 &&
                              ::getsockname(reservation, reinterpret_cast<sockaddr*>(&address), &length) == 0;
        const auto port = ntohs(address.sin_port);
        testResult.expectTrue(reserved && port != 0, "reserve a non-listening loopback port");

        core::SNodeC::init(argc, argv);
        web::http::legacy::in::Client client(
            "ipv4-http-connect-failure-client",
            [&state](const auto& request) {
                ++state.httpConnectedCount;
                request->method = "GET";
                request->url = "/must-not-send";
                request->set("Connection", "close");
                request->end(
                    [&state](const auto&, const auto&) {
                        ++state.clientResponseCount;
                        core::SNodeC::stop();
                    },
                    [&state](const auto&, const std::string&) {
                        ++state.parseErrorCount;
                        core::SNodeC::stop();
                    });
            },
            [&state](const auto&) {
                ++state.httpDisconnectedCount;
            });
        client.getConfig()->Instance::forceUnrequired();
        if (port == 0) {
            ++state.parseErrorCount;
        } else {
            client.connect(net::in::SocketAddress("127.0.0.1", port), [&state](const auto&, core::socket::State connectState) {
                if (connectState != core::socket::State::OK) {
                    ++state.clientConnectFailureCount;
                } else {
                    ++state.unexpectedConnectOkCount;
                }
                core::SNodeC::stop();
            });
        }
        const int startResult = core::SNodeC::start(utils::Timeval({1, 0}));
        if (reservation >= 0) {
            ::close(reservation);
        }
        testResult.expectEqual(0, startResult, "event loop stops successfully after IPv4 legacy HTTP connect failure");
        testResult.expectEqual(1, state.clientConnectFailureCount, "HTTP client connect callback reports one failure");
        testResult.expectEqual(0, state.unexpectedConnectOkCount, "HTTP client connect callback never reports OK");
        testResult.expectEqual(0, state.httpConnectedCount, "HTTP connected/request callback does not fire");
        testResult.expectEqual(0, state.clientResponseCount, "HTTP response callback does not fire");
        testResult.expectEqual(0, state.parseErrorCount, "HTTP parse-error callback does not fire");
        result = testResult.processResult();
        core::SNodeC::free();
    }
    return result;
}
