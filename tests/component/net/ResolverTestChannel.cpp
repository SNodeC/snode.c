// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
// Redirect only this executable's channel to the fixture's ephemeral loopback port.
#include <ares.h>
#include <cstdlib>
#include <dlfcn.h>
#include <string>
#include <tuple>
#include <vector>

namespace {
    template <typename R, typename... Args>
    auto parameters(R (*)(Args...)) -> std::tuple<Args...>;
    using Init = decltype(parameters(&ares_init_options));
    ares_channel liveChannel = nullptr;
    int destructions = 0;
} // namespace

extern "C" int ares_init_options(std::tuple_element_t<0, Init> channel, std::tuple_element_t<1, Init> options, int mask) {
    static const auto real = reinterpret_cast<decltype(&ares_init_options)>(dlsym(RTLD_NEXT, "ares_init_options"));
    ares_options local = *options;
    char dnsOnly[] = "b";
    local.lookups = dnsOnly;
    local.tries = 1;
    local.timeout = 900;
    if (const char* path = std::getenv("SNODEC_TEST_RESOLV_CONF")) {
        local.resolvconf_path = const_cast<char*>(path);
        mask |= ARES_OPT_RESOLVCONF;
    }
    int status = real(channel, &local, mask | ARES_OPT_LOOKUPS | ARES_OPT_TRIES | ARES_OPT_TIMEOUTMS);
    if (status == ARES_SUCCESS) {
        liveChannel = *channel;
        const auto* port = std::getenv("SNODEC_TEST_DNS_PORT");
        if (!port || ares_set_servers_ports_csv(*channel, (std::string("127.0.0.1:") + port).c_str()) != ARES_SUCCESS) {
            std::abort();
        }
    }
    return status;
}

extern "C" void ares_destroy(ares_channel channel) {
    static const auto real = reinterpret_cast<decltype(&ares_destroy)>(dlsym(RTLD_NEXT, "ares_destroy"));
    if (channel == liveChannel && channel) {
        ++destructions;
        liveChannel = nullptr;
    }
    real(channel);
}

int destroyedResolverChannels() {
    return destructions;
}

std::vector<int> resolverSockets() {
    std::vector<int> result;
    if (liveChannel) {
        ares_socket_t sockets[ARES_GETSOCK_MAXNUM];
        const unsigned int mask = ares_getsock(liveChannel, sockets, ARES_GETSOCK_MAXNUM);
        for (unsigned int i = 0; i < ARES_GETSOCK_MAXNUM; ++i) {
            if (mask & ((1U << i) | (1U << (i + ARES_GETSOCK_MAXNUM)))) {
                result.push_back(sockets[i]);
            }
        }
    }
    return result;
}
