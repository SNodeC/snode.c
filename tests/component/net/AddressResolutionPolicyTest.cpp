// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
// Controlled resolver and syscall fixtures exercise the real public socket APIs.
#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "core/socket/stream/SocketContext.h"
#include "core/socket/stream/SocketContextFactory.h"
#include "net/in/stream/legacy/SocketClient.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "net/in/stream/tls/SocketClient.h"
#include "net/in/stream/tls/SocketServer.h"
#include "net/in6/stream/legacy/SocketClient.h"
#include "support/TestResult.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <fstream>
#include <initializer_list>
#include <netdb.h>
#include <netinet/in.h>
#include <openssl/asn1.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/ssl.h>
#include <openssl/types.h>
#include <openssl/x509.h>
#include <sys/epoll.h>
#include <unistd.h>
#include <vector>

int destroyedResolverChannels();
std::vector<int> resolverSockets();

namespace {
    std::string mode;
    std::vector<std::string> attempts;
    int completions = 0;
    int failRegistration = 0;
    int pendingFd = -1;
    int pendingPeer = -1;
    int testPort = 0;
    int injectedError = 0;
    int forcedFailures = 0;

    std::string numericHost(const sockaddr* address) {
        char host[INET6_ADDRSTRLEN]{};
        if (address->sa_family == AF_INET)
            inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(address)->sin_addr, host, sizeof(host));
        else if (address->sa_family == AF_INET6)
            inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr, host, sizeof(host));
        return host;
    }
} // namespace

extern "C" SSL_CTX* SSL_CTX_new(const SSL_METHOD* method) {
    static const auto real = reinterpret_cast<decltype(&SSL_CTX_new)>(dlsym(RTLD_NEXT, "SSL_CTX_new"));
    return mode == "tls-config-error" ? nullptr : real(method);
}

extern "C" int epoll_ctl(int epfd, int operation, int fd, epoll_event* event) noexcept {
    static const auto real = reinterpret_cast<decltype(&epoll_ctl)>(dlsym(RTLD_NEXT, "epoll_ctl"));
    int result = -1;
    if (operation == EPOLL_CTL_ADD && failRegistration > 0 && --failRegistration == 0) {
        errno = mode == "first-registration" ? ENOSPC : EINVAL;
    } else {
        result = real(epfd, operation, fd, event);
    }
    return result;
}

extern "C" int connect(int fd, const sockaddr* address, socklen_t length) {
    static const auto real = reinterpret_cast<decltype(&connect)>(dlsym(RTLD_NEXT, "connect"));
    const bool inet = address->sa_family == AF_INET || address->sa_family == AF_INET6;
    const int port = address->sa_family == AF_INET6 ? ntohs(reinterpret_cast<const sockaddr_in6*>(address)->sin6_port)
                                                    : (inet ? ntohs(reinterpret_cast<const sockaddr_in*>(address)->sin_port) : 0);
    int type = 0;
    socklen_t typeSize = sizeof(type);
    if (inet && port == testPort && getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &typeSize) == 0 && type == SOCK_STREAM) {
        attempts.push_back(numericHost(address));
        if (forcedFailures > 0) {
            --forcedFailures;
            if (mode.starts_with("async") || mode == "timer") {
                pendingFd = fd;
                if (mode == "timer") {
                    // A full socket-pair send buffer stays non-writable until
                    // the framework timeout, without contacting any network.
                    int pair[2];
                    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, pair) != 0)
                        std::abort();
                    char data[4096]{};
                    while (send(pair[0], data, sizeof(data), MSG_NOSIGNAL) > 0) {
                    }
                    if (dup2(pair[0], fd) < 0)
                        std::abort();
                    close(pair[0]);
                    pendingPeer = pair[1];
                } else {
                    // A completed connection makes the descriptor writable;
                    // the SO_ERROR fixture controls the reported failure.
                    real(fd, address, length);
                }
                errno = EINPROGRESS;
            } else {
                errno = injectedError;
            }
            return -1;
        }
    }
    return real(fd, address, length);
}

extern "C" int getsockopt(int fd, int level, int option, void* value, socklen_t* length) noexcept {
    static const auto real = reinterpret_cast<decltype(&getsockopt)>(dlsym(RTLD_NEXT, "getsockopt"));
    if (fd == pendingFd && level == SOL_SOCKET && option == SO_ERROR) {
        *static_cast<int*>(value) = mode == "timer" ? EINPROGRESS : injectedError;
        *length = sizeof(int);
        if (mode != "timer")
            pendingFd = -1;
        return 0;
    }
    return real(fd, level, option, value, length);
}

extern "C" int close(int fd) {
    static const auto real = reinterpret_cast<decltype(&close)>(dlsym(RTLD_NEXT, "close"));
    if (fd == pendingFd) {
        pendingFd = -1;
        if (pendingPeer >= 0) {
            real(pendingPeer);
            pendingPeer = -1;
        }
    }
    return real(fd);
}

namespace {
    class Context : public core::socket::stream::SocketContext {
    public:
        using SocketContext::SocketContext;

    private:
        void onConnected() override {
        }

        void onDisconnected() override {
        }

        std::size_t onReceivedFromPeer() override {
            return 0;
        }

        bool onSignal(int) override {
            return true;
        }
    };

    class Factory : public core::socket::stream::SocketContextFactory {
    public:
        core::socket::stream::SocketContext* create(core::socket::stream::SocketConnection* connection) override {
            return new Context(connection);
        }
    };

    template <typename Address>
    void resolution(tests::support::TestResult& result, const std::vector<std::string>& literals) {
        for (const auto& literal : literals) {
            Address address(literal, 8080);
            address.resolve(
                [&result, literal](auto answer, auto state) {
                    result.expectTrue(state == core::socket::State::OK &&
                                          numericHost(&answer.getSockAddr()) == (literal == "0:0:0:0:0:0:0:1" ? "::1" : literal),
                                      "numeric literal resolves to expected address: " + literal);
                    ++completions;
                },
                {.aiFlags = AI_NUMERICHOST, .aiSockType = SOCK_STREAM});
        }
        Address("multi.test", 8080).resolve([&result, literal = literals.front()](auto original, auto state) {
            result.expectTrue(state == core::socket::State::OK, "multi-answer lookup succeeds");
            const auto first = numericHost(&original.getSockAddr());
            Address a = original;
            Address b = original;
            a.setPort(99);
            result.expectTrue(a.useNext() && b.useNext(), "two copies independently select a second candidate");
            result.expectTrue(numericHost(&a.getSockAddr()) == numericHost(&b.getSockAddr()), "copies select the same address");
            result.expectTrue(a.getPort() == 99 && b.getPort() == 8080, "copies retain independent ports");
            result.expectTrue(numericHost(&original.getSockAddr()) == first && !a.useNext(), "advancing a copy preserves original");
            b.setHost(literal);
            b.resolve([&result, original, first](auto replacement, auto replacementState) mutable {
                result.expectTrue(replacementState == core::socket::State::OK &&
                                      numericHost(&replacement.getSockAddr()) == replacement.getHost(),
                                  "copy resolves its new host");
                result.expectTrue(original.useNext() && numericHost(&original.getSockAddr()) != first,
                                  "original still owns both candidates");
                ++completions;
            });
        });
    }

    void tlsServerFallback(tests::support::TestResult& result) {
        const int blocker = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in occupied{};
        occupied.sin_family = AF_INET;
        inet_pton(AF_INET, "127.0.0.2", &occupied.sin_addr);
        result.expectEqual(0, bind(blocker, reinterpret_cast<sockaddr*>(&occupied), sizeof(occupied)), "first address is occupied");
        result.expectEqual(0, listen(blocker, 1), "first address cannot be reused by the TLS listener");
        socklen_t length = sizeof(occupied);
        getsockname(blocker, reinterpret_cast<sockaddr*>(&occupied), &length);
        testPort = ntohs(occupied.sin_port);

        net::in::stream::tls::SocketServer<Factory> server("policy-server");
        net::in::stream::tls::SocketClient<Factory> client("policy-client");
        server.getConfig()->Instance::forceUnrequired();
        client.getConfig()->Instance::forceUnrequired();
        client.getConfig()->setCaCertAcceptUnknown();
        SSL_CTX* context = server.getConfig()->getSslCtx();
        EVP_PKEY_CTX* keyContext = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, nullptr);
        EVP_PKEY* key = nullptr;
        const bool keyReady = keyContext && EVP_PKEY_keygen_init(keyContext) == 1 &&
                              EVP_PKEY_CTX_set_ec_paramgen_curve_nid(keyContext, NID_X9_62_prime256v1) == 1 &&
                              EVP_PKEY_keygen(keyContext, &key) == 1;
        EVP_PKEY_CTX_free(keyContext);
        X509* certificate = X509_new();
        bool ready = context && keyReady && certificate;
        if (ready) {
            X509_set_version(certificate, 2);
            ASN1_INTEGER_set(X509_get_serialNumber(certificate), 1);
            X509_gmtime_adj(X509_get_notBefore(certificate), -60);
            X509_gmtime_adj(X509_get_notAfter(certificate), 3600);
            X509_set_pubkey(certificate, key);
            X509_NAME* name = X509_get_subject_name(certificate);
            X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("localhost"), -1, -1, 0);
            X509_set_issuer_name(certificate, name);
            ready = X509_sign(certificate, key, EVP_sha256()) > 0 && SSL_CTX_use_certificate(context, certificate) == 1 &&
                    SSL_CTX_use_PrivateKey(context, key) == 1;
        }
        X509_free(certificate);
        EVP_PKEY_free(key);
        result.expectTrue(ready, "in-memory TLS certificate is installed");
        if (ready) {
            int handshakes = 0;
            int failedListeners = 0;
            server.setOnConnected([&](auto* connection) {
                result.expectTrue(SSL_get_SSL_CTX(connection->getSSL()) == context, "fallback listener uses its shared TLS context");
                result.expectTrue(SSL_get_ex_data(connection->getSSL(), 1) == server.getConfig(), "SNI uses the retained configuration");
                if (++handshakes == 2)
                    core::SNodeC::stop();
            });
            client.setOnConnected([&](auto*) {
                if (++handshakes == 2)
                    core::SNodeC::stop();
            });
            server.listen(net::in::SocketAddress("multi.test", testPort), [&](const auto& address, core::socket::State state) {
                if (state == core::socket::State::ERROR) {
                    ++failedListeners;
                } else if (state == core::socket::State::OK) {
                    auto copy = address;
                    result.expectTrue(numericHost(&copy.getSockAddr()) == "127.0.0.1", "second address supplies the listener");
                    client.connect(net::in::SocketAddress("127.0.0.1", address.getPort()), [](const auto&, auto) {
                    });
                } else {
                    core::SNodeC::stop();
                }
            });
            core::SNodeC::start();
            result.expectEqual(1, failedListeners, "first acceptor fails before fallback accepts a connection");
            result.expectEqual(2, handshakes, "client and fallback server complete TLS handshakes");
        }
        close(blocker);
    }

    template <typename Client, typename Address>
    void clientTest(tests::support::TestResult& result, int count) {
        const int listener = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
        result.expectEqual(0, bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)), "raw fixture binds");
        result.expectEqual(0, listen(listener, 16), "raw fixture listens");
        socklen_t length = sizeof(address);
        getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length);
        testPort = ntohs(address.sin_port);
        Client client("policy-client");
        client.getConfig()->Instance::forceUnrequired();
        client.getConfig()->setRetry(true)->setRetryTimeout(0.01)->setRetryTries(1);
        int connected = 0;
        const bool multiple = mode == "client" || mode == "client6" || mode == "client-tls" || mode == "retry";
        for (int i = 0; i < count; ++i)
            client.connect(Address(multiple ? "multi.test" : "127.0.0.1", testPort), [&](const Address&, core::socket::State state) {
                if (state == core::socket::State::OK && ++connected == count) {
                    if (mode == "retry") {
                        client.getConfig()->Remote::renew();
                        client.connect(Address("multi.test", testPort), [&](const Address&, core::socket::State renewed) {
                            if (renewed == core::socket::State::OK) {
                                ++connected;
                                core::SNodeC::stop();
                            }
                        });
                    } else {
                        core::SNodeC::stop();
                    }
                } else if (state == core::socket::State::FATAL) {
                    core::SNodeC::stop();
                }
            });
        core::SNodeC::start();
        result.expectEqual(mode == "permanent" ? 0 : mode == "retry" ? 2 : count, connected, "connection outcome matches error policy");
        if (mode == "retry")
            result.expectTrue(attempts ==
                                  std::vector<std::string>{"127.0.0.2", "127.0.0.1", "127.0.0.2", "127.0.0.1", "127.0.0.3", "127.0.0.1"},
                              "retry reuses both cached candidates; renew obtains the new candidate list");
        else if (!multiple)
            result.expectEqual(mode == "permanent" ? 1 : 2,
                               static_cast<int>(attempts.size()),
                               "transient errors retry once; permission errors do not retry");
        else {
            result.expectEqual(4, static_cast<int>(attempts.size()), "two flows each try both candidates");
            const std::string second = mode == "client6" ? "::ffff:127.0.0.1" : "127.0.0.1";
            result.expectEqual(
                2, static_cast<int>(std::count(attempts.begin(), attempts.end(), second)), "both flows reach second candidate");
        }
        close(listener);
    }
} // namespace

