#include "tusb_option.h"
#include "devices/usb/host/xinput_host.h"
#include "devices/usb/host/xinput_tick_helpers.h"
#include "protocols/xinput.hpp"
#include "class/hid/hid.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "emulation/usb/usb_devices.h"
#include "devices/usb.hpp"
#include "emulation/usb/hid_device.h"
#include "config/config.hpp"
#include "managers/device_manager.hpp"
#include "utils.h"
#include <algorithm>

std::shared_ptr<UsbHostInterface> XInputGamepadHost::open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *desc_itf, uint16_t max_len, uint16_t *out_len)
{
    TU_VERIFY(TUSB_CLASS_VENDOR_SPECIFIC == desc_itf->bInterfaceClass && desc_itf->bInterfaceSubClass == 0x5D && desc_itf->bInterfaceProtocol == 0x01, nullptr);
    uint8_t dev_addr = list->dev_addr();
    uint16_t len = 0;
    uint8_t const *p_desc = (uint8_t const *)desc_itf;

    auto intf = std::make_shared<XInputGamepadHost>(dev_addr, desc_itf->bInterfaceNumber, list->m_id);
    len += desc_itf->bLength;
    p_desc = tu_desc_next(p_desc);
    XBOX_ID_DESCRIPTOR *x_desc =
        (XBOX_ID_DESCRIPTOR *)p_desc;
    len += x_desc->bLength;
    TU_VERIFY(XINPUT_DESC_TYPE_RESERVED == x_desc->bDescriptorType, nullptr);
    intf->m_subtype = get_subtype_from_xinput(x_desc->subtype);
    uint16_t vid = 0, pid = 0;
    if (intf->m_subtype == DisneyInfinity && tuh_vid_pid_get(dev_addr, &vid, &pid) &&
        vid == XBOX_360_TOY_PORTAL_VID && pid == XBOX_360_LEGO_DIMENSIONS_PID)
    {
        intf->m_subtype = LegoDimensions;
    }
    if (is_toy_portal(intf->m_subtype))
    {
        intf->m_portal = std::make_unique<ToyPortalLink>(intf->m_subtype);
    }
    uint8_t endpoints = desc_itf->bNumEndpoints;
    while (endpoints--)
    {
        p_desc = tu_desc_next(p_desc);
        tusb_desc_endpoint_t const *desc_ep =
            (tusb_desc_endpoint_t const *)p_desc;
        TU_VERIFY(TUSB_DESC_ENDPOINT == desc_ep->bDescriptorType, nullptr);
        if (desc_ep->bEndpointAddress & 0x80)
        {
            intf->m_ep_in = desc_ep->bEndpointAddress;
            intf->m_ep_in_size = std::min<uint16_t>(desc_ep->wMaxPacketSize, sizeof(intf->m_ep_in_buf));
            TU_VERIFY(tuh_edpt_open(dev_addr, desc_ep), nullptr);
        }
        else
        {
            intf->m_ep_out = desc_ep->bEndpointAddress;
            intf->m_ep_out_size = desc_ep->wMaxPacketSize;
            tusb_desc_endpoint_t desc_out = *desc_ep;
            if (intf->m_portal)
            {
                // The speaker takes a packet every 7.5ms, with messages in between
                desc_out.bInterval = 1;
            }
            TU_VERIFY(tuh_edpt_open(dev_addr, &desc_out), nullptr);
        }
        len += desc_ep->bLength;
    }
    if (intf->m_ep_out)
    {
        list->host_devices_by_endpoint_out[intf->m_ep_out] = intf;
    }
    if (intf->m_ep_in)
    {
        list->host_devices_by_endpoint_in[intf->m_ep_in & (~0x80)] = intf;
    }
    usb_host_add_assignable_interface(intf);
    *out_len = len;
    return intf;
}

