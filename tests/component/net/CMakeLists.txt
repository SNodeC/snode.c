# SNode.C - A Slim Toolkit for Network Communication
# Copyright (C) Volker Christian <me@vchrist.at>
#               2020, 2021, 2022, 2023, 2024, 2025, 2026
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU Lesser General Public License as published
# by the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU Lesser General Public License for more details.
#
# You should have received a copy of the GNU Lesser General Public License
# along with this program. If not, see <http://www.gnu.org/licenses/>.
#
# ---------------------------------------------------------------------------
#
# MIT License
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.

snodec_add_test(
    InetLegacyServerClientCompositionTest
    InetLegacyServerClientCompositionTest.cpp
)

target_link_libraries(
    InetLegacyServerClientCompositionTest PRIVATE snodec-test-support
                                                  snodec::net-in-stream-legacy
)
target_compile_features(
    InetLegacyServerClientCompositionTest PRIVATE cxx_std_20
)

add_test(NAME ManualTickComposition
         COMMAND InetLegacyServerClientCompositionTest manual
)
set_tests_properties(
    InetLegacyServerClientCompositionTest ManualTickComposition
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;composition"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    Inet6LegacyServerClientCompositionTest
    Inet6LegacyServerClientCompositionTest.cpp
)

target_link_libraries(
    Inet6LegacyServerClientCompositionTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_compile_features(
    Inet6LegacyServerClientCompositionTest PRIVATE cxx_std_20
)

set_tests_properties(
    Inet6LegacyServerClientCompositionTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;composition"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    UnixLegacyServerClientCompositionTest
    UnixLegacyServerClientCompositionTest.cpp
)

target_link_libraries(
    UnixLegacyServerClientCompositionTest PRIVATE snodec-test-support
                                                  snodec::net-un-stream-legacy
)
target_compile_features(
    UnixLegacyServerClientCompositionTest PRIVATE cxx_std_20
)

set_tests_properties(
    UnixLegacyServerClientCompositionTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;composition"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    InetLegacyServerMultipleClientsCompositionTest
    InetLegacyServerMultipleClientsCompositionTest.cpp
)
snodec_add_test(
    Inet6LegacyServerMultipleClientsCompositionTest
    Inet6LegacyServerMultipleClientsCompositionTest.cpp
)
snodec_add_test(
    UnixLegacyServerMultipleClientsCompositionTest
    UnixLegacyServerMultipleClientsCompositionTest.cpp
)

target_link_libraries(
    InetLegacyServerMultipleClientsCompositionTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    Inet6LegacyServerMultipleClientsCompositionTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    UnixLegacyServerMultipleClientsCompositionTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)
target_compile_features(
    InetLegacyServerMultipleClientsCompositionTest PRIVATE cxx_std_20
)
target_compile_features(
    Inet6LegacyServerMultipleClientsCompositionTest PRIVATE cxx_std_20
)
target_compile_features(
    UnixLegacyServerMultipleClientsCompositionTest PRIVATE cxx_std_20
)

set_tests_properties(
    InetLegacyServerMultipleClientsCompositionTest
    PROPERTIES LABELS
               "component;net;stream;legacy;ipv4;multi-client;composition"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    Inet6LegacyServerMultipleClientsCompositionTest
    PROPERTIES LABELS
               "component;net;stream;legacy;ipv6;multi-client;composition"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    UnixLegacyServerMultipleClientsCompositionTest
    PROPERTIES LABELS
               "component;net;stream;legacy;unix;multi-client;composition"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    InetLegacyServerClientMultiMessagePayloadExchangeTest
    InetLegacyServerClientMultiMessagePayloadExchangeTest.cpp
)
snodec_add_test(
    Inet6LegacyServerClientMultiMessagePayloadExchangeTest
    Inet6LegacyServerClientMultiMessagePayloadExchangeTest.cpp
)
snodec_add_test(
    UnixLegacyServerClientMultiMessagePayloadExchangeTest
    UnixLegacyServerClientMultiMessagePayloadExchangeTest.cpp
)

target_link_libraries(
    InetLegacyServerClientMultiMessagePayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    Inet6LegacyServerClientMultiMessagePayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    UnixLegacyServerClientMultiMessagePayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)
target_compile_features(
    InetLegacyServerClientMultiMessagePayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    Inet6LegacyServerClientMultiMessagePayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    UnixLegacyServerClientMultiMessagePayloadExchangeTest PRIVATE cxx_std_20
)

set_tests_properties(
    InetLegacyServerClientMultiMessagePayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;multi-message;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    Inet6LegacyServerClientMultiMessagePayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;multi-message;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    UnixLegacyServerClientMultiMessagePayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;multi-message;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    InetLegacyServerMultipleClientsPayloadExchangeTest
    InetLegacyServerMultipleClientsPayloadExchangeTest.cpp
)
snodec_add_test(
    Inet6LegacyServerMultipleClientsPayloadExchangeTest
    Inet6LegacyServerMultipleClientsPayloadExchangeTest.cpp
)
snodec_add_test(
    UnixLegacyServerMultipleClientsPayloadExchangeTest
    UnixLegacyServerMultipleClientsPayloadExchangeTest.cpp
)

target_link_libraries(
    InetLegacyServerMultipleClientsPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    Inet6LegacyServerMultipleClientsPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    UnixLegacyServerMultipleClientsPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)
target_compile_features(
    InetLegacyServerMultipleClientsPayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    Inet6LegacyServerMultipleClientsPayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    UnixLegacyServerMultipleClientsPayloadExchangeTest PRIVATE cxx_std_20
)

set_tests_properties(
    InetLegacyServerMultipleClientsPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;multi-client;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    Inet6LegacyServerMultipleClientsPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;multi-client;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    UnixLegacyServerMultipleClientsPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;multi-client;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    UnixLegacyServerClientPayloadExchangeTest
    UnixLegacyServerClientPayloadExchangeTest.cpp
)
snodec_add_test(
    UnixLegacyServerClientDisconnectLifecycleTest
    UnixLegacyServerClientDisconnectLifecycleTest.cpp
)
snodec_add_test(
    UnixLegacyClientConnectFailureTest UnixLegacyClientConnectFailureTest.cpp
)

target_link_libraries(
    UnixLegacyServerClientPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)
target_link_libraries(
    UnixLegacyServerClientDisconnectLifecycleTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)
target_link_libraries(
    UnixLegacyClientConnectFailureTest PRIVATE snodec-test-support
                                               snodec::net-un-stream-legacy
)
target_compile_features(
    UnixLegacyServerClientPayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    UnixLegacyServerClientDisconnectLifecycleTest PRIVATE cxx_std_20
)
target_compile_features(UnixLegacyClientConnectFailureTest PRIVATE cxx_std_20)

set_tests_properties(
    UnixLegacyServerClientPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    UnixLegacyServerClientDisconnectLifecycleTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;disconnect"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    UnixLegacyClientConnectFailureTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;connect-failure"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    InetLegacyServerClientPayloadExchangeTest
    InetLegacyServerClientPayloadExchangeTest.cpp
)
snodec_add_test(
    InetLegacyServerClientDisconnectLifecycleTest
    InetLegacyServerClientDisconnectLifecycleTest.cpp
)
snodec_add_test(
    InetLegacyClientConnectFailureTest InetLegacyClientConnectFailureTest.cpp
)

target_link_libraries(
    InetLegacyServerClientPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    InetLegacyServerClientDisconnectLifecycleTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    InetLegacyClientConnectFailureTest PRIVATE snodec-test-support
                                               snodec::net-in-stream-legacy
)
target_compile_features(
    InetLegacyServerClientPayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    InetLegacyServerClientDisconnectLifecycleTest PRIVATE cxx_std_20
)
target_compile_features(InetLegacyClientConnectFailureTest PRIVATE cxx_std_20)

set_tests_properties(
    InetLegacyServerClientPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    InetLegacyServerClientDisconnectLifecycleTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;disconnect"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    InetLegacyClientConnectFailureTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;connect-failure"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    Inet6LegacyServerClientPayloadExchangeTest
    Inet6LegacyServerClientPayloadExchangeTest.cpp
)
snodec_add_test(
    Inet6LegacyServerClientDisconnectLifecycleTest
    Inet6LegacyServerClientDisconnectLifecycleTest.cpp
)
snodec_add_test(
    Inet6LegacyClientConnectFailureTest Inet6LegacyClientConnectFailureTest.cpp
)

target_link_libraries(
    Inet6LegacyServerClientPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    Inet6LegacyServerClientDisconnectLifecycleTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    Inet6LegacyClientConnectFailureTest PRIVATE snodec-test-support
                                                snodec::net-in6-stream-legacy
)
target_compile_features(
    Inet6LegacyServerClientPayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    Inet6LegacyServerClientDisconnectLifecycleTest PRIVATE cxx_std_20
)
target_compile_features(Inet6LegacyClientConnectFailureTest PRIVATE cxx_std_20)

set_tests_properties(
    Inet6LegacyServerClientPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    Inet6LegacyServerClientDisconnectLifecycleTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;disconnect"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    Inet6LegacyClientConnectFailureTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;connect-failure"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

snodec_add_test(
    InetLegacyServerEffectiveListenAddressTest
    InetLegacyServerEffectiveListenAddressTest.cpp
)
snodec_add_test(
    InetPhysicalServerEffectiveBindAddressTest
    InetPhysicalServerEffectiveBindAddressTest.cpp
)
snodec_add_test(
    UnixPhysicalSocketPathSafetyTest UnixPhysicalSocketPathSafetyTest.cpp
)

target_link_libraries(
    InetLegacyServerEffectiveListenAddressTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    InetPhysicalServerEffectiveBindAddressTest
    PRIVATE snodec-test-support snodec::net-in-phy-stream
)
target_link_libraries(
    UnixPhysicalSocketPathSafetyTest PRIVATE snodec-test-support
                                             snodec::net-un-phy-stream
)
target_compile_features(
    InetLegacyServerEffectiveListenAddressTest PRIVATE cxx_std_20
)
target_compile_features(
    InetPhysicalServerEffectiveBindAddressTest PRIVATE cxx_std_20
)
target_compile_features(UnixPhysicalSocketPathSafetyTest PRIVATE cxx_std_20)

set_tests_properties(
    InetLegacyServerEffectiveListenAddressTest
    PROPERTIES LABELS
               "component;net;stream;legacy;ipv4;listen;effective-address"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)

set_tests_properties(
    InetPhysicalServerEffectiveBindAddressTest
    PROPERTIES LABELS
               "component;net;stream;legacy;ipv4;listen;effective-address"
               TIMEOUT 5
)

set_tests_properties(
    UnixPhysicalSocketPathSafetyTest
    PROPERTIES LABELS "component;net;stream;unix;path-safety" TIMEOUT 5
)

snodec_add_test(
    InetLegacyServerClientLargePayloadExchangeTest
    InetLegacyServerClientLargePayloadExchangeTest.cpp
)
snodec_add_test(
    InetLegacyServerClientFramedPayloadExchangeTest
    InetLegacyServerClientFramedPayloadExchangeTest.cpp
)
snodec_add_test(
    Inet6LegacyServerClientFramedPayloadExchangeTest
    Inet6LegacyServerClientFramedPayloadExchangeTest.cpp
)
snodec_add_test(
    UnixLegacyServerClientFramedPayloadExchangeTest
    UnixLegacyServerClientFramedPayloadExchangeTest.cpp
)
snodec_add_test(
    Inet6LegacyServerClientLargePayloadExchangeTest
    Inet6LegacyServerClientLargePayloadExchangeTest.cpp
)
snodec_add_test(
    UnixLegacyServerClientLargePayloadExchangeTest
    UnixLegacyServerClientLargePayloadExchangeTest.cpp
)
snodec_add_test(
    InetLegacyServerControlledCloseLifecycleTest
    InetLegacyServerControlledCloseLifecycleTest.cpp
)
snodec_add_test(
    Inet6LegacyServerControlledCloseLifecycleTest
    Inet6LegacyServerControlledCloseLifecycleTest.cpp
)
snodec_add_test(
    UnixLegacyServerControlledCloseLifecycleTest
    UnixLegacyServerControlledCloseLifecycleTest.cpp
)
snodec_add_test(
    InetLegacyServerMultipleClientsDisconnectLifecycleTest
    InetLegacyServerMultipleClientsDisconnectLifecycleTest.cpp
)
snodec_add_test(
    Inet6LegacyServerMultipleClientsDisconnectLifecycleTest
    Inet6LegacyServerMultipleClientsDisconnectLifecycleTest.cpp
)
snodec_add_test(
    UnixLegacyServerMultipleClientsDisconnectLifecycleTest
    UnixLegacyServerMultipleClientsDisconnectLifecycleTest.cpp
)

target_link_libraries(
    InetLegacyServerClientLargePayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    InetLegacyServerClientFramedPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    Inet6LegacyServerClientFramedPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    UnixLegacyServerClientFramedPayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)
target_link_libraries(
    Inet6LegacyServerClientLargePayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    UnixLegacyServerClientLargePayloadExchangeTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)
target_link_libraries(
    InetLegacyServerControlledCloseLifecycleTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    Inet6LegacyServerControlledCloseLifecycleTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    UnixLegacyServerControlledCloseLifecycleTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)
target_link_libraries(
    InetLegacyServerMultipleClientsDisconnectLifecycleTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
)
target_link_libraries(
    Inet6LegacyServerMultipleClientsDisconnectLifecycleTest
    PRIVATE snodec-test-support snodec::net-in6-stream-legacy
)
target_link_libraries(
    UnixLegacyServerMultipleClientsDisconnectLifecycleTest
    PRIVATE snodec-test-support snodec::net-un-stream-legacy
)

target_compile_features(
    InetLegacyServerClientLargePayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    InetLegacyServerClientFramedPayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    Inet6LegacyServerClientFramedPayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    UnixLegacyServerClientFramedPayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    Inet6LegacyServerClientLargePayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    UnixLegacyServerClientLargePayloadExchangeTest PRIVATE cxx_std_20
)
target_compile_features(
    InetLegacyServerControlledCloseLifecycleTest PRIVATE cxx_std_20
)
target_compile_features(
    Inet6LegacyServerControlledCloseLifecycleTest PRIVATE cxx_std_20
)
target_compile_features(
    UnixLegacyServerControlledCloseLifecycleTest PRIVATE cxx_std_20
)
target_compile_features(
    InetLegacyServerMultipleClientsDisconnectLifecycleTest PRIVATE cxx_std_20
)
target_compile_features(
    Inet6LegacyServerMultipleClientsDisconnectLifecycleTest PRIVATE cxx_std_20
)
target_compile_features(
    UnixLegacyServerMultipleClientsDisconnectLifecycleTest PRIVATE cxx_std_20
)

set_tests_properties(
    InetLegacyServerClientLargePayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;large-payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    InetLegacyServerClientFramedPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;framed-payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    Inet6LegacyServerClientFramedPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;framed-payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    UnixLegacyServerClientFramedPayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;framed-payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    Inet6LegacyServerClientLargePayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;large-payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    UnixLegacyServerClientLargePayloadExchangeTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;large-payload"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    InetLegacyServerControlledCloseLifecycleTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;server-close"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    Inet6LegacyServerControlledCloseLifecycleTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv6;server-close"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    UnixLegacyServerControlledCloseLifecycleTest
    PROPERTIES LABELS "component;net;stream;legacy;unix;server-close"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    InetLegacyServerMultipleClientsDisconnectLifecycleTest
    PROPERTIES LABELS
               "component;net;stream;legacy;ipv4;multi-client;disconnect"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    Inet6LegacyServerMultipleClientsDisconnectLifecycleTest
    PROPERTIES LABELS
               "component;net;stream;legacy;ipv6;multi-client;disconnect"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
set_tests_properties(
    UnixLegacyServerMultipleClientsDisconnectLifecycleTest
    PROPERTIES LABELS
               "component;net;stream;legacy;unix;multi-client;disconnect"
               SKIP_RETURN_CODE 77 TIMEOUT 5
)
snodec_add_test(InetPerCallFlowTest InetPerCallFlowTest.cpp)
target_link_libraries(
    InetPerCallFlowTest PRIVATE snodec-test-support
                                snodec::net-in-stream-legacy
)
target_compile_features(InetPerCallFlowTest PRIVATE cxx_std_20)
set_tests_properties(
    InetPerCallFlowTest
    PROPERTIES LABELS "component;net;stream;legacy;ipv4;flow" SKIP_RETURN_CODE
               77 TIMEOUT 5
)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(PkgConfig REQUIRED)
pkg_check_modules(TEST_CARES REQUIRED IMPORTED_TARGET libcares>=1.18.1)
add_library(resolver-test-channel OBJECT ResolverTestChannel.cpp)
target_link_libraries(
    resolver-test-channel PUBLIC PkgConfig::TEST_CARES ${CMAKE_DL_LIBS}
)
add_executable(AddressResolutionPolicyTest AddressResolutionPolicyTest.cpp)
add_test(
    NAME AddressResolutionPolicyTest
    COMMAND
        ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/resolver_dns.py
        $<TARGET_FILE:AddressResolutionPolicyTest> resolution
)
set_tests_properties(AddressResolutionPolicyTest PROPERTIES TIMEOUT 10)
add_executable(ResolverEchoTest ResolverEchoTest.cpp)
target_include_directories(ResolverEchoTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    ResolverEchoTest PRIVATE snodec-test-support snodec::net-in-stream-legacy
                             resolver-test-channel
)
foreach(mode IN ITEMS numeric ptr a)
    add_test(
        NAME ResolverEcho-${mode}
        COMMAND
            ${Python3_EXECUTABLE} -B
            ${CMAKE_CURRENT_SOURCE_DIR}/resolver_dns.py
            $<TARGET_FILE:ResolverEchoTest> ${mode}
    )
    set_tests_properties(
        ResolverEcho-${mode} PROPERTIES TIMEOUT 6 LABELS
                                        "component;net;resolution"
    )
endforeach()
target_link_libraries(
    AddressResolutionPolicyTest
    PRIVATE resolver-test-channel snodec-test-support
            snodec::net-in-stream-legacy snodec::net-in6-stream-legacy
            snodec::net-in-stream-tls ${CMAKE_DL_LIBS}
)
target_link_options(AddressResolutionPolicyTest PRIVATE -Wl,--export-dynamic)
foreach(
    scenario
    client
    client6
    server6
    server-stop
    config-list
    refused-list4
    refused-list6
    timer-list4
    timer-list6
    stop-list4
    stop-list6
    client-tls
    dns-timeout
    tls-config-error
    tls-dns-error
    tls-transient
    server-first
    client-first
    client-all
    client-mixed
    server-mixed
    client-recover
    reconnect-dns
    idle-channel
    ptr-burst
    addrconfig
    server
    server-tls
    server-tls-close
    retry
    mapped
    host
    timeout
    async-host
    async-timeout
    timer
    permanent
)
    add_test(
        NAME AddressResolutionPolicy-${scenario}
        COMMAND
            ${Python3_EXECUTABLE} -B
            ${CMAKE_CURRENT_SOURCE_DIR}/resolver_dns.py
            $<TARGET_FILE:AddressResolutionPolicyTest> ${scenario}
    )
    set_tests_properties(
        AddressResolutionPolicy-${scenario}
        PROPERTIES TIMEOUT 5 LABELS "component;net;resolution;retry"
    )
endforeach()

if(SNODEC_IO_MULTIPLEXER STREQUAL "epoll")
    foreach(failure IN ITEMS first-registration second-registration)
        add_test(
            NAME Resolver-${failure}
            COMMAND
                ${Python3_EXECUTABLE} -B
                ${CMAKE_CURRENT_SOURCE_DIR}/resolver_dns.py
                $<TARGET_FILE:AddressResolutionPolicyTest> ${failure}
        )
        set_tests_properties(
            Resolver-${failure} PROPERTIES TIMEOUT 5 LABELS
                                           "component;net;resolution"
        )
    endforeach()
endif()

add_executable(ConnectionActivationTest ConnectionActivationTest.cpp)
target_link_libraries(
    ConnectionActivationTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
            snodec::net-in-stream-tls ${CMAKE_DL_LIBS}
)
target_compile_features(ConnectionActivationTest PRIVATE cxx_std_20)
target_link_options(ConnectionActivationTest PRIVATE -Wl,--export-dynamic)
if(SNODEC_IO_MULTIPLEXER STREQUAL "select")
    add_test(NAME ConnectionActivation-select COMMAND ConnectionActivationTest
                                                      accept-select
    )
    set_tests_properties(
        ConnectionActivation-select PROPERTIES TIMEOUT 5 LABELS
                                               "component;net;activation"
    )
elseif(SNODEC_IO_MULTIPLEXER STREQUAL "epoll")
    foreach(transport IN ITEMS legacy tls)
        set(paths accept-exhausted accept-recovery client-sockerror
                  accept-connect client-connect
        )
        if(transport STREQUAL "legacy")
            list(APPEND paths accept-connected client-connected)
        endif()
        foreach(path IN LISTS paths)
            add_test(NAME ConnectionActivation-${transport}-${path}
                     COMMAND ConnectionActivationTest ${transport}-${path}
            )
            set_tests_properties(
                ConnectionActivation-${transport}-${path}
                PROPERTIES TIMEOUT 5 LABELS "component;net;activation"
            )
        endforeach()
        foreach(path IN ITEMS accept client-immediate client-deferred)
            foreach(registration IN ITEMS first second)
                add_test(
                    NAME ConnectionActivation-${transport}-${path}-${registration}
                    COMMAND ConnectionActivationTest
                            ${transport}-${path}-${registration}
                )
                set_tests_properties(
                    ConnectionActivation-${transport}-${path}-${registration}
                    PROPERTIES TIMEOUT 5 LABELS "component;net;activation"
                )
            endforeach()
        endforeach()
    endforeach()
endif()

add_executable(StdioConnectionTest StdioConnectionTest.cpp)
target_link_libraries(
    StdioConnectionTest
    PRIVATE snodec-test-support snodec::core-socket-stream-stdio
            snodec::net-stdio-phy-stream ${CMAKE_DL_LIBS}
)
set(stdio_modes
    pipes
    duplex
    epipe
    timeout
    terminate
    receive
    transmit
    blocked
)
if(SNODEC_IO_MULTIPLEXER STREQUAL "epoll")
    list(APPEND stdio_modes resume resume-shutdown handover)
    foreach(mode IN ITEMS eof close shutdown)
        add_test(NAME PipeSource-registration-${mode}
                 COMMAND StdioConnectionTest pipe-${mode}
        )
        set_tests_properties(
            PipeSource-registration-${mode}
            PROPERTIES TIMEOUT 5 LABELS "component;core;pipe;registration"
        )
    endforeach()
endif()
foreach(mode IN LISTS stdio_modes)
    add_test(NAME StdioConnection-${mode} COMMAND StdioConnectionTest ${mode})
    set_tests_properties(
        StdioConnection-${mode} PROPERTIES TIMEOUT 5 LABELS
                                           "component;net;stdio"
    )
endforeach()

add_executable(StdioLaunchTest StdioLaunchTest.cpp)
target_link_libraries(
    StdioLaunchTest PRIVATE snodec-test-support snodec::net-stdio-stream
)

# Manual F13 qualification requires epoll traces and inspection of the child
# link.
if(SNODEC_IO_MULTIPLEXER STREQUAL "epoll" AND CMAKE_CXX_COMPILER_ID STREQUAL
                                              "GNU"
)
    add_executable(
        StdioShutdownQualification EXCLUDE_FROM_ALL
        stdio-shutdown/ShutdownQualification.cpp
    )
    target_compile_options(
        StdioShutdownQualification PRIVATE -fno-access-control
    )
    target_link_libraries(
        StdioShutdownQualification PRIVATE snodec-test-support
                                           snodec::net-stdio-stream
    )
endif()

set(launch_failures observer-failure observer-shutdown)
if(SNODEC_IO_MULTIPLEXER STREQUAL "epoll")
    list(APPEND launch_failures enable-failure)
endif()
foreach(
    mode IN
    ITEMS final-output
          large-output
          descendant
          half-close
          reply-after-eof
          escalation
          activation-failure
          ${launch_failures}
          destroy
          unavailable
          shutdown
          queue-clear
)
    add_test(NAME StdioLaunch-${mode} COMMAND StdioLaunchTest ${mode})
    set_tests_properties(
        StdioLaunch-${mode} PROPERTIES TIMEOUT 15 LABELS
                                       "component;net;stdio;launch"
    )
endforeach()

foreach(mode IN LISTS launch_failures)
    set_tests_properties(StdioLaunch-${mode} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()

find_program(STRACE_EXECUTABLE strace)
if(STRACE_EXECUTABLE)
    foreach(mode IN ITEMS ${launch_failures} destroy escalation reply-after-eof
                          shutdown
    )
        add_test(
            NAME StdioLaunch-trace-${mode}
            COMMAND
                ${Python3_EXECUTABLE} -B
                ${CMAKE_CURRENT_SOURCE_DIR}/stdio_reap_test.py
                ${STRACE_EXECUTABLE} $<TARGET_FILE:StdioLaunchTest> ${mode}
        )
        set_tests_properties(
            StdioLaunch-trace-${mode}
            PROPERTIES TIMEOUT 15 LABELS "component;net;stdio;launch;strace"
                       SKIP_RETURN_CODE 77
        )
    endforeach()
endif()

add_executable(StdioEndpointTest StdioEndpointTest.cpp)
target_link_libraries(
    StdioEndpointTest PRIVATE snodec-test-support snodec::net-stdio-stream
                              snodec::net-in-stream-legacy
)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
foreach(check IN ITEMS quoting roundtrip precedence options brackets invalid)
    add_test(
        NAME StdioExec-${check}
        COMMAND
            ${Python3_EXECUTABLE} -B
            ${CMAKE_CURRENT_SOURCE_DIR}/stdio_exec_test.py
            $<TARGET_FILE:StdioEndpointTest> ${check}
    )
    set_tests_properties(
        StdioExec-${check} PROPERTIES TIMEOUT 20 LABELS "component;net;stdio"
    )
endforeach()
foreach(
    mode IN
    ITEMS success
          flow
          flow-stop
          stop-during-resolution
          destroy
          stop
          disabled
          invalid
          lifecycle
          stopping
          null
          throw
          close
          network
          retry
          first
          halt
          borrow
)
    add_test(NAME StdioEndpoint-${mode} COMMAND StdioEndpointTest ${mode})
    set_tests_properties(
        StdioEndpoint-${mode} PROPERTIES TIMEOUT 5 LABELS
                                         "component;net;stdio;endpoint"
    )
endforeach()

add_executable(
    ConnectionAddressReverseLookupTest ConnectionAddressReverseLookupTest.cpp
)
target_include_directories(
    ConnectionAddressReverseLookupTest PRIVATE ${PROJECT_SOURCE_DIR}
)
target_link_libraries(
    ConnectionAddressReverseLookupTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
            snodec::net-in6-stream-legacy
)
foreach(family IN ITEMS ipv4 ipv6)
    if((family STREQUAL "ipv4" AND IN_REVERSE_LOOKUP)
       OR (family STREQUAL "ipv6" AND IN6_REVERSE_LOOKUP)
    )
        set(lookup_default true)
    else()
        set(lookup_default false)
    endif()
    add_test(
        NAME AcceptedAddress-${family}-default
        COMMAND ConnectionAddressReverseLookupTest ${family} ${lookup_default}
                ${lookup_default} ${lookup_default} --config-file=/dev/null
    )
    add_test(
        NAME AcceptedAddress-${family}-lookup
        COMMAND
            ConnectionAddressReverseLookupTest ${family} true true
            ${lookup_default} --config-file=/dev/null listener local
            --reverse-lookup remote --reverse-lookup=true
    )
    add_test(
        NAME AcceptedAddress-${family}-remote-only
        COMMAND
            ConnectionAddressReverseLookupTest ${family} false true
            ${lookup_default} --config-file=/dev/null listener local
            --reverse-lookup=false remote --reverse-lookup
    )
    add_test(
        NAME OutgoingAddress-${family}-lookup
        COMMAND
            ConnectionAddressReverseLookupTest ${family} ${lookup_default}
            ${lookup_default} true --config-file=/dev/null client local
            --reverse-lookup=true remote --reverse-lookup
    )
    set_tests_properties(
        AcceptedAddress-${family}-default AcceptedAddress-${family}-lookup
        AcceptedAddress-${family}-remote-only OutgoingAddress-${family}-lookup
        PROPERTIES TIMEOUT 5 LABELS "component;net;${family};resolution"
    )
endforeach()

add_library(resolver-descriptor-check OBJECT ResolverDescriptorTest.cpp)
target_compile_definitions(
    resolver-descriptor-check PRIVATE CARES_NO_DEPRECATED
)
target_link_libraries(
    resolver-descriptor-check PUBLIC snodec-test-support snodec::net-in
                                     PkgConfig::TEST_CARES ${CMAKE_DL_LIBS}
)
foreach(backend IN ITEMS epoll poll select)
    if(TARGET core-mux-${backend})
        add_executable(ResolverDescriptor-${backend})
        target_link_libraries(
            ResolverDescriptor-${backend} PRIVATE core-mux-${backend}
                                                  resolver-descriptor-check
        )
        target_link_options(
            ResolverDescriptor-${backend} PRIVATE -Wl,--export-dynamic
        )
        add_test(NAME ResolverDescriptor-${backend}
                 COMMAND ResolverDescriptor-${backend} ${backend}
        )
        set_tests_properties(
            ResolverDescriptor-${backend} PROPERTIES TIMEOUT 5 LABELS
                                                     "component;net;resolution"
        )
    endif()
endforeach()

add_executable(ResolverLifetimeTest ResolverLifetimeTest.cpp)
target_include_directories(ResolverLifetimeTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    ResolverLifetimeTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
            resolver-test-channel
)
foreach(mode IN ITEMS shutdown cancel-flow cancel-listen cancel-ptr)
    add_test(
        NAME ResolverLifetime-${mode}
        COMMAND
            ${Python3_EXECUTABLE} -B
            ${CMAKE_CURRENT_SOURCE_DIR}/resolver_dns.py
            $<TARGET_FILE:ResolverLifetimeTest> ${mode}
    )
    set_tests_properties(
        ResolverLifetime-${mode} PROPERTIES TIMEOUT 8 LABELS
                                            "component;net;resolution"
    )
endforeach()
