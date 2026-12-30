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

add_executable(
    ShutdownReceiverNotificationTest ShutdownReceiverNotificationTest.cpp
)
target_link_libraries(
    ShutdownReceiverNotificationTest PRIVATE snodec-test-support snodec::core
)
target_compile_features(ShutdownReceiverNotificationTest PRIVATE cxx_std_20)

add_executable(TlsWriterReadinessTest TlsWriterReadinessTest.cpp)
target_include_directories(TlsWriterReadinessTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    TlsWriterReadinessTest PRIVATE snodec-test-support
                                   snodec::net-in-stream-tls ${CMAKE_DL_LIBS}
)

set(shutdown_cases)
if(BUILD_PACKAGING_TESTS)
    list(APPEND shutdown_cases requested signal)
endif()
if(BUILD_DEVELOPMENT_TESTS)
    list(APPEND shutdown_cases signal-wait)
endif()
foreach(scenario IN LISTS shutdown_cases)
    add_test(NAME ShutdownReceiverNotification_${scenario}
             COMMAND ShutdownReceiverNotificationTest ${scenario}
    )
    set_tests_properties(
        ShutdownReceiverNotification_${scenario}
        PROPERTIES LABELS "component;core;lifecycle;shutdown" SKIP_RETURN_CODE
                   77 TIMEOUT 5
    )
endforeach()

