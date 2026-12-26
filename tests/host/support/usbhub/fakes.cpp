#include "usbhub_test_support.hpp"
#include <deque>
#include <stdio.h>
#include <string.h>
#include "config/FlashPROM.h"
#include "pico/unique_id.h"
#include "utils.h"

//--------------------------------------------------------------------+
// Clock, core 1, board id, the native device descriptor
//--------------------------------------------------------------------+

static uint32_t s_now = 0;
namespace fake_clock
{
void set(uint32_t ms) { s_now = ms; }
void advance(uint32_t ms)
{
    // A host sends a frame every ms
    s_now += ms;
    fake_mdev::add_frames(ms);
}
void advance_idle(uint32_t ms) { s_now += ms; }
} // namespace fake_clock

uint32_t millis() { return s_now; }

void core1_run(void (*fn)()) { fn(); }

void pico_get_unique_board_id_string(char *id_out, size_t len)
{
    snprintf(id_out, len, "E66118604B1F4A2E");
}

tusb_desc_device_t desc_device_init = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0,
    .bDeviceSubClass = 0,
    .bDeviceProtocol = 0,
    .bMaxPacketSize0 = 64,
    .idVendor = 0x1209,
    .idProduct = 0x2883,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

//--------------------------------------------------------------------+
// The native port's tinyusb. usb_port.cpp's __real_ calls land here, as these
// are the real symbols --wrap leaves under their own names.
//--------------------------------------------------------------------+

namespace fake_native
{
int control_xfer_calls = 0;
int edpt_xfer_calls = 0;
bool mounted = false;
} // namespace fake_native

extern "C"
{
    bool tud_control_xfer(uint8_t, tusb_control_request_t const *, void *, uint16_t)
    {
        fake_native::control_xfer_calls++;
        return true;
    }
    bool tud_control_status(uint8_t, tusb_control_request_t const *) { return true; }
    bool usbd_edpt_xfer(uint8_t, uint8_t, uint8_t *, uint16_t, bool)
    {
        fake_native::edpt_xfer_calls++;
        return true;
    }
    bool usbd_edpt_busy(uint8_t, uint8_t) { return false; }
    bool usbd_edpt_claim(uint8_t, uint8_t) { return true; }
    bool usbd_edpt_release(uint8_t, uint8_t) { return true; }
    bool usbd_open_edpt_pair(uint8_t, uint8_t const *, uint8_t, uint8_t, uint8_t *, uint8_t *) { return true; }
    bool usbd_edpt_open(uint8_t, tusb_desc_endpoint_t const *) { return true; }
    void usbd_edpt_stall(uint8_t, uint8_t) {}
    bool usbd_edpt_stalled(uint8_t, uint8_t) { return false; }
    void usbd_edpt_abort(uint8_t, uint8_t) {}
    bool tud_mounted(void) { return fake_native::mounted; }
    bool tud_suspended(void) { return false; }
    bool tud_remote_wakeup(void) { return false; }
}

//--------------------------------------------------------------------+
// pio_usb_multi_device
//--------------------------------------------------------------------+

namespace
{
struct Endpoint
{
    bool open = false;
    bool stalled = false;
    bool has_transfer = false;
    uint8_t *buffer = nullptr;
    uint16_t len = 0;
    uint16_t size = 64;
};

struct Slot
{
    uint8_t addr = PIO_USB_MDEV_ADDR_NONE;
    uint8_t pending_addr = PIO_USB_MDEV_ADDR_NONE;
    Endpoint ep[16][2];
};

struct State
{
    bool initialized = false;
    Slot slots[PIO_USB_MDEV_SLOT_CNT];
    std::deque<pio_usb_mdev_event_t> events;
    uint32_t frames = 0;
};
State s_mdev;

Endpoint &endpoint(uint8_t slot, uint8_t ep_addr)
{
    return s_mdev.slots[slot].ep[ep_addr & 0x0f][(ep_addr & 0x80) ? 1 : 0];
}

void open_control(uint8_t slot)
{
    endpoint(slot, 0x00) = Endpoint{.open = true};
    endpoint(slot, 0x80) = Endpoint{.open = true};
}

void push(uint8_t type, uint8_t slot, uint8_t ep_addr, uint16_t len, const uint8_t *setup)
{
    pio_usb_mdev_event_t event = {};
    event.type = type;
    event.slot = slot;
    event.ep_addr = ep_addr;
    event.len = len;
    if (setup)
    {
        memcpy(event.setup, setup, 8);
    }
    s_mdev.events.push_back(event);
}
} // namespace

