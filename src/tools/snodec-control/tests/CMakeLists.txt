cmake_minimum_required(VERSION 3.18)

add_library(
    snodec-control-test-support STATIC EXCLUDE_FROM_ALL TestResult.cpp
                                                        TestResult.h
)
target_include_directories(
    snodec-control-test-support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
)

function(snodec_control_add_test target)
    add_executable(${target} ${target}.cpp)
    target_link_libraries(
        ${target} PRIVATE snodec-control-test-support snodec-control-core
                          snodec-control-ui-logic
    )
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES TIMEOUT 10)
endfunction()

if(BUILD_PACKAGING_TESTS)
    snodec_control_add_test(SnodecControlConfigParserTest)
    snodec_control_add_test(SnodecControlMetadataTest)
    snodec_control_add_test(SnodecControlModelMetadataEnrichmentTest)
    snodec_control_add_test(SnodecControlSniRegressionTest)
    snodec_control_add_test(SnodecControlJsonWriterTest)
    snodec_control_add_test(SnodecControlMaterializerTest)
    snodec_control_add_test(SnodecControlConfigEditorTest)
    snodec_control_add_test(SnodecControlCommandBuilderTest)
    snodec_control_add_test(SnodecControlUiTreeTest)
    snodec_control_add_test(SnodecControlUiTreeMetadataTest)
    snodec_control_add_test(SnodecControlUiStateTest)
    snodec_control_add_test(SnodecControlLineEditorTest)
    snodec_control_add_test(SnodecControlRenderUtilTest)
    snodec_control_add_test(SnodecControlProcessRunnerTest)

    # Only this test needs the actual Ui.h entry point
    # (isUiAvailable()/runInteractiveUi()), to verify whichever of
    # CursesUi.cpp/UiUnavailable.cpp this build picked behaves per its
    # documented contract.
    snodec_control_add_test(SnodecControlUiAvailabilityTest)
    target_link_libraries(
        SnodecControlUiAvailabilityTest PRIVATE snodec-control-ui
    )
endif()

if(BUILD_DEVELOPMENT_TESTS)
    set(test_runner "${CMAKE_CROSSCOMPILING_EMULATOR}")
    if(NOT test_runner AND IS_SYMLINK "/proc/thread-self/exe")
        # With binfmt_misc, CMake itself runs under the QEMU interpreter.
        file(READ_SYMLINK "/proc/thread-self/exe" test_runner)
    endif()

    if(NOT test_runner MATCHES "(^|[/;])qemu-[^/;]+(;|$)")
        snodec_control_add_test(SnodecControlSpawnFailureTest)
    endif()
endif()
