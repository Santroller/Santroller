#include "tusb_option.h"
#include <memory>
#include "managers/profile_manager.hpp"
#include "emulation/usb/hid_device.h"
#include "commands.pb.h"
#include "enums.pb.h"
#include "config/config.hpp"
#include "main.hpp"
#include "device/usbd.h"
#include "hid_reports.h"
#include "device/usbd_pvt.h"
#include "pico/bootrom.h"
#include "utils.h"
#include <stdint.h>
#include <class/hid/hid_device.h>
#include "emulation/keyboard_mouse.hpp"

uint8_t const desc_hid_keyboard_report[] = {TUD_HID_REPORT_DESC_KEYBOARD_10KRO()};
uint8_t const desc_hid_mouse_report[] = {TUD_HID_REPORT_DESC_MOUSE(HID_REPORT_ID(MOUSE_REPORT_ID)),
                                         TUD_HID_REPORT_DESC_CONSUMER_MULTI(HID_REPORT_ID(CONSUMER_REPORT_ID))};

void HIDMouseInterface::initialize()
{
    m_epin = next_epin();
    ProfileManager::instance().map_usb_instance_epin(m_epin, interface_id);
}

size_t HIDMouseInterface::config_descriptor(uint8_t *dest, size_t remaining)
{
    // the media key report (plus its id) is the larger of the two
    uint8_t desc[] = {TUD_HID_DESCRIPTOR(interface_id, 0, HID_ITF_PROTOCOL_NONE, sizeof(desc_hid_mouse_report), m_epin, sizeof(ConsumerReport) + 1, 1)};
    assert(sizeof(desc) <= remaining);
    memcpy(dest, desc, sizeof(desc));
    return sizeof(desc);
}

const uint8_t *HIDMouseInterface::report_descriptor()
{
    return desc_hid_mouse_report;
}

uint16_t HIDMouseInterface::report_desc_len()
{
    return sizeof(desc_hid_mouse_report);
}

HIDKeyboardDevice::HIDKeyboardDevice()
{
}
void HIDKeyboardDevice::initialize()
{
    m_epin = next_epin();
    m_strid = next_strid();
    ProfileManager::instance().map_usb_instance_epin(m_epin, interface_id);
    m_mouse.interface_id = interface_id + 1;
    m_mouse.subtype = subtype;
    m_mouse.initialize();
    memset(&m_initial_report, 0, sizeof(m_initial_report));
    memset(m_last_report, 0, sizeof(m_last_report));
    m_sent_first_report = false;
    m_reports.reset();
}

uint16_t HIDKeyboardDevice::open(tusb_desc_interface_t const *itf_desc, uint16_t max_len)
{
    if (itf_desc->bInterfaceNumber == m_mouse.interface_id)
    {
        return m_mouse.open(itf_desc, max_len);
    }
    return HIDDevice::open(itf_desc, max_len);
}

bool HIDKeyboardDevice::control_transfer(uint8_t stage, tusb_control_request_t const *request)
{
    const uint8_t index = tu_u16_low(request->wIndex);
    const bool for_mouse = request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_ENDPOINT ? m_mouse.owns_endpoint(index)
                                                                                         : index == m_mouse.interface_id;
    return for_mouse ? m_mouse.control_transfer(stage, request) : HIDDevice::control_transfer(stage, request);
}

bool HIDKeyboardDevice::interrupt_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    return m_mouse.owns_endpoint(ep_addr) ? m_mouse.interrupt_xfer(ep_addr, result, xferred_bytes)
                                          : HIDDevice::interrupt_xfer(ep_addr, result, xferred_bytes);
}

void HIDKeyboardDevice::protocol_changed()
{
    // A report still waiting to go out is the old protocol's length. A boot protocol host only reads 8 bytes,
    // so a longer one is an error to it, and the Switch 2 then retries that same report forever
    usbd_edpt_abort(TUD_OPT_RHPORT, m_epin);
    m_reports.resend_keyboard();
}

