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

find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(TARGET jsonrpc-calculator)
    set(transports)
    if(BUILD_PACKAGING_TESTS)
        list(APPEND transports stdio unix)
    endif()
    if(BUILD_DEVELOPMENT_TESTS)
        list(APPEND transports tcp websocket)
    endif()
    foreach(transport IN LISTS transports)
        foreach(framing IN ITEMS newline content-length)
            if(NOT transport STREQUAL "websocket" OR framing STREQUAL "newline")
                add_test(
                    NAME JsonRpcExample_${transport}_${framing}
                    COMMAND
                        ${Python3_EXECUTABLE} -B
                        ${CMAKE_CURRENT_SOURCE_DIR}/transport_test.py
                        $<TARGET_FILE:jsonrpc-calculator> ${transport}
                        ${framing}
                )
                set_tests_properties(
                    JsonRpcExample_${transport}_${framing}
                    PROPERTIES LABELS "jsonrpc;component;example" TIMEOUT 30
                )
            endif()
        endforeach()
    endforeach()
endif()
