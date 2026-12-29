#include "tusb_option.h"
#include "devices/usb/host/hid/hid_host.h"
#include "devices/usb/host/hid/ps3_host.h"
#include "devices/usb/host/hid/ps4_host.h"
#include "devices/usb/host/hid/ps5_host.h"
#include "devices/usb/host/hid/steam_host.h"
#include "devices/usb/host/hid/steam_triton_host.h"
#include "devices/usb/host/hid/spice2x_host.h"
#include "devices/usb/host/hid/santroller_host.h"
#include "devices/usb/host/hid/xbox_hid_host.h"
#include "class/hid/hid.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "emulation/usb/usb_devices.h"
#include "config/config.hpp"
#include "hidparser.h"

const uint8_t HidHost::dpad_bindings_reverse[] = {UP, UP | RIGHT, RIGHT, DOWN | RIGHT, DOWN, DOWN | LEFT, LEFT, UP | LEFT};
static std::shared_ptr<UsbHostInterface> (*hid_device_types[])(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t vid, uint16_t pid, uint16_t revision, HID_ReportInfo_t *info) = {
    SantrollerHost::open, // before the generic matchers, which would otherwise claim it
    Ps3Host::open,
    Ps4Host::open,
    Ps5Host::open,
    KeyboardHost::open,
    LTekHost::open,
    StepmaniaHost::open,
    Spice2xHost::open,
    RaphnetHost::open,
    StreamDeckHost::open,
    SwitchHost::open,
    SteamHost::open,
    SteamTritonHost::open,
    StadiaHost::open,
    SkylandersHost::open,
    UDrawHost::open,
    XboxHidHost::open,
    KeyboardHost::open_report, // non boot keyboards, e.g. NKRO interfaces, after the vid / pid matchers
    MouseHost::open,
    GenericHost::open};
static CFG_TUSB_MEM_ALIGN uint8_t temp_buf[512];
const uint8_t *HidHost::s_report_desc = temp_buf;
uint16_t HidHost::s_report_desc_len = 0;
std::shared_ptr<UsbHostInterface> HidHost::open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *desc_itf, uint16_t max_len, uint16_t *out_len)
{
    TU_VERIFY(TUSB_CLASS_HID == desc_itf->bInterfaceClass && desc_itf->bAlternateSetting == 0, nullptr);
    const uint16_t drv_len = (uint16_t)(sizeof(tusb_desc_interface_t) + sizeof(tusb_hid_descriptor_hid_t) +
                                        desc_itf->bNumEndpoints * sizeof(tusb_desc_endpoint_t));
    uint8_t dev_addr = list->dev_addr();

    uint8_t const *p_desc = (uint8_t const *)desc_itf;
    p_desc = tu_desc_next(p_desc);
    tusb_hid_descriptor_hid_t *x_desc =
        (tusb_hid_descriptor_hid_t *)p_desc;
    TU_VERIFY(HID_DESC_TYPE_HID == x_desc->bDescriptorType, nullptr);

    uint16_t vid, pid;
    tuh_vid_pid_get(dev_addr, &vid, &pid);
    printf("hid %04x:%04x itf=%d len=%d\r\n", vid, pid, desc_itf->bInterfaceNumber, x_desc->wReportLength);
    s_report_desc_len = tu_min16(x_desc->wReportLength, sizeof(temp_buf));
    tuh_descriptor_get_hid_report_sync(dev_addr, desc_itf->bInterfaceNumber, x_desc->bReportType, 0, temp_buf, s_report_desc_len);
    HID_ReportInfo_t *info = nullptr;
    auto parse_res = USB_ProcessHIDReport(temp_buf, s_report_desc_len, &info);
    if (parse_res == HID_PARSE_Successful || parse_res == HID_PARSE_NoUnfilteredReportItems)
    {
        tusb_desc_device_t desc;
        tuh_descriptor_get_device_sync(dev_addr, &desc, sizeof(tusb_desc_device_t));
        for (auto &open : hid_device_types)
        {
            auto ret = open(list, desc_itf, max_len, vid, pid, desc.bcdDevice, info);
            if (ret != nullptr)
            {
                *out_len = drv_len;
                return ret;
            }
        }
        if (info)
        {
            USB_FreeReportInfo(info);
        }
    }
    return nullptr;
}

uint32_t HidHost::get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen, bool *status)
{
    tusb_control_request_t get_report = {
        bmRequestType_bit : {
            recipient : TUSB_REQ_RCPT_INTERFACE,
            type : TUSB_REQ_TYPE_CLASS,
            direction : TUSB_DIR_IN
        },
        bRequest : HID_REQ_CONTROL_GET_REPORT,
        wValue : tu_u16(report_type, report_id),
        wIndex : m_interface,
        wLength : reqlen
    };
    return send_ctrl_xfer(get_report, buffer, status);
}
uint32_t HidHost::set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t bufsize, bool *status)
{
    tusb_control_request_t set_report = {
        bmRequestType_bit : {
            recipient : TUSB_REQ_RCPT_INTERFACE,
            type : TUSB_REQ_TYPE_CLASS,
            direction : TUSB_DIR_OUT
        },
        bRequest : HID_REQ_CONTROL_SET_REPORT,
        wValue : tu_u16(report_type, report_id),
        wIndex : m_interface,
        wLength : bufsize
    };
    return send_ctrl_xfer(set_report, buffer, status);
}