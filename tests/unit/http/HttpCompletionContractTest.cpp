// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "HttpTestConnection.h"
#include "core/SNodeC.h"
#include "core/socket/stream/SocketConnection.h"
#include "express/Response.h"
#include "tests/support/DispatchTick.h"
#include "tests/support/TestResult.h"
#include "web/http/client/Request.h"
#include "web/http/client/SocketContext.h"
#include "web/http/server/Response.h"
#include "web/http/server/SocketContext.h"
#include "web/http/server/SocketContextUpgradeFactory.h"

#include <string_view>

namespace {
    using tests::http::TestSocketConnection;
    using tests::support::TestResult;

    class UnavailableProtocol final : public web::http::server::SocketContextUpgradeFactory {
    public:
        std::string name() override {
            return "unavailable";
        }
        web::http::SocketContextUpgrade<Request, Response>* create(core::socket::stream::SocketConnection*, Request*, Response*) override {
            ++attempts;
            checkRefCount();
            return nullptr;
        }
        static inline int attempts = 0;
    };

    enum class Delivery { Live, Released, Stopping };

    void clientNotification(TestResult& test, bool upgrade, Delivery delivery) {
        int calls = 0;
        {
            TestSocketConnection connection;
            web::http::client::SocketContext context(
                &connection,
                [&](const auto& request) {
                    if (upgrade) {
                        request->upgrade(
                            "/",
                            "unknown-test-protocol",
                            [&](bool success) {
                                test.expectTrue(!success, "client reports unsupported upgrade");
                                ++calls;
                            },
                            [](const auto&, const auto&, bool) {
                            },
                            [](const auto&, const auto&) {
                            });
                    } else {
                        request->sendFile(
                            "/dev/null/missing",
                            [&](int error) {
                                test.expectTrue(error != 0, "client reports file open failure");
                                ++calls;
                            },
                            [](const auto&, const auto&) {
                            },
                            [](const auto&, const auto&) {
                            });
                    }
                    test.expectEqual(0, calls, "client submission returns before status");
                },
                [](const auto&) {
                },
                "localhost",
                false);
            connection.setSocketContext(&context);
            if (delivery != Delivery::Released) {
                tests::support::dispatchTick();
            }
        }
        tests::support::dispatchTick();
        test.expectEqual(delivery == Delivery::Live ? 1 : 0, calls, "client delivers once to a live owner on a running loop");
    }

    void stopWithQueuedClientRequest(TestResult& test) {
        std::weak_ptr<const void> queuedPayload;
        {
            TestSocketConnection connection;
            web::http::client::SocketContext context(
                &connection,
                [&](const auto& request) {
                    const auto payload = std::make_shared<int>();
                    queuedPayload = payload;
                    request->sendFile(
                        "/dev/null/missing",
                        [](int) {
                        },
                        [](const auto&, const auto&) {
                        },
                        [](const auto&, const auto&) {
                        });
                    request->url = "/queued";
                    request->end(
                        [payload](const auto&, const auto&) {
                        },
                        [](const auto&, const auto&) {
                        });
                },
                [](const auto&) {
                },
                "localhost",
                false);
            connection.setSocketContext(&context);
            test.expectTrue(!queuedPayload.expired(), "the queued request owns its callback after submission");
            core::SNodeC::stop();
            tests::support::dispatchTick();
            test.expectTrue(connection.written.empty(),
                            "the failed request's deferred dequeue cannot send another request during shutdown");
        }
        test.expectTrue(queuedPayload.expired(), "destroying the HTTP context releases the unstarted request and its callbacks");
    }

    void pendingResponse(TestResult& test) {
        struct Connection : TestSocketConnection {
            using SocketConnection::finishContextSwitch;
        } connection;
        struct Context : web::http::server::SocketContext {
            using core::socket::stream::SocketContext::readFromPeer;
            using SocketContext::SocketContext;
        };
        int requests = 0;
        int aborted = 0;
        auto* context = new Context(&connection, [&](const auto&, const auto& response) {
            const int id = ++requests;
            response->getSocketContext()->setOnRequestAborted([&, id] {
                aborted += id;
            });
            if (id == 1) {
                response->end();
            }
        });
        connection.setSocketContext(context);
        const auto input = connection.input;
        context->readFromPeer();
        connection.input = input;
        context->readFromPeer();
        Context replacement(&connection, {});
        connection.setSocketContext(&replacement);
        connection.finishContextSwitch();
        test.expectTrue(requests == 2 && aborted == 2, "detachment synchronously aborts only the unfinished HTTP request");
    }

    void serverNotification(
        TestResult& test,
        bool upgrade,
        Delivery delivery,
        std::string_view input = "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: Upgrade\r\nUpgrade: unknown-test-protocol\r\n\r\n",
        int expectedStatus = 404) {
        int calls = 0;
        {
            TestSocketConnection connection;
            connection.input = input;
            struct Context : web::http::server::SocketContext {
                using core::socket::stream::SocketContext::readFromPeer;
                using SocketContext::SocketContext;
            };
            Context context(&connection, [&](const auto& request, const auto& response) {
                if (upgrade) {
                    response->upgrade(request, [&](const std::string& selected) {
                        test.expectTrue(selected.empty(), "server reports no selected protocol");
                        ++calls;
                    });
                    test.expectTrue(connection.written.starts_with("HTTP/1.1 " + std::to_string(expectedStatus) + " "),
                                    "framework sends the selected error");
                } else {
                    express::Response facade(response);
                    const auto status = [&](int error) {
                        test.expectTrue(error != 0, "server reports file open failure");
                        ++calls;
                    };
                    facade.sendFile("/dev/null/missing", status);
                    facade.download("/dev/null/missing", status);
                }
                test.expectEqual(0, calls, "server submission returns before status");
            });
            while (!connection.input.empty() && context.readFromPeer() != 0) {
            }
            if (delivery != Delivery::Released) {
                tests::support::dispatchTick();
            }
        }
        tests::support::dispatchTick();
        test.expectEqual(delivery == Delivery::Live ? (upgrade ? 1 : 2) : 0, calls, "server delivers once to each live submission");
    }
} // namespace

int main(int argc, char** argv) {
    TestResult test;
    core::SNodeC::init(argc, argv);
    pendingResponse(test);
    web::http::server::SocketContextUpgradeFactory::link("unavailable", []() -> web::http::server::SocketContextUpgradeFactory* {
        return new UnavailableProtocol;
    });
    serverNotification(test, true, Delivery::Live, "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n", 400);
    serverNotification(
        test, true, Delivery::Live, "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: Upgrade\r\nUpgrade: unavailable\r\n\r\n");
    test.expectEqual(1, UnavailableProtocol::attempts, "a selected factory that cannot create a context reports failure");
    for (const auto delivery : {Delivery::Live, Delivery::Released, Delivery::Stopping}) {
        if (delivery == Delivery::Stopping) {
            stopWithQueuedClientRequest(test);
        }
        for (const bool upgrade : {false, true}) {
            clientNotification(test, upgrade, delivery);
            serverNotification(test, upgrade, delivery);
        }
    }
    core::SNodeC::free();
    return test.processResult();
}
