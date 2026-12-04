#pragma once
// A fake pio_usb_multi_device (what the hub drives) that keeps the transfers the hub and its devices
// start, and a Console that plays the host on the other end of it.
#include <optional>
#include <stdint.h>
#include <vector>
#include "tusb.h"
#include "pio_usb_multi_device.h"
#include "usb/pio_hub/pio_usb_hub.hpp"

namespace fake_clock
{
void set(uint32_t ms);
// Time going by with the host sending its frames
void advance(uint32_t ms);
// Time going by on a bus the host has stopped sending frames on
void advance_idle(uint32_t ms);
} // namespace fake_clock

namespace fake_mdev
{
// Back to before pio_usb_mdev_init
void reset();
void push_setup(uint8_t slot, const tusb_control_request_t &request);
void push_bus_reset();
void add_frames(uint32_t frames);
// The slot on an address, -1 if none is: what the packet handler matches a token against
int slot_for_address(uint8_t addr);
bool endpoint_open(uint8_t slot, uint8_t ep_addr);
bool has_transfer(uint8_t slot, uint8_t ep_addr);
bool stalled(uint8_t slot, uint8_t ep_addr);
// What an IN transfer has to send
std::vector<uint8_t> pending_in(uint8_t slot, uint8_t ep_addr);
// The host took an IN transfer, or sent an OUT one (data), so it completes. Moves a slot to the address
// it was waiting on once a control IN completes, like the packet handler.
void complete(uint8_t slot, uint8_t ep_addr, const std::vector<uint8_t> &data = {});
} // namespace fake_mdev

// The tinyusb calls that went to the native port rather than a hub port
namespace fake_native
{
extern int control_xfer_calls;
extern int edpt_xfer_calls;
extern bool mounted;
} // namespace fake_native

// Plays the host: enumerates the hub and the devices behind it through the fake
class Console
{
public:
    struct Result
    {
        bool ok = false;
        bool stalled = false;
        std::vector<uint8_t> data;
    };

    void run() { PioUsbHub::instance().task(); }

    Result control(uint8_t addr, uint8_t bmRequestType, uint8_t bRequest, uint16_t wValue, uint16_t wIndex,
                   uint16_t wLength, const std::vector<uint8_t> &out = {});
    // Reads an interrupt IN endpoint, nothing if the device has nothing for it (a NAK)
    std::optional<std::vector<uint8_t>> interrupt_in(uint8_t addr, uint8_t ep_addr);
    bool interrupt_out(uint8_t addr, uint8_t ep_addr, const std::vector<uint8_t> &data);

    // Standard requests
    Result get_descriptor(uint8_t addr, uint8_t type, uint8_t index, uint16_t len, uint16_t langid = 0)
    {
        return control(addr, 0x80, TUSB_REQ_GET_DESCRIPTOR, (type << 8) | index, langid, len);
    }
    bool set_address(uint8_t addr, uint8_t new_addr)
    {
        return control(addr, 0x00, TUSB_REQ_SET_ADDRESS, new_addr, 0, 0).ok;
    }
    bool set_configuration(uint8_t addr, uint8_t cfg)
    {
        return control(addr, 0x00, TUSB_REQ_SET_CONFIGURATION, cfg, 0, 0).ok;
    }

    // Hub class requests
    bool set_port_feature(uint8_t hub_addr, uint8_t port, uint16_t feature)
    {
        return control(hub_addr, 0x23, 3, feature, port, 0).ok;
    }
    bool clear_port_feature(uint8_t hub_addr, uint8_t port, uint16_t feature)
    {
        return control(hub_addr, 0x23, 1, feature, port, 0).ok;
    }
    // wPortStatus and wPortChange
    std::pair<uint16_t, uint16_t> port_status(uint8_t hub_addr, uint8_t port);

    // Resets the bus and enumerates the hub at hub_addr, with every port powered
    void enumerate_hub(uint8_t hub_addr);
    // Resets a port and enumerates what's on it at addr, true if it got configured
    bool enumerate_port(uint8_t hub_addr, uint8_t port, uint8_t addr);
};
