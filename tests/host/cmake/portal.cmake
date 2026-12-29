# The emulated Skylanders HID portal (src/emulation/usb/skylanders_device.cpp), built on the real HIDDevice
# declaration with its USB transfers faked in the test, so a test can play the console and the portal.
add_executable(portal_tests
  ${CMAKE_CURRENT_SOURCE_DIR}/portal/skylanders_device_test.cpp
  ${SANTROLLER_ROOT}/src/emulation/usb/skylanders_device.cpp
  ${SANTROLLER_ROOT}/src/protocols/g721.cpp
  ${SANTROLLER_ROOT}/src/protocols/toy_portal.cpp
)
# The gip area's fakes come first so they shadow the firmware's own headers
target_include_directories(portal_tests BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support/gip)
target_include_directories(portal_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/support
  ${CMAKE_CURRENT_SOURCE_DIR}/support/descriptors
  ${SANTROLLER_ROOT}/lib/xgip_protocol
)
target_compile_options(portal_tests PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/support/portal/hid_device_names.hpp -Wall -Wextra -fno-sanitize=vptr -Wno-volatile -Wno-missing-field-initializers -Wno-unused-parameter)
target_link_libraries(portal_tests PRIVATE santroller_headers GTest::gtest_main)
gtest_discover_tests(portal_tests DISCOVERY_MODE PRE_TEST)