if(BUILD_PACKAGING_TESTS)
    snodec_add_test(SingleshotTimerTest SingleshotTimerTest.cpp)
    snodec_add_test(TimerEqualDeadlineTest TimerEqualDeadlineTest.cpp)
    target_link_libraries(
        TimerEqualDeadlineTest PRIVATE snodec-test-support snodec::core
    )
    target_compile_features(TimerEqualDeadlineTest PRIVATE cxx_std_20)
    set_tests_properties(
        TimerEqualDeadlineTest PROPERTIES LABELS "component;core;timer"
                                          SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    snodec_add_test(IntervalTimerStopableTest IntervalTimerStopableTest.cpp)
    snodec_add_test(SNodeCStopFromCallbackTest SNodeCStopFromCallbackTest.cpp)
    snodec_add_test(SNodeCReconfigureTest SNodeCReconfigureTest.cpp)
    target_link_libraries(
        SNodeCReconfigureTest PRIVATE snodec-test-support
                                      snodec::http-server-express snodec::net
    )
    set_tests_properties(
        SNodeCReconfigureTest
        PROPERTIES LABELS "component;core;config;lifecycle" SKIP_RETURN_CODE 77
                   TIMEOUT 5
    )
    snodec_add_test(TimerCancelBeforeFireTest TimerCancelBeforeFireTest.cpp)
    snodec_add_test(
        IntervalTimerCancelFromCallbackTest
        IntervalTimerCancelFromCallbackTest.cpp
    )
    snodec_add_test(PipeBoundedQueueTest PipeBoundedQueueTest.cpp)
    snodec_add_test(PipeOwnershipTest PipeOwnershipTest.cpp)
    snodec_add_test(PipeImmediateCloseTest PipeImmediateCloseTest.cpp)
    snodec_add_test(PipeSinkFairnessTest PipeSinkFairnessTest.cpp)
    snodec_add_test(FileReaderTest FileReaderTest.cpp)

    target_link_libraries(
        SingleshotTimerTest PRIVATE snodec-test-support snodec::core
    )
    target_link_libraries(
        IntervalTimerStopableTest PRIVATE snodec-test-support snodec::core
    )
    target_link_libraries(
        SNodeCStopFromCallbackTest PRIVATE snodec-test-support snodec::core
    )
    target_link_libraries(
        TimerCancelBeforeFireTest PRIVATE snodec-test-support snodec::core
    )
    target_link_libraries(
        IntervalTimerCancelFromCallbackTest PRIVATE snodec-test-support
                                                    snodec::core
    )
    target_link_libraries(
        PipeBoundedQueueTest PRIVATE snodec-test-support snodec::core
    )
    target_link_libraries(
        PipeOwnershipTest PRIVATE snodec-test-support snodec::core
    )
    target_link_libraries(
        PipeImmediateCloseTest PRIVATE snodec-test-support snodec::core
    )
    target_link_libraries(
        PipeSinkFairnessTest PRIVATE snodec-test-support snodec::core
    )
    target_link_libraries(
        FileReaderTest PRIVATE snodec-test-support snodec::core
    )

    target_compile_features(SingleshotTimerTest PRIVATE cxx_std_20)
    target_compile_features(IntervalTimerStopableTest PRIVATE cxx_std_20)
    target_compile_features(SNodeCStopFromCallbackTest PRIVATE cxx_std_20)
    target_compile_features(TimerCancelBeforeFireTest PRIVATE cxx_std_20)
    target_compile_features(
        IntervalTimerCancelFromCallbackTest PRIVATE cxx_std_20
    )
    target_compile_features(PipeBoundedQueueTest PRIVATE cxx_std_20)
    target_compile_features(PipeOwnershipTest PRIVATE cxx_std_20)
    target_compile_features(PipeImmediateCloseTest PRIVATE cxx_std_20)
    target_compile_features(PipeSinkFairnessTest PRIVATE cxx_std_20)
    target_compile_features(FileReaderTest PRIVATE cxx_std_20)

    set_tests_properties(
        SingleshotTimerTest PROPERTIES LABELS "component;core;timer"
                                       SKIP_RETURN_CODE 77
    )
    set_tests_properties(
        IntervalTimerStopableTest PROPERTIES LABELS "component;core;timer"
                                             SKIP_RETURN_CODE 77
    )
    set_tests_properties(
        SNodeCStopFromCallbackTest PROPERTIES LABELS "component;core;lifecycle"
                                              SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    set_tests_properties(
        TimerCancelBeforeFireTest PROPERTIES LABELS "component;core;timer"
                                             SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    set_tests_properties(
        IntervalTimerCancelFromCallbackTest
        PROPERTIES LABELS "component;core;timer" SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    set_tests_properties(
        PipeBoundedQueueTest PROPERTIES LABELS "component;core;pipe"
                                        SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    set_tests_properties(
        PipeOwnershipTest PROPERTIES LABELS "component;core;pipe"
                                     SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    set_tests_properties(
        PipeImmediateCloseTest PROPERTIES LABELS "component;core;pipe"
                                          SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    set_tests_properties(
        PipeSinkFairnessTest PROPERTIES LABELS "component;core;pipe"
                                        SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    set_tests_properties(
        FileReaderTest PROPERTIES LABELS "component;core;file;streaming"
                                  SKIP_RETURN_CODE 77 TIMEOUT 5
    )

    snodec_add_test(
        DescriptorRegistrationFailureTest DescriptorRegistrationFailureTest.cpp
    )

    target_link_libraries(
        DescriptorRegistrationFailureTest PRIVATE snodec-test-support
                                                  snodec::core
    )

    target_compile_features(
        DescriptorRegistrationFailureTest PRIVATE cxx_std_20
    )

    set_tests_properties(
        DescriptorRegistrationFailureTest
        PROPERTIES LABELS "component;core;descriptor" SKIP_RETURN_CODE 77
                   TIMEOUT 5
    )

    snodec_add_test(PipeCascadingCloseTest PipeCascadingCloseTest.cpp)
    target_link_libraries(
        PipeCascadingCloseTest PRIVATE snodec-test-support snodec::core
    )
    target_compile_features(PipeCascadingCloseTest PRIVATE cxx_std_20)
    add_test(NAME PipeCascadingCloseReverseTest COMMAND PipeCascadingCloseTest)
    set_tests_properties(
        PipeCascadingCloseTest PipeCascadingCloseReverseTest
        PROPERTIES LABELS "component;core;pipe;lifecycle" SKIP_RETURN_CODE 77
                   TIMEOUT 5
    )
    set_tests_properties(
        PipeCascadingCloseReverseTest PROPERTIES ENVIRONMENT
                                                 "SNODEC_CLOSE_SECOND_FIRST=1"
    )

    foreach(backend IN ITEMS epoll poll select)
        if(TARGET core-mux-${backend})
            add_executable(
                SharedDescriptorReadiness-${backend}
                SharedDescriptorReadinessTest.cpp
            )
            target_compile_definitions(
                SharedDescriptorReadiness-${backend}
                PRIVATE
                    EXPECTED_MUX_HEADER="core/multiplexer/${backend}/EventMultiplexer.h"
                    EXPECTED_MUX_TYPE=core::multiplexer::${backend}::EventMultiplexer
            )
            target_link_libraries(
                SharedDescriptorReadiness-${backend}
                PRIVATE core-mux-${backend} snodec-test-support snodec::core
            )
            target_link_options(
                SharedDescriptorReadiness-${backend} PRIVATE
                -Wl,--export-dynamic
            )
            add_test(NAME SharedDescriptorReadiness-${backend}
                     COMMAND SharedDescriptorReadiness-${backend}
            )
            set_tests_properties(
                SharedDescriptorReadiness-${backend}
                PROPERTIES TIMEOUT 5 LABELS "component;core;descriptor"
            )
        endif()
    endforeach()

    add_executable(TlsExDataTest TlsExDataTest.cpp)
    target_include_directories(TlsExDataTest PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
        TlsExDataTest PRIVATE snodec-test-support snodec::net-in-stream-tls
    )
    foreach(scenario IN ITEMS foreign-slot missing-name missing-config)
        add_test(NAME TlsExData-${scenario} COMMAND TlsExDataTest ${scenario})
        set_tests_properties(
            TlsExData-${scenario} PROPERTIES TIMEOUT 10 LABELS
                                             "component;core;tls"
        )
    endforeach()
    foreach(scenario IN ITEMS want-read client-hello)
        add_test(NAME TlsWriterReadiness-${scenario}
                 COMMAND TlsWriterReadinessTest ${scenario}
        )
        set_tests_properties(
            TlsWriterReadiness-${scenario}
            PROPERTIES TIMEOUT 15 LABELS "component;core;stream;tls"
        )
    endforeach()

    add_executable(TlsReaderLifecycleTest TlsReaderLifecycleTest.cpp)
    target_include_directories(
        TlsReaderLifecycleTest PRIVATE ${PROJECT_SOURCE_DIR}
    )
    target_link_libraries(
        TlsReaderLifecycleTest
        PRIVATE snodec-test-support snodec::net-in-stream-tls ${CMAKE_DL_LIBS}
    )
    foreach(scenario IN ITEMS fatal-read peer-close-notify shutdown-during-read
                              read-wants-write blocked-retry blocked-close
    )
        add_test(NAME TlsReaderLifecycle-${scenario}
                 COMMAND TlsReaderLifecycleTest ${scenario}
        )
        set_tests_properties(
            TlsReaderLifecycle-${scenario}
            PROPERTIES TIMEOUT 15 LABELS "component;core;stream;tls"
        )
    endforeach()
endif()

if(BUILD_DEVELOPMENT_TESTS)
    snodec_add_test(PipeTimeoutTest PipeTimeoutTest.cpp)
    target_link_libraries(
        PipeTimeoutTest PRIVATE snodec-test-support snodec::core
    )
    target_compile_features(PipeTimeoutTest PRIVATE cxx_std_20)
    set_tests_properties(
        PipeTimeoutTest PROPERTIES LABELS "component;core;pipe"
                                   SKIP_RETURN_CODE 77 TIMEOUT 5
    )
    add_executable(TimerSignalShutdownTest TimerSignalShutdownTest.cpp)
    target_link_libraries(
        TimerSignalShutdownTest PRIVATE snodec-test-support snodec::core
    )
    target_compile_features(TimerSignalShutdownTest PRIVATE cxx_std_20)
    foreach(signal IN ITEMS 1 2 14 15)
        foreach(mask IN ITEMS blocked unblocked)
            add_test(NAME TimerSignalShutdown_${signal}_${mask}
                     COMMAND TimerSignalShutdownTest ${signal} ${mask}
            )
            set_tests_properties(
                TimerSignalShutdown_${signal}_${mask}
                PROPERTIES LABELS "component;core;timer;lifecycle;shutdown"
                           SKIP_RETURN_CODE 77 TIMEOUT 5
            )
        endforeach()
    endforeach()

    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(
        NAME TlsRenegotiation-hello-request
        COMMAND
            ${Python3_EXECUTABLE} -B
            ${CMAKE_CURRENT_SOURCE_DIR}/tls_hello_request_test.py
            $<TARGET_FILE:TlsWriterReadinessTest>
    )
    set_tests_properties(
        TlsRenegotiation-hello-request
        PROPERTIES TIMEOUT 20 SKIP_RETURN_CODE 77 LABELS
                   "component;core;stream;tls"
    )
    add_executable(EventLoopStallWarningTest EventLoopStallWarningTest.cpp)
    target_link_libraries(
        EventLoopStallWarningTest PRIVATE snodec-test-support snodec::core
    )
    foreach(scenario IN ITEMS execute timeouts release idle)
        add_test(NAME EventLoopStallWarning-${scenario}
                 COMMAND EventLoopStallWarningTest ${scenario}
        )
        set_tests_properties(
            EventLoopStallWarning-${scenario}
            PROPERTIES LABELS "component;core;event-loop" TIMEOUT 10
        )
    endforeach()
endif()
