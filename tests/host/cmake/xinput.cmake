# The emulated Xbox 360 device (src/emulation/usb/xinput_device.cpp) as a Skylanders portal, against the fakes in
# support/xinput, with its USB transfers faked in the test.
add_executable(xinput_tests
  ${CMAKE_CURRENT_SOURCE_DIR}/xinput/xinput_portal_test.cpp
  ${SANTROLLER_ROOT}/src/emulation/usb/xinput_device.cpp
  ${SANTROLLER_ROOT}/src/protocols/g721.cpp
  ${SANTROLLER_ROOT}/src/protocols/toy_portal.cpp
)
# support/gip has the fake clock and tinyusb headers. support/xinput comes first, so its own fakes win
target_include_directories(xinput_tests BEFORE PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/support/xinput
  ${CMAKE_CURRENT_SOURCE_DIR}/support/gip
)
target_include_directories(xinput_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/support
  ${SANTROLLER_ROOT}/lib/xsm3
)
target_compile_options(xinput_tests PRIVATE "SHELL:-include cassert -include optional" -Wall -Wextra -fno-sanitize=vptr -Wno-volatile -Wno-missing-field-initializers -Wno-unused-parameter -Wno-pedantic -Wno-format)
target_link_libraries(xinput_tests PRIVATE santroller_headers GTest::gtest_main)
gtest_discover_tests(xinput_tests DISCOVERY_MODE PRE_TEST)
