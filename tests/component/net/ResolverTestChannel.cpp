// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
// Redirect only this executable's channel to the fixture's ephemeral loopback port.
#include <ares.h>
#include <cstdlib>
#include <dlfcn.h>
#include <string>
#include <tuple>

namespace {
    template <typename R, typename... Args>
    auto parameters(R (*)(Args...)) -> std::tuple<Args...>;
    using Init = decltype(parameters(&ares_init_options));
} // namespace

extern "C" int ares_init_options(std::tuple_element_t<0, Init> channel, std::tuple_element_t<1, Init> options, int mask) {
    static const auto real = reinterpret_cast<decltype(&ares_init_options)>(dlsym(RTLD_NEXT, "ares_init_options"));
    ares_options local = *options;
    char dnsOnly[] = "b";
    local.lookups = dnsOnly;
    local.tries = 1;
    local.timeout = 900;
    int status = real(channel, &local, mask | ARES_OPT_LOOKUPS | ARES_OPT_TRIES | ARES_OPT_TIMEOUTMS);
    if (status == ARES_SUCCESS) {
        const auto* port = std::getenv("SNODEC_TEST_DNS_PORT");
        if (!port || ares_set_servers_ports_csv(*channel, (std::string("127.0.0.1:") + port).c_str()) != ARES_SUCCESS) {
            std::abort();
        }
    }
    return status;
}
