snodec_add_test(Mqtt311PacketValidationTest Mqtt311PacketValidationTest.cpp)
target_include_directories(
    Mqtt311PacketValidationTest PRIVATE ${PROJECT_SOURCE_DIR}
)
target_compile_features(Mqtt311PacketValidationTest PRIVATE cxx_std_20)
target_link_libraries(
    Mqtt311PacketValidationTest PRIVATE snodec-test-support snodec::mqtt
                                        snodec::mqtt-server snodec::mqtt-client
)
set_tests_properties(
    Mqtt311PacketValidationTest
    PROPERTIES LABELS "unit;mqtt;mqtt311;validation" TIMEOUT 10
)

snodec_add_test(MqttLifecycleTest MqttLifecycleTest.cpp)
target_include_directories(MqttLifecycleTest PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_features(MqttLifecycleTest PRIVATE cxx_std_20)
target_link_libraries(
    MqttLifecycleTest PRIVATE snodec-test-support snodec::mqtt-server
                              snodec::logger
)
set_tests_properties(
    MqttLifecycleTest PROPERTIES LABELS "unit;mqtt;protocol;lifecycle;log"
                                 TIMEOUT 10
)

snodec_add_test(MqttOwnershipTest MqttOwnershipTest.cpp)
target_include_directories(MqttOwnershipTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    MqttOwnershipTest PRIVATE snodec-test-support snodec::mqtt-server
                              snodec::logger
)
set_tests_properties(
    MqttOwnershipTest PROPERTIES LABELS "unit;mqtt;ownership;retained" TIMEOUT
                                 5
)

snodec_add_test(MqttConnectionStateTest MqttConnectionStateTest.cpp)
target_include_directories(
    MqttConnectionStateTest PRIVATE ${PROJECT_SOURCE_DIR}
)
target_link_libraries(
    MqttConnectionStateTest PRIVATE snodec-test-support snodec::mqtt-server
                                    snodec::mqtt-client
)
set_tests_properties(
    MqttConnectionStateTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 10
)

snodec_add_test(MqttQos2ReceiverTest MqttQos2ReceiverTest.cpp)
target_include_directories(MqttQos2ReceiverTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    MqttQos2ReceiverTest PRIVATE snodec-test-support snodec::mqtt-server
)
set_tests_properties(
    MqttQos2ReceiverTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 10
)

snodec_add_test(MqttSessionTakeoverTest MqttSessionTakeoverTest.cpp)
target_include_directories(
    MqttSessionTakeoverTest PRIVATE ${PROJECT_SOURCE_DIR}
)
target_link_libraries(
    MqttSessionTakeoverTest PRIVATE snodec-test-support snodec::mqtt-server
)
set_tests_properties(
    MqttSessionTakeoverTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 10
)

snodec_add_test(MqttSessionResumeTest MqttSessionResumeTest.cpp)
target_include_directories(MqttSessionResumeTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    MqttSessionResumeTest PRIVATE snodec-test-support snodec::mqtt-server
)
set_tests_properties(
    MqttSessionResumeTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 10
)

snodec_add_test(MqttResendOrderTest MqttResendOrderTest.cpp)
target_include_directories(MqttResendOrderTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    MqttResendOrderTest PRIVATE snodec-test-support snodec::mqtt-server
)
set_tests_properties(
    MqttResendOrderTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 10
)

snodec_add_test(MqttTopicMatchingTest MqttTopicMatchingTest.cpp)
target_include_directories(MqttTopicMatchingTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    MqttTopicMatchingTest PRIVATE snodec-test-support snodec::mqtt-server
)
set_tests_properties(
    MqttTopicMatchingTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 10
)

snodec_add_test(MqttPublishLengthTest MqttPublishLengthTest.cpp)
target_include_directories(MqttPublishLengthTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    MqttPublishLengthTest PRIVATE snodec-test-support snodec::mqtt-server
                                  snodec::mqtt-client
)
set_tests_properties(
    MqttPublishLengthTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 10
)

snodec_add_test(MqttSubmissionTest MqttSubmissionTest.cpp)
target_include_directories(MqttSubmissionTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    MqttSubmissionTest PRIVATE snodec-test-support snodec::mqtt-server
                               snodec::mqtt-client
)
set_tests_properties(
    MqttSubmissionTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 30
)

# Common packets must link without either protocol role.
snodec_add_test(MqttCommonPacketsTest MqttCommonPacketsTest.cpp)
target_include_directories(MqttCommonPacketsTest PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(
    MqttCommonPacketsTest PRIVATE snodec-test-support snodec::mqtt
)
set_tests_properties(
    MqttCommonPacketsTest PROPERTIES LABELS "unit;mqtt" TIMEOUT 10
)
