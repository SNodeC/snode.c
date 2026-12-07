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
#include "support/TestResult.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "core/SNodeC.h"

#include <netdb.h>
#include <string>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {

    void expectInvalid(tests::support::TestResult& result, int& completed, const std::string& host) {
        net::in6::SocketAddress(host, 8080).resolve({.aiFlags = AI_NUMERICHOST}, [&result, &completed, host](auto, const auto& state) {
            result.expectTrue(state == core::socket::State::FATAL, "invalid numeric address is rejected: " + host);
            ++completed;
        });
    }

} // namespace

int main(int argc, char** argv) {
    core::SNodeC::init(argc, argv);
    int completed = 0;
    tests::support::TestResult testResult;

    expectInvalid(testResult, completed, "not-an-ipv6-address");
    expectInvalid(testResult, completed, "2001:db8:::1");
    expectInvalid(testResult, completed, "2001:db8::g");
    expectInvalid(testResult, completed, "");

    net::in6::SocketAddress socketAddress("::1", 8080);
    socketAddress.setHost("2001:db8:::2");
    testResult.expectTrue(socketAddress.getHost() == "2001:db8:::2", "IPv6 setHost stores invalid input until resolution validates it");
    expectInvalid(testResult, completed, socketAddress.getHost());

    testResult.expectEqual(0, completed, "no reentrant completions");
    core::SNodeC::start();
    testResult.expectEqual(5, completed, "every validation completed");
    const int result = testResult.processResult();

    return result;
}
