snodec_add_test(Base64Test Base64Test.cpp)
target_include_directories(Base64Test PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(Base64Test PRIVATE snodec-test-support snodec::utils)
set_tests_properties(Base64Test PROPERTIES LABELS "unit;utils;base64" TIMEOUT 5)

snodec_add_test(
    ConfigFormatterCommentMetadataTest ConfigFormatterCommentMetadataTest.cpp
)
target_link_libraries(
    ConfigFormatterCommentMetadataTest PRIVATE snodec-test-support
                                               snodec::utils
)
set_tests_properties(
    ConfigFormatterCommentMetadataTest
    PROPERTIES LABELS "unit;utils;config;format" TIMEOUT 5
)

snodec_add_test(ConfigRequirementStateTest ConfigRequirementStateTest.cpp)
target_link_libraries(
    ConfigRequirementStateTest PRIVATE snodec-test-support snodec::utils
                                       snodec::net
)
set_tests_properties(
    ConfigRequirementStateTest PROPERTIES LABELS "unit;utils;config" TIMEOUT 5
)

snodec_add_test(HexDumpPresentationTest HexDumpPresentationTest.cpp)
target_include_directories(
    HexDumpPresentationTest PRIVATE ${PROJECT_SOURCE_DIR}
)
target_compile_features(HexDumpPresentationTest PRIVATE cxx_std_20)
target_link_libraries(
    HexDumpPresentationTest PRIVATE snodec-test-support snodec::utils
                                    snodec::logger
)
set_tests_properties(
    HexDumpPresentationTest PROPERTIES LABELS "unit;utils;hexdump" TIMEOUT 5
)

add_executable(
    ConfigDirectoryInitializationTest ConfigDirectoryInitializationTest.cpp
)
target_link_libraries(
    ConfigDirectoryInitializationTest PRIVATE snodec-test-support snodec::utils
                                              ${CMAKE_DL_LIBS}
)
target_compile_features(ConfigDirectoryInitializationTest PRIVATE cxx_std_20)
target_link_options(
    ConfigDirectoryInitializationTest PRIVATE -Wl,--export-dynamic
)
foreach(
    scenario
    fresh
    existing
    race-config
    race-state
    race-runtime
    file-config
    file-state
    file-runtime
)
    add_test(NAME ConfigDirectoryInitializationTest-${scenario}
             COMMAND ConfigDirectoryInitializationTest ${scenario}
    )
    set_tests_properties(
        ConfigDirectoryInitializationTest-${scenario}
        PROPERTIES LABELS "unit;utils;config;filesystem" SKIP_RETURN_CODE 77
                   TIMEOUT 5
    )
endforeach()

snodec_add_test(SubCommandForwardingTest SubCommandForwardingTest.cpp)
target_link_libraries(
    SubCommandForwardingTest PRIVATE snodec-test-support snodec::utils
)
set_tests_properties(
    SubCommandForwardingTest PROPERTIES LABELS "unit;utils;config" TIMEOUT 5
)

add_executable(ConfigVersionPolicyTest ConfigVersionPolicyTest.cpp)
target_link_libraries(
    ConfigVersionPolicyTest PRIVATE snodec-test-support snodec::utils
                                    snodec::logger
)
foreach(version IN ITEMS true false)
    add_test(NAME ConfigVersionPolicyTest-${version}
             COMMAND ConfigVersionPolicyTest --version=${version} --config-file
                     /dev/null --log-format=json
    )
    set_tests_properties(
        ConfigVersionPolicyTest-${version}
        PROPERTIES LABELS "unit;utils;config;log" TIMEOUT 5
    )
endforeach()

if(TARGET snodec-dev-http)
    find_program(CONFIG_OUTPUT_PYTHON NAMES python3 REQUIRED)
    add_test(
        NAME ConfigOutputStreamsTest
        COMMAND
            ${CONFIG_OUTPUT_PYTHON} -B
            ${CMAKE_CURRENT_SOURCE_DIR}/config_output_test.py
            $<TARGET_FILE:snodec-dev-http> ${SNode.C_VERSION}
    )
    set_tests_properties(
        ConfigOutputStreamsTest PROPERTIES LABELS "utils;config;cli;component"
                                           TIMEOUT 20
    )
endif()

snodec_add_test(
    AttributeInjectorOwnershipTest AttributeInjectorOwnershipTest.cpp
)
target_include_directories(
    AttributeInjectorOwnershipTest PRIVATE ${PROJECT_SOURCE_DIR}
)
target_link_libraries(
    AttributeInjectorOwnershipTest PRIVATE snodec-test-support snodec::utils
)
set_tests_properties(
    AttributeInjectorOwnershipTest PROPERTIES LABELS "unit;utils;ownership"
                                              TIMEOUT 5
)
