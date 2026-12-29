// Link-time fakes for what the GIP sources call outside lib/xgip_protocol and lib/gip_common:
// the TinyUSB device / host endpoint calls, the USB host interface bookkeeping and the
// UsbDevice statics. Everything a fake does is recorded in gip_fake (gip_fakes.hpp).
#include "gip_fakes.hpp"
#include "devices/usb.hpp"
#include "emulation/usb/device.hpp"
#include "usb/auth_broker.h"
#include "managers/config_manager.hpp"
#include "pico/time.h"
#include "usb/pio_hub/usb_port.hpp"
#include <algorithm>

std::array<std::shared_ptr<UsbHostDevice>, 127> host_devices;

void gip_fake::reset()
{
    device_mounted = true;
    device_suspended = false;
    device_in_busy = false;
    device_in_busy_after_transfer = false;
    device_in.clear();
    device_out_arms = 0;
    device_iso_out = nullptr;
    device_iso.clear();
    host_vid = host_pid = 0;
    host_interface_set.clear();
    host_opened_size = 0;
    host_out.clear();
    host_out_fail = false;
    host_in_buffer = nullptr;
    host_in_size = 0;
    host_in_arms = 0;
    enumerating.clear();
    assignable.clear();
    delayed_init_calls = 0;
    hotplug_events.clear();
    host_started_at = 0;
    for (auto &dev : host_devices)
    {
        if (dev)
        {
            dev->disconnect();
            dev.reset();
        }
    }
    auth_broker.unregister_handler(ModeXboxOne);
    auth_broker.unregister_response_handler(ModeXboxOne);
    auth_broker.set_auth_completed(ModeXboxOne, false);
    ConfigManager::instance().set_current_mode(ModeHid);
    ConfigManager::instance().request_mode(ModeHid);
    ConfigManager::instance().clear_reinit();
    ConfigManager::instance().finish_reinit(0);
    gip_fake_time::now_us = 0;
}

// --- USB host interface bookkeeping (src/devices/usb/host/host.cpp) ---

bool UsbHostInterface::send_intr_xfer(uint8_t endpoint, const void *buffer, uint8_t len)
{
    if (gip_fake::host_out_fail)
        return false;
    const uint8_t *bytes = (const uint8_t *)buffer;
    gip_fake::host_out.push_back({endpoint, std::vector<uint8_t>(bytes, bytes + len)});
    return true;
}

uint32_t usb_host_started_at()
{
    return gip_fake::host_started_at;
}

void usb_host_add_assignable_interface(std::shared_ptr<UsbHostInterface> device)
{
    gip_fake::assignable.push_back(device);
}

void usb_host_add_enumerating_interface(std::shared_ptr<UsbHostInterface> device)
{
    gip_fake::enumerating.push_back(device.get());
}

void usb_host_remove_enumerating_interface(UsbHostInterface *device)
{
    std::erase(gip_fake::enumerating, device);
}

void usb_host_remove_assignable_interface(UsbHostInterface *device)
{
    std::erase_if(gip_fake::assignable, [device](const auto &candidate) { return candidate.get() == device; });
}

void UsbHostInterface::send_hotplug_event(bool connected)
{
    gip_fake::hotplug_events.emplace_back(this, connected);
}

void process_delayed_init()
{
    gip_fake::delayed_init_calls++;
}

// --- TinyUSB host ---

extern "C" bool tuh_edpt_open(uint8_t daddr, tusb_desc_endpoint_t const *desc_ep)
{
    (void)daddr;
    gip_fake::host_opened_size = desc_ep->wMaxPacketSize;
    return true;
}

extern "C" bool tuh_vid_pid_get(uint8_t daddr, uint16_t *vid, uint16_t *pid)
{
    (void)daddr;
    *vid = gip_fake::host_vid;
    *pid = gip_fake::host_pid;
    return true;
}

extern "C" bool usbh_edpt_busy(uint8_t dev_addr, uint8_t ep_addr)
{
    (void)dev_addr;
    (void)ep_addr;
    return false;
}

extern "C" bool tuh_interface_set(uint8_t daddr, uint8_t itf_num, uint8_t itf_alt, tuh_xfer_cb_t complete_cb, uintptr_t user_data)
{
    gip_fake::host_interface_set = {itf_num, itf_alt};
    tuh_xfer_t xfer = {};
    xfer.daddr = daddr;
    xfer.result = XFER_RESULT_SUCCESS;
    xfer.user_data = user_data;
    complete_cb(&xfer);
    return true;
}