void XInputGamepadHost::set_stagekit_led(uint8_t param, uint8_t command)
{
    set_rumble(command, param);
}
bool XInputGamepadHost::set_config()
{
    UsbHostInterface::set_config();
    if (m_ep_in)
    {
        usbh_edpt_xfer(m_dev_addr, m_ep_in, m_ep_in_buf, m_ep_in_size);
    }
    XInputInputCapabilities_t caps = {};
    XInputVibrationCapabilities_t caps_vibr;
    uint32_t serial;

    tusb_control_request_t setup_input_caps = {
        bmRequestType_bit : {
            recipient : TUSB_REQ_RCPT_INTERFACE,
            type : TUSB_REQ_TYPE_VENDOR,
            direction : TUSB_DIR_IN
        },
        bRequest : HID_REQ_CONTROL_GET_REPORT,
        wValue : INPUT_CAPABILITIES_WVALUE,
        wIndex : m_interface,
        wLength : sizeof(XInputInputCapabilities_t)
    };
    tusb_control_request_t setup_vibration_caps = {
        bmRequestType_bit : {
            recipient : TUSB_REQ_RCPT_INTERFACE,
            type : TUSB_REQ_TYPE_VENDOR,
            direction : TUSB_DIR_IN
        },
        bRequest : HID_REQ_CONTROL_GET_REPORT,
        wValue : VIBRATION_CAPABILITIES_WVALUE,
        wIndex : m_interface,
        wLength : sizeof(XInputVibrationCapabilities_t)
    };
    tusb_control_request_t setup_serial = {
        bmRequestType_bit : {
            recipient : TUSB_REQ_RCPT_DEVICE,
            type : TUSB_REQ_TYPE_VENDOR,
            direction : TUSB_DIR_IN
        },
        bRequest : HID_REQ_CONTROL_GET_REPORT,
        wValue : SERIAL_NUMBER_WVALUE,
        wIndex : m_interface,
        wLength : sizeof(serial)
    };
    // request serial, some controllers might expect this. It also identifies the controller for the serial of
    // the pad it drives
    if (send_ctrl_xfer(setup_serial, &serial, nullptr) == sizeof(serial))
    {
        m_hardware_id = hardware_id_from_serial(serial);
    }
    // request input capabilities, lets us differenciate controllers
    if (send_ctrl_xfer(setup_input_caps, &caps, nullptr) != 0)
    {
        // GHL guitars set no navigation
        if (m_subtype == GuitarHeroGuitar && caps.flags & XINPUT_FLAGS_NO_NAV)
        {
            m_subtype = LiveGuitar;
        }
        // RB2 kits set ffb flag
        m_rb2 = caps.flags & XINPUT_FLAGS_FORCE_FEEDBACK;
        // RB1 kits zero the sticks
        bool zeroed_sticks = !caps.leftThumbX && !caps.leftThumbY && !caps.rightThumbX && !caps.rightThumbY;
        if (m_subtype == RockBandDrums || m_subtype == GuitarHeroDrums)
        {
            m_subtype = (!m_rb2 && !zeroed_sticks) ? GuitarHeroDrums : RockBandDrums;
        }
        if (m_subtype == GuitarHeroGuitar && caps.leftThumbX == 0xFFC0 && caps.rightThumbX == 0xFFC0)
        {
            m_wt = true;
        }
        // Pro guitars we have to identify by vid+pid
        if (caps.leftThumbX == HARMONIX_VID)
        {
            switch (caps.leftThumbY)
            {
            case XBOX_360_MUSTANG_PID:
            case XBOX_360_MPA_MUSTANG_PID:
                m_subtype = ProGuitarMustang;
                break;
            case XBOX_360_MPA_SQUIER_PID:
            case XBOX_360_SQUIER_PID:
                m_subtype = ProGuitarSquier;
                break;
            }
        }
    }
    if (m_vid == XBOX_REDOCTANE_VID && m_pid == XBOX_360_WT_KIOSK_PID)
    {
        m_wt = true;
    }
    if (m_subtype == GuitarHeroGuitar)
    {
        printf("xinput gh wt=%u lx=%04x rx=%04x vid=%04x pid=%04x\r\n",
               m_wt, caps.leftThumbX, caps.rightThumbX, m_vid, m_pid);
    }
    // request vibration caps since some devices expect it
    send_ctrl_xfer(setup_vibration_caps, &caps_vibr, nullptr);
    return true;
}

bool XInputGamepadHost::xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (ep_addr == m_ep_out)
    {
        m_out_result = result;
        m_out_done.store(true, std::memory_order_release);
    }
    if (ep_addr & 0x80 && result != XFER_RESULT_FAILED)
    {
        if (m_portal && result == XFER_RESULT_SUCCESS)
        {
            m_portal->receive_x360(m_ep_in_buf, xferred_bytes);
        }
        if (m_subtype == GuitarHeroDrums && result == XFER_RESULT_SUCCESS && m_ep_in_buf[0] == 0x00 &&
            xferred_bytes >= sizeof(XInputGuitarHeroDrums_Data_t))
        {
            auto *data = reinterpret_cast<XInputGuitarHeroDrums_Data_t *>(m_ep_in_buf);
            m_hi_hat_filter.filter_report(data->kickVelocity, data->midiPacket[0], data->midiPacket[1],
                                          data->midiPacket[2], millis());
        }
        usbh_edpt_xfer(m_dev_addr, m_ep_in, m_ep_in_buf, m_ep_in_size);
    }
    return true;
}