uint8_t HIDKeyboardDevice::keyboard_report_len() const
{
    return protocol_mode == HID_PROTOCOL_BOOT ? KEYBOARD_BOOT_REPORT_SIZE : sizeof(KeyboardReport);
}

void HIDKeyboardDevice::process(bool full_poll, bool send_events)
{
    if (!tud_ready())
    {
        for (const auto &profile : profiles)
        {
            for (const auto &led : profile->leds)
            {
                led->update(full_poll, send_events);
            }
        }
        return;
    }
    for (const auto &profile : profiles)
    {
        profile->reset_drum_state();
        profile->keyboard_state().clear_all();
        profile->mouse_state().clear_all();
        profile->consumer_state().clear_all();
        for (const auto &mapping : profile->mappings)
        {
            mapping->update(full_poll, send_events);
            mapping->update_hid(epin_buf);
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }
    }
    m_reports.collect(profiles);
    KeyboardReport keyboard;
    if (ready() && m_reports.keyboard_pending(keyboard) && send_report(keyboard_report_len(), 0, &keyboard))
    {
        // for GET_REPORT
        memcpy(m_last_report, &keyboard, sizeof(keyboard));
        m_reports.keyboard_sent(keyboard);
    }
    if (!m_mouse.ready())
    {
        return;
    }
    ConsumerReport consumer;
    if (m_reports.consumer_pending(consumer))
    {
        if (m_mouse.send_report(sizeof(consumer), CONSUMER_REPORT_ID, &consumer))
        {
            m_reports.consumer_sent(consumer);
        }
        return;
    }
    MouseReport mouse;
    if (m_reports.mouse_pending(mouse) && m_mouse.send_report(sizeof(mouse), MOUSE_REPORT_ID, &mouse))
    {
        m_reports.mouse_sent(mouse);
    }
}

size_t HIDKeyboardDevice::compatible_section_descriptor(uint8_t *dest, size_t remaining)
{
    return 0;
}

size_t HIDKeyboardDevice::config_descriptor(uint8_t *dest, size_t remaining)
{
    // No OUT endpoint, like other boot keyboards, so hosts set the lock lights with SET_REPORT
    uint8_t desc[] = {TUD_HID_DESCRIPTOR(interface_id, m_strid, HID_ITF_PROTOCOL_KEYBOARD, sizeof(desc_hid_keyboard_report), m_epin, sizeof(KeyboardReport), 1)};
    assert(sizeof(desc) <= remaining);
    memcpy(dest, desc, sizeof(desc));
    return sizeof(desc) + m_mouse.config_descriptor(dest + sizeof(desc), remaining - sizeof(desc));
}

size_t HIDKeyboardDevice::device_name(uint8_t idx, char *desc)
{
    if (idx == m_strid)
    {
        memcpy(desc, profiles[0]->name, sizeof(profiles[0]->name));
        return sizeof(profiles[0]->name);
    }
    return 0;
}

void HIDKeyboardDevice::device_descriptor(tusb_desc_device_t *desc)
{
}
const uint8_t *HIDKeyboardDevice::report_descriptor()
{
    UsbDetectionState::instance().mark_hid_descriptor_read();
    return desc_hid_keyboard_report;
}

uint16_t HIDKeyboardDevice::report_desc_len()
{
    return sizeof(desc_hid_keyboard_report);
}

void HIDKeyboardDevice::set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    if (report_type != HID_REPORT_TYPE_OUTPUT || !bufsize)
    {
        return;
    }
    // The lock lights
    set_keyboard_leds(buffer[0]);
}

uint16_t HIDKeyboardDevice::get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    if (report_type != HID_REPORT_TYPE_INPUT)
    {
        return 0;
    }
    uint16_t const len = tu_min16(reqlen, keyboard_report_len());
    memcpy(buffer, m_last_report, len);
    return len;
}