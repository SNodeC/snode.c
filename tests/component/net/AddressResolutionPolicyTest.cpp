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
#include "net/in6/stream/legacy/SocketServer.h"
#include "support/TestResult.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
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
    int contexts = 0;
    int attachments = 0;
    int failRegistration = 0;
    int pendingFd = -1;
    int pendingPeer = -1;
    std::uint16_t testPort = 0;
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
    SSL_CTX* context = nullptr;
    ++contexts;
    if (mode == "tls-transient" && contexts == 1) {
        errno = ENOMEM;
    } else if (mode == "tls-config-error") {
        errno = EINVAL;
    } else {
        context = real(method);
    }
    return context;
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
            if (mode.starts_with("async") || mode.starts_with("timer")) {
                pendingFd = fd;
                if (mode.starts_with("timer")) {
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
        *static_cast<int*>(value) = mode.starts_with("timer") ? EINPROGRESS : injectedError;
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
            ++attachments;
            return new Context(connection);
        }
    };

    template <typename Address>
    void resolution(tests::support::TestResult& result, const std::vector<std::string>& literals) {
        for (const auto& literal : literals) {
            Address address(literal, 8080);
            address.resolve(
                [&result, literal](auto answer, auto state) {
                    result.expectTrue(state == core::socket::State::OK && answer.size() == 1 &&
                                          numericHost(&answer.front().getSockAddr()) == (literal == "0:0:0:0:0:0:0:1" ? "::1" : literal),
                                      "numeric literal resolves to expected address: " + literal);
                    ++completions;
                },
                {.aiFlags = AI_NUMERICHOST, .aiSockType = SOCK_STREAM});
        }
        Address("multi.test", 8080).resolve([&result, literal = literals.front()](auto addresses, auto state) {
            const std::vector<std::string> expected =
                literal == "::1" ? std::vector<std::string>{"::1", "::ffff:127.0.0.1"} : std::vector<std::string>{"127.0.0.2", "127.0.0.1"};
            std::vector<std::string> hosts;
            for (auto& address : addresses) {
                hosts.push_back(numericHost(&address.getSockAddr()));
                result.expectTrue(address.getCanonName() == "multi.test" && address.getHost() == "multi.test" && address.getPort() == 8080,
                                  "each result retains the canonical name and configured endpoint");
            }
            result.expectTrue(state == core::socket::State::OK && hosts == expected, "complete list follows resolver order");
            if (!addresses.empty()) {
                Address copy = addresses.front();
                copy.setHost(literal).setPort(99).resolve([&result, original = addresses.front()](auto replacement, auto replacementState) {
                    result.expectTrue(replacementState == core::socket::State::OK && replacement.size() == 1 &&
                                          numericHost(&replacement.front().getSockAddr()) == replacement.front().getHost() &&
                                          replacement.front().getPort() == 99 && original.getHost() == "multi.test" &&
                                          original.getPort() == 8080,
                                      "resolving a modified copy leaves the original address intact");
                    ++completions;
                });
            }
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
        const int foreignIndex = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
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
            const auto checkSlot = [&](auto* connection) {
                SSL* ssl = connection->getSSL();
                result.expectTrue(foreignIndex >= 0 && SSL_get_ex_data(ssl, foreignIndex) == nullptr &&
                                      SSL_set_ex_data(ssl, foreignIndex, &result) == 1 &&
                                      SSL_get_ex_data(ssl, core::socket::stream::tls::detail::connectionNameIndex()) != &result &&
                                      SSL_get_ex_data(ssl, core::socket::stream::tls::detail::configIndex()) != &result,
                                  "TLS leaves third-party OpenSSL data intact");
            };
            int handshakes = 0;
            int failedListeners = 0;
            server.setOnConnected([&](auto* connection) {
                checkSlot(connection);
                result.expectTrue(SSL_get_SSL_CTX(connection->getSSL()) == context, "fallback listener uses its shared TLS context");
                result.expectTrue(SSL_get_ex_data(connection->getSSL(), core::socket::stream::tls::detail::configIndex()) ==
                                      server.getConfig(),
                                  "SNI uses the retained configuration");
                if (mode == "server-tls-close") {
                    connection->close();
                }
                if (++handshakes == 2) {
                    core::SNodeC::stop();
                }
            });
            client.setOnConnected([&](auto* connection) {
                checkSlot(connection);
                if (mode == "server-tls-close") {
                    connection->close();
                }
                if (++handshakes == 2) {
                    core::SNodeC::stop();
                }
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
            result.expectEqual(mode == "server-tls-close" ? 0 : 2, attachments, "only active TLS connections attach a context");
        }
        close(blocker);
    }

    template <typename Client>
    void listFallback(tests::support::TestResult& result, const std::vector<std::string>& expected) {
        const bool timeout = mode.starts_with("timer");
        const bool stopping = mode.starts_with("stop");
        const int listener = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(local);
        result.expectEqual(0, bind(listener, reinterpret_cast<sockaddr*>(&local), length), "reserve the final candidate's port");
        getsockname(listener, reinterpret_cast<sockaddr*>(&local), &length);
        testPort = ntohs(local.sin_port);
        if (timeout) {
            result.expectEqual(0, listen(listener, 1), "final candidate accepts after fallback");
            forcedFailures = 1;
        }
        Client client("policy-client");
        client.getConfig()->Instance::forceUnrequired();
        client.getConfig()->setRetry(false);
        std::vector<std::string> reported;
        std::vector<int> states;
        client.connect({"multi.test", testPort}, [&](auto address, core::socket::State state) {
            reported.push_back(numericHost(&address.getSockAddr()));
            states.push_back(state);
            if (timeout && states.size() == 1) {
                result.expectTrue(state.what().ends_with("[" + std::to_string(ETIMEDOUT) + "]"), "first candidate timed out");
            }
            if (stopping || attempts.size() == expected.size()) {
                core::SNodeC::stop();
            }
        });
        core::SNodeC::start();
        result.expectTrue(attempts == expected, "only the expected addresses were attempted, in order");
        if (timeout) {
            std::vector<int> expectedStates(expected.size(), core::socket::State::ERROR);
            expectedStates.back() = core::socket::State::OK;
            result.expectTrue(states == expectedStates && reported == expected,
                              "the timeout and subsequent attempts report their own address in order");
        } else {
            result.expectTrue(reported == expected && states == std::vector<int>(expected.size(), core::socket::State::ERROR),
                              "each refusal reports its own address, through the final attempted candidate");
        }
        close(listener);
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
    char traceOption[] = "--log-level=6";
    char* arguments[] = {argv[0], clientName, socketSection, timeoutOption, traceOption, nullptr};
    const int clientArgc = mode == "timer-list4" ? 5 : 4;
    char serverName[] = "policy-server";
    char listenAll[] = "--listen-all";
    char connectAll[] = "--connect-all";
    if (mode == "server") {
        arguments[1] = serverName;
        arguments[3] = listenAll;
    } else if (mode == "client-all") {
        arguments[3] = connectAll;
    }
    core::SNodeC::init((mode.starts_with("server") && mode != "server") || mode == "idle-channel" || mode == "ptr-burst" ||
                               mode == "addrconfig" || mode.starts_with("tls-") || mode == "mapped" || mode.ends_with("registration") ||
                               mode == "dns-timeout" || mode == "reconnect-dns" || mode == "resolution" || mode == "config-list"
                           ? 1
                           : clientArgc,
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
            result.expectTrue(state == core::socket::State::OK && first.size() == 1 &&
                                  numericHost(&first.front().getSockAddr()) == "127.0.0.1",
                              "first search domain was loaded");
            result.expectEqual(1, destroyedResolverChannels(), "last completion retired first channel at next tick");
            result.expectTrue(pendingSockets.size() == 1 && fcntl(pendingSockets.front(), F_GETFD) == -1 && errno == EBADF,
                              "idle channel released its DNS fd");
            std::ofstream(path) << "search second.test\n";
            net::in::SocketAddress("refresh").resolve([&](auto second, auto secondState) {
                result.expectTrue(secondState == core::socket::State::OK && second.size() == 1 &&
                                      numericHost(&second.front().getSockAddr()) == "127.0.0.2",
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
    } else if (mode == "tls-transient") {
        net::in::stream::tls::SocketServer<Factory> server("error-server");
        server.getConfig()->Instance::forceUnrequired();
        server.getConfig()->setRetry(true)->setRetryTimeout(0.01)->setRetryTries(1);
        std::vector<int> statuses;
        server.listen({"mapped.test", 0}, [&](const auto&, auto state) {
            statuses.push_back(state);
            if (state == core::socket::State::OK) {
                core::SNodeC::stop();
            }
        });
        core::SNodeC::start();
        result.expectTrue(statuses == std::vector<int>{core::socket::State::ERROR, core::socket::State::OK},
                          "TLS context allocation retries after transient failure");
    } else if (mode == "tls-config-error" || mode == "tls-dns-error") {
        net::in::stream::tls::SocketClient<Factory> client("error-client");
        net::in::stream::tls::SocketServer<Factory> server("error-server");
        const bool dnsFailure = mode == "tls-dns-error";
        const net::in::SocketAddress configured(dnsFailure ? "missing.test" : "mapped.test", 853);
        client.getConfig()->Instance::forceUnrequired();
        server.getConfig()->Instance::forceUnrequired();
        client.getConfig()->setRetry(true)->setRetryTries(1)->setRetryTimeout(0.01);
        server.getConfig()->setRetry(true)->setRetryTries(1)->setRetryTimeout(0.01);
        client.getConfig()->Remote::setSocketAddress(configured);
        server.getConfig()->Local::setSocketAddress(configured);
        result.expectTrue(client.getConfig()->Remote::getSocketAddress().toString(false) == configured.toString(false),
                          "unresolved accessor returns the configured endpoint");
        client.connect(configured, [&](const auto& address, auto state) {
            result.expectTrue((dnsFailure || address.toString(false) == configured.toString(false)) && state == core::socket::State::FATAL,
                              "TLS client reports configured address and original TLS failure");
            ++completions;
        });
        server.listen(configured, [&](const auto& address, auto state) {
            result.expectTrue((dnsFailure || address.toString(false) == configured.toString(false)) && state == core::socket::State::FATAL,
                              "TLS server reports configured address and original TLS failure");
            ++completions;
        });
        core::SNodeC::start();
        result.expectEqual(2, completions, "both failures reported once without retry");
        result.expectEqual(dnsFailure ? 0 : 2, contexts, "TLS setup occurs only after DNS success");
    } else if (mode == "config-list") {
        net::in::stream::legacy::config::ConfigSocketClient config("list-client");
        config.Instance::forceUnrequired();
        config.Remote::setHost("multi.test")->setPort(8080);
        const auto check = [&](auto addresses, const auto& state) {
            std::vector<std::string> hosts;
            for (auto& address : addresses) {
                hosts.push_back(numericHost(&address.getSockAddr()));
            }
            result.expectTrue(state == core::socket::State::OK && hosts == std::vector<std::string>{"127.0.0.2", "127.0.0.1"},
                              "every config observer receives the complete ordered list");
            ++completions;
        };
        config.Remote::getSocketAddress([&](const auto& addresses, const auto& state) {
            check(addresses, state);
            config.Remote::getSocketAddress(check);
            result.expectEqual(1, completions, "the cache hit waits until the next tick");
        });
        config.Remote::getSocketAddress(check);
        core::SNodeC::start();
        result.expectEqual(3, completions, "two pending observers and one cache hit share one lookup");
    } else if (mode == "resolution") {
        resolution<net::in::SocketAddress>(result, {"127.0.0.1", "0.0.0.0"});
        resolution<net::in6::SocketAddress>(result, {"::1", "0:0:0:0:0:0:0:1", "::", "::ffff:127.0.0.1"});
        net::in::SocketAddress("alias.test", 42).resolve([&](auto answer, auto state) {
            result.expectTrue(state == core::socket::State::OK && answer.size() == 1 && answer.front().getCanonName() == "terminal.test",
                              "CNAME chain ends at terminal name");
            ++completions;
        });
        net::in6::SocketAddress("renamed.test", 42)
            .resolve(
                [&](auto addresses, const auto& state) {
                    result.expectTrue(state == core::socket::State::OK && addresses.size() == 2 &&
                                          numericHost(&addresses[0].getSockAddr()) == "::1" && addresses[0].getCanonName() == "old.test" &&
                                          numericHost(&addresses[1].getSockAddr()) == "::ffff:127.0.0.1" &&
                                          addresses[1].getCanonName() == "new.test",
                                      "each address keeps the canonical name from its own DNS answer");
                    ++completions;
                },
                {.aiFlags = AI_V4MAPPED | AI_ALL, .aiSockType = SOCK_STREAM});
        result.expectEqual(0, completions, "numeric and DNS lookups all return before delivery");
        core::SNodeC::start();
        result.expectEqual(10, completions, "all resolution results delivered");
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
    } else if (mode.ends_with("-list4") || mode.ends_with("-list6")) {
        if (mode == "timer-list4") {
            listFallback<net::in::stream::legacy::SocketClient<Factory>>(result, {"127.0.0.2", "127.0.0.3", "127.0.0.1"});
        } else if (mode.ends_with("4")) {
            listFallback<net::in::stream::legacy::SocketClient<Factory>>(
                result,
                mode.starts_with("stop") ? std::vector<std::string>{"127.0.0.2"} : std::vector<std::string>{"127.0.0.2", "127.0.0.1"});
        } else {
            listFallback<net::in6::stream::legacy::SocketClient<Factory>>(
                result, mode.starts_with("stop") ? std::vector<std::string>{"::1"} : std::vector<std::string>{"::1", "::ffff:127.0.0.1"});
        }
    } else if (mode.starts_with("server-tls")) {
        tlsServerFallback(result);
    } else if (mode == "server6") {
        const int blocker = socket(AF_INET6, SOCK_STREAM, 0);
        sockaddr_in6 busy{};
        busy.sin6_family = AF_INET6;
        busy.sin6_addr = in6addr_loopback;
        socklen_t length = sizeof(busy);
        result.expectEqual(0, bind(blocker, reinterpret_cast<sockaddr*>(&busy), length), "reserve the first IPv6 listener address");
        result.expectEqual(0, listen(blocker, 1), "occupy the first IPv6 listener address");
        getsockname(blocker, reinterpret_cast<sockaddr*>(&busy), &length);
        net::in6::stream::legacy::SocketServer<Factory> server("policy-server");
        server.getConfig()->Instance::forceUnrequired();
        std::vector<std::pair<std::string, int>> statuses;
        server.listen({"multi.test", ntohs(busy.sin6_port)}, [&](auto address, core::socket::State state) {
            statuses.emplace_back(numericHost(&address.getSockAddr()), state);
            if (statuses.size() == 2) {
                core::SNodeC::stop();
            }
        });
        core::SNodeC::start();
        result.expectTrue(statuses ==
                              decltype(statuses){{"::1", core::socket::State::ERROR}, {"::ffff:127.0.0.1", core::socket::State::OK}},
                          "IPv6 bind failure advances to the second listener address");
        close(blocker);
    } else if (mode == "server-mixed") {
        const int blocker = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in busy{};
        busy.sin_family = AF_INET;
        busy.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(busy);
        result.expectEqual(0, bind(blocker, reinterpret_cast<sockaddr*>(&busy), length), "reserve the last listener address");
        result.expectEqual(0, listen(blocker, 1), "occupy the last listener address");
        getsockname(blocker, reinterpret_cast<sockaddr*>(&busy), &length);
        net::in::stream::legacy::SocketServer<Factory> server("policy-server");
        server.getConfig()->Instance::forceUnrequired();
        server.getConfig()->setListenAll(true);
        server.getConfig()->setRetry(true)->setRetryTimeout(0.02)->setRetryTries(1);
        std::vector<std::string> reports;
        auto flow = server.listen({"multi.test", ntohs(busy.sin_port)}, [&](auto address, auto state) {
            reports.push_back(numericHost(&address.getSockAddr()));
            const bool blocked = reports.size() == 2;
            result.expectTrue(state == (blocked ? core::socket::State::ERROR : core::socket::State::OK), "last address initially busy");
            result.expectTrue(state.requestedCount == 2 && state.successfulCount == (reports.size() == 3 ? 2U : 1U),
                              "last failure retains first listener");
            if (blocked) {
                close(blocker);
            } else if (reports.size() == 3) {
                core::SNodeC::stop();
            }
        });
        core::SNodeC::start();
        result.expectTrue(reports == std::vector<std::string>{"127.0.0.2", "127.0.0.1", "127.0.0.1"} && flow->getRetryCount() == 1,
                          "only the failed listener is retried");
    } else if (mode == "server" || mode == "server-stop" || mode == "server-first") {
        net::in::stream::legacy::SocketServer<Factory> server("policy-server");
        server.getConfig()->Instance::forceUnrequired();
        if (mode == "server-stop") {
            server.getConfig()->setListenAll(true);
        }
        std::vector<std::string> bound;
        server.listen(net::in::SocketAddress("multi.test", 0), [&](const auto& address, core::socket::State state) {
            if (state == core::socket::State::OK) {
                auto copy = address;
                bound.push_back(numericHost(&copy.getSockAddr()));
            }
            result.expectTrue(state.successfulCount == bound.size() && state.requestedCount == 2, "per-listen counts");
            if (mode == "server-first") {
                core::EventReceiver::atNextTick([] {
                    core::SNodeC::stop();
                });
            }
            if (mode == "server-stop" || bound.size() == 2 || state == core::socket::State::FATAL) {
                core::SNodeC::stop();
            }
        });
        core::SNodeC::start();
        const std::vector<std::string> expected =
            mode != "server" ? std::vector<std::string>{"127.0.0.2"} : std::vector<std::string>{"127.0.0.2", "127.0.0.1"};
        result.expectTrue(bound == expected, "listener visits the configured addresses until shutdown");
    } else if (mode == "reconnect-dns") {
        net::in::stream::legacy::SocketServer<Factory> server("dns-retry-server");
        net::in::stream::legacy::SocketClient<Factory> client("dns-retry-client");
        server.getConfig()->Instance::forceUnrequired();
        client.getConfig()->Instance::forceUnrequired();
        client.getConfig()->setReconnect(true)->setReconnectTime(0.01);
        client.getConfig()->setRetry(true)->setRetryOnFatal(true)->setRetryTries(1)->setRetryTimeout(0.01);
        int failures = 0;
        client.setOnConnected([&](auto* connection) {
            if (attempts.size() == 1) {
                client.getConfig()->Remote::setHost("missing.test");
                connection->close();
            } else {
                core::SNodeC::stop();
            }
        });
        server.listen({"0.0.0.0", 0}, [&](const auto& bound, auto state) {
            if (state == core::socket::State::OK) {
                testPort = bound.getPort();
                client.connect({"127.0.0.1", testPort}, [&](const auto&, auto status) {
                    if (status != core::socket::State::OK) {
                        ++failures;
                        client.getConfig()->Remote::setHost("127.0.0.2");
                    }
                });
            }
        });
        core::SNodeC::start();
        result.expectEqual(1, failures, "reconnect reports the DNS failure once");
        result.expectTrue(attempts == std::vector<std::string>{"127.0.0.1", "127.0.0.2"}, "retry resolves the new host");
    } else if (mode == "client-all" || mode == "client-mixed" || mode == "client-first" || mode == "client-recover") {
        const int listener = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in bound{};
        bound.sin_family = AF_INET;
        socklen_t length = sizeof(bound);
        result.expectEqual(0, bind(listener, reinterpret_cast<sockaddr*>(&bound), length), "bind both loopback addresses");
        getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &length);
        testPort = ntohs(bound.sin_port);
        result.expectEqual(0, listen(listener, 8), "listen on both addresses");
        net::in::stream::legacy::SocketClient<Factory> client("policy-client");
        client.getConfig()->Instance::forceUnrequired();
        if (mode == "client-mixed") {
            client.getConfig()->setConnectAll(true);
            forcedFailures = 1;
            injectedError = ECONNREFUSED;
            client.getConfig()->setRetry(true)->setRetryTries(1)->setRetryTimeout(0.01);
        }
        int connections = 0;
        if (mode == "client-recover") {
            client.getConfig()->setConnectAll(true)->setReconnect(true)->setReconnectTime(0.01);
            client.getConfig()->setRetry(true)->setRetryTries(1)->setRetryTimeout(0.01)->setRetryJitter(0);
            client.setOnConnected([&](auto* connection) {
                if (++connections <= 2) {
                    connection->close();
                } else if (connections == 4) {
                    core::SNodeC::stop();
                }
            });
            forcedFailures = 2;
            injectedError = ECONNREFUSED;
        }
        std::size_t successes = 0;
        auto flow = client.connect({"multi.test", testPort}, [&](const auto&, auto state) {
            if (state == core::socket::State::OK) {
                ++successes;
            }
            result.expectTrue(state.requestedCount == 2 && state.successfulCount <= 2 &&
                                  (mode == "client-recover" || state.successfulCount == successes),
                              "per-connect counts exclude retries");
            if ((mode != "client-recover" && successes == 2) || mode == "client-first") {
                core::EventReceiver::atNextTick([] {
                    core::SNodeC::stop();
                });
            }
        });
        core::SNodeC::start();
        result.expectEqual(mode == "client-first"     ? 1
                           : mode == "client-recover" ? 4
                                                      : 2,
                           static_cast<int>(successes),
                           "requested connections established");
        std::vector<std::string> expected{"127.0.0.2"};
        if (mode != "client-first") {
            expected.emplace_back("127.0.0.1");
        }
        if (mode == "client-mixed") {
            expected.emplace_back("127.0.0.2");
        }
        if (mode == "client-recover") {
            result.expectTrue(flow->getRetryCount() == 2 && flow->getReconnectCount() == 2, "each address has its own retry and reconnect");
            result.expectTrue(attempts.size() == 6 && std::count(attempts.begin(), attempts.end(), "127.0.0.2") == 3 &&
                                  std::count(attempts.begin(), attempts.end(), "127.0.0.1") == 3,
                              "both candidates recover");
        } else {
            result.expectTrue(attempts == expected, "only failed candidates are retried");
        }
        close(listener);
    } else if (mode == "mapped") {
        for (bool enabled : {false, true}) {
            auto client = std::make_shared<net::in6::stream::legacy::SocketClient<Factory>>(enabled ? "mapped-on" : "mapped-off");
            client->getConfig()->Remote::setHost("mapped.test")->setPort(8080);
            client->getConfig()->Remote::getOption("--ipv4-mapped")->add_result(enabled ? "true" : "false");
            client->getConfig()->Remote::getSocketAddress([&, enabled, client](auto address, auto state) {
                const bool resolved = state == core::socket::State::OK && address.size() == 1 &&
                                      numericHost(&address.front().getSockAddr()) == "::ffff:127.0.0.1";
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
