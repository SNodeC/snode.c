/*
 * SNode.C - A Slim Toolkit for Network Communication
 * Copyright (C) Volker Christian <me@vchrist.at>
 *               2020, 2021, 2022, 2023, 2024, 2025, 2026
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

/*
 * MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "net/in/SocketAddrInfo.h"

#include "core/Descriptor.h"
#include "core/State.h"
#include "core/eventreceiver/ReadEventReceiver.h"
#include "core/eventreceiver/WriteEventReceiver.h"
#include "log/SemanticLogger.h"
#include "utils/Timeval.h"

// These interfaces are supported by the minimum c-ares version (1.18.1).
#include <ares_version.h>
#if ARES_VERSION >= 0x011b00
#define CARES_NO_DEPRECATED
#endif
#include <algorithm>
#include <ares.h>
#include <arpa/inet.h>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <ifaddrs.h>
#include <map>
#include <memory>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <new>
#include <string_view>
#include <strings.h>
#include <sys/time.h>
#include <system_error>
#include <type_traits>
#include <utility>

struct iovec;
struct timeval;

namespace net::in {
    namespace {
        void deliverResult(SocketAddrInfo::Callback callback, SocketAddrInfo::Result result) {
            core::EventReceiver::atNextTick([callback = std::move(callback), result = std::move(result)]() mutable {
                callback(std::move(result));
            });
        }

        using Reader = core::eventreceiver::ReadEventReceiver;
        using Writer = core::eventreceiver::WriteEventReceiver;
        constexpr logger::LogScope dnsScope{
            logger::LogOrigin::Framework, logger::LogBoundary::System, "net.resolver", {}, logger::LogRole::Unknown, {}};

        template <typename N>
        constexpr bool ipv6 = std::is_same_v<N, sockaddr_in6>;

        template <typename N>
        std::string numeric(const N& address) {
            char buffer[INET6_ADDRSTRLEN]{};
            std::string zone;
            if constexpr (ipv6<N>) {
                inet_ntop(AF_INET6, &address.sin6_addr, buffer, sizeof(buffer));
                if (address.sin6_scope_id) {
                    char interface[IF_NAMESIZE]{};
                    zone.push_back('%');
                    zone += if_indextoname(address.sin6_scope_id, interface) ? interface : std::to_string(address.sin6_scope_id);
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
        bool configuredFamily(int family) {
            ifaddrs* interfaces = nullptr;
            bool available = getifaddrs(&interfaces) != 0;
            for (const auto* interface = interfaces; !available && interface; interface = interface->ifa_next) {
                if (interface->ifa_addr && interface->ifa_addr->sa_family == family) {
                    if (family == AF_INET) {
                        available = reinterpret_cast<const sockaddr_in*>(interface->ifa_addr)->sin_addr.s_addr != htonl(INADDR_LOOPBACK);
                    } else {
                        available = !IN6_IS_ADDR_LOOPBACK(&reinterpret_cast<const sockaddr_in6*>(interface->ifa_addr)->sin6_addr);
                    }
                }
            }
            freeifaddrs(interfaces);
            return available;
        }

        int resolverFlags(int flags) {
            int result = ARES_AI_CANONNAME | ARES_AI_NUMERICSERV;
            if (flags & AI_ADDRCONFIG) {
                result |= ARES_AI_ADDRCONFIG;
            }
            if (flags & AI_PASSIVE) {
                result |= ARES_AI_PASSIVE;
            }
            if (flags & AI_V4MAPPED) {
                result |= ARES_AI_V4MAPPED;
            }
            if (flags & AI_ALL) {
                result |= ARES_AI_ALL;
            }
            return result;
        }

        bool equalName(std::string_view left, std::string_view right) {
            if (left.ends_with('.')) {
                left.remove_suffix(1);
            }
            if (right.ends_with('.')) {
                right.remove_suffix(1);
            }
            return left.size() == right.size() && strncasecmp(left.data(), right.data(), left.size()) == 0;
        }

        SocketAddrInfo::Result copyAnswer(const ares_addrinfo& answer, int family, const std::string& host) {
            SocketAddrInfo::Result result;
            result.name = answer.name ? answer.name : host;
            std::size_t links = 0;
            for (auto* record = answer.cnames; record; record = record->next) {
                ++links;
                if (!record->alias && record->name) {
                    result.name = record->name;
                }
            }
            bool advanced = true;
            for (std::size_t hop = 0; advanced && hop <= links; ++hop) {
                advanced = false;
                for (auto* record = answer.cnames; record && !advanced; record = record->next) {
                    if (record->name && record->alias && equalName(record->alias, result.name)) {
                        advanced = true;
                        result.name = record->name;
                    }
                }
            }
            if (advanced) {
                result.error = EAI_FAIL;
            } else {
                const auto length = family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6);
                for (auto* node = answer.nodes; node; node = node->ai_next) {
                    if (node->ai_family == family && node->ai_addr && node->ai_addrlen == length && node->ai_addr->sa_family == family) {
                        if (family != AF_INET || result.addresses.empty() ||
                            std::memcmp(&result.addresses.back(), node->ai_addr, length) != 0) {
                            auto& address = result.addresses.emplace_back();
                            std::memcpy(&address, node->ai_addr, length);
                        }
                    }
                }
                if (result.addresses.empty()) {
                    result.error = EAI_NONAME;
                }
            }
            return result;
        }
    } // namespace

    class SocketAddrInfo::Channel {
        class Socket final
            : public core::Descriptor
            , public Reader
            , public Writer {
        public:
            Socket(Channel& owner, int fd)
                : core::Descriptor(fd)
                , Reader("DNS", dnsScope, 0)
                , Writer("DNS", dnsScope, 0)
                , owner(owner) {
            }
            bool observe() {
                int error = 0;
                bool observed = Reader::enable(getFd());
                if (observed) {
                    Reader::suspend();
                    observed = Writer::enable(getFd());
                    if (observed) {
                        Writer::suspend();
                    } else {
                        error = errno;
                        Reader::disable();
                    }
                } else {
                    error = errno;
                    delete this;
                }
                if (!observed) {
                    errno = error;
                }
                return observed;
            }
            void errorEvent(const core::DescriptorEventReceiver&, int errnum) override {
                owner.socketError = errnum;
            }
            void interest(bool read, bool write) {
                if (Reader::isSuspended() == read) {
                    if (read) {
                        Reader::resume();
                    } else {
                        Reader::suspend();
                    }
                }
                if (Writer::isSuspended() == write) {
                    if (write) {
                        Writer::resume();
                    } else {
                        Writer::suspend();
                    }
                }
            }
            void deadline(const utils::Timeval& delay) {
                Reader::setTimeout(delay);
            }
            void retire() {
                Reader::disable();
                Writer::disable();
            }

        private:
            void readEvent() override {
                if (!Reader::isSuspended()) {
                    owner.process(getFd(), ARES_SOCKET_BAD);
                }
            }
            void writeEvent() override {
                if (!Writer::isSuspended()) {
                    owner.process(ARES_SOCKET_BAD, getFd());
                }
            }
            void readTimeout() override {
                if (Reader::isEnabled()) {
                    owner.process(ARES_SOCKET_BAD, ARES_SOCKET_BAD);
                }
            }
            void shutdownEvent(const core::ShutdownContext&) override {
                owner.close();
            }
            void unobservedEvent() override;
            Channel& owner;
        };

        struct Query {
            Channel& channel;
            Callback callback;
            std::string host;
            int family;
            void finish(int status, Result result) {
                if (channel.socketError) {
                    result.error = EAI_SYSTEM;
                    result.systemError = channel.socketError;
                    result.diagnostic = std::strerror(channel.socketError);
                } else if (status != ARES_SUCCESS) {
                    result.error = addressError(status);
                    result.diagnostic = ares_strerror(status);
                }
                if (--channel.pending == 0 && channel.handle && !channel.retiring) {
                    channel.retiring = true;
                    core::EventReceiver::atNextTick(
                        [&owner = channel] {
                            owner.close();
                            owner.retiring = false;
                        },
                        core::EventReceiver::DuringStopping::Run);
                }
                const bool tearingDown = status == ARES_ECANCELLED || status == ARES_EDESTRUCTION;
                if (!tearingDown || channel.socketError) {
                    deliverResult(std::move(callback), std::move(result));
                }
            }
        };

    public:
        Channel()
            : libraryStatus(ares_library_init(ARES_LIB_INIT_ALL)) {
        }
        ~Channel() {
            close();
            if (libraryStatus == ARES_SUCCESS) {
                ares_library_cleanup();
            }
        }

        void submit(std::function<void()> launch) {
            if (retiring) {
                core::EventReceiver::atNextTick([launch = std::move(launch)] {
                    channel().submit(launch);
                });
            } else {
                launch();
            }
        }

        void forward(const std::string& host, unsigned short port, int family, Hints options, Callback callback) {
            ++pending;
            auto* query = new Query{*this, std::move(callback), host, family};
            const int status = open();
            if (status == ARES_SUCCESS) {
                ares_addrinfo_hints hints{};
                hints.ai_family = family;
                hints.ai_socktype = options.aiSockType;
                hints.ai_protocol = options.aiProtocol;
                hints.ai_flags = resolverFlags(options.aiFlags);
                ares_getaddrinfo(
                    handle,
                    host.c_str(),
                    port ? std::to_string(port).c_str() : nullptr,
                    &hints,
                    [](void* data, int code, int, ares_addrinfo* raw) {
                        std::unique_ptr<Query> request(static_cast<Query*>(data));
                        std::unique_ptr<ares_addrinfo, decltype(&ares_freeaddrinfo)> answer(raw, ares_freeaddrinfo);
                        Result result;
                        if (code == ARES_SUCCESS && answer) {
                            result = copyAnswer(*answer, request->family, request->host);
                        } else if (code == ARES_SUCCESS) {
                            result.error = EAI_NONAME;
                        }
                        request->finish(code, std::move(result));
                    },
                    query);
                updateDeadline();
            } else {
                query->finish(status, {});
                delete query;
            }
        }

        void reverse(const sockaddr& address, socklen_t length, Callback callback) {
            ++pending;
            auto* query = new Query{*this, std::move(callback), {}, address.sa_family};
            const int status = open();
            if (status == ARES_SUCCESS) {
                ares_getnameinfo(
                    handle,
                    &address,
                    length,
                    ARES_NI_LOOKUPHOST | ARES_NI_NAMEREQD,
                    [](void* data, int code, int timeouts, char* host, char*) {
                        // A failed PTR can exhaust the DNS/hosts search as ENOTFOUND.
                        // c-ares retains the timeout count even when it loses the DNS status.
                        if (code == ARES_ENOTFOUND && timeouts > 0) {
                            code = ARES_ETIMEOUT;
                        }
                        std::unique_ptr<Query> request(static_cast<Query*>(data));
                        Result result;
                        if (host) {
                            result.name = host;
                        } else if (code == ARES_SUCCESS) {
                            result.error = EAI_NONAME;
                        }
                        request->finish(code, std::move(result));
                    },
                    query);
                updateDeadline();
            } else {
                query->finish(status, {});
                delete query;
            }
        }

    private:
        int open() {
            int status = libraryStatus;
            if (status == ARES_SUCCESS && !handle) {
                socketError = 0;
                ares_options options{};
                options.sock_state_cb_data = this;
                options.sock_state_cb = [](void* data, int fd, int read, int write) {
                    auto& sockets = static_cast<Channel*>(data)->sockets;
                    const auto socket = sockets.find(fd);
                    if (socket != sockets.end()) {
                        socket->second->interest(read != 0, write != 0);
                    }
                };
                int mask = ARES_OPT_SOCK_STATE_CB;
#ifdef ARES_OPT_QUERY_CACHE
                options.qcache_max_ttl = 0;
                mask |= ARES_OPT_QUERY_CACHE;
#endif
                status = ares_init_options(&handle, &options, mask);
                if (status == ARES_SUCCESS) {
                    static const ares_socket_functions functions{
                        [](int domain, int type, int protocol, void* data) {
                            auto& channel = *static_cast<Channel*>(data);
                            int fd = ARES_SOCKET_BAD;
                            // Allocate the receiver before acquiring the fd. Every later failure has an owner.
                            try {
                                auto socket = std::make_unique<Socket>(channel, -1);
                                fd = ::socket(domain, type | SOCK_NONBLOCK | SOCK_CLOEXEC, protocol);
                                if (fd >= 0) {
                                    static_cast<core::Descriptor&>(*socket) = fd;
                                    auto watch = channel.sockets.emplace(fd, socket.get()).first;
                                    if (!socket.release()->observe()) {
                                        const int error = errno;
                                        channel.sockets.erase(watch);
                                        if (!channel.socketError) {
                                            channel.socketError = error;
                                        }
                                        errno = error;
                                        fd = ARES_SOCKET_BAD;
                                    }
                                }
                            } catch (const std::bad_alloc&) {
                                channel.socketError = ENOMEM;
                                errno = ENOMEM;
                                fd = ARES_SOCKET_BAD;
                            }
                            return fd;
                        },
                        [](int fd, void* data) {
                            auto& sockets = static_cast<Channel*>(data)->sockets;
                            const auto socket = sockets.extract(fd);
                            if (!socket.empty()) {
                                socket.mapped()->retire();
                            }
                            return 0;
                        },
                        [](int fd, const sockaddr* addr, ares_socklen_t length, void*) {
                            return ::connect(fd, addr, length);
                        },
                        [](int fd, void* buf, size_t size, int flags, sockaddr* addr, ares_socklen_t* length, void*) {
                            return ::recvfrom(fd, buf, size, flags, addr, length);
                        },
                        [](int fd, const iovec* vectors, int count, void*) {
                            msghdr msg{};
                            msg.msg_iov = const_cast<iovec*>(vectors);
                            msg.msg_iovlen = static_cast<size_t>(count);
                            return ::sendmsg(fd, &msg, MSG_NOSIGNAL);
                        }};
                    ares_set_socket_functions(handle, &functions, this);
                }
            }
            return status;
        }
        void close() {
            if (handle) {
                const auto closing = std::exchange(handle, nullptr);
                ares_destroy(closing);
            }
        }
        void process(int read, int write) {
            ares_process_fd(handle, read, write);
            updateDeadline();
        }
        void updateDeadline() {
            if (socketError) {
                close();
            } else {
                timeval next{};
                const timeval* timeout = ares_timeout(handle, nullptr, &next);
                // Zero disables a receiver timeout. An expired DNS deadline must fire on the next tick.
                if (timeout && !next.tv_sec && !next.tv_usec) {
                    next.tv_usec = 1;
                }
                bool assigned = false;
                for (auto& [fd, socket] : sockets) {
                    socket->deadline(timeout && !assigned ? utils::Timeval(next) : utils::Timeval(0));
                    assigned = true;
                }
            }
        }
        ares_channel handle = nullptr;
        int libraryStatus;
        int socketError = 0;
        unsigned int pending = 0;
        bool retiring = false;
        std::map<int, Socket*> sockets;
    };

    void SocketAddrInfo::Channel::Socket::unobservedEvent() {
        delete this;
    }

    SocketAddrInfo::Channel& SocketAddrInfo::channel() {
        static Channel instance;
        return instance;
    }
    core::socket::State SocketAddrInfo::Result::state(const std::string& endpoint) const {
        using S = core::socket::State;
        const int code = error == EAI_SYSTEM ? systemError : error;
        const bool temporary = error == EAI_AGAIN || error == EAI_MEMORY;
        const std::string message = diagnostic.empty() ? gai_strerror(error) : diagnostic;
        return core::socket::STATE(code ? (temporary ? S::ERROR : S::FATAL) : S::OK, code, code ? endpoint + message : message);
    }

    std::string SocketAddrInfo::numeric(const sockaddr& address) {
        return address.sa_family == AF_INET6 ? net::in::numeric(reinterpret_cast<const sockaddr_in6&>(address))
                                             : net::in::numeric(reinterpret_cast<const sockaddr_in&>(address));
    }

    void SocketAddrInfo::forward(const std::string& host, unsigned short port, int family, Hints options, Callback callback) {
        sockaddr_in ipv4{};
        sockaddr_in6 ipv6{};
        const bool valid = family == AF_INET ? literal(host, port, options.aiFlags, ipv4) : literal(host, port, options.aiFlags, ipv6);
        if (core::eventLoopState() != core::State::STOPPING) {
            if ((options.aiFlags & AI_ADDRCONFIG) && !configuredFamily(family)) {
                Result result;
                result.error = EAI_NONAME;
                deliverResult(std::move(callback), std::move(result));
            } else if (valid) {
                Result result;
                auto& native = result.addresses.emplace_back();
                if (family == AF_INET) {
                    std::memcpy(&native, &ipv4, sizeof(ipv4));
                } else {
                    std::memcpy(&native, &ipv6, sizeof(ipv6));
                }
                result.name = host;
                deliverResult(std::move(callback), std::move(result));
            } else if (host.empty() || (options.aiFlags & AI_NUMERICHOST) || host.find(':') != std::string::npos) {
                Result result;
                result.error = EAI_NONAME;
                deliverResult(std::move(callback), std::move(result));
            } else {
                const auto forward = [host, port, options](int af, Callback next) {
                    channel().submit([host, port, af, options, next = std::move(next)]() mutable {
                        channel().forward(host, port, af, options, std::move(next));
                    });
                };
                if (family == AF_INET6 && (options.aiFlags & AI_V4MAPPED)) {
                    forward(AF_INET6, [forward, all = bool(options.aiFlags & AI_ALL), callback = std::move(callback)](Result v6) mutable {
                        if (v6.error == EAI_NONAME || (all && !v6.error)) {
                            forward(AF_INET, [v6 = std::move(v6), callback = std::move(callback)](Result v4) mutable {
                                if (!v4.error) {
                                    v6.error = 0;
                                    v6.diagnostic.clear();
                                    if (v6.name.empty()) {
                                        v6.name = std::move(v4.name);
                                    } else if (v4.name != v6.name) {
                                        v6.mappedName.emplace(v6.addresses.size(), std::move(v4.name));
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
                                callback(std::move(v6));
                            });
                        } else {
                            callback(std::move(v6));
                        }
                    });
                } else {
                    forward(family, std::move(callback));
                }
            }
        }
    }
    void SocketAddrInfo::reverse(const sockaddr& address, socklen_t length, Callback callback) {
        if (core::eventLoopState() != core::State::STOPPING) {
            sockaddr_storage native{};
            length = std::min<socklen_t>(length, sizeof(native));
            std::memcpy(&native, &address, length);
            channel().submit([native, length, callback = std::move(callback)]() mutable {
                channel().reverse(reinterpret_cast<const sockaddr&>(native), length, std::move(callback));
            });
        }
    }
    int SocketAddrInfo::addressError(int status) {
        int error = EAI_FAIL;
        switch (status) {
            case ARES_SUCCESS:
                error = 0;
                break;
            case ARES_ETIMEOUT:
            case ARES_ESERVFAIL:
            case ARES_EREFUSED:
            case ARES_ECONNREFUSED:
            case ARES_EOF:
#if ARES_VERSION >= 0x011b00
            case ARES_ENOSERVER:
#endif
                error = EAI_AGAIN;
                break;
            case ARES_ENOMEM:
                error = EAI_MEMORY;
                break;
            case ARES_ENOTFOUND:
            case ARES_ENONAME:
            case ARES_ENODATA:
                error = EAI_NONAME;
                break;
            case ARES_EBADFAMILY:
                error = EAI_FAMILY;
                break;
            case ARES_EBADFLAGS:
            case ARES_EBADHINTS:
                error = EAI_BADFLAGS;
                break;
            case ARES_ESERVICE:
                error = EAI_SERVICE;
                break;
            default:
                break;
        }
        return error;
    }
} // namespace net::in