int main(int argc, char* argv[]) {
    mode = argc > 1 ? argv[1] : "resolution";
    tests::support::TestResult result;
    char clientName[] = "policy-client";
    char socketSection[] = "socket";
    char timeoutOption[] = "--connect-timeout=0.03";
    char* arguments[] = {argv[0], clientName, socketSection, timeoutOption};
    core::SNodeC::init(mode == "server" || mode == "server-tls" || mode == "idle-channel" || mode == "ptr-burst" || mode == "addrconfig" ||
                               mode == "tls-config-error" || mode == "mapped" || mode.ends_with("registration") || mode == "dns-timeout" ||
                               mode == "resolution"
                           ? 1
                           : 4,
                       arguments);
    if (mode == "ptr-burst") {
        sockaddr_in native{};
        native.sin_family = AF_INET;
        for (unsigned int i = 1; i <= 1000; ++i) {
            native.sin_addr.s_addr = htonl(0x0a4d0000U + i);
            net::in::SocketAddress::resolve(native, sizeof(native), true, [&](const auto&, auto) {
                ++completions;
            });
        }
        result.expectEqual(0, completions, "all 1000 reverse queries are pending");
        result.expectEqual(1, static_cast<int>(resolverSockets().size()), "all pending PTRs share one DNS descriptor");
        core::EventReceiver::atNextTick([] {
            core::SNodeC::stop();
        });
        core::SNodeC::start();
        result.expectEqual(0, completions, "shutdown suppresses pending PTR deliveries");
        result.expectEqual(1, destroyedResolverChannels(), "burst used one channel");
    } else if (mode == "idle-channel") {
        const auto path = std::getenv("SNODEC_TEST_RESOLV_CONF");
        std::ofstream(path) << "search first.test\n";
        std::vector<int> pendingSockets;
        net::in::SocketAddress("refresh").resolve([&](auto first, auto state) {
            result.expectTrue(state == core::socket::State::OK && numericHost(&first.getSockAddr()) == "127.0.0.1",
                              "first search domain was loaded");
            result.expectEqual(1, destroyedResolverChannels(), "last completion retired first channel at next tick");
            result.expectTrue(pendingSockets.size() == 1 && fcntl(pendingSockets.front(), F_GETFD) == -1 && errno == EBADF,
                              "idle channel released its DNS fd");
            std::ofstream(path) << "search second.test\n";
            net::in::SocketAddress("refresh").resolve([&](auto second, auto secondState) {
                result.expectTrue(secondState == core::socket::State::OK && numericHost(&second.getSockAddr()) == "127.0.0.2",
                                  "next lookup reads changed resolver configuration");
                ++completions;
            });
        });
        pendingSockets = resolverSockets();
        result.expectEqual(0, destroyedResolverChannels(), "pending channel stays alive");
        core::SNodeC::start();
        result.expectEqual(1, completions, "second lookup completed");
        result.expectEqual(2, destroyedResolverChannels(), "both idle channels destroyed");
    } else if (mode == "addrconfig") {
        const auto check = [&]<typename Address>(const char* literal, int family) {
            addrinfo hints{};
            hints.ai_family = family;
            hints.ai_flags = AI_ADDRCONFIG | AI_NUMERICHOST;
            addrinfo* native = nullptr;
            const int expected = getaddrinfo(literal, nullptr, &hints, &native);
            if (native) {
                freeaddrinfo(native);
            }
            Address(literal).resolve(
                [&, available = expected == 0](const auto&, const auto& state) {
                    result.expectTrue((state == core::socket::State::OK) == available,
                                      "numeric AI_ADDRCONFIG honors local interfaces");
                },
                {.aiFlags = AI_ADDRCONFIG});
            Address("multi.test")
                .resolve(
                    [&, available = expected == 0](const auto&, const auto& state) {
                        result.expectTrue((state == core::socket::State::OK) == available, "DNS AI_ADDRCONFIG honors local interfaces");
                        ++completions;
                    },
                    {.aiFlags = AI_ADDRCONFIG});
        };
        check.operator()<net::in::SocketAddress>("127.0.0.1", AF_INET);
        check.operator()<net::in6::SocketAddress>("::1", AF_INET6);
        core::SNodeC::start();
        result.expectEqual(2, completions, "both address families completed");
    } else if (mode == "tls-config-error") {
        net::in::stream::tls::SocketClient<Factory> client("error-client");
        net::in::stream::tls::SocketServer<Factory> server("error-server");
        const net::in::SocketAddress configured("unanswered.test.", 853);
        client.getConfig()->Instance::forceUnrequired();
        server.getConfig()->Instance::forceUnrequired();
        client.getConfig()->Remote::setSocketAddress(configured);
        server.getConfig()->Local::setSocketAddress(configured);
        result.expectTrue(client.getConfig()->Remote::getSocketAddress().toString(false) == configured.toString(false),
                          "unresolved accessor returns the configured endpoint");
        client.connect(configured, [&](const auto& address, auto state) {
            result.expectTrue(address.toString(false) == configured.toString(false) && state == core::socket::State::FATAL,
                              "TLS client reports configured address and original TLS failure");
            ++completions;
        });
        server.listen(configured, [&](const auto& address, auto state) {
            result.expectTrue(address.toString(false) == configured.toString(false) && state == core::socket::State::ERROR,
                              "TLS server reports configured address and original TLS failure");
            ++completions;
        });
        core::SNodeC::start();
        result.expectEqual(2, completions, "both TLS failures reported");
    } else if (mode == "resolution") {
        resolution<net::in::SocketAddress>(result, {"127.0.0.1", "0.0.0.0"});
        resolution<net::in6::SocketAddress>(result, {"::1", "0:0:0:0:0:0:0:1", "::", "::ffff:127.0.0.1"});
        net::in::SocketAddress("alias.test", 42).resolve([&](auto answer, auto state) {
            result.expectTrue(state == core::socket::State::OK && answer.getCanonName() == "terminal.test",
                              "CNAME chain ends at terminal name");
            ++completions;
        });
        result.expectEqual(0, completions, "numeric and DNS lookups all return before delivery");
        core::SNodeC::start();
        result.expectEqual(9, completions, "all resolution results delivered");
    } else if (mode.ends_with("registration")) {
        failRegistration = mode == "first-registration" ? 1 : 2;
        net::in::SocketAddress("mapped.test", 80).resolve([&](auto, auto state) {
            result.expectTrue(failRegistration == 0 && state == core::socket::State::FATAL,
                              "registration failure reports its system error class");
            net::in::SocketAddress("mapped.test", 80).resolve([&](auto, auto next) {
                result.expectTrue(next == core::socket::State::OK, "next lookup opens a working channel");
                ++completions;
            });
        });
        core::SNodeC::start();
        result.expectEqual(1, completions, "failed watch recovered");
    } else if (mode == "dns-timeout") {
        net::in::SocketAddress("unanswered.test.", 80).resolve([&](auto, auto state) {
            result.expectTrue(state == core::socket::State::ERROR, "unanswered lookup is retryable");
            ++completions;
        });
        core::SNodeC::start();
        result.expectEqual(1, completions, "c-ares timeout drove one completion");
    } else if (mode == "server-tls") {
        tlsServerFallback(result);
    } else if (mode == "server") {
        net::in::stream::legacy::SocketServer<Factory> server("policy-server");
        server.getConfig()->Instance::forceUnrequired();
        std::vector<std::string> bound;
        server.listen(net::in::SocketAddress("multi.test", 0), [&](const auto& address, core::socket::State state) {
            if (state == core::socket::State::OK) {
                auto copy = address;
                bound.push_back(numericHost(&copy.getSockAddr()));
            }
            if (bound.size() == 2 || state == core::socket::State::FATAL)
                core::SNodeC::stop();
        });
        core::SNodeC::start();
        result.expectTrue(bound == std::vector<std::string>{"127.0.0.2", "127.0.0.1"}, "server binds both distinct candidates");
    } else if (mode == "mapped") {
        for (bool enabled : {false, true}) {
            auto client = std::make_shared<net::in6::stream::legacy::SocketClient<Factory>>(enabled ? "mapped-on" : "mapped-off");
            client->getConfig()->Remote::setHost("mapped.test")->setPort(8080);
            client->getConfig()->Remote::getOption("--ipv4-mapped")->add_result(enabled ? "true" : "false");
            client->getConfig()->Remote::getSocketAddress([&, enabled, client](auto address, auto state) {
                const bool resolved = state == core::socket::State::OK && numericHost(&address.getSockAddr()) == "::ffff:127.0.0.1";
                result.expectTrue(resolved == enabled, "IPv4-only host resolves only with mapping enabled");
                ++completions;
            });
        }
        core::SNodeC::start();
        result.expectEqual(2, completions, "both mapped policies finished");
    } else {
        if (mode == "retry") {
            injectedError = ECONNREFUSED;
            forcedFailures = 2;
        } else if (mode != "client" && mode != "client6" && mode != "client-tls") {
            injectedError = mode == "permanent" ? EACCES : (mode.find("host") != std::string::npos ? EHOSTUNREACH : ETIMEDOUT);
            forcedFailures = 1;
        }
        if (mode == "client-tls")
            clientTest<net::in::stream::tls::SocketClient<Factory>, net::in::SocketAddress>(result, 2);
        else if (mode == "client6")
            clientTest<net::in6::stream::legacy::SocketClient<Factory>, net::in6::SocketAddress>(result, 2);
        else
            clientTest<net::in::stream::legacy::SocketClient<Factory>, net::in::SocketAddress>(result, mode == "client" ? 2 : 1);
    }
    core::SNodeC::free();
    return result.processResult();
}