namespace fake_mdev
{
void reset() { s_mdev = State{}; }

void push_setup(uint8_t slot, const tusb_control_request_t &request)
{
    // Like the packet handler, a setup ends the control transfer before it
    for (uint8_t ep : {0x00, 0x80})
    {
        auto &e = endpoint(slot, ep);
        e.has_transfer = false;
        e.stalled = false;
    }
    push(PIO_USB_MDEV_EVENT_SETUP, slot, 0, 8, (const uint8_t *)&request);
}

void push_bus_reset()
{
    for (uint8_t s = 1; s < PIO_USB_MDEV_SLOT_CNT; s++)
    {
        s_mdev.slots[s].addr = PIO_USB_MDEV_ADDR_NONE;
        s_mdev.slots[s].pending_addr = PIO_USB_MDEV_ADDR_NONE;
    }
    s_mdev.slots[0].addr = 0;
    s_mdev.slots[0].pending_addr = PIO_USB_MDEV_ADDR_NONE;
    push(PIO_USB_MDEV_EVENT_BUS_RESET, 0, 0, 0, nullptr);
}

void add_frames(uint32_t frames) { s_mdev.frames += frames; }

int slot_for_address(uint8_t addr)
{
    for (uint8_t s = 0; s < PIO_USB_MDEV_SLOT_CNT; s++)
    {
        if (s_mdev.slots[s].addr == addr)
        {
            return s;
        }
    }
    return -1;
}

bool endpoint_open(uint8_t slot, uint8_t ep_addr) { return endpoint(slot, ep_addr).open; }
bool has_transfer(uint8_t slot, uint8_t ep_addr) { return endpoint(slot, ep_addr).has_transfer; }
bool stalled(uint8_t slot, uint8_t ep_addr) { return endpoint(slot, ep_addr).stalled; }

std::vector<uint8_t> pending_in(uint8_t slot, uint8_t ep_addr)
{
    auto &e = endpoint(slot, ep_addr);
    if (!e.has_transfer || !e.buffer)
    {
        return {};
    }
    return std::vector<uint8_t>(e.buffer, e.buffer + e.len);
}

void complete(uint8_t slot, uint8_t ep_addr, const std::vector<uint8_t> &data)
{
    auto &e = endpoint(slot, ep_addr);
    if (!e.has_transfer)
    {
        return;
    }
    uint16_t len = e.len;
    if (!(ep_addr & 0x80))
    {
        len = std::min<uint16_t>(data.size(), e.len);
        if (len)
        {
            memcpy(e.buffer, data.data(), len);
        }
    }
    e.has_transfer = false;
    auto &s = s_mdev.slots[slot];
    if (ep_addr == 0x80 && s.pending_addr != PIO_USB_MDEV_ADDR_NONE)
    {
        s.addr = s.pending_addr;
        s.pending_addr = PIO_USB_MDEV_ADDR_NONE;
    }
    push(PIO_USB_MDEV_EVENT_XFER_COMPLETE, slot, ep_addr, len, nullptr);
}
} // namespace fake_mdev

extern "C"
{
    bool pio_usb_mdev_init(const pio_usb_configuration_t *)
    {
        s_mdev = State{};
        s_mdev.initialized = true;
        pio_usb_mdev_slot_enable(0, 0);
        return true;
    }
    void pio_usb_mdev_deinit(void) { s_mdev.initialized = false; }
    bool pio_usb_mdev_initialized(void) { return s_mdev.initialized; }
    void pio_usb_mdev_poll(void) {}

    bool pio_usb_mdev_pop_event(pio_usb_mdev_event_t *event)
    {
        if (s_mdev.events.empty())
        {
            return false;
        }
        *event = s_mdev.events.front();
        s_mdev.events.pop_front();
        return true;
    }
    uint32_t pio_usb_mdev_dropped_events(void) { return 0; }
    uint32_t pio_usb_mdev_frame_count(void) { return s_mdev.frames; }

    void pio_usb_mdev_slot_disable(uint8_t slot)
    {
        s_mdev.slots[slot] = Slot{};
    }
    void pio_usb_mdev_slot_enable(uint8_t slot, uint8_t addr)
    {
        s_mdev.slots[slot] = Slot{};
        open_control(slot);
        s_mdev.slots[slot].addr = addr;
    }
    uint8_t pio_usb_mdev_slot_address(uint8_t slot) { return s_mdev.slots[slot].addr; }
    void pio_usb_mdev_set_address(uint8_t slot, uint8_t addr) { s_mdev.slots[slot].pending_addr = addr; }

    bool pio_usb_mdev_endpoint_open(uint8_t slot, uint8_t const *desc_endpoint)
    {
        auto *desc = (const tusb_desc_endpoint_t *)desc_endpoint;
        auto &e = endpoint(slot, desc->bEndpointAddress);
        e = Endpoint{.open = true, .size = tu_edpt_packet_size(desc)};
        return true;
    }
    void pio_usb_mdev_endpoint_close_all(uint8_t slot)
    {
        for (uint8_t num = 1; num < 16; num++)
        {
            s_mdev.slots[slot].ep[num][0] = Endpoint{};
            s_mdev.slots[slot].ep[num][1] = Endpoint{};
        }
    }

    bool pio_usb_mdev_transfer(uint8_t slot, uint8_t ep_addr, uint8_t *buffer, uint16_t len)
    {
        auto &e = endpoint(slot, ep_addr);
        if (!e.open || e.has_transfer)
        {
            return false;
        }
        e.has_transfer = true;
        e.buffer = buffer;
        e.len = len;
        return true;
    }
    bool pio_usb_mdev_busy(uint8_t slot, uint8_t ep_addr) { return endpoint(slot, ep_addr).has_transfer; }
    void pio_usb_mdev_stall(uint8_t slot, uint8_t ep_addr)
    {
        auto &e = endpoint(slot, ep_addr);
        e.has_transfer = false;
        e.stalled = true;
    }
    void pio_usb_mdev_clear_stall(uint8_t slot, uint8_t ep_addr) { endpoint(slot, ep_addr).stalled = false; }
    bool pio_usb_mdev_stalled(uint8_t slot, uint8_t ep_addr) { return endpoint(slot, ep_addr).stalled; }
}

//--------------------------------------------------------------------+
// Console
//--------------------------------------------------------------------+

Console::Result Console::control(uint8_t addr, uint8_t bmRequestType, uint8_t bRequest, uint16_t wValue,
                                 uint16_t wIndex, uint16_t wLength, const std::vector<uint8_t> &out)
{
    Result result;
    int slot = fake_mdev::slot_for_address(addr);
    if (slot < 0)
    {
        return result;
    }
    tusb_control_request_t request = {};
    request.bmRequestType = bmRequestType;
    request.bRequest = bRequest;
    request.wValue = wValue;
    request.wIndex = wIndex;
    request.wLength = wLength;
    fake_mdev::push_setup(slot, request);
    run();

    const bool in = bmRequestType & 0x80;
    auto stalled = [&](uint8_t ep) {
        if (fake_mdev::stalled(slot, ep))
        {
            result.stalled = true;
            return true;
        }
        return false;
    };
    if (wLength && in)
    {
        while (true)
        {
            if (stalled(0x80) || !fake_mdev::has_transfer(slot, 0x80))
            {
                return result;
            }
            auto packet = fake_mdev::pending_in(slot, 0x80);
            fake_mdev::complete(slot, 0x80);
            run();
            result.data.insert(result.data.end(), packet.begin(), packet.end());
            if (packet.size() < 64 || result.data.size() >= wLength)
            {
                break;
            }
        }
        // Status stage: the host's zero length OUT
        if (stalled(0x00) || !fake_mdev::has_transfer(slot, 0x00))
        {
            return result;
        }
        fake_mdev::complete(slot, 0x00);
        run();
    }
    else
    {
        for (size_t sent = 0; wLength && sent < out.size(); sent += 64)
        {
            if (stalled(0x00) || !fake_mdev::has_transfer(slot, 0x00))
            {
                return result;
            }
            std::vector<uint8_t> chunk(out.begin() + sent, out.begin() + std::min(out.size(), sent + 64));
            fake_mdev::complete(slot, 0x00, chunk);
            run();
        }
        // Status stage: the device's zero length IN
        if (stalled(0x80) || !fake_mdev::has_transfer(slot, 0x80) || !fake_mdev::pending_in(slot, 0x80).empty())
        {
            return result;
        }
        fake_mdev::complete(slot, 0x80);
        run();
    }
    result.ok = true;
    return result;
}

std::optional<std::vector<uint8_t>> Console::interrupt_in(uint8_t addr, uint8_t ep_addr)
{
    int slot = fake_mdev::slot_for_address(addr);
    if (slot < 0 || !fake_mdev::has_transfer(slot, ep_addr))
    {
        return std::nullopt;
    }
    auto data = fake_mdev::pending_in(slot, ep_addr);
    fake_mdev::complete(slot, ep_addr);
    run();
    return data;
}

bool Console::interrupt_out(uint8_t addr, uint8_t ep_addr, const std::vector<uint8_t> &data)
{
    int slot = fake_mdev::slot_for_address(addr);
    if (slot < 0 || !fake_mdev::has_transfer(slot, ep_addr))
    {
        return false;
    }
    fake_mdev::complete(slot, ep_addr, data);
    run();
    return true;
}

std::pair<uint16_t, uint16_t> Console::port_status(uint8_t hub_addr, uint8_t port)
{
    auto result = control(hub_addr, 0xA3, 0, 0, port, 4);
    if (!result.ok || result.data.size() != 4)
    {
        return {0xffff, 0xffff};
    }
    return {(uint16_t)(result.data[0] | (result.data[1] << 8)), (uint16_t)(result.data[2] | (result.data[3] << 8))};
}

void Console::enumerate_hub(uint8_t hub_addr)
{
    fake_mdev::push_bus_reset();
    run();
    get_descriptor(0, TUSB_DESC_DEVICE, 0, 64);
    set_address(0, hub_addr);
    get_descriptor(hub_addr, TUSB_DESC_CONFIGURATION, 0, 255);
    set_configuration(hub_addr, 1);
    for (uint8_t port = 1; port <= 4; port++)
    {
        set_port_feature(hub_addr, port, 8); // PORT_POWER
    }
}

bool Console::enumerate_port(uint8_t hub_addr, uint8_t port, uint8_t addr)
{
    clear_port_feature(hub_addr, port, 16); // C_PORT_CONNECTION
    set_port_feature(hub_addr, port, 4);    // PORT_RESET
    fake_clock::advance(20);
    run();
    clear_port_feature(hub_addr, port, 20); // C_PORT_RESET
    if (!get_descriptor(0, TUSB_DESC_DEVICE, 0, 64).ok || !set_address(0, addr))
    {
        return false;
    }
    auto config = get_descriptor(addr, TUSB_DESC_CONFIGURATION, 0, 255);
    return config.ok && set_configuration(addr, 1);
}
