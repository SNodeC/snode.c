// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "net/InternetAddress.h"

#include "core/EventLoop.h"
#include "core/NameResolver.h"
#include "net/SocketAddress.hpp"

#include <arpa/inet.h>
#include <charconv>
#include <cstring>
#include <net/if.h>
#include <type_traits>
#include <utility>

namespace net {
    namespace {
        using Resolver = core::NameResolver;
        using Result = Resolver::Result;
        template <typename N>
        constexpr bool ipv6 = std::is_same_v<N, sockaddr_in6>;
        template <typename N>
        constexpr int family = ipv6<N> ? AF_INET6 : AF_INET;

        template <typename N>
        std::string numeric(const N& address) {
            char buffer[INET6_ADDRSTRLEN]{};
            std::string zone;
            if constexpr (ipv6<N>) {
                inet_ntop(AF_INET6, &address.sin6_addr, buffer, sizeof(buffer));
                if (address.sin6_scope_id) {
                    char interface[IF_NAMESIZE]{};
                    zone = "%" + (if_indextoname(address.sin6_scope_id, interface) ? std::string(interface)
                                                                                   : std::to_string(address.sin6_scope_id));
                }
            } else {
                inet_ntop(AF_INET, &address.sin_addr, buffer, sizeof(buffer));
            }
            return std::string(buffer) + zone;
        }
        in6_addr mapped(in_addr ip) {
            in6_addr result{};
            result.s6_addr[10] = result.s6_addr[11] = 0xff;
            std::memcpy(result.s6_addr + 12, &ip, sizeof(ip));
            return result;
        }
        template <typename N>
        bool literal(const std::string& host, uint16_t port, int flags, N& value) {
            bool valid = false;
            if constexpr (ipv6<N>) {
                auto split = host.find('%');
                const auto ip = host.substr(0, split);
                value.sin6_family = AF_INET6;
                value.sin6_port = htons(port);
                valid = inet_pton(AF_INET6, ip.c_str(), &value.sin6_addr) == 1;
                if (!valid && (flags & AI_V4MAPPED)) {
                    in_addr v4{};
                    valid = inet_pton(AF_INET, ip.c_str(), &v4) == 1;
                    if (valid) {
                        value.sin6_addr = mapped(v4);
                    }
                }
                if (valid && split != std::string::npos) {
                    const auto zone = host.substr(split + 1);
                    const auto [end, ec] = std::from_chars(zone.data(), zone.data() + zone.size(), value.sin6_scope_id);
                    if (ec != std::errc{} || end != zone.data() + zone.size()) {
                        value.sin6_scope_id = if_nametoindex(zone.c_str());
                        valid = value.sin6_scope_id != 0;
                    }
                }
            } else {
                value.sin_family = AF_INET;
                value.sin_port = htons(port);
                valid = inet_pton(AF_INET, host.c_str(), &value.sin_addr) == 1;
            }
            return valid;
        }
        core::socket::State stateOf(const Result& result) {
            using S = core::socket::State;
            const int error = result.error == EAI_SYSTEM ? result.systemError : result.error;
            const bool temporary = result.error == EAI_AGAIN || result.error == EAI_MEMORY ||
                                   (result.error == EAI_SYSTEM &&
                                    (error == ENOMEM || error == ENOSPC || error == EMFILE || error == ENFILE || error == ENOBUFS));
            return core::socket::STATE(error ? (temporary ? S::ERROR : S::FATAL) : S::OK,
                                       error,
                                       !result.diagnostic.empty() ? result.diagnostic : gai_strerror(result.error));
        }
    } // namespace

    template <typename N>
    InternetAddress<N>::InternetAddress()
        : InternetAddress(ipv6<N> ? "::" : "0.0.0.0", 0) {
    }
    template <typename N>
    InternetAddress<N>::InternetAddress(const std::string& host)
        : InternetAddress(host, 0) {
    }
    template <typename N>
    InternetAddress<N>::InternetAddress(uint16_t port)
        : InternetAddress(ipv6<N> ? "::" : "0.0.0.0", port) {
    }
    template <typename N>
    InternetAddress<N>::InternetAddress(const std::string& host, uint16_t port, Hints hints)
        : Super(family<N>)
        , hints(hints)
        , host(host)
        , port(port) {
    }
    template <typename N>
    InternetAddress<N>::InternetAddress(const N& address, socklen_t length)
        : Super(address, length)
        , nativeInput(true) {
        if (length != sizeof(N) || this->getAddressFamily() != family<N>) {
            throw core::socket::SocketAddress::BadSocketAddress(core::socket::STATE_FATAL, "Invalid native Internet address", EINVAL);
        }
        host = numeric(address);
        if constexpr (ipv6<N>) {
            port = ntohs(address.sin6_port);
        } else {
            port = ntohs(address.sin_port);
        }
    }

