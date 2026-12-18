// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/SNodeC.h"
#include "core/socket/State.h"
#include "net/in/SocketAddress.h"
#include "net/in/stream/legacy/config/ConfigSocketClient.h"
#include "net/in6/SocketAddress.h"
#include "net/in6/stream/legacy/config/ConfigSocketClient.h"
#include "net/stdio/SocketAddress.h"
#include "net/un/SocketAddress.h"
#include "support/DispatchTick.h"
#include "support/TestResult.h"
#ifdef SNODEC_TEST_BLUETOOTH
#include "net/l2/SocketAddress.h"
#include "net/rc/SocketAddress.h"
#endif

#include <cstddef>
#include <netdb.h>
#include <utility>
#include <vector>

namespace {
    using State = core::socket::State;

    template <typename Address, typename Check>
    void bothDirections(const std::string& family, Address address, Check check) {
        check(family + " forward", State::OK, [&](auto callback) {
            address.resolve(callback);
        });
        check(family + " reverse", State::OK, [&](auto callback) {
            const auto& native = reinterpret_cast<const typename Address::SockAddr&>(address.getSockAddr());
            Address::resolve(native, address.getSockAddrLen(), false, callback);
        });
    }

    template <typename Config, typename Check>
    void ipCases(const std::string& family, Config& config, Check check) {
        auto& remote = static_cast<typename Config::Remote&>(config);
        auto address = remote.getSocketAddress();
        using Address = decltype(address);
        bothDirections(family, address, check);
        check(family + " cache hit", State::OK, [&](auto callback) {
            remote.getSocketAddress(callback);
        });
        check(
            family + " numeric error",
            State::FATAL,
            [](auto callback) {
                Address("invalid").resolve(callback, {.aiFlags = AI_NUMERICHOST});
            },
            0);
        check(family + " invalid native address", State::FATAL, [](auto callback) {
            typename Address::SockAddr invalid{};
            Address::resolve(invalid, sizeof(invalid), true, callback);
        });
    }
} // namespace

int main(int argc, char* argv[]) {
    tests::support::TestResult result;
    net::in::stream::legacy::config::ConfigSocketClient v4("callback4");
    net::in6::stream::legacy::config::ConfigSocketClient v6("callback6");
    v4.Instance::forceUnrequired();
    v6.Instance::forceUnrequired();
    core::SNodeC::init(argc, argv);
    int primed = 0;
    const auto prime = [&](const auto&, const State& state) {
        result.expectTrue(state == State::OK, "cached endpoint resolved");
        ++primed;
    };
    v4.Remote::setSocketAddress({"127.0.0.1", 80})->getSocketAddress(prime);
    v6.Remote::setSocketAddress({"::1", 80})->getSocketAddress(prime);
    result.expectEqual(0, primed, "cache misses are deferred");
    tests::support::dispatchTick();
    result.expectEqual(2, primed, "both caches primed");

    std::vector<std::pair<std::string, int>> deliveries;
    const auto check = [&](const std::string& name, int expected, auto submit, std::size_t addressCount = 1) {
        const auto index = deliveries.size();
        deliveries.emplace_back(name, 0);
        submit([&, index, expected, addressCount](const auto& value, const State& state) {
            auto& [label, count] = deliveries.at(index);
            ++count;
            if constexpr (requires { value.size(); }) {
                result.expectTrue(value.size() == addressCount, label + " returns the expected address count");
            }
            result.expectTrue(state == expected, label + " reports the expected state");
        });
        result.expectEqual(0, deliveries[index].second, name + " returned before callback");
    };
    const auto submitAll = [&] {
        ipCases("IPv4", v4, check);
        ipCases("IPv6", v6, check);
        bothDirections("Unix", net::un::SocketAddress("/tmp/socket"), check);
        bothDirections("stdio", net::stdio::SocketAddress(0, 1), check);
        check("unspecified stdio descriptors", State::FATAL, [](auto callback) {
            net::stdio::SocketAddress().resolve(callback);
        });
#ifdef SNODEC_TEST_BLUETOOTH
        bothDirections("L2CAP", net::l2::SocketAddress("00:00:00:00:00:01", 1), check);
        bothDirections("RFCOMM", net::rc::SocketAddress("00:00:00:00:00:01", 1), check);
#endif
    };
    submitAll();
    tests::support::dispatchTick();
    for (const auto& [name, count] : deliveries) {
        result.expectEqual(1, count, name + " delivered exactly once");
    }
    const auto change = [&](auto& remote, const std::string& host) {
        int completed = 0;
        remote.getSocketAddress([&](const auto&, auto) {
            ++completed;
        });
        remote.setPort(81);
        remote.getSocketAddress([&](auto addresses, auto status) {
            result.expectTrue(status == State::OK && addresses.size() == 1 && addresses.front().getPort() == 81,
                              "port-only change invalidates a cached answer");
            ++completed;
        });
        tests::support::dispatchTick();
        result.expectEqual(1, completed, "stale pending result excluded");
        remote.setHost(host);
        remote.getSocketAddress([&](auto addresses, auto status) {
            result.expectTrue(status == State::OK && addresses.size() == 1 && addresses.front().getHost() == host &&
                                  addresses.front().getPort() == 81,
                              "host-only change keeps the port");
            ++completed;
        });
        remote.setHost(host)->setPort(81);
        tests::support::dispatchTick();
        result.expectEqual(2, completed, "unchanged effective address keeps pending resolution");
    };
    change(static_cast<decltype(v4)::Remote&>(v4), "127.0.0.2");
    change(static_cast<decltype(v6)::Remote&>(v6), "::");
    deliveries.clear();
    submitAll();
    core::SNodeC::stop();
    submitAll();
    core::SNodeC::free();
    for (const auto& [name, count] : deliveries) {
        result.expectEqual(0, count, name + " suppressed during shutdown");
    }
    return result.processResult();
}