void XInputGamepadHost::update(bool full_poll, bool send_events)
{
    UsbHostInterface::update(full_poll, send_events);

    if (m_out_done.exchange(false, std::memory_order_acquire))
    {
        m_out_pending = false;
        if (m_out_result != XFER_RESULT_SUCCESS)
        {
            // A game asks again if its portal doesn't answer
            if (m_pending_player_led)
                m_player_led_dirty = true;
            else if (!m_pending_portal)
                m_rumble_dirty = true;
            printf("xinput out fail dev=%u ep=%u res=%u\r\n",
                   m_dev_addr, m_ep_out, unsigned(m_out_result));
        }
        m_pending_player_led = false;
        m_pending_portal = false;
    }

    if (!m_ep_out || m_out_pending ||
        usbh_edpt_busy(m_dev_addr, m_ep_out))
        return;

    if (m_portal && (m_portal->to_portal.front() || m_portal->audio.samples() >= SKYLANDERS_X360_AUDIO_SIZE * 2))
    {
        if (m_portal->to_portal.front() ? send_portal_message() : send_portal_audio())
        {
            m_out_pending = true;
            m_pending_portal = true;
        }
        return;
    }

    bool send_led = m_player_led_dirty &&
                    (!m_rumble_dirty || !m_last_output_was_led);
    if (!m_player_led_dirty && !m_rumble_dirty)
        return;

    bool submitted = send_led ? send_player_led_report() : send_rumble_report();
    if (!submitted)
    {
        if (!m_out_submit_failed)
            printf("xinput out submit fail dev=%u ep=%u\r\n",
                   m_dev_addr, m_ep_out);
        m_out_submit_failed = true;
        return;
    }

    m_out_submit_failed = false;
    m_out_pending = true;
    m_pending_player_led = send_led;
    m_last_output_was_led = send_led;
    if (send_led)
        m_player_led_dirty = false;
    else
        m_rumble_dirty = false;
}

bool XInputGamepadHost::send_portal_message()
{
    uint8_t report[TOY_PORTAL_X360_SIZE];
    toy_portal_to_x360(m_subtype, *m_portal->to_portal.front(), report);
    static_assert(sizeof(report) <= sizeof(m_ep_out_buf));
    memcpy(m_ep_out_buf, report, sizeof(report));
    if (!send_intr_xfer(m_ep_out, m_ep_out_buf, sizeof(report)))
    {
        return false;
    }
    m_portal->to_portal.pop();
    return true;
}

bool XInputGamepadHost::send_portal_audio()
{
    static_assert(TOY_PORTAL_X360_SIZE <= sizeof(m_ep_out_buf));
    m_ep_out_buf[0] = 0x0B;
    m_ep_out_buf[1] = 0x17;
    return m_portal->audio.read_g721(m_ep_out_buf + 2, SKYLANDERS_X360_AUDIO_SIZE) &&
           send_intr_xfer(m_ep_out, m_ep_out_buf, TOY_PORTAL_X360_SIZE);
}

bool XInputGamepadHost::tick_digital(proto_Output &type)
{
    if (m_portal)
        return false;
    return xinput_tick_digital_impl(m_ep_in_buf, m_subtype, type, m_wt, m_rb2, &m_wt_filter);
}
uint16_t XInputGamepadHost::tick_analog(proto_Output &type)
{
    if (m_portal)
        return 0;
    return xinput_tick_analog_impl(m_ep_in_buf, m_subtype, type, m_rb2);
}
uint16_t XInputGamepadHost::tick_button_pressure(proto_Output &type)
{
    if (m_portal)
        return 0;
    return xinput_tick_button_pressure_impl(m_ep_in_buf, m_subtype, type, m_wt, m_rb2, &m_wt_filter);
}

void XInputGamepadHost::set_rumble(uint8_t left, uint8_t right)
{
    if (m_rumble_left == left && m_rumble_right == right)
        return;
    m_rumble_left = left;
    m_rumble_right = right;
    m_rumble_dirty = true;
}

bool XInputGamepadHost::send_rumble_report()
{
    XInputRumbleReport_t report = {0x00, 0x08, 0x00, m_rumble_left, m_rumble_right, {0, 0, 0}};
    if (m_subtype == DjHeroTurntable)
    {
        report.leftRumble = m_euphoria ? 0xFF : 0x00;
    }
    memcpy(m_ep_out_buf, &report, sizeof(report));
    return send_intr_xfer(m_ep_out, m_ep_out_buf, sizeof(report));
}

void XInputGamepadHost::set_player_led(uint8_t player)
{
    if (player < 1 || player > 4)
        return;
    uint8_t led = static_cast<uint8_t>(player + 1);
    if (m_player_led == led)
        return;
    m_player_led = led;
    m_player_led_dirty = true;
}

bool XInputGamepadHost::send_player_led_report()
{
    XInputLEDReport_t report = {0x01, 0x03, m_player_led};
    memcpy(m_ep_out_buf, &report, sizeof(report));
    return send_intr_xfer(m_ep_out, m_ep_out_buf, sizeof(report));
}

void XInputGamepadHost::set_euphoria_led(bool state)
{
    if (m_euphoria == state)
        return;
    m_euphoria = state;
    if (m_subtype == DjHeroTurntable)
    {
        m_rumble_dirty = true;
    }
}