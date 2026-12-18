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
 */

#include "net/in6/SocketAddress.h"
#include "core/socket/State.h"
#include "support/DispatchTick.h"
#include "support/TestResult.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <netdb.h>
#include <string>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {

    bool rejectsNumericHost(const std::string& host) {
        net::in6::SocketAddress socketAddress(host, 8080);

        int completions = 0;
        bool rejected = false;
        socketAddress.resolve(
            [&](const auto&, const auto& state) {
                ++completions;
                rejected = state == core::socket::State::FATAL;
            },
            {.aiFlags = AI_NUMERICHOST});
        tests::support::dispatchTick();
        return rejected && completions == 1;
    }

} // namespace

int main() {
    tests::support::TestResult testResult;

    testResult.expectTrue(rejectsNumericHost("not-an-ipv6-address"), "syntactically invalid IPv6 host is rejected by resolve");
    testResult.expectTrue(rejectsNumericHost("2001:db8:::1"), "malformed compressed IPv6 host is rejected by resolve");
    testResult.expectTrue(rejectsNumericHost("2001:db8::g"), "IPv6 host with invalid characters is rejected by resolve");
    testResult.expectTrue(rejectsNumericHost(""), "empty IPv6 host is rejected by numeric lookup");

    net::in6::SocketAddress socketAddress("::1", 8080);
    socketAddress.setHost("2001:db8:::2");
    testResult.expectTrue(socketAddress.getHost() == "2001:db8:::2", "IPv6 setHost stores invalid input until init validates it");
    testResult.expectTrue(rejectsNumericHost(socketAddress.getHost()), "IPv6 setHost invalid input is rejected by resolve");

    const int result = testResult.processResult();

    return result;
}
