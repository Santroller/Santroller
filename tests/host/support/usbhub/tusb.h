#pragma once
// Fake tusb.h: the hub sources only need the common types and the device stack's declarations. The native
// port's functions are faked in fakes.cpp, the hub port's go through usb_port.cpp's wrappers.
#include "common/tusb_common.h"
#include "class/hid/hid.h"
#include "device/usbd.h"
