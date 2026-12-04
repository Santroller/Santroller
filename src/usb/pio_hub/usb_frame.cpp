#include "usb/pio_hub/usb_port.hpp"
#include "hardware/structs/usb.h"
#include "pio_usb_multi_device.h"

uint16_t usb_port::frame_number()
{
    if (current() == NATIVE)
    {
        return usb_hw->sof_rd & USB_SOF_RD_BITS;
    }
    return pio_usb_mdev_frame_count() & USB_SOF_RD_BITS;
}
