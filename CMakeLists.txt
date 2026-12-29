# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
cmake_minimum_required(VERSION 3.13)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Reuses compiled objects from earlier builds when ccache is installed (the board variant builds
# run this file too, so they pick it up as well)
option(SANTROLLER_USE_CCACHE "Compile through ccache when it is installed" ON)
find_program(CCACHE_PROGRAM ccache)
if(SANTROLLER_USE_CCACHE AND CCACHE_PROGRAM)
  set(CMAKE_C_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
  set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
endif()

set(SANTROLLER_BOARD_VARIANTS pico_w_compat pico2_w_compat CACHE STRING "Board variants to build")
option(SANTROLLER_VARIANT_DRIVER "Configure this build tree as a board variant driver" OFF)
option(SANTROLLER_VARIANT_BUILD "Internal flag for single-board variant builds" OFF)
# The debug info only ends up in the elf, so builds that don't keep the elf (CI) can compile faster without it
option(SANTROLLER_DEBUG_INFO "Compile with debug info" ON)
option(ENABLE_WIFI "Enable WiFi support (CYW43 driver)" ON)
set(ENABLE_XBOX_WIRELESS ON CACHE BOOL "Enable Xbox Wireless Adapter support")

set(XBOX_STATIC_FIRMWARE_SIZE_KB 0)
if(ENABLE_XBOX_WIRELESS)
  set(XBOX_STATIC_FIRMWARE_SIZE_KB 96)
endif()
set(CYW43_STATIC_FIRMWARE_SIZE_KB 0)
if(ENABLE_WIFI)
  set(CYW43_STATIC_FIRMWARE_SIZE_KB 232)
endif()
math(EXPR PFB_STATIC_FIRMWARE_SIZE_KB
  "${XBOX_STATIC_FIRMWARE_SIZE_KB} + ${CYW43_STATIC_FIRMWARE_SIZE_KB}")

if(SANTROLLER_VARIANT_DRIVER AND NOT SANTROLLER_VARIANT_BUILD)
  # Resolve the SDK once in the driver tree and share it with all variants.
  set(PICO_SDK_FETCH_FROM_GIT TRUE)
  include(pico_sdk_import.cmake)
  find_package(Git)
  execute_process(
    COMMAND ${GIT_EXECUTABLE} rev-parse --short=8 HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE SANTROLLER_GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  execute_process(
    COMMAND ${GIT_EXECUTABLE} describe --tags --always --abbrev=7
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE SANTROLLER_GIT_REPO_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  execute_process(
    COMMAND ${GIT_EXECUTABLE} describe --always --abbrev=7
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE SANTROLLER_GIT_REPO_BUILD_ID
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  # Counts up with every commit, so the configurator can tell older firmware from newer firmware
  # (a hash can only say they differ). Needs the full history, a shallow clone counts from 1.
  execute_process(
    COMMAND ${GIT_EXECUTABLE} rev-list --count HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE SANTROLLER_GIT_BUILD
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  file(WRITE "${CMAKE_BINARY_DIR}/commit.hash" "${SANTROLLER_GIT_COMMIT}")
  file(WRITE "${CMAKE_BINARY_DIR}/commit.build" "${SANTROLLER_GIT_BUILD}")
  if(ENABLE_XBOX_WIRELESS OR ENABLE_WIFI)
    if(ENABLE_XBOX_WIRELESS)
      include(cmake/DownloadFirmware.cmake)
    endif()
    include(cmake/ConvertFirmware.cmake)
  endif()

  project(santroller_variants NONE)

  # Has to be a number: without one, make starts every compile at once and runs out of memory
  cmake_host_system_information(RESULT SANTROLLER_HOST_CORES QUERY NUMBER_OF_LOGICAL_CORES)
  set(SANTROLLER_BUILD_JOBS ${SANTROLLER_HOST_CORES} CACHE STRING "Compile jobs for each board variant")

  add_custom_target(prepare_board_variants
    COMMAND ${CMAKE_COMMAND} -E rm -f "${CMAKE_BINARY_DIR}/santroller.uf2" "${CMAKE_BINARY_DIR}/santroller_fota.uf2" "${CMAKE_BINARY_DIR}/santroller_fota_image.bin"
  )

  foreach(SANTROLLER_VARIANT IN LISTS SANTROLLER_BOARD_VARIANTS)
    set(SANTROLLER_VARIANT_BINARY_DIR "${CMAKE_BINARY_DIR}/${SANTROLLER_VARIANT}")
    add_custom_target(build_${SANTROLLER_VARIANT} ALL
      COMMAND ${CMAKE_COMMAND}
        -Wno-dev
        -S "${CMAKE_SOURCE_DIR}"
        -B "${SANTROLLER_VARIANT_BINARY_DIR}"
        -G "${CMAKE_GENERATOR}"
        -DPICO_BOARD=${SANTROLLER_VARIANT}
        -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        -DCMAKE_EXPORT_COMPILE_COMMANDS=${CMAKE_EXPORT_COMPILE_COMMANDS}
        -DENABLE_WIFI=${ENABLE_WIFI}
        -DENABLE_XBOX_WIRELESS=${ENABLE_XBOX_WIRELESS}
        -DPICO_SDK_PATH=${PICO_SDK_PATH}
        -DPICO_SDK_FETCH_FROM_GIT=OFF
        -DSANTROLLER_GIT_COMMIT=${SANTROLLER_GIT_COMMIT}
        -DSANTROLLER_GIT_BUILD=${SANTROLLER_GIT_BUILD}
        -DSANTROLLER_GIT_REPO_VERSION=${SANTROLLER_GIT_REPO_VERSION}
        -DSANTROLLER_GIT_REPO_BUILD_ID=${SANTROLLER_GIT_REPO_BUILD_ID}
        -DSANTROLLER_SHARED_GENERATED_DIR=${CMAKE_BINARY_DIR}/generated
        -DSANTROLLER_DEBUG_INFO=${SANTROLLER_DEBUG_INFO}
        -DSANTROLLER_VARIANT_BUILD=ON
      COMMAND ${CMAKE_COMMAND} --build "${SANTROLLER_VARIANT_BINARY_DIR}" --parallel ${SANTROLLER_BUILD_JOBS}
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SANTROLLER_VARIANT_BINARY_DIR}/santroller.uf2" "${CMAKE_BINARY_DIR}/santroller_${SANTROLLER_VARIANT}.uf2"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SANTROLLER_VARIANT_BINARY_DIR}/santroller_fota.uf2" "${CMAKE_BINARY_DIR}/santroller_${SANTROLLER_VARIANT}_fota.uf2"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SANTROLLER_VARIANT_BINARY_DIR}/santroller_fota_image.bin" "${CMAKE_BINARY_DIR}/santroller_${SANTROLLER_VARIANT}.bin"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SANTROLLER_VARIANT_BINARY_DIR}/santroller_layout.json" "${CMAKE_BINARY_DIR}/santroller_${SANTROLLER_VARIANT}_layout.json"
    )
    add_dependencies(build_${SANTROLLER_VARIANT} prepare_board_variants)
    # One after the other, as each already uses every core
    if(SANTROLLER_PREVIOUS_VARIANT)
      add_dependencies(build_${SANTROLLER_VARIANT} build_${SANTROLLER_PREVIOUS_VARIANT})
    endif()
    set(SANTROLLER_PREVIOUS_VARIANT ${SANTROLLER_VARIANT})
  endforeach()

  return()
endif()

set(PICO_EXTRAS_FETCH_FROM_GIT TRUE)
set(PICO_SDK_FETCH_FROM_GIT TRUE)
set(PICO_PIO_USB_PATH ${CMAKE_SOURCE_DIR}/lib/pico_pio_usb)
set(PICO_TINYUSB_PATH ${CMAKE_SOURCE_DIR}/lib/tinyusb)
set(PICO_BTSTACK_PATH ${CMAKE_SOURCE_DIR}/lib/btstack)
set(PICO_BOARD pico_w_compat CACHE STRING "Board type")
list(PREPEND PICO_BOARD_HEADER_DIRS ${CMAKE_SOURCE_DIR}/boards)
set(PICO_BOARD_HEADER_DIRS ${PICO_BOARD_HEADER_DIRS} CACHE STRING "PICO board header directories" FORCE)
set(PFB_WITH_IMAGE_ENCRYPTION OFF)
set(PFB_WITH_SHA256_HASHING ON)
# The config lives in the last 32KB of flash (EEPROM_SIZE_BYTES). Reserving it keeps firmware updates out
# of it. Changing this moves the download slot, which the bootloader has compiled in, so the app reports
# that a UF2 update is needed until the bootloader matches (pfb_bootloader_layout_matches)
set(PFB_RESERVED_FILESYSTEM_SIZE_KB 32)
set(PFB_WITH_BOOTLOADER_LOGS OFF)

if(DEFINED SANTROLLER_SHARED_GENERATED_DIR)
  set(SANTROLLER_GENERATED_DIR "${SANTROLLER_SHARED_GENERATED_DIR}")
else()
  set(SANTROLLER_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
endif()

include(pico_sdk_import.cmake)
include(pico_extras_import.cmake)

project(santroller C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
# set(PFB_REDIRECT_BOOTLOADER_LOGS_TO_UART ON)
add_compile_options(-Wall
  -Wtype-limits
  -Wno-format # int != int32_t as far as the compiler is concerned because gcc has int32_t as long int
  -Wno-unused-function # we have some for the docs that aren't called
  -Werror=return-type
)
if(NOT SANTROLLER_DEBUG_INFO)
  # Comes after the build type's -g, so it wins
  add_compile_options(-g0)
endif()

include(compile_proto.cmake)
compile_proto()

pico_sdk_init()

if(ENABLE_WIFI)
  target_compile_definitions(cyw43_driver INTERFACE
    CYW43_CHIPSET_FIRMWARE_INCLUDE_FILE="cyw43_static_firmware.h")
  target_include_directories(cyw43_driver_headers INTERFACE
    ${SANTROLLER_GENERATED_DIR})
endif()

add_compile_options(-fdata-sections -ffunction-sections)
add_link_options(-Wl,--gc-sections)
# Store identical constants once, even from different files (~3.4KB of flash). Two constants with the same contents
# can then share an address, so don't tell constants apart by address.
add_compile_options(-fmerge-all-constants)
# Use relative paths for __FILE__ (asserts and logs) rather than baking absolute paths into flash.
# Only affects macros, the debug info keeps full paths so debuggers still find the sources.
add_compile_options(
  -fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=
  -fmacro-prefix-map=${CMAKE_BINARY_DIR}/=build/
  -fmacro-prefix-map=${PICO_SDK_PATH}/=pico-sdk/)

include(cmake/Uzlib.cmake)
add_subdirectory(lib)
add_subdirectory(lib/pico_fota_bootloader)
# Drawing on a display isn't time critical, so it's built for size, as RP2040 flash is nearly full
set_source_files_properties(
  ${CMAKE_CURRENT_SOURCE_DIR}/lib/display/libdisplay.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/lib/display/mono_framebuffer.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/devices/display.cpp
  PROPERTIES COMPILE_OPTIONS -Os
)


if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  # Activate some compiler / linker options to aid us with diagnosing stack space issues in Debug builds
  add_compile_options(-fstack-usage -Wstack-usage=500)
  set_source_files_properties(
    ${PICO_SDK_PATH}/lib/mbedtls/library/aes.c
    ${PICO_SDK_PATH}/lib/mbedtls/library/ctr_drbg.c
    PROPERTIES COMPILE_OPTIONS -Wno-stack-usage
  )
  # add_compile_definitions(PICO_DEBUG_MALLOC=1)
endif()

# We want a larger stack of 4kb per core instead of the default 2kb. Core 1's stack is in main RAM
# (see core1_stack in main.cpp), which leaves SCRATCH_X free for core 0's stack to grow into as well
add_compile_definitions(PICO_STACK_SIZE=0x1000 PICO_CORE1_STACK_SIZE=0)
# Fault as soon as a stack overflows, instead of silently corrupting whatever is below it
add_compile_definitions(PICO_USE_STACK_GUARDS=1)
# Heap locking is done by src/malloc_lock.c instead, which also keeps out IRQs (BTstack allocates from one)
add_compile_definitions(PICO_USE_MALLOC_MUTEX=0)

find_package(Git)
if(DEFINED SANTROLLER_GIT_REPO_VERSION)
  set(GIT_REPO_VERSION ${SANTROLLER_GIT_REPO_VERSION})
else()
  execute_process(COMMAND ${GIT_EXECUTABLE} describe --tags --always --abbrev=7
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_REPO_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
if(DEFINED SANTROLLER_GIT_REPO_BUILD_ID)
  set(GIT_REPO_BUILD_ID ${SANTROLLER_GIT_REPO_BUILD_ID})
else()
  execute_process(COMMAND ${GIT_EXECUTABLE} describe --always --abbrev=7
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_REPO_BUILD_ID
    OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
if(DEFINED SANTROLLER_GIT_COMMIT)
  set(GIT_COMMIT ${SANTROLLER_GIT_COMMIT})
else()
  execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --short=8 HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
string(REGEX REPLACE "v([0-9]+\\.[0-9]+\\.[0-9]+).*" "\\1" CMAKE_GIT_REPO_VERSION ${GIT_REPO_VERSION})
string(REGEX REPLACE "^(.......-.*)|(.......)$" "0.0.0" CMAKE_GIT_REPO_VERSION ${CMAKE_GIT_REPO_VERSION}) # fix if all we have is the git SHA
configure_file("include/version.h.in" "include/version.h")
message("GIT_REPO_VERSION is ${GIT_REPO_VERSION}")
message("CMAKE_GIT_REPO_VERSION is ${CMAKE_GIT_REPO_VERSION}")
message("GIT_REPO_BUILD_ID is ${GIT_REPO_BUILD_ID}")
if(DEFINED SANTROLLER_GIT_BUILD)
  set(GIT_BUILD ${SANTROLLER_GIT_BUILD})
else()
  execute_process(COMMAND ${GIT_EXECUTABLE} rev-list --count HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_BUILD
    OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
if(NOT GIT_BUILD MATCHES "^[0-9]+$")
  set(GIT_BUILD 0)
endif()
# Only these need them. On every file they would change every compile command with each commit,
# rebuilding the whole firmware and never reusing anything ccache has.
set_property(SOURCE
  src/emulation/usb/hid_config_device.cpp
  src/devices/secondary_pico.cpp
  lib/secondary_pico/secondary_pico.cpp
  APPEND PROPERTY COMPILE_DEFINITIONS "GIT_HASH=\"${GIT_COMMIT}\"" "GIT_BUILD=${GIT_BUILD}")

set(TARGET santroller)
message(STATUS ${TARGET})
FILE(WRITE ${CMAKE_BINARY_DIR}/commit.hash.in
"${GIT_COMMIT}"
)
add_executable(
  ${TARGET}
  src/main.cpp
  src/bootsel_pairing.cpp
  src/instance.cpp
  src/malloc_lock.c
  src/emulation/usb/usb_descriptors.cpp
  src/emulation/usb/xinput_device.cpp
  src/emulation/usb/xone_device.cpp
  src/emulation/usb/ogxbox_device.cpp
  src/emulation/usb/ps3_device.cpp
  src/emulation/usb/ps4_device.cpp
  src/emulation/usb/ps5_device.cpp
  src/emulation/usb/hid_device.cpp
  src/emulation/usb/hid_keyboard_device.cpp
  src/emulation/usb/hid_tablet_device.cpp
  src/emulation/usb/midi_device.cpp
  src/emulation/usb/mic_device.cpp
  src/emulation/usb/hid_gamepad_device.cpp
  src/emulation/usb/hid_config_device.cpp
  src/emulation/usb/switch_device.cpp
  src/emulation/usb/gh_arcade_device.cpp
  src/emulation/usb/spice2x_device.cpp
  src/emulation/usb/gamecube_adapter_device.cpp
  src/emulation/usb/skylanders_device.cpp
  src/emulation/usb/keyboardmania_device.cpp
  src/emulation/usb/pdloader_device.cpp
  src/devices/usb/host/xone_host.cpp
  src/devices/usb/host/midi_host.cpp
  src/devices/usb/host/mic_host.cpp
  src/devices/mic_stream.cpp
  src/devices/usb/host/ogxbox_host.cpp
  src/devices/usb/host/hid/hid_host.cpp
  src/devices/usb/host/hid/ps3_host.cpp
  src/devices/usb/host/hid/ps4_host.cpp
  src/devices/usb/host/hid/ps5_host.cpp
  src/devices/usb/host/hid/mouse_host.cpp
  src/devices/usb/host/hid/keyboard_host.cpp
  src/devices/usb/host/hid/generic_host.cpp
  src/devices/usb/host/hid/ltek_host.cpp
  src/devices/usb/host/hid/spice2x_host.cpp
  src/devices/usb/host/pdloader_host.cpp
  src/devices/usb/host/hid/raphnet_host.cpp
  src/devices/usb/host/hid/stadia_host.cpp
  src/devices/usb/host/hid/skylanders_host.cpp
  src/protocols/g721.cpp
  src/protocols/toy_portal.cpp
  src/devices/usb/host/hid/xbox_hid_host.cpp
  src/devices/usb/host/hid/santroller_host.cpp
  src/devices/santroller_v1_decode.cpp
  src/emulation/santroller_commands.cpp
  src/devices/usb/host/hid/stepmania_host.cpp
  src/devices/usb/host/hid/streamdeck_host.cpp
  src/devices/usb/host/hid/udraw_host.cpp
  src/devices/usb/host/hid/switch_host.cpp
  src/devices/usb/host/gamecube_adapter_host.cpp
  src/devices/usb/host/switch2_command_host.cpp
  src/devices/usb/host/hid/steam_host.cpp
  src/devices/usb/host/hid/steam_triton_host.cpp
  src/devices/usb/host/xinput_tick_helpers.cpp
  src/devices/usb/host/xinput/xinput_audio_host.cpp
  src/devices/usb/host/xinput/xinput_gamepad_host.cpp
  src/devices/usb/host/xinput/xinput_wireless_gamepad_host.cpp
  src/devices/usb/host/xinput/xinput_wireless_audio_host.cpp
  src/devices/usb/host/xinput/xinput_big_button_host.cpp
  src/devices/usb/host/xinput/xinput_plugin_module_host.cpp
  src/devices/usb/host/xinput/xinput_chatpad_host.cpp
  src/devices/usb/host/chatpad_host.cpp
  src/devices/usb/host/xone_chatpad_host.cpp
  src/devices/usb/host/xinput/xinput_security_host.cpp
  src/emulation/ps2_emulation.cpp
  src/emulation/joybus_emulation.cpp
  src/emulation/snes_emulation.cpp
  src/emulation/standby_lighting.cpp
  src/emulation/wii_emulation.cpp
  src/input/accelerometer.cpp
  src/input/crkd.cpp
  src/input/crkd_drum.cpp
  src/input/infinium_fader.cpp
  src/input/secondary_pico.cpp
  src/input/gh5.cpp
  src/input/gpio.cpp
  src/input/matrix.cpp
  src/input/switch_network.cpp
  src/input/wii.cpp
  src/input/shortcut.cpp
  src/input/usb.cpp
  src/input/ps2.cpp
  src/input/snes.cpp
  src/input/joybus.cpp
  src/input/midi.cpp
  src/input/mpr121.cpp
  src/input/protar_neck.cpp
  src/input/vtechexpander.cpp
  src/input/cycle.cpp
  src/input/toggle.cpp
  src/input/held.cpp
  src/input/shifted.cpp
  src/input/fixed.cpp
  src/input/ads1115.cpp
  src/input/multiplexer.cpp
  src/input/encoder.cpp
  src/input/crazy_guitar_neck.cpp
  src/input/djh_platter.cpp
  src/emulation/keyboard_mouse.cpp
  src/leds/base_led.cpp
  src/leds/led_devices.cpp
  src/leds/led_mapping.cpp
  src/leds/led_mappings.cpp
  src/triggers/activation_trigger_list.cpp
  src/triggers/input_trigger.cpp
  src/triggers/device_type_triggers.cpp
  src/triggers/mode_triggers.cpp
  src/managers/profile_manager.cpp
  src/managers/device_manager.cpp
  src/managers/config_manager.cpp
  src/managers/inactivity_manager.cpp
  src/devices/power_management.cpp
  src/devices/adc_battery.cpp
  src/devices/pins.cpp
  src/profiles/profile.cpp
  src/profiles/socd.cpp
  src/config/device_factory.cpp
  src/config/device_gate.cpp
  src/config/input_factory.cpp
  src/config/input_decoder.cpp
  src/config/input_detector.cpp
  src/config/mapping_factory.cpp
  src/config/trigger_factory.cpp
  src/config/led_factory.cpp
  src/config/instance_factory.cpp
  src/mappings/base_mapping.cpp
  src/mappings/gamepad_mapping.cpp
  src/mappings/red_octane_mappings.cpp
  src/mappings/rock_band_mappings.cpp
  src/mappings/konami_mappings.cpp
  src/mappings/djmax_mappings.cpp
  src/mappings/project_diva_mappings.cpp
  src/mappings/taiko_mappings.cpp
  src/mappings/peripheral_mappings.cpp
  src/mappings/wheel_mapping.cpp
  src/mappings/powergig_mappings.cpp
  src/mappings/rock_revolution_mappings.cpp
  src/devices/bt/ble_rx.cpp
  src/devices/bt/bt_classic_rx.cpp
  src/devices/bt/bluetooth_stack.cpp
  src/devices/bt/btstack_ram_flash_bank.cpp
  src/devices/bt/btstack_aes.c
  src/devices/bt/usb_dongle_transport.cpp
  src/devices/usb/host/bt_dongle_host.cpp
  src/devices/bt/bt_host.cpp
  src/devices/bt/bt_classic_host.cpp
  src/devices/bt/bt_ble_host.cpp
  src/devices/bt/host/ds3_host.cpp
  src/devices/bt/host/ds4_host.cpp
  src/devices/bt/host/ds5_host.cpp
  src/devices/bt/host/switch_host.cpp
  src/devices/bt/host/xbox_host.cpp
  src/devices/bt/host/generic_host.cpp
  src/devices/bt/host/stadia_host.cpp
  src/devices/bt/host/wii_host.cpp
  src/devices/bt/host/ghl_ios_host.cpp
  src/devices/bt/host/skylanders_host.cpp
  src/devices/bt/host/midi_host.cpp
  src/devices/bt/host/santroller_host.cpp
  src/devices/bt/host/steam_host.cpp
  src/devices/bt/host/steam_triton_host.cpp
  src/devices/bt/bt_tlv_storage.cpp
  src/input/bt.cpp
  src/devices/usb.cpp
  src/usb/auth_broker.cpp
  src/usb/auth_source.cpp
  src/usb/local_auth_source.cpp
  src/usb/ps4_auth_arbiter.cpp
  src/devices/usb_hub_output.cpp
  src/usb/pio_hub/usb_port.cpp
  src/usb/pio_hub/usb_frame.cpp
  src/usb/pio_hub/control_pipe.cpp
  src/usb/pio_hub/virtual_usb_device.cpp
  src/usb/pio_hub/pio_usb_hub.cpp
  ${PICO_PIO_USB_PATH}/src/pio_usb_multi_device.c
  src/devices/wii.cpp
  src/devices/ps2.cpp
  src/devices/ps2_emulation.cpp
  src/devices/snes.cpp
  src/devices/snes_emulation.cpp
  src/devices/joybus.cpp
  src/devices/joybus_emulation.cpp
  src/devices/wii_emulation.cpp
  src/devices/crkd.cpp
  src/devices/encoder.cpp
  src/devices/xbox360_rf.cpp
  src/devices/crkd_drum.cpp
  src/devices/infinium_fader.cpp
  src/devices/secondary_pico.cpp
  src/devices/ads1115.cpp
  src/devices/device.cpp
  src/devices/accelerometer.cpp
  src/devices/bhdrum.cpp
  src/devices/wtdrum.cpp
  src/devices/protar_neck.cpp
  src/devices/debug.cpp
  src/devices/matrix.cpp
  src/devices/switch_network.cpp
  src/devices/vtechexpander.cpp
  src/devices/cycle.cpp
  src/devices/toggle.cpp
  src/devices/crazyneck.cpp
  ${CYW43_FIRMWARE_SOURCES}
  src/devices/multiplexer.cpp
  src/devices/midiserial.cpp
  src/devices/djh.cpp
  src/devices/midi.cpp
  src/devices/gh5neck.cpp
  src/devices/max1704x.cpp
  src/devices/xbox_one_auth.cpp
  src/devices/mpr121.cpp
  src/devices/display.cpp
  src/devices/ws2812.cpp
  src/devices/apa102.cpp
  src/devices/dmx.cpp
  src/devices/led.cpp
  src/devices/bluetooth.cpp
  src/devices/stp16cpc.cpp
  src/config/FlashPROM.cpp
  src/config/flash_chip.cpp
  src/radio_firmware.cpp
  src/config/config.cpp
  src/config/config_loader.cpp
  src/config/config_storage.cpp
  src/emulation/bt/bt_gamepad.cpp
  src/emulation/bt/bt_config_service.cpp
  src/emulation/bt/bt_gatt_changes.cpp
  src/emulation/bt/bt_identity.cpp
  src/emulation/bt/bt_config_profile.cpp
  src/emulation/bt/wii_remote_emulation.cpp
  src/emulation/wii_extension_input.cpp
  src/emulation/bt/bt_descriptors.cpp
  ${PROTO_OUTPUT_DIR}/input_enums.pb.c
  ${PROTO_OUTPUT_DIR}/enums.pb.c
  ${PROTO_OUTPUT_DIR}/device.pb.c
  ${PROTO_OUTPUT_DIR}/config.pb.c
  ${PROTO_OUTPUT_DIR}/input.pb.c
  ${PROTO_OUTPUT_DIR}/events.pb.c
  ${PROTO_OUTPUT_DIR}/commands.pb.c
)

# Xbox Wireless Adapter (MT76) Support
if(ENABLE_XBOX_WIRELESS)
    message(STATUS "Xbox Wireless Adapter support enabled")
    
    # Use Pico SDK's mbedTLS with custom config for Xbox Wireless crypto
    set(HAVE_MBEDTLS TRUE)
    message(STATUS "Using Pico SDK's mbedTLS with Xbox Wireless crypto features")
    target_compile_definitions(${TARGET} PRIVATE ENABLE_XBOX_WIRELESS=1)

    if(NOT DEFINED SANTROLLER_SHARED_GENERATED_DIR)
      # Download and package static firmware once for a normal single-board build.
      include(cmake/DownloadFirmware.cmake)
    endif()

    # Add MT76 sources to main executable
    target_sources(${TARGET} PRIVATE
        src/devices/usb/host/xbox/mt76.c
        src/devices/usb/host/xbox/mt76_init.c
        src/devices/usb/host/xbox/wireless.c
        src/devices/usb/host/xbox/gip_crypto.c
        src/devices/usb/host/xbox_wireless_host.cpp
        src/devices/usb/host/xbox_wireless_controller.cpp
    )

    # Add include directories
    target_include_directories(${TARGET} PRIVATE
        include/devices/usb/host/xbox
        ${CMAKE_BINARY_DIR}/generated
        ${SANTROLLER_GENERATED_DIR}
    )

    # Link uzlib for firmware decompression
    target_link_libraries(${TARGET} uzlib)
    
    # Link Pico SDK's mbedTLS libraries
    if(HAVE_MBEDTLS)
        target_compile_definitions(${TARGET} PRIVATE HAVE_MBEDTLS=1)
        target_link_libraries(${TARGET}
            pico_mbedtls
        )
        message(STATUS "mbedTLS libraries linked to ${TARGET}")
    endif()
    
    message(STATUS "Xbox Wireless Adapter integration complete")
endif()

# Radio firmware area (src/radio_firmware.cpp): the generated layout, and uzlib's crc32
target_include_directories(${TARGET} PRIVATE
    ${CMAKE_BINARY_DIR}/generated
    ${SANTROLLER_GENERATED_DIR}
)
target_link_libraries(${TARGET} uzlib)
if(ENABLE_WIFI)
  # Ahead of the SDK's own firmware directory, so cybt_shared_bus.c (compiled as part of this target) gets
  # the generated cyw43_btfw_43439.h and downloads the bluetooth firmware from the radio area
  target_include_directories(${TARGET} BEFORE PRIVATE ${SANTROLLER_GENERATED_DIR}/cyw43_bt)
endif()

if((ENABLE_WIFI OR ENABLE_XBOX_WIRELESS) AND NOT DEFINED SANTROLLER_SHARED_GENERATED_DIR)
  include(cmake/ConvertFirmware.cmake)
endif()

target_include_directories(${TARGET} PUBLIC
  ${SRC}
  include
  ${PROTO_OUTPUT_DIR}
  ${CMAKE_BINARY_DIR}/headers
  ${SANTROLLER_GENERATED_DIR})

# if (CMAKE_BUILD_TYPE EQUAL "DEBUG")
# pico_enable_stdio_uart(${TARGET} 0)
# pico_enable_stdio_usb(${TARGET} 0)
# else()
# pico_enable_stdio_uart(${TARGET} 1)
# pico_enable_stdio_usb(${TARGET} 0)

# endif()
pico_set_program_name(${TARGET} "Santroller")
# BTstack's flash bank would sit inside the config, see btstack_ram_flash_bank.cpp
target_link_options(${TARGET} PRIVATE -Wl,--wrap=pico_flash_bank_instance)
# The USB hub output's packet handler keeps running on core1 while core0 writes flash, so nothing it reaches can
# be in flash. GCC would otherwise turn its copy loops into calls to the SDK's memcpy and memset wrappers, which are.
set_source_files_properties(
  ${PICO_PIO_USB_PATH}/src/pio_usb.c
  ${PICO_PIO_USB_PATH}/src/pio_usb_multi_device.c
  PROPERTIES COMPILE_OPTIONS "-fno-tree-loop-distribute-patterns")
# The tinyusb calls the emulated devices make, sent to the USB hub output's devices while one of its ports is
# current (see usb/pio_hub/usb_port.hpp)
foreach(fn tud_control_xfer tud_control_status usbd_edpt_xfer usbd_edpt_busy usbd_edpt_claim usbd_edpt_release
        usbd_open_edpt_pair usbd_edpt_open usbd_edpt_stall usbd_edpt_stalled usbd_edpt_abort tud_mounted tud_suspended tud_remote_wakeup)
  target_link_options(${TARGET} PRIVATE -Wl,--wrap=${fn})
endforeach()
target_compile_definitions(${TARGET} PRIVATE PFB_RESERVED_FILESYSTEM_SIZE_KB=${PFB_RESERVED_FILESYSTEM_SIZE_KB})
# Isochronous IN on the USB host port, for microphones. The RX buffer fits a 48kHz stereo 16 bit packet,
# and the ring holds ~20 frames of it so a slow main loop doesn't lose audio
target_compile_definitions(${TARGET} PRIVATE PIO_USB_ISO_RING_SIZE=2048 PIO_USB_RX_BUFFER_SIZE=264)
pico_set_program_version(${TARGET} ${GIT_REPO_VERSION})
target_link_libraries(
  ${TARGET}
  pico_stdlib
  pico_rand
  pico_btstack_cyw43
  pico_btstack_classic
  pico_btstack_ble
  pico_cyw43_arch_threadsafe_background
  pico_async_context_poll
  ring_buffer
  CRC32
  protar_neck
  crkd_neck
  crkd_drum
  infinium_fader
  wm_crypto
  peripherals
  quadrature_encoder
  accelerometer
  band_hero_drum
  midi_serial
  crazy_guitar_neck
  dj_hero_turntable
  guitar_hero_5_neck
  gip_common
  xgip_protocol
  vtech_guitar_ioexpander
  pico_audio_i2s
  xsm3
  matrix
  max1704x
  xbox_one_auth
  mpr121
  display
  ads1115
  multiplexer
  picodmx
  psx_controller
  psx_emulation
  secondary_pico
  wii_extensions
  world_tour_drum
  psx_emulation
  wii_extension_emulation
  wii_remote_emulation
  SNESpad
  n64_gamecube_controller
  joybus_emulation
  snes_emulation
  ws2812
  xbox360_rf
  apa102
  stp16cpc
  nanopb
  hidparser
  hardware_i2c
  hardware_spi
  hardware_adc
  hardware_pio
  hardware_gpio
  hardware_pwm
  hardware_flash
  hardware_timer
  hardware_sleep
  pico_unique_id
  pico_bootsel_via_double_reset
  tinyusb_host
  tinyusb_device
  tinyusb_pico_pio_usb
  pico_multicore
  hardware_flash
  pico_fota_bootloader_lib
  tinyusb_device_unmarked)

pfb_compile_with_bootloader(${TARGET})

pico_add_extra_outputs(${TARGET})

# The config tool builds UF2s with a config in them (the seller tool), so it needs to know where the
# firmware reads the config from: the last EEPROM_SIZE_BYTES of flash (FlashPROM.h)
file(STRINGS "${CMAKE_SOURCE_DIR}/include/config/FlashPROM.h" SANTROLLER_CONFIG_SIZE_LINE
  REGEX "^#define EEPROM_SIZE_BYTES[ \t]+")
if(NOT SANTROLLER_CONFIG_SIZE_LINE MATCHES "^#define EEPROM_SIZE_BYTES[ \t]+(0x[0-9A-Fa-f]+|[0-9]+)")
  message(FATAL_ERROR "Couldn't find EEPROM_SIZE_BYTES in FlashPROM.h")
endif()
math(EXPR SANTROLLER_CONFIG_SIZE "${CMAKE_MATCH_1}")
if(NOT DEFINED PICO_FLASH_SIZE_BYTES)
  message(FATAL_ERROR "The board doesn't set PICO_FLASH_SIZE_BYTES")
endif()
math(EXPR SANTROLLER_FLASH_SIZE "${PICO_FLASH_SIZE_BYTES}")
file(WRITE "${CMAKE_BINARY_DIR}/santroller_layout.json"
  "{\"board\":\"${PICO_BOARD}\",\"flashSize\":${SANTROLLER_FLASH_SIZE},\"configSize\":${SANTROLLER_CONFIG_SIZE}}\n")

add_custom_target(build_combined ALL
    DEPENDS pico_fota_bootloader ${TARGET}
)
add_custom_command(
        TARGET build_combined
        POST_BUILD
        COMMAND python ${CMAKE_SOURCE_DIR}/build.py "${GIT_COMMIT}" "${CMAKE_CURRENT_BINARY_DIR}" "${PICO_BOARD}" "${SANTROLLER_GENERATED_DIR}"
)

if(NOT SANTROLLER_VARIANT_BUILD)
  add_custom_target(build_board_variants
    COMMAND ${CMAKE_COMMAND}
      -S "${CMAKE_SOURCE_DIR}"
      -B "${CMAKE_BINARY_DIR}/variants"
      -G "${CMAKE_GENERATOR}"
      -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
      -DCMAKE_EXPORT_COMPILE_COMMANDS=${CMAKE_EXPORT_COMPILE_COMMANDS}
      -DENABLE_WIFI=${ENABLE_WIFI}
      -DENABLE_XBOX_WIRELESS=${ENABLE_XBOX_WIRELESS}
      -DSANTROLLER_VARIANT_DRIVER=ON
    COMMAND ${CMAKE_COMMAND} --build "${CMAKE_BINARY_DIR}/variants" --parallel 1
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/variants/santroller_pico_w.uf2" "${CMAKE_BINARY_DIR}/santroller_pico_w.uf2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/variants/santroller_pico_w_fota.uf2" "${CMAKE_BINARY_DIR}/santroller_pico_w_fota.uf2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/variants/santroller_pico2_w.uf2" "${CMAKE_BINARY_DIR}/santroller_pico2_w.uf2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/variants/santroller_pico2_w_fota.uf2" "${CMAKE_BINARY_DIR}/santroller_pico2_w_fota.uf2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/variants/santroller_pico_w_compat.uf2" "${CMAKE_BINARY_DIR}/santroller_pico_w_compat.uf2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/variants/santroller_pico_w_compat_fota.uf2" "${CMAKE_BINARY_DIR}/santroller_pico_w_compat_fota.uf2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/variants/santroller_pico2_w_compat.uf2" "${CMAKE_BINARY_DIR}/santroller_pico2_w_compat.uf2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/variants/santroller_pico2_w_compat_fota.uf2" "${CMAKE_BINARY_DIR}/santroller_pico2_w_compat_fota.uf2"
  )
endif()