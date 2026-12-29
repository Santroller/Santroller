# Bluetooth LE hosts that talk to BTstack themselves, with it and their base class faked in support/ble
add_executable(ble_tests
  ${CMAKE_CURRENT_SOURCE_DIR}/ble/skylanders_ble_test.cpp
  ${SANTROLLER_ROOT}/src/devices/bt/host/skylanders_host.cpp
  ${SANTROLLER_ROOT}/src/protocols/g721.cpp
  ${SANTROLLER_ROOT}/src/protocols/toy_portal.cpp
)
# The fakes come first so they shadow the firmware's own headers
target_include_directories(ble_tests BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support/ble)
target_include_directories(ble_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support)
target_compile_options(ble_tests PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter)
target_link_libraries(ble_tests PRIVATE santroller_headers GTest::gtest_main)
gtest_discover_tests(ble_tests DISCOVERY_MODE PRE_TEST)
