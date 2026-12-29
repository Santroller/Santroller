#include "tusb_option.h"
#include "devices/usb/host/hid/hid_host.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "managers/device_manager.hpp"
#include <algorithm>

std::shared_ptr<UsbHostInterface> UDrawHost::open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t vid, uint16_t pid, uint16_t revision, HID_ReportInfo_t *info)
{
    if (vid != UDRAW_PS3_VID || pid != UDRAW_PS3_PID)
    {
        return nullptr;
    }
    const uint8_t dev_addr = list->dev_addr();
    auto intf = std::make_shared<UDrawHost>(dev_addr, itf_desc->bInterfaceNumber, list->m_id);
    intf->m_vid = vid;
    intf->m_pid = pid;
    uint8_t const *p_desc = tu_desc_next(itf_desc);
    TU_VERIFY(HID_DESC_TYPE_HID == tu_desc_type(p_desc), nullptr);
    for (uint8_t i = 0; i < itf_desc->bNumEndpoints; i++)
    {
        p_desc = tu_desc_next(p_desc);
        auto desc_ep = reinterpret_cast<tusb_desc_endpoint_t const *>(p_desc);
        TU_VERIFY(TUSB_DESC_ENDPOINT == desc_ep->bDescriptorType, nullptr);
        // it has nothing to send to
        if (tu_edpt_dir(desc_ep->bEndpointAddress) == TUSB_DIR_IN && !intf->m_ep_in)
        {
            TU_VERIFY(tuh_edpt_open(dev_addr, desc_ep), nullptr);
            intf->m_ep_in = desc_ep->bEndpointAddress;
            intf->m_ep_in_size = std::min<uint16_t>(tu_edpt_packet_size(desc_ep), sizeof(intf->m_ep_in_buf));
        }
    }
    if (intf->m_ep_in)
    {
        list->host_devices_by_endpoint_in[tu_edpt_number(intf->m_ep_in)] = intf;
    }
    usb_host_add_assignable_interface(intf);
    USB_FreeReportInfo(info);
    return intf;
}

bool UDrawHost::set_config()
{
    UsbHostInterface::set_config();
    if (m_ep_in)
    {
        usbh_edpt_xfer(m_dev_addr, m_ep_in, m_ep_in_buf, m_ep_in_size);
    }
    return true;
}

bool UDrawHost::xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (ep_addr == m_ep_in)
    {
        if (result == XFER_RESULT_SUCCESS && xferred_bytes == sizeof(m_report))
        {
            memcpy(&m_report, m_ep_in_buf, sizeof(m_report));
        }
        usbh_edpt_xfer(m_dev_addr, m_ep_in, m_ep_in_buf, m_ep_in_size);
    }
    return true;
}

bool UDrawHost::tick_digital(proto_Output &type)
{
    if (type.which_mapping == proto_Output_tabletButton_tag)
    {
        return tablet_pen_button(udraw_pen(m_report), type.mapping.tabletButton);
    }
    if (type.which_mapping != proto_Output_gamepadButton_tag)
    {
        return false;
    }
    const uint8_t dpad = m_report.hat < sizeof(dpad_bindings_reverse) ? dpad_bindings_reverse[m_report.hat] : 0;
    switch (type.mapping.gamepadButton)
    {
    case Gamepad_A:
        return m_report.a;
    case Gamepad_B:
        return m_report.b;
    case Gamepad_X:
        return m_report.x;
    case Gamepad_Y:
        return m_report.y;
    case Gamepad_Back:
        return m_report.back;
    case Gamepad_Start:
        return m_report.start;
    case Gamepad_Guide:
        return m_report.guide;
    case Gamepad_DpadUp:
        return dpad & (UP);
    case Gamepad_DpadDown:
        return dpad & (DOWN);
    case Gamepad_DpadLeft:
        return dpad & (LEFT);
    case Gamepad_DpadRight:
        return dpad & (RIGHT);
    default:
        return false;
    }
}

uint16_t UDrawHost::tick_analog(proto_Output &type)
{
    if (type.which_mapping == proto_Output_tabletAxis_tag)
    {
        return tablet_pen_axis(udraw_pen(m_report), type.mapping.tabletAxis);
    }
    if (type.which_mapping == proto_Output_gamepadAxis_tag)
    {
        if (is_motion_axis(type.mapping.gamepadAxis))
        {
            return udraw_motion_axis(m_report, type.mapping.gamepadAxis);
        }
        return tablet_pen_gamepad_axis(udraw_pen(m_report), type.mapping.gamepadAxis);
    }
    return 0;
}
