# The PIO-USB hub output (src/usb/pio_hub): the hub a console enumerates, the emulated devices behind its
# ports, and the wrapped tinyusb calls that send those devices' traffic to their own port. Built against a
# fake pio_usb_multi_device in support/usbhub, which a test drives as the console would.
file(GLOB SANTROLLER_USBHUB_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/usbhub/*_test.cpp)
add_executable(usbhub_tests
  ${SANTROLLER_USBHUB_TESTS}
  ${SANTROLLER_ROOT}/src/usb/pio_hub/usb_port.cpp
  ${SANTROLLER_ROOT}/src/usb/pio_hub/control_pipe.cpp
  ${SANTROLLER_ROOT}/src/usb/pio_hub/virtual_usb_device.cpp
  ${SANTROLLER_ROOT}/src/usb/pio_hub/pio_usb_hub.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/support/usbhub/fakes.cpp
)
# The fakes come first so they shadow the firmware's own headers
target_include_directories(usbhub_tests BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support/usbhub)
target_include_directories(usbhub_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/support
  ${SANTROLLER_ROOT}/lib/pico_pio_usb/src
)
target_compile_options(usbhub_tests PRIVATE -Wall -Wextra -Wno-volatile -Wno-missing-field-initializers -Wno-unused-parameter)
# The same wrapping as the firmware (see CMakeLists.txt), so the test device's tinyusb calls take the same route
foreach(fn tud_control_xfer tud_control_status usbd_edpt_xfer usbd_edpt_busy usbd_edpt_claim usbd_edpt_release
        usbd_open_edpt_pair usbd_edpt_open usbd_edpt_stall usbd_edpt_stalled usbd_edpt_abort tud_mounted tud_suspended tud_remote_wakeup)
  target_link_options(usbhub_tests PRIVATE -Wl,--wrap=${fn})
endforeach()
target_link_libraries(usbhub_tests PRIVATE santroller_headers GTest::gtest_main)
gtest_discover_tests(usbhub_tests DISCOVERY_MODE PRE_TEST)