extern "C" bool usbh_edpt_xfer_with_callback(uint8_t dev_addr, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes,
                                             tuh_xfer_cb_t complete_cb, uintptr_t user_data)
{
    (void)dev_addr;
    (void)ep_addr;
    (void)complete_cb;
    (void)user_data;
    gip_fake::host_in_buffer = buffer;
    gip_fake::host_in_size = total_bytes;
    gip_fake::host_in_arms++;
    return true;
}

// --- TinyUSB device ---

extern "C" bool tud_mounted(void)
{
    return gip_fake::device_mounted;
}

extern "C" bool tud_suspended(void)
{
    return gip_fake::device_suspended;
}

extern "C" bool usbd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes, bool is_isr)
{
    (void)rhport;
    (void)is_isr;
    if (tu_edpt_dir(ep_addr) == TUSB_DIR_IN)
    {
        gip_fake::device_in.push_back({ep_addr, std::vector<uint8_t>(buffer, buffer + total_bytes)});
        if (gip_fake::device_in_busy_after_transfer)
            gip_fake::device_in_busy = true;
    }
    else
    {
        gip_fake::device_out_arms++;
        if (std::count(gip_fake::device_iso.begin(), gip_fake::device_iso.end(), ep_addr))
            gip_fake::device_iso_out = buffer;
    }
    return true;
}

extern "C" bool usbd_edpt_iso_alloc(uint8_t, uint8_t, uint16_t)
{
    return true;
}

extern "C" bool usbd_edpt_iso_activate(uint8_t, tusb_desc_endpoint_t const *desc_ep)
{
    gip_fake::device_iso.push_back(desc_ep->bEndpointAddress);
    return true;
}

extern "C" bool tud_control_status(uint8_t, tusb_control_request_t const *)
{
    return true;
}

extern "C" bool tud_control_xfer(uint8_t, tusb_control_request_t const *, void *, uint16_t)
{
    return true;
}

// src/usb/pio_hub/usb_port.cpp
uint8_t usb_port::current()
{
    return NATIVE;
}

extern "C" bool usbd_edpt_busy(uint8_t rhport, uint8_t ep_addr)
{
    (void)rhport;
    (void)ep_addr;
    return gip_fake::device_in_busy;
}

extern "C" bool usbd_edpt_claim(uint8_t rhport, uint8_t ep_addr)
{
    (void)rhport;
    (void)ep_addr;
    return true;
}

extern "C" bool usbd_edpt_release(uint8_t rhport, uint8_t ep_addr)
{
    (void)rhport;
    (void)ep_addr;
    return true;
}

extern "C" bool usbd_open_edpt_pair(uint8_t rhport, uint8_t const *p_desc, uint8_t ep_count, uint8_t xfer_type,
                                    uint8_t *ep_out, uint8_t *ep_in)
{
    (void)rhport;
    (void)xfer_type;
    for (uint8_t i = 0; i < ep_count; i++)
    {
        auto const *desc_ep = (tusb_desc_endpoint_t const *)p_desc;
        if (tu_edpt_dir(desc_ep->bEndpointAddress) == TUSB_DIR_IN)
            *ep_in = desc_ep->bEndpointAddress;
        else
            *ep_out = desc_ep->bEndpointAddress;
        p_desc = tu_desc_next(p_desc);
    }
    return true;
}

// --- UsbDevice (src/emulation/usb/device.cpp) ---

uint8_t UsbDevice::m_last_epin = 0x81;
uint8_t UsbDevice::m_last_epout = 0x01;
uint8_t UsbDevice::m_last_strid = 0;
volatile uint32_t UsbDevice::suspend_generation = 0;

void UsbDevice::process_suspended(bool full_poll, bool send_events)
{
    (void)full_poll;
    (void)send_events;
}

// --- update_aux_auth_trace (src/config/config.cpp) ---

AuthTrace last_saved_auth_trace;
int auth_trace_saves = 0;
void update_aux_auth_trace(const AuthTrace &trace)
{
    last_saved_auth_trace = trace;
    auth_trace_saves++;
}
