#pragma once
// Fake emulated device base: just what the hub and its virtual devices call. A test device implements it,
// and calls tinyusb the way the real devices do, so its calls go through usb_port.cpp's wrappers.
#include <stddef.h>
#include <stdint.h>
#include <memory>
#include <vector>
#include "tusb.h"
#include "device/usbd_pvt.h"

class Profile;

class UsbDevice
{
public:
    virtual ~UsbDevice() {}
    struct AllocationState
    {
        uint8_t epin;
        uint8_t epout;
        uint8_t strid;
    };
    uint8_t interface_id = 0;
    // a hub port's product string is its first profile's name
    std::vector<std::shared_ptr<Profile>> profiles;
    virtual uint8_t interface_count() const { return 1; }
    virtual size_t config_descriptor(uint8_t *desc, size_t remaining) = 0;
    virtual size_t device_name(uint8_t idx, char *desc) = 0;
    virtual void device_descriptor(tusb_desc_device_t *desc) = 0;
    virtual bool interrupt_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) = 0;
    virtual bool control_transfer(uint8_t stage, tusb_control_request_t const *request) = 0;
    virtual uint16_t open(tusb_desc_interface_t const *itf_desc, uint16_t max_len) = 0;
};
