// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/EventLoop.h"
#include "core/timer/Timer.h"
#include "express/Dispatcher.h"
#include "express/legacy/in/WebApp.h"
#include "support/TestResult.h"
#include "tests/support/NetworkTest.h"

#include <cstddef>
#include <iostream>
#include <list>

namespace {
    // Count traversal at its first boundary. A failed assertion here never needs a stale socket context.
    class TraversalProbe final : public express::Dispatcher {
    public:
        TraversalProbe(const express::Route& routes, int& lateTraversals)
            : lateTraversals(lateTraversals) {
            nextRoute = std::make_shared<express::Route>(routes);
        }

        bool dispatch(express::Controller& controller, const express::MountPoint&, bool strict, bool insensitive, bool merge) override {
            bool handled = true;
            if (controller.getResponse()->isConnected()) {
                handled = dispatchNext(controller, strict, insensitive, merge);
            } else {
                ++lateTraversals;
            }
            return handled;
        }

        std::list<std::string> getRoutes(const std::string& path, const express::MountPoint&, bool strict) const override {
            return nextRoute->getRoute(path, strict);
        }

    private:
        int& lateTraversals;
    };

    class TestRouter : public express::Router {
    public:
        void observeTraversal(int& lateTraversals) {
            static_cast<express::Route&>(*rootRoute) =
                express::Route("use", "", std::make_shared<TraversalProbe>(*rootRoute, lateTraversals));
        }
    };
} // namespace

int main(int, char** argv) {
    using namespace tests::support;
    Runtime runtime;
    TestResult result;
    Peer peer;
    const std::string scenario(argv[1]);
    const bool delayed = scenario == "timer-connected" || scenario == "timer-disconnected";
    const bool disconnectedTimer = scenario == "timer-disconnected";
    TestRouter router;
    int entered = 0, middle = 0, handlers = 0, resumed = 0, lateTraversals = 0, disconnects = 0;
    unsigned long traversalTick = 0, disconnectTick = 0;
    bool chainComplete = false;
    std::string wire;
    router.get(
        "/test",
        [&] MIDDLEWARE(req, res, next) {
            ++entered;
            traversalTick = core::EventLoop::getTickCounter();
            auto scheduleNext = [&, next, res] {
                core::timer::Timer::singleshotTimer(
                    [&, next, res] {
                        result.expectTrue(core::EventLoop::getTickCounter() > traversalTick, "timer resumed in a later tick");
                        result.expectTrue(res->isConnected() == !disconnectedTimer, "timer observes the expected response state");
                        next();
                        ++resumed;
                    },
                    utils::Timeval(0.001));
            };
            res->getSocketContext()->setOnDisconnected([&, scheduleNext, res] {
                ++disconnects;
                disconnectTick = core::EventLoop::getTickCounter();
                result.expectTrue(!res->isConnected(), "onDisconnected observes the detached response");
                if (disconnectedTimer) {
                    scheduleNext();
                } else if (!delayed) {
                    result.expectTrue(chainComplete, "onDisconnected runs after the complete synchronous traversal");
                }
            });
            if (disconnectedTimer) {
                peer.close();
            } else if (delayed) {
                scheduleNext();
            } else {
                if (scenario == "handler-closes") {
                    res->getSocketContext()->close();
                } else {
                    peer.close();
                }
                result.expectTrue(res->isConnected(), "requesting closure leaves the running middleware connected");
                next();
            }
        },
        [&] MIDDLEWARE(req, res, next) {
            ++middle;
            result.expectTrue(res->isConnected(), "next middleware observes a connected response");
            next();
        },
        [&] APPLICATION(req, res) {
            ++handlers;
            result.expectTrue(res->isConnected(), "terminal handler observes a connected response");
            if (delayed) {
                res->send("timer reached handler");
            } else {
                result.expectTrue(core::EventLoop::getTickCounter() == traversalTick && disconnects == 0, "chain completes synchronously");
            }
            chainComplete = true;
        });
    router.observeTraversal(lateTraversals);
    const express::legacy::in::WebApp app("async-next", router);
    app.getConfig()->Instance::forceUnrequired();
    app.listen(net::in::SocketAddress("127.0.0.1", 0), [&](const auto& address, auto state) {
        require(state == core::socket::State::OK, "listen on loopback");
        peer.connect(address.getPort());
        const std::string request = "GET /test HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        require(peer.write(request) == static_cast<int>(request.size()), "write request");
    });
    result.expectTrue(runUntil(
                          [&] {
                              return disconnects == 1 &&
                                     (!delayed || (resumed == 1 && (disconnectedTimer || wire.ends_with("timer reached handler"))));
                          },
                          [&] {
                              if (scenario == "timer-connected") {
                                  char bytes[1024];
                                  const int count = peer.read(bytes, sizeof(bytes));
                                  if (count > 0) {
                                      wire.append(bytes, static_cast<std::size_t>(count));
                                  }
                              }
                          }),
                      "request lifecycle completed");
    result.expectEqual(1, entered, "first middleware entered exactly once");
    result.expectEqual(delayed ? 1 : 0, resumed, "timer continuation returned exactly once when scheduled");
    result.expectEqual(0, lateTraversals, "root abandoned traversal before reaching its first dispatcher");
    result.expectEqual(disconnectedTimer ? 0 : 1, middle, "middle middleware calls");
    result.expectEqual(disconnectedTimer ? 0 : 1, handlers, "terminal handler calls");
    result.expectEqual(1, disconnects, "one disconnect notification");
    if (!delayed) {
        std::cout << scenario << " traversal tick=" << traversalTick << " disconnect tick=" << disconnectTick << '\n';
    }
    return result.processResult();
}
