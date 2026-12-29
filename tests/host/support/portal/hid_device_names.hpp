#pragma once
// What the real emulation/usb/hid_device.h gets from the Pico SDK and the real profile.hpp, which the gip area's
// fakes don't have. Included ahead of everything else, see portal.cmake
#include "input/input.hpp"
class Device;
#define NUM_BANK0_GPIOS 48
#define NUM_ADC_CHANNELS 9
