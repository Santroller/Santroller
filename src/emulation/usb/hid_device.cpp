#include "tusb_option.h"
#include "emulation/usb/hid_device.h"
#include "commands.pb.h"
#include "enums.pb.h"
#include "config/config.hpp"
#include "config/instance_factory.hpp"
#include "managers/config_manager.hpp"
#include "main.hpp"
#include "emulation/usb/hid_device.h"
#include "emulation/usb/ps3_device.h"
#include "emulation/usb/ps4_device.h"
#include "device/usbd.h"
#include "hid_reports.h"
#include "device/usbd_pvt.h"
#include "pico/bootrom.h"
#include "utils.h"
#include "hardware/structs/usb.h"
#include "pico/time.h"
#include "usb/pio_hub/usb_port.hpp"

// Unchanged reports are skipped, but one still goes out this often
#define HID_IDLE_REPORT_INTERVAL_US 10000

uint16_t HIDDevice::open(tusb_desc_interface_t const *desc_itf, uint16_t max_len)
{
    TU_VERIFY(TUSB_CLASS_HID == desc_itf->bInterfaceClass, 0);

    uint16_t const drv_len = (uint16_t)(sizeof(tusb_desc_interface_t) + sizeof(tusb_hid_descriptor_hid_t) +
                                        desc_itf->bNumEndpoints * sizeof(tusb_desc_endpoint_t));
    TU_VERIFY(max_len >= drv_len, 0);

    uint8_t const *p_desc = (uint8_t const *)desc_itf;
    p_desc = tu_desc_next(p_desc);
    TU_VERIFY(HID_DESC_TYPE_HID == tu_desc_type(p_desc), 0);
    hid_descriptor = (tusb_hid_descriptor_hid_t const *)p_desc;
    p_desc = tu_desc_next(p_desc);

    TU_VERIFY(usbd_open_edpt_pair(TUD_OPT_RHPORT, p_desc, desc_itf->bNumEndpoints, TUSB_XFER_INTERRUPT, &m_epout, &m_epin), 0);

    // Boot devices start in report protocol too, until the host picks boot protocol
    protocol_mode = HID_PROTOCOL_REPORT;
    if (desc_itf->bInterfaceSubClass == HID_SUBCLASS_BOOT)
    {
        itf_protocol = desc_itf->bInterfaceProtocol;
    }

    if (m_epout)
    {
        TU_VERIFY(usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, m_epout_xfer_len, false), drv_len);
    }

    return drv_len;
}
bool HIDDevice::ready()
{
    return tud_ready() && !usbd_edpt_busy(TUD_OPT_RHPORT, m_epin);
}
bool HIDDevice::send_report(uint8_t len, uint8_t report_id, void const *report)
{
    if (report_id)
    {
        memmove(epin_buf + 1, report, len);
        epin_buf[0] = report_id;
        len += 1;
    }
    else
    {
        memmove(epin_buf, report, len);
    }
    if (!usbd_edpt_claim(TUD_OPT_RHPORT, m_epin))
    {
        return false;
    }
    if (!usbd_edpt_xfer(TUD_OPT_RHPORT, m_epin, epin_buf, len, false))
    {
        // Otherwise the endpoint stays claimed and nothing can be sent on it again
        usbd_edpt_release(TUD_OPT_RHPORT, m_epin);
        return false;
    }
    return true;
}
bool HIDDevice::skip_report_this_frame()
{
    if (m_has_last_report && time_us_32() - m_last_report_us < min_report_interval_us())
    {
        return true;
    }
    return m_has_unchanged_frame && usb_port::frame_number() == m_unchanged_frame;
}
bool HIDDevice::send_report_if_changed(uint8_t len, void const *report)
{
    uint32_t now = time_us_32();
    if (m_has_last_report && now - m_last_report_us < HID_IDLE_REPORT_INTERVAL_US &&
        memcmp(m_last_report, report, len) == 0)
    {
        m_unchanged_frame = usb_port::frame_number();
        m_has_unchanged_frame = true;
        return false;
    }
    m_has_unchanged_frame = false;
    // report may be epin_buf, which send_report writes over, so keep a copy first
    memcpy(m_last_report, report, len);
    m_has_last_report = send_report(len, 0, report);
    if (m_has_last_report)
    {
        m_last_report_us = now;
    }
    return m_has_last_report;
}
bool HIDDevice::interrupt_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (tu_edpt_dir(ep_addr) == TUSB_DIR_IN)
    {
        return true;
    }

    if (XFER_RESULT_SUCCESS == result)
    {
        set_report(epout_buf[0], HID_REPORT_TYPE_OUTPUT, epout_buf, (uint16_t)xferred_bytes);
    }

    TU_VERIFY(usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, m_epout_xfer_len, false));
    return true;
}
uint16_t HIDDevice::deferred_report_done(uint8_t report_id, const AuthRequest &request, uint8_t *buffer, uint16_t reqlen)
{
    if (request.state != AuthRequest::State::Done)
    {
        return 0;
    }
    uint16_t const len = tu_min16(request.len, reqlen);
    memcpy(buffer, request.data, len);
    return len;
}

