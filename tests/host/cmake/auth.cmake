# Console auth sharing (src/usb/auth_source.cpp, src/usb/ps4_auth_arbiter.cpp): one real controller
# signing the challenges of several emulated PS4 devices
file(GLOB SANTROLLER_AUTH_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/auth/*_test.cpp)
add_executable(auth_tests
  ${SANTROLLER_AUTH_TESTS}
  ${SANTROLLER_ROOT}/src/usb/auth_source.cpp
  ${SANTROLLER_ROOT}/src/usb/ps4_auth_arbiter.cpp
  ${SANTROLLER_ROOT}/lib/CRC32/src/CRC32.cpp
)
target_include_directories(auth_tests PRIVATE ${SANTROLLER_ROOT}/include ${SANTROLLER_ROOT}/lib/CRC32/src)
target_compile_options(auth_tests PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter)
target_link_libraries(auth_tests PRIVATE GTest::gtest_main)
gtest_discover_tests(auth_tests DISCOVERY_MODE PRE_TEST)
