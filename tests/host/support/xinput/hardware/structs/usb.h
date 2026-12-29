#pragma once
#include <stdint.h>
// Every test process() call is in a new frame
struct FakeUsbHw
{
    uint32_t sof_rd = 0;
};
inline FakeUsbHw fake_usb_hw;
#define usb_hw (&fake_usb_hw)
#define USB_SOF_RD_BITS 0x7FF
