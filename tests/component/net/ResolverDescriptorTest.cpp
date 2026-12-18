// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/DescriptorEventPublisher.h"
#include "core/EventLoop.h"
#include "core/EventMultiplexer.h"
#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "net/in/SocketAddress.h"
#include "support/TestResult.h"

#include <ares.h>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <dlfcn.h>
#include <fcntl.h>
#include <functional>
#include <netinet/in.h>
#include <string>
#include <tuple>
#include <typeinfo>
#include <unistd.h>

namespace {
    const ares_socket_functions* sockets = nullptr;
    void* owner = nullptr;
    ares_sock_state_cb interest = nullptr;
    int first = -1;
    std::string testServer;
    std::function<void(int)> ready;
    template <typename R, typename... Args>
    auto parameters(R (*)(Args...)) -> std::tuple<Args...>;
    using Install = decltype(parameters(&ares_set_socket_functions));

    std::array<int, 2> registrations() {
        auto& mux = core::EventLoop::instance().getEventMultiplexer();
        return {mux.getDescriptorEventPublisher(core::EventMultiplexer::RD).getObservedEventReceiverCount(),
                mux.getDescriptorEventPublisher(core::EventMultiplexer::WR).getObservedEventReceiverCount()};
    }
} // namespace

extern "C" void
ares_set_socket_functions(std::tuple_element_t<0, Install> channel, std::tuple_element_t<1, Install> functions, void* data) {
    static const auto real = reinterpret_cast<decltype(&ares_set_socket_functions)>(dlsym(RTLD_NEXT, "ares_set_socket_functions"));
    sockets = functions;
    owner = data;
    real(channel, functions, data);
}

using Init = decltype(parameters(&ares_init_options));
extern "C" int ares_init_options(std::tuple_element_t<0, Init> channel, std::tuple_element_t<1, Init> options, int mask) {
    static const auto real = reinterpret_cast<decltype(&ares_init_options)>(dlsym(RTLD_NEXT, "ares_init_options"));
    if (mask & ARES_OPT_SOCK_STATE_CB) {
        interest = options->sock_state_cb;
    }
    ares_options local = *options;
    char lookupOrder[] = "b";
    local.lookups = lookupOrder;
    int status = real(channel, &local, mask | ARES_OPT_LOOKUPS);
    if (status == ARES_SUCCESS) {
        status = ares_set_servers_ports_csv(*channel, testServer.c_str());
    }
    return status;
}

extern "C" void ares_process_fd(std::tuple_element_t<0, Install> channel, int read, int write) {
    static const auto real = reinterpret_cast<decltype(&ares_process_fd)>(dlsym(RTLD_NEXT, "ares_process_fd"));
    if (first >= 0 && (read == first || write == first)) {
        ready(read);
    } else {
        real(channel, read, write);
    }
}

int main(int, char** argv) {
    std::string backend = argv[1];
    core::SNodeC::init(1, argv);
    tests::support::TestResult result;
    auto& mux = core::EventLoop::instance().getEventMultiplexer();
    result.expectTrue(std::string(typeid(mux).name()).find(backend) != std::string::npos, "selected descriptor multiplexer is " + backend);
    result.expectTrue(&mux == &::EventMultiplexer(), "loop uses the linked multiplexer factory");
    const auto idle = registrations();
    auto baseline = idle;
    int stages = 0;
    int events = 0;
    const int sink = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    sockaddr_in server{};
    server.sin_family = AF_INET;
    server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(server);
    result.expectTrue(bind(sink, reinterpret_cast<sockaddr*>(&server), size) == 0 &&
                          getsockname(sink, reinterpret_cast<sockaddr*>(&server), &size) == 0,
                      "private DNS sink bound");
    testServer = "127.0.0.1:" + std::to_string(ntohs(server.sin_port));
    net::in::SocketAddress("pending.test.").resolve([&](auto, auto) {
        result.expectTrue(false, "shutdown cancels pending query");
    });
    core::EventReceiver::atNextTick([&] {
        baseline = registrations();
        result.expectTrue(baseline == std::array{idle[0] + 1, idle[1] + 1}, "one pending query keeps its DNS socket registered");
        first = sockets->asocket(AF_INET, SOCK_DGRAM, 0, owner);
        result.expectTrue(registrations() == std::array{baseline[0] + 1, baseline[1] + 1}, "opening registers both directions");
        sockaddr_in loopback{};
        loopback.sin_family = AF_INET;
        loopback.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(loopback);
        result.expectTrue(bind(first, reinterpret_cast<sockaddr*>(&loopback), length) == 0 &&
                              getsockname(first, reinterpret_cast<sockaddr*>(&loopback), &length) == 0 &&
                              sendto(first, "x", 1, 0, reinterpret_cast<sockaddr*>(&loopback), length) == 1,
                          "UDP socket is simultaneously readable and writable");
        interest(owner, first, 1, 1);
    });
    ready = [&](int read) {
        ++events;
        if (events == 1) {
            interest(owner, first, 0, 0);
            core::EventReceiver::atNextTick([&] {
                result.expectEqual(1, events, "queued sibling readiness suppressed after suspension");
                interest(owner, first, 1, 0);
            });
        } else {
            result.expectTrue(read == first, "only resumed read direction delivered");
            sockets->aclose(first, owner);
            result.expectTrue(registrations() == std::array{baseline[0] + 1, baseline[1] + 1},
                              "logical close leaves both watches until release");
            const int second = sockets->asocket(AF_INET, SOCK_DGRAM, 0, owner);
            result.expectTrue(first >= 0 && second >= 0 && second != first && fcntl(first, F_GETFD) >= 0,
                              "logical close retains first fd while opening second");
            result.expectTrue(registrations() == std::array{baseline[0] + 2, baseline[1] + 2},
                              "both descriptor numbers retain distinct registrations");
            ++stages;
            core::EventReceiver::atNextTick([&, second] {
                result.expectTrue(fcntl(first, F_GETFD) < 0 && errno == EBADF && fcntl(second, F_GETFD) >= 0,
                                  "release closes precisely the retired socket");
                result.expectTrue(registrations() == std::array{baseline[0] + 1, baseline[1] + 1}, "only second watch remains");
                sockets->aclose(second, owner);
                ++stages;
                core::EventReceiver::atNextTick([&] {
                    result.expectTrue(registrations() == baseline, "read and write registrations return to baseline");
                    ++stages;
                    core::SNodeC::stop();
                });
            });
        }
    };
    core::SNodeC::start();
    ready = {};
    close(sink);
    result.expectEqual(2, events, "exactly two readiness deliveries");
    result.expectEqual(3, stages, "all release boundaries observed");
    return result.processResult();
}
