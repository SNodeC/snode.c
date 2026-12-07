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

snodec_add_test(InetSocketAddressTest InetSocketAddressTest.cpp)
snodec_add_test(InetSocketAddressNativeTest InetSocketAddressNativeTest.cpp)
snodec_add_test(Inet6SocketAddressTest Inet6SocketAddressTest.cpp)
snodec_add_test(Inet6SocketAddressNativeTest Inet6SocketAddressNativeTest.cpp)
snodec_add_test(UnixSocketAddressTest UnixSocketAddressTest.cpp)
snodec_add_test(UnixSocketAddressInitTest UnixSocketAddressInitTest.cpp)
snodec_add_test(
    InetSocketAddressInvalidInputTest InetSocketAddressInvalidInputTest.cpp
)
snodec_add_test(
    Inet6SocketAddressInvalidInputTest Inet6SocketAddressInvalidInputTest.cpp
)
snodec_add_test(
    UnixSocketAddressPathLengthTest UnixSocketAddressPathLengthTest.cpp
)
snodec_add_test(UnixPeerCredentialsTest UnixPeerCredentialsTest.cpp)
snodec_add_test(SocketAddressFormattingTest SocketAddressFormattingTest.cpp)
snodec_add_test(StdioDescriptorTest StdioDescriptorTest.cpp)
target_link_libraries(
    StdioDescriptorTest PRIVATE snodec-test-support
                                snodec::net-stdio-phy-stream
)
set_tests_properties(
    StdioDescriptorTest PROPERTIES LABELS "unit;net;stdio;ownership" TIMEOUT 5
)

target_link_libraries(
    InetSocketAddressTest PRIVATE snodec-test-support snodec::net-in
)
target_link_libraries(
    InetSocketAddressNativeTest PRIVATE snodec-test-support snodec::net-in
)
target_link_libraries(
    Inet6SocketAddressTest PRIVATE snodec-test-support snodec::net-in6
)
target_link_libraries(
    Inet6SocketAddressNativeTest PRIVATE snodec-test-support snodec::net-in6
)
target_link_libraries(
    UnixSocketAddressTest PRIVATE snodec-test-support snodec::net-un
)
target_link_libraries(
    UnixSocketAddressInitTest PRIVATE snodec-test-support snodec::net-un
)
target_link_libraries(
    InetSocketAddressInvalidInputTest PRIVATE snodec-test-support
                                              snodec::net-in
)
target_link_libraries(
    Inet6SocketAddressInvalidInputTest PRIVATE snodec-test-support
                                               snodec::net-in6
)
target_link_libraries(
    UnixSocketAddressPathLengthTest PRIVATE snodec-test-support snodec::net-un
)
target_link_libraries(
    UnixPeerCredentialsTest PRIVATE snodec-test-support snodec::net-un
)
target_link_libraries(
    SocketAddressFormattingTest PRIVATE snodec-test-support snodec::net-in
                                        snodec::net-in6 snodec::net-un
)

set_tests_properties(
    InetSocketAddressTest PROPERTIES LABELS "unit;net;address" TIMEOUT 5
)
set_tests_properties(
    InetSocketAddressNativeTest
    PROPERTIES LABELS "unit;net;address;native;ipv4" TIMEOUT 5
)
set_tests_properties(
    Inet6SocketAddressTest PROPERTIES LABELS "unit;net;address" TIMEOUT 5
)
set_tests_properties(
    Inet6SocketAddressNativeTest
    PROPERTIES LABELS "unit;net;address;native;ipv6" TIMEOUT 5
)
set_tests_properties(
    UnixSocketAddressTest PROPERTIES LABELS "unit;net;address" TIMEOUT 5
)
set_tests_properties(
    UnixSocketAddressInitTest PROPERTIES LABELS "unit;net;address;unix;init"
                                         TIMEOUT 5
)
set_tests_properties(
    InetSocketAddressInvalidInputTest
    PROPERTIES LABELS "unit;net;address;invalid;ipv4" TIMEOUT 5
)
set_tests_properties(
    Inet6SocketAddressInvalidInputTest
    PROPERTIES LABELS "unit;net;address;invalid;ipv6" TIMEOUT 5
)
set_tests_properties(
    UnixSocketAddressPathLengthTest
    PROPERTIES LABELS "unit;net;address;unix;path" TIMEOUT 5
)
set_tests_properties(
    UnixPeerCredentialsTest PROPERTIES LABELS "unit;net;unix;credentials"
                                       TIMEOUT 5
)
set_tests_properties(
    SocketAddressFormattingTest PROPERTIES LABELS "unit;net;address;format"
                                           TIMEOUT 5
)

snodec_add_test(SocketAddressCallbackTest SocketAddressCallbackTest.cpp)
target_link_libraries(
    SocketAddressCallbackTest
    PRIVATE snodec-test-support snodec::net-in-stream-legacy
            snodec::net-in6-stream-legacy snodec::net-un snodec::net-stdio
)
if(TARGET snodec::net-l2 AND TARGET snodec::net-rc)
    snodec_add_test(BluetoothNativeAddressTest BluetoothNativeAddressTest.cpp)
    target_link_libraries(
        BluetoothNativeAddressTest PRIVATE snodec-test-support snodec::net-l2
                                           snodec::net-rc
    )
    target_compile_definitions(
        SocketAddressCallbackTest PRIVATE SNODEC_TEST_BLUETOOTH
    )
    target_link_libraries(
        SocketAddressCallbackTest PRIVATE snodec::net-l2 snodec::net-rc
    )
endif()