void HIDDevice::service_deferred_report()
{
    if (!m_deferred || !m_deferred->finished())
    {
        return;
    }
    auto request = std::move(m_deferred);
    uint16_t const req_len = tu_min16(m_deferred_request.wLength, CFG_TUD_HID_EP_BUFSIZE);
    uint16_t const len = deferred_report_done(tu_u16_low(m_deferred_request.wValue), *request, ctrl_buf, req_len);
    if (!len && request->state == AuthRequest::State::Failed)
    {
        // Nothing to answer with. An empty reply would pass for a real one (a blank auth page, say),
        // a stall shows the host the request failed
        usbd_edpt_stall(TUD_OPT_RHPORT, 0x80);
        usbd_edpt_stall(TUD_OPT_RHPORT, 0x00);
        return;
    }
    tud_control_xfer(TUD_OPT_RHPORT, &m_deferred_request, ctrl_buf, len);
}

bool HIDDevice::control_transfer(uint8_t stage, tusb_control_request_t const *request)
{
    if (stage == CONTROL_STAGE_SETUP)
    {
        // A new request ends the one that was waiting, the host gave up on it
        m_deferred.reset();
    }
    if (request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_ENDPOINT && request->bRequest == TUSB_REQ_CLEAR_FEATURE)
    {
        clearedIn |= tu_edpt_dir(request->wIndex) == TUSB_DIR_IN;
        clearedOut |= tu_edpt_dir(request->wIndex) == TUSB_DIR_OUT;
        if (clearedIn && clearedOut && ConfigManager::instance().get_current_mode() == ModeHid)
        {
            ConfigManager::instance().host_detected(ModeSwitch);
            return false;
        }
    }
    TU_VERIFY(request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_INTERFACE);
    if (request->bmRequestType_bit.direction == TUSB_DIR_IN)
    {
        if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR)
        {
            if (request->bRequest == 6 && request->wValue == 0x4200)
            {
                ConfigManager::instance().host_detected(ModeOgXbox);
                return false;
            }
        }
    }
    if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_STANDARD)
    {
        if (stage == CONTROL_STAGE_SETUP)
        {
            uint8_t const desc_type = tu_u16_high(request->wValue);

            if (request->bRequest == TUSB_REQ_GET_DESCRIPTOR && desc_type == HID_DESC_TYPE_HID)
            {
                TU_VERIFY(hid_descriptor);
                TU_VERIFY(tud_control_xfer(TUD_OPT_RHPORT, request, (void *)(uintptr_t)hid_descriptor, hid_descriptor->bLength));
            }
            else if (request->bRequest == TUSB_REQ_GET_DESCRIPTOR && desc_type == HID_DESC_TYPE_REPORT)
            {
                TU_VERIFY(tud_control_xfer(TUD_OPT_RHPORT, request, (void *)(uintptr_t)report_descriptor(), report_desc_len()));
                auto &detection = UsbDetectionState::instance();
                // KeyboardMania is HID only, there is no xinput or xbox one equivalent to swap to
                if (ConfigManager::instance().get_current_mode() == ModeHid && subtype != SubType_KeyboardMania &&
                    detection.seen_windows_xb1())
                {
                    if (detection.seen_windows_string())
                    {
                        // Built before we knew it was windows, reload so this profile comes back as xinput.
                        // Windows is remembered across the reload, so it is only built as HID the first time.
                        if (InstanceFactory::uses_xinput_on_windows(subtype, xinput_on_windows))
                        {
                            reload();
                        }
                    }
                    else
                    {
                        ConfigManager::instance().host_detected(ModeXboxOne);
                    }
                }
            }
            else
            {
                return false;
            }
        }
    }
    else if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_CLASS)
    {
        switch (request->bRequest)
        {
        case HID_REQ_CONTROL_GET_REPORT:
            if (stage == CONTROL_STAGE_SETUP)
            {
                uint8_t const report_type = tu_u16_high(request->wValue);
                uint8_t const report_id = tu_u16_low(request->wValue);

                uint8_t *report_buf = ctrl_buf;
                uint16_t req_len = tu_min16(request->wLength, CFG_TUD_HID_EP_BUFSIZE);
                uint16_t xferlen = 0;

                auto deferred = get_report_deferred(report_id, (hid_report_type_t)report_type, req_len);
                if (deferred)
                {
                    // Nothing goes out until it finishes, so the data stage is NAKed until then
                    m_deferred = std::move(deferred);
                    m_deferred_request = *request;
                    service_deferred_report();
                    break;
                }

                xferlen += get_report(report_id, (hid_report_type_t)report_type, report_buf, req_len);

                tud_control_xfer(TUD_OPT_RHPORT, request, ctrl_buf, xferlen);
            }
            break;

        case HID_REQ_CONTROL_SET_REPORT:
            if (stage == CONTROL_STAGE_SETUP)
            {
                TU_VERIFY(request->wLength <= CFG_TUD_HID_EP_BUFSIZE);
                tud_control_xfer(TUD_OPT_RHPORT, request, ctrl_buf, request->wLength);
            }
            else if (stage == CONTROL_STAGE_ACK)
            {
                uint8_t const report_type = tu_u16_high(request->wValue);
                uint8_t const report_id = tu_u16_low(request->wValue);

                uint8_t const *report_buf = ctrl_buf;
                uint16_t report_len = tu_min16(request->wLength, CFG_TUD_HID_EP_BUFSIZE);

                set_report(report_id, (hid_report_type_t)report_type, report_buf, report_len);
            }
            break;

        case HID_REQ_CONTROL_SET_IDLE:
            if (stage == CONTROL_STAGE_SETUP)
            {
                idle_rate = tu_u16_high(request->wValue);
                tud_control_status(TUD_OPT_RHPORT, request);
            }
            break;

        case HID_REQ_CONTROL_GET_IDLE:
            if (stage == CONTROL_STAGE_SETUP)
            {
                tud_control_xfer(TUD_OPT_RHPORT, request, &idle_rate, 1);
            }
            break;

        case HID_REQ_CONTROL_GET_PROTOCOL:
            if (stage == CONTROL_STAGE_SETUP)
            {
                tud_control_xfer(TUD_OPT_RHPORT, request, &protocol_mode, 1);
            }
            break;

        case HID_REQ_CONTROL_SET_PROTOCOL:
            if (stage == CONTROL_STAGE_SETUP)
            {
                // Before the reply, as the host can ask for a report in the new protocol right after it
                const uint8_t protocol = (uint8_t)request->wValue;
                if (protocol != protocol_mode)
                {
                    protocol_mode = protocol;
                    protocol_changed();
                }
                printf("protocol mode %d\r\n", protocol_mode);
                tud_control_status(TUD_OPT_RHPORT, request);
            }
            break;

        default:
            return false;
        }
    }

    return true;
}
