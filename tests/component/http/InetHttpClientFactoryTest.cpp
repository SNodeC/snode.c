#include "core/SNodeC.h"
#include "core/socket/State.h"
#include "net/in/SocketAddress.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "support/TestResult.h"
#include "utils/Timeval.h"
#include "web/http/client/Client.h"
#include "web/http/client/Request.h"
#include "web/http/client/Response.h"
#include "web/http/client/SocketContextFactory.h"
#include "web/http/legacy/in/Server.h"
#include "web/http/server/Request.h"
#include "web/http/server/Response.h"

#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <utility>

namespace {
    using Request = std::shared_ptr<web::http::client::MasterRequest>;
    using Callback = std::function<void(const Request&)>;

    template <typename Argument>
    class Factory final : public web::http::client::SocketContextFactory {
    public:
        Factory(Callback onConnected,
                Callback onDisconnected,
                const std::function<net::config::ConfigInstance&()>& getConfig,
                Argument argument)
            : SocketContextFactory(
                  [onConnected = std::move(onConnected),
                   extra = std::tuple<Argument>(std::forward<Argument>(argument))](const Request& request) {
                      request->set("X-Factory-Argument", std::get<0>(extra));
                      onConnected(request);
                  },
                  std::move(onDisconnected),
                  getConfig) {
        }
    };

    template <typename Argument>
    using Client = web::http::client::Client<net::in::stream::legacy::SocketClient, Factory<Argument>, Argument>;
} // namespace

int main(int argc, char* argv[]) {
    using tests::support::TestResult;
    int result = tests::support::cTestSkipReturnCode;

    if (tests::support::shouldSkipRootWithoutSNodeCGroup()) {
        tests::support::printRootWithoutSNodeCGroupSkipMessage("InetHttpClientFactoryTest");
    } else {
        core::SNodeC::init(argc, argv);
        TestResult test;
        int responses = 0;
        int disconnected = 0;
        std::string host;

        const auto connected = [&](std::string expected) -> Callback {
            return [&, expected = std::move(expected)](const Request& request) {
                request->method = "GET";
                request->url = "/";
                request->set("Connection", "close");
                request->end(
                    [&, expected](const auto&, const auto& response) {
                        test.expectTrue(response->get("X-Factory-Argument") == expected,
                                        "HTTP server receives factory argument " + expected);
                        test.expectTrue(response->get("X-Request-Host") == host, "HTTP server receives the fallback Host");
                        ++responses;
                    },
                    [&](const auto&, const std::string&) {
                        test.expectTrue(false, "HTTP response parses");
                        core::SNodeC::stop();
                    });
            };
        };
        const Callback onValueConnected = connected("value");
        const Callback onReferenceConnected = connected("updated reference");
        const Callback onDisconnected = [&](const Request&) {
            if (++disconnected == 2) {
                core::SNodeC::stop();
            }
        };

        const web::http::legacy::in::Server server("factory-server", [](const auto& request, const auto& response) {
            response->set("X-Factory-Argument", request->get("X-Factory-Argument")).set("X-Request-Host", request->get("Host")).send("ok");
        });
        server.getConfig()->Instance::forceUnrequired();

        std::string byValue = "value";
        std::string byReference = "reference";
        const Client<std::string> valueClient("factory-value", onValueConnected, onDisconnected, byValue);
        const Client<std::string&> referenceClient(onReferenceConnected, onDisconnected, byReference);
        byValue = "updated value";
        byReference = "updated reference";
        valueClient.getConfig()->Instance::forceUnrequired();
        referenceClient.getConfig()->Instance::forceUnrequired();

        const auto onConnect = [&](const net::in::SocketAddress&, core::socket::State state) {
            if (state != core::socket::State::OK) {
                test.expectTrue(false, "HTTP client connects");
                core::SNodeC::stop();
            }
        };
        server.listen(net::in::SocketAddress("127.0.0.1", 0), [&](const auto& address, core::socket::State state) {
            if (state == core::socket::State::OK) {
                host = address.toString(false);
                valueClient.connect(address, onConnect);
                referenceClient.connect(address, onConnect);
            } else {
                test.expectTrue(false, "HTTP server listens");
                core::SNodeC::stop();
            }
        });

        test.expectEqual(0, core::SNodeC::start(utils::Timeval({1, 0})), "HTTP event loop stops successfully");
        test.expectEqual(2, responses, "both clients receive an HTTP response");
        test.expectEqual(2, disconnected, "both clients invoke the lvalue disconnection callback");
        core::SNodeC::free();
        result = test.processResult();
    }

    return result;
}