    template <typename N>
    void InternetAddress<N>::resolve(Callback callback) const {
        resolve(hints, std::move(callback));
    }
    template <typename N>
    void InternetAddress<N>::resolve(Hints options, Callback callback) const {
        auto finish = [address = *this, callback = std::move(callback)](Result result) mutable {
            if (!result.error) {
                if (address.nativeInput) {
                    address.host = std::move(result.name);
                } else {
                    auto nodes = std::make_shared<std::vector<N>>();
                    for (const auto& entry : result.addresses) {
                        N node{};
                        std::memcpy(&node, &entry, sizeof(node));
                        if constexpr (ipv6<N>) {
                            nodes->push_back(node);
                        } else if (nodes->empty() || nodes->back().sin_addr.s_addr != node.sin_addr.s_addr) {
                            nodes->push_back(node);
                        }
                    }
                    if (!nodes->empty()) {
                        address.sockAddr = nodes->front();
                        address.candidates = std::move(nodes);
                        address.cursor = 0;
                        address.canonName = std::move(result.name);
                    } else {
                        result.error = EAI_NONAME;
                    }
                }
            }
            callback(std::move(address), stateOf(result));
        };
        if (nativeInput) {
            core::EventLoop::instance().getNameResolver().reverse(
                reinterpret_cast<const sockaddr&>(this->sockAddr), sizeof(N), std::move(finish));
        } else {
            N binary{};
            Result local;
            bool query = false;
            if (options.aiFlags & ~(AI_NUMERICHOST | AI_NUMERICSERV | AI_CANONNAME | AI_PASSIVE | AI_V4MAPPED | AI_ALL)) {
                local.error = EAI_BADFLAGS;
            } else if (literal(host, port, options.aiFlags, binary)) {
                std::memcpy(&local.addresses.emplace_back(), &binary, sizeof(binary));
                local.name = host;
            } else if (host.empty() || (options.aiFlags & AI_NUMERICHOST) || host.find(':') != std::string::npos) {
                local.error = EAI_NONAME;
            } else {
                query = true;
            }
            if (!query) {
                Resolver::deliver(std::move(finish), std::move(local));
            } else {
                const auto forward = [host = host, port = port, options](int af, Resolver::Callback next) {
                    core::EventLoop::instance().getNameResolver().forward(
                        host, port, af, options.aiSockType, options.aiProtocol, std::move(next));
                };
                if (ipv6<N> && (options.aiFlags & AI_V4MAPPED)) {
                    forward(AF_INET6, [forward, all = bool(options.aiFlags & AI_ALL), finish = std::move(finish)](Result v6) mutable {
                        if (v6.error == EAI_NONAME || (all && !v6.error)) {
                            forward(AF_INET, [v6 = std::move(v6), finish = std::move(finish)](Result v4) mutable {
                                if (!v4.error) {
                                    v6.error = 0;
                                    v6.diagnostic.clear();
                                    if (v6.name.empty()) {
                                        v6.name = std::move(v4.name);
                                    }
                                    for (const auto& address : v4.addresses) {
                                        sockaddr_in ipv4{};
                                        std::memcpy(&ipv4, &address, sizeof(ipv4));
                                        sockaddr_in6 node{};
                                        node.sin6_family = AF_INET6;
                                        node.sin6_port = ipv4.sin_port;
                                        node.sin6_addr = mapped(ipv4.sin_addr);
                                        std::memcpy(&v6.addresses.emplace_back(), &node, sizeof(node));
                                    }
                                } else if (v6.addresses.empty()) {
                                    v6 = std::move(v4);
                                }
                                finish(std::move(v6));
                            });
                        } else {
                            finish(std::move(v6));
                        }
                    });
                } else {
                    forward(family<N>, std::move(finish));
                }
            }
        }
    }
    template <typename N>
    const sockaddr& InternetAddress<N>::getSockAddr() {
        if (!isResolved() && !literal(host, port, hints.aiFlags, this->sockAddr)) {
            throw core::socket::SocketAddress::BadSocketAddress(
                core::socket::STATE_FATAL, "Resolve this host before using its native address", EAI_NONAME);
        }
        return Super::getSockAddr();
    }
    template <typename N>
    bool InternetAddress<N>::isResolved() const {
        return nativeInput || bool(candidates);
    }
    template <typename N>
    bool InternetAddress<N>::isNative() const {
        return nativeInput;
    }
    template <typename N>
    bool InternetAddress<N>::useNext() {
        const bool available = candidates && cursor + 1 < candidates->size();
        if (available) {
            this->sockAddr = (*candidates)[++cursor];
            setPort(port);
        }
        return available;
    }
    template <typename N>
    InternetAddress<N>& InternetAddress<N>::setHost(const std::string& value) {
        *this = InternetAddress(value, port, hints);
        return *this;
    }
    template <typename N>
    std::string InternetAddress<N>::getHost() const {
        return host;
    }
    template <typename N>
    InternetAddress<N>& InternetAddress<N>::setPort(uint16_t value) {
        port = value;
        if constexpr (ipv6<N>) {
            this->sockAddr.sin6_port = htons(port);
        } else {
            this->sockAddr.sin_port = htons(port);
        }
        return *this;
    }
    template <typename N>
    uint16_t InternetAddress<N>::getPort() const {
        return port;
    }
    template <typename N>
    std::string InternetAddress<N>::getCanonName() const {
        return canonName;
    }
    template <typename N>
    std::string InternetAddress<N>::toString(bool expanded) const {
        const auto text = [this](const std::string& name) {
            return (name.find(':') == std::string::npos ? name : "[" + name + "]") + ":" + std::to_string(port);
        };
        return text(host) + (expanded && !canonName.empty() ? " (" + text(numeric(this->sockAddr)) + ")" : "");
    }
    template class InternetAddress<sockaddr_in>;
    template class InternetAddress<sockaddr_in6>;
    template class SocketAddress<sockaddr_in>;
    template class SocketAddress<sockaddr_in6>;
} // namespace net
