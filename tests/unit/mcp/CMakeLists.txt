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

if(BUILD_PACKAGING_TESTS)
    snodec_add_test(McpServerTest McpServerTest.cpp)
    target_include_directories(McpServerTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpServerTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(
        McpServerTest PROPERTIES LABELS "unit;mcp;schema;dispatch"
    )

    snodec_add_test(McpResultTest McpResultTest.cpp)
    target_include_directories(McpResultTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpResultTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpResultTest PROPERTIES LABELS "unit;mcp;results")

    snodec_add_test(McpContextTest McpContextTest.cpp)
    target_include_directories(McpContextTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpContextTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(
        McpContextTest PROPERTIES LABELS "unit;mcp;cancellation;deadline"
    )

    snodec_add_test(McpRegistrationTest McpRegistrationTest.cpp)
    target_include_directories(
        McpRegistrationTest PRIVATE ${PROJECT_SOURCE_DIR}
    )
    target_link_libraries(
        McpRegistrationTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(
        McpRegistrationTest PROPERTIES LABELS "unit;mcp;registration"
    )

    snodec_add_test(McpConfigTest McpConfigTest.cpp)
    target_include_directories(McpConfigTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpConfigTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpConfigTest PROPERTIES LABELS "unit;mcp;config")

    snodec_add_test(McpStdioEntryTest McpStdioEntryTest.cpp)
    target_include_directories(McpStdioEntryTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpStdioEntryTest PRIVATE snodec::mcp-server snodec::net-stdio-stream
                                  snodec-test-support
    )
    set_tests_properties(McpStdioEntryTest PROPERTIES LABELS "unit;mcp;startup")
    add_test(NAME McpStdioEntryWrongOrder COMMAND McpStdioEntryTest wrong-order)
    set_tests_properties(
        McpStdioEntryWrongOrder PROPERTIES LABELS "unit;mcp;startup" TIMEOUT 5
    )

    snodec_add_test(McpClassTest McpClassTest.cpp)
    target_include_directories(McpClassTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpClassTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpClassTest PROPERTIES LABELS "unit;mcp;registration")

    snodec_add_test(McpTemplateTest McpTemplateTest.cpp)
    target_include_directories(McpTemplateTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpTemplateTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpTemplateTest PROPERTIES LABELS "unit;mcp;templates")

    snodec_add_test(McpCompletionTest McpCompletionTest.cpp)
    target_include_directories(McpCompletionTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpCompletionTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(
        McpCompletionTest PROPERTIES LABELS "unit;mcp;completion"
    )

    snodec_add_test(McpSubscriptionTest McpSubscriptionTest.cpp)
    target_include_directories(
        McpSubscriptionTest PRIVATE ${PROJECT_SOURCE_DIR}
    )
    target_link_libraries(
        McpSubscriptionTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(
        McpSubscriptionTest PROPERTIES LABELS "unit;mcp;subscriptions"
    )

    snodec_add_test(McpInputTest McpInputTest.cpp)
    target_include_directories(McpInputTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpInputTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpInputTest PROPERTIES LABELS "unit;mcp;mrtr")

    snodec_add_test(McpMetadataTest McpMetadataTest.cpp)
    target_include_directories(McpMetadataTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpMetadataTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpMetadataTest PROPERTIES LABELS "unit;mcp;metadata")

    snodec_add_test(McpRuntimeTest McpRuntimeTest.cpp)
    target_include_directories(McpRuntimeTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpRuntimeTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(
        McpRuntimeTest PROPERTIES LABELS "unit;mcp;registration;subscriptions"
    )

    snodec_add_test(McpPaginationTest McpPaginationTest.cpp)
    target_include_directories(McpPaginationTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpPaginationTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(
        McpPaginationTest PROPERTIES LABELS "unit;mcp;pagination"
    )

    snodec_add_test(McpLoggingTest McpLoggingTest.cpp)
    target_include_directories(McpLoggingTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpLoggingTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpLoggingTest PROPERTIES LABELS "unit;mcp;logging")

    snodec_add_test(McpTaskTest McpTaskTest.cpp)
    target_include_directories(McpTaskTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpTaskTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpTaskTest PROPERTIES LABELS "unit;mcp;tasks")

    snodec_add_test(McpReplayTest McpReplayTest.cpp)
    target_include_directories(McpReplayTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpReplayTest PRIVATE snodec::mcp-server-http snodec-test-support
    )
    set_tests_properties(
        McpReplayTest PROPERTIES LABELS "unit;mcp;http;resumability"
    )

    snodec_add_test(McpClientTest McpClientTest.cpp)
    target_include_directories(McpClientTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpClientTest PRIVATE snodec::mcp-client-http snodec::mcp-server
                              snodec-test-support
    )
    set_tests_properties(McpClientTest PROPERTIES LABELS "unit;mcp;client")

    snodec_add_test(McpHeadersTest McpHeadersTest.cpp)
    target_include_directories(McpHeadersTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(McpHeadersTest PRIVATE mcp snodec-test-support)
    set_tests_properties(
        McpHeadersTest PROPERTIES LABELS "unit;mcp;http;headers"
    )

    snodec_add_test(McpTaskLimitsTest McpTaskLimitsTest.cpp)
    target_include_directories(McpTaskLimitsTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpTaskLimitsTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpTaskLimitsTest PROPERTIES LABELS "unit;mcp;tasks")

    snodec_add_test(McpClientElicitationTest McpClientElicitationTest.cpp)
    target_include_directories(
        McpClientElicitationTest PRIVATE ${PROJECT_SOURCE_DIR}
    )
    target_link_libraries(
        McpClientElicitationTest PRIVATE snodec::mcp-client snodec-test-support
    )
    set_tests_properties(
        McpClientElicitationTest PROPERTIES LABELS
                                            "unit;mcp;client;elicitation"
    )

    snodec_add_test(McpClientInputsTest McpClientInputsTest.cpp)
    target_include_directories(
        McpClientInputsTest PRIVATE ${PROJECT_SOURCE_DIR}
    )
    target_link_libraries(
        McpClientInputsTest PRIVATE snodec::mcp-client snodec::mcp-server
                                    snodec-test-support
    )
    set_tests_properties(
        McpClientInputsTest PROPERTIES LABELS "unit;mcp;client;sampling;roots"
    )
endif()

if(BUILD_DEVELOPMENT_TESTS)
    snodec_add_test(McpReplyTypeTest McpReplyTypeTest.cpp)
    target_include_directories(McpReplyTypeTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        McpReplyTypeTest PRIVATE snodec::mcp-server snodec-test-support
    )
    set_tests_properties(McpReplyTypeTest PROPERTIES LABELS "unit;mcp;results")
endif()

if(TARGET snodec-dev-tools)
    add_executable(McpSchemaTest McpSchemaTest.cpp)
    target_include_directories(McpSchemaTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_definitions(
        McpSchemaTest PRIVATE MCP_SOURCE_ROOT="${PROJECT_SOURCE_DIR}"
    )
    target_link_libraries(
        McpSchemaTest PRIVATE snodec-dev-tools snodec-test-support
    )
    if(BUILD_PACKAGING_TESTS)
        add_test(NAME McpSchemaTest COMMAND McpSchemaTest)
        set_tests_properties(
            McpSchemaTest PROPERTIES LABELS "unit;mcp;schema" TIMEOUT 10
        )
    endif()
    if(BUILD_DEVELOPMENT_TESTS)
        add_test(NAME McpSchemaFormattingTest COMMAND McpSchemaTest --format)
        set_tests_properties(
            McpSchemaFormattingTest PROPERTIES LABELS "unit;mcp;format" TIMEOUT
                                               10
        )
    endif()
endif()
