// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "net/in/SocketAddress.h"
#include "net/in6/SocketAddress.h"
#include "net/stdio/SocketAddress.h"
#include "net/un/SocketAddress.h"
#include "support/TestResult.h"
#ifdef SNODEC_TEST_BLUETOOTH
#include "net/l2/SocketAddress.h"
#include "net/rc/SocketAddress.h"
#endif

namespace {
    template <typename Address>
    void expectInline(tests::support::TestResult& result, const Address& address, int expectedState) {
        int calls = 0;
        address.resolve([&](const Address&, const core::socket::State& state) {
            ++calls;
            result.expectTrue(state == expectedState, "address callback reports the expected state");
        });
        result.expectEqual(1, calls, "address without DNS calls back exactly once before returning");
    }
} // namespace

int main() {
    using State = core::socket::State;
    tests::support::TestResult result;
    expectInline(result, net::in::SocketAddress("127.0.0.1", 80), State::OK);
    expectInline(result, net::in6::SocketAddress("::1", 80), State::OK);
    expectInline(result, net::un::SocketAddress("/tmp/socket"), State::OK);
    expectInline(result, net::stdio::SocketAddress(0, 1), State::OK);
    expectInline(result, net::stdio::SocketAddress(), State::FATAL);
#ifdef SNODEC_TEST_BLUETOOTH
    expectInline(result, net::l2::SocketAddress("00:00:00:00:00:01", 1), State::OK);
    expectInline(result, net::rc::SocketAddress("00:00:00:00:00:01", 1), State::OK);
#endif
    return result.processResult();
}
