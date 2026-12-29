#include "tusb_option.h"
#include "devices/usb/host/hid/misc_hid_host.h"
#include "class/hid/hid.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "emulation/usb/usb_devices.h"
#include "hidparser.h"

CFG_TUSB_MEM_ALIGN uint8_t SkylandersHost::s_out_buf[SKYLANDERS_HID_SIZE];
SkylandersHost *SkylandersHost::s_sending = nullptr;

std::shared_ptr<UsbHostInterface> SkylandersHost::open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t vid, uint16_t pid, uint16_t revision, HID_ReportInfo_t *info)
{
    if (vid != XBOX_REDOCTANE_VID || pid != SKYLANDERS_HID_PID)
    {
        return nullptr;
    }
    uint8_t dev_addr = list->dev_addr();
    auto intf = std::make_shared<SkylandersHost>(dev_addr, itf_desc->bInterfaceNumber, list->m_id);
    intf->m_vid = vid;
    intf->m_pid = pid;
    uint8_t const *p_desc = tu_desc_next(itf_desc);
    TU_VERIFY(HID_DESC_TYPE_HID == tu_desc_type(p_desc), nullptr);
    for (uint8_t i = 0; i < itf_desc->bNumEndpoints; i++)
    {
        p_desc = tu_desc_next(p_desc);
        auto const *desc_ep = (tusb_desc_endpoint_t const *)p_desc;
        TU_VERIFY(TUSB_DESC_ENDPOINT == desc_ep->bDescriptorType, nullptr);
        TU_VERIFY(tuh_edpt_open(dev_addr, desc_ep), nullptr);
        if (tu_edpt_dir(desc_ep->bEndpointAddress) == TUSB_DIR_IN)
        {
            intf->m_ep_in = desc_ep->bEndpointAddress;
            intf->m_ep_in_size = tu_min16(tu_edpt_packet_size(desc_ep), sizeof(intf->m_ep_in_buf));
        }
        else if (tu_edpt_packet_size(desc_ep) >= sizeof(intf->m_audio_buf))
        {
            // Only for the speaker's audio
            intf->m_ep_out = desc_ep->bEndpointAddress;
            list->host_devices_by_endpoint_out[tu_edpt_number(intf->m_ep_out)] = intf;
        }
    }
    TU_VERIFY(intf->m_ep_in, nullptr);
    list->host_devices_by_endpoint_in[tu_edpt_number(intf->m_ep_in)] = intf;
    usb_host_add_assignable_interface(intf);
    USB_FreeReportInfo(info);
    return intf;
}

SkylandersHost::~SkylandersHost()
{
    if (s_sending == this)
    {
        s_sending = nullptr;
    }
}

bool SkylandersHost::set_config()
{
    UsbHostInterface::set_config();
    usbh_edpt_xfer(m_dev_addr, m_ep_in, m_ep_in_buf, m_ep_in_size);
    return true;
}

bool SkylandersHost::xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (ep_addr == m_ep_in)
    {
        if (result == XFER_RESULT_SUCCESS && xferred_bytes)
        {
            m_portal.receive(skylanders_message(m_ep_in_buf, xferred_bytes));
        }
        usbh_edpt_xfer(m_dev_addr, m_ep_in, m_ep_in_buf, m_ep_in_size);
    }
    return true;
}

void SkylandersHost::sent(tuh_xfer_t *xfer)
{
    // Unplugged while it was on its way
    if (!s_sending || (uintptr_t)s_sending != xfer->user_data)
    {
        return;
    }
    s_sending = nullptr;
    if (xfer->result != XFER_RESULT_SUCCESS)
    {
        // A game asks again if its portal doesn't answer
        printf("portal out fail %d\r\n", xfer->result);
    }
}

void SkylandersHost::update(bool full_poll, bool send_events)
{
    UsbHostInterface::update(full_poll, send_events);
    if (m_ep_out && m_portal.audio.samples() >= SKYLANDERS_HID_AUDIO_SAMPLES && !usbh_edpt_busy(m_dev_addr, m_ep_out) &&
        m_portal.audio.read_pcm(m_audio_buf, SKYLANDERS_HID_AUDIO_SAMPLES))
    {
        send_intr_xfer(m_ep_out, m_audio_buf, sizeof(m_audio_buf));
    }
    const SkylandersMessage *message = m_portal.to_portal.front();
    if (!message || s_sending)
    {
        return;
    }
    // Without waiting for it to finish, which would hold up the console
    skylanders_to_hid(*message, s_out_buf);
    tusb_control_request_t request = {};
    request.bmRequestType_bit.recipient = TUSB_REQ_RCPT_INTERFACE;
    request.bmRequestType_bit.type = TUSB_REQ_TYPE_CLASS;
    request.bmRequestType_bit.direction = TUSB_DIR_OUT;
    request.bRequest = HID_REQ_CONTROL_SET_REPORT;
    request.wValue = tu_u16(HID_REPORT_TYPE_OUTPUT, 0);
    request.wIndex = m_interface;
    request.wLength = sizeof(s_out_buf);
    tuh_xfer_t xfer = {};
    xfer.daddr = m_dev_addr;
    xfer.setup = &request;
    xfer.buffer = s_out_buf;
    xfer.complete_cb = sent;
    xfer.user_data = (uintptr_t)this;
    s_sending = this;
    if (tuh_control_xfer(&xfer))
    {
        m_portal.to_portal.pop();
    }
    else
    {
        s_sending = nullptr;
    }
}
