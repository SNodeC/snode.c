// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/NameResolver.h"

#include "core/Descriptor.h"
#include "core/EventLoop.h"
#include "core/eventreceiver/ReadEventReceiver.h"
#include "core/eventreceiver/WriteEventReceiver.h"
#include "core/timer/Timer.h"
#include "log/SemanticLogger.h"

// These interfaces are supported by the minimum c-ares version (1.18.1).
#include <ares.h>
#include <cerrno>
#include <cstring>
#include <map>
#include <netdb.h>
#include <netinet/in.h>
#include <optional>
#include <strings.h>
#include <sys/uio.h>
#include <unistd.h>
#include <utility>

namespace core {
    namespace {
        using Reader = eventreceiver::ReadEventReceiver;
        using Writer = eventreceiver::WriteEventReceiver;
        constexpr logger::LogScope dnsScope{
            logger::LogOrigin::Framework, logger::LogBoundary::System, "net.resolver", {}, logger::LogRole::Unknown, {}};

        bool equalName(std::string_view left, std::string_view right) {
            if (left.ends_with('.')) {
                left.remove_suffix(1);
            }
            if (right.ends_with('.')) {
                right.remove_suffix(1);
            }
            return left.size() == right.size() && strncasecmp(left.data(), right.data(), left.size()) == 0;
        }

        NameResolver::Result copyAnswer(const ares_addrinfo& answer, int family, const std::string& host) {
            NameResolver::Result result;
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
                        auto& address = result.addresses.emplace_back();
                        std::memcpy(&address, node->ai_addr, length);
                    }
                }
                if (result.addresses.empty()) {
                    result.error = EAI_NONAME;
                }
            }
            return result;
        }
    } // namespace

    class NameResolver::Channel {
        class Socket final
            : public Descriptor
            , public Reader
            , public Writer {
        public:
            Socket(Channel& owner, int fd)
                : Descriptor(fd)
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
                const bool tearingDown = status == ARES_ECANCELLED || status == ARES_EDESTRUCTION;
                if (EventLoop::getEventLoopState() != State::STOPPING && (!tearingDown || channel.socketError)) {
                    deliver(std::move(callback), std::move(result));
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

        void forward(const std::string& host, unsigned short port, int family, int socketType, int protocol, Callback callback) {
            auto* query = new Query{*this, std::move(callback), host, family};
            const int status = open();
            if (status == ARES_SUCCESS) {
                ares_addrinfo_hints hints{};
                hints.ai_family = family;
                hints.ai_socktype = socketType;
                hints.ai_protocol = protocol;
                hints.ai_flags = ARES_AI_CANONNAME | ARES_AI_NUMERICSERV;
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
                                    static_cast<Descriptor&>(*socket) = fd;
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
            if (timer) {
                timer->cancel();
                timer.reset();
            }
            if (handle) {
                ares_cancel(handle);
                ares_destroy(handle);
                handle = nullptr;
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
                if (timer) {
                    timer->cancel();
                    timer.reset();
                }
                timeval delay{};
                if (ares_timeout(handle, nullptr, &delay)) {
                    timer.emplace(timer::Timer::singleshotTimer(
                        [this] {
                            timer.reset();
                            process(ARES_SOCKET_BAD, ARES_SOCKET_BAD);
                        },
                        delay));
                }
            }
        }
        ares_channel handle = nullptr;
        int libraryStatus;
        int socketError = 0;
        std::map<int, Socket*> sockets;
        std::optional<timer::Timer> timer;
    };

    void NameResolver::Channel::Socket::unobservedEvent() {
        delete this;
    }

    NameResolver::NameResolver()
        : channel(std::make_unique<Channel>()) {
    }
    NameResolver::~NameResolver() = default;
    void NameResolver::forward(const std::string& host, unsigned short port, int family, int socketType, int protocol, Callback callback) {
        if (EventLoop::getEventLoopState() != State::STOPPING) {
            channel->forward(host, port, family, socketType, protocol, std::move(callback));
        }
    }
    void NameResolver::reverse(const sockaddr& address, socklen_t length, Callback callback) {
        if (EventLoop::getEventLoopState() != State::STOPPING) {
            channel->reverse(address, length, std::move(callback));
        }
    }
    void NameResolver::deliver(Callback callback, Result result) {
        EventReceiver::atNextTick([callback = std::move(callback), result = std::move(result)]() mutable {
            if (EventLoop::getEventLoopState() != State::STOPPING) {
                callback(std::move(result));
            }
        });
    }
    int NameResolver::addressError(int status) {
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
} // namespace core
