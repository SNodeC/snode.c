// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/EventLoop.h"
#include "core/NameResolver.h"
#include "core/SNodeC.h"
#include "net/in/SocketAddress.h"
#include "net/in6/SocketAddress.h"
#include "support/TestResult.h"
#include <ares.h>
#include <arpa/inet.h>
#include <array>
#include <tuple>

namespace {
    template <typename R, typename... Args>
    auto parameters(R (*)(Args...)) -> std::tuple<Args...>;
    using Lookup = decltype(parameters(&ares_getaddrinfo));
    constexpr char host[] = "unit.test";
    ares_addrinfo answer{};
    int released = 0;
} // namespace

// A synchronous c-ares answer also exercises ownership after the C callback returns.
extern "C" void ares_getaddrinfo(std::tuple_element_t<0, Lookup>,
                                 const char* name,
                                 const char*,
                                 const ares_addrinfo_hints* hints,
                                 ares_addrinfo_callback callback,
                                 void* data) {
    sockaddr_in native{};
    native.sin_family = AF_INET;
    native.sin_port = htons(8080);
    inet_pton(AF_INET, "127.0.0.2", &native.sin_addr);
    ares_addrinfo_node node{};
    node.ai_family = AF_INET;
    node.ai_addrlen = sizeof(native);
    node.ai_addr = reinterpret_cast<sockaddr*>(&native);
    answer.nodes = &node;
    char alias[] = "unit.test", middle[] = "middle.test", target[] = "terminal.test";
    ares_addrinfo_cname first{}, last{};
    first.alias = alias;
    first.name = middle;
    last.alias = middle;
    last.name = target;
    last.next = &first;
    answer.cnames = &last;
    answer.name = alias;
    std::string_view question(name);
    sockaddr_in6 scoped{};
    if (question == "scope.test") {
        scoped.sin6_family = AF_INET6;
        scoped.sin6_port = htons(8080);
        scoped.sin6_scope_id = 42;
        scoped.sin6_flowinfo = 17;
        inet_pton(AF_INET6, "fe80::a", &scoped.sin6_addr);
        node.ai_family = hints->ai_family;
        node.ai_addrlen = sizeof(scoped);
        node.ai_addr = reinterpret_cast<sockaddr*>(&scoped);
    } else if (question == "cycle.test") {
        last.name = alias;
    } else if (question == "hosts-alias") {
        first.alias = nullptr;
        first.name = target;
        answer.cnames = &first;
    } else if (question == "short") {
        answer.cnames = nullptr;
        answer.name = target;
    }
    callback(data, ARES_SUCCESS, 0, &answer);
    // Poison fields whose lifetime ended at the callback boundary.
    answer = {};
}

extern "C" void ares_freeaddrinfo(ares_addrinfo* result) {
    if (result == &answer) {
        ++released;
    }
}

int main(int argc, char** argv) {
    tests::support::TestResult result;
    using Resolver = core::NameResolver;
    const std::pair<int, int> cases[] = {{ARES_SUCCESS, 0},
                                         {ARES_ETIMEOUT, EAI_AGAIN},
                                         {ARES_ESERVFAIL, EAI_AGAIN},
                                         {ARES_ENOMEM, EAI_MEMORY},
                                         {ARES_ENONAME, EAI_NONAME},
                                         {ARES_ENODATA, EAI_NONAME},
                                         {ARES_EBADFAMILY, EAI_FAMILY},
                                         {ARES_EBADFLAGS, EAI_BADFLAGS},
                                         {ARES_ESERVICE, EAI_SERVICE},
                                         {ARES_EBADRESP, EAI_FAIL}};
    for (auto [input, expected] : cases) {
        result.expectEqual(expected, Resolver::addressError(input), "c-ares status " + std::to_string(input));
    }
    core::SNodeC::init(argc, argv);
    int completed = 0;
    net::in::SocketAddress(host, 8080).resolve([&](auto address, auto state) {
        result.expectTrue(state == core::socket::State::OK && address.getCanonName() == "terminal.test",
                          "canonical name follows reversed CNAME list");
        const auto& ip = reinterpret_cast<const sockaddr_in&>(address.getSockAddr());
        result.expectTrue(ntohs(ip.sin_port) == 8080 && ntohl(ip.sin_addr.s_addr) == 0x7f000002U,
                          "owned result preserves the full sockaddr");
        ++completed;
    });
    net::in6::SocketAddress(host, 8080).resolve([&](auto, auto state) {
        result.expectTrue(state == core::socket::State::FATAL, "IPv6 request rejects mismatched IPv4 nodes");
        ++completed;
    });
    net::in::SocketAddress("cycle.test", 8080).resolve([&](auto, auto state) {
        result.expectTrue(state == core::socket::State::FATAL, "cyclic CNAME chain rejected");
        ++completed;
    });
    for (const char* alias : {"hosts-alias", "short"}) {
        net::in::SocketAddress(alias, 8080).resolve([&](auto address, auto state) {
            result.expectTrue(state == core::socket::State::OK && address.getCanonName() == "terminal.test",
                              "hosts primary or search-suffixed name preserved");
            ++completed;
        });
    }
    net::in6::SocketAddress("scope.test", 8080).resolve([&](auto address, auto state) {
        const auto& ip = reinterpret_cast<const sockaddr_in6&>(address.getSockAddr());
        result.expectTrue(state == core::socket::State::OK && ip.sin6_scope_id == 42 && ip.sin6_flowinfo == 17 &&
                              ip.sin6_addr.s6_addr[15] == 10,
                          "IPv6 native fields survive c-ares release");
        ++completed;
    });
    result.expectTrue(completed == 0 && released == 6, "C results released before deferred public delivery");
    core::SNodeC::start();
    result.expectEqual(6, completed, "all answers delivered");
    return result.processResult();
}
