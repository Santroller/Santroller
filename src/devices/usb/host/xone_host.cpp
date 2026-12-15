#include "tusb_option.h"
#include "devices/usb/host/xone_host.h"
#include "xgip_protocol.h"
#include "usb/auth_broker.h"
#include "managers/profile_manager.hpp"
#include "class/hid/hid.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "emulation/usb/usb_devices.h"
#include "devices/usb.hpp"
#include "config/config.hpp"
#include "managers/config_manager.hpp"
#include "managers/device_manager.hpp"
#include "utils.h"

extern "C"
{
#include "gip_packet_handler.h"
#include "gip_device.h"
#include "gip_button_mapping.h"
#include "gip_device_mappings.h"
}

#include <algorithm>

// How soon after the host starts a device must be configured to count as already plugged in. Leaves room for
// one behind a hub, which enumerates after the hub does
#define GIP_RESET_WINDOW_MS 3000u

static void xone_on_device_descriptor_wrapper(void *context, SubType subtype);
static void xone_on_arrival_wrapper(void *context);
static void xone_queue_packet_wrapper(void *context, const uint8_t *data, uint16_t len);
static void xone_send_ack_wrapper(void *context, const uint8_t *data, uint16_t len);
static uint16_t xone_process_secondary_wrapper(void *context, const uint8_t *data, uint16_t len);

#define GIP_TRACE_ENABLED 0
#define GIP_TRACE_HEXDUMP 0

static void dump_gip_packet(const char *direction, const uint8_t *data, uint16_t len)
{
#if GIP_TRACE_ENABLED
#if GIP_TRACE_HEXDUMP
    printf("GIP %s: size = %d\n", direction, len);
    for (uint16_t offset = 0; offset < len; offset += 8)
    {
        printf("%02X:      ", offset);
        for (uint16_t index = offset; index < len && index < offset + 8; ++index)
        {
            printf(" 0x%02X", data[index]);
        }
        printf("\n");
    }
#else
    printf("GIP %s %d:", direction, len);
    for (uint16_t k = 0; k < len && k < 16; k++)
        printf(" %02x", data[k]);
    printf("\n");
#endif
#else
    (void)direction;
    (void)data;
    (void)len;
#endif
}

static const gip_device_interface_t xone_gip_interface = {
    .on_device_descriptor = xone_on_device_descriptor_wrapper,
    .on_arrival = xone_on_arrival_wrapper,
    .queue_packet = xone_queue_packet_wrapper,
    .send_ack = xone_send_ack_wrapper,
    .process_secondary = xone_process_secondary_wrapper};

XboxOneHost::XboxOneHost(uint8_t dev_addr, uint8_t interface, uint16_t id) : UsbHostInterface(dev_addr, interface, id)
{
    m_delayed_init = true;
    gip_device_init(&m_gip_device);
    m_gip_device.user_context = this;
    m_gip_device.interface = &xone_gip_interface;
    m_report_queue = gip_report_queue_create();
}

XboxOneHost::~XboxOneHost()
{
    if (m_auth_registered)
    {
        auth_broker.remove_signer(ModeXboxOne, this);
        m_auth_registered = false;
    }

    gip_device_cleanup(&m_gip_device);
    gip_report_queue_destroy(m_report_queue);
}

void XboxOneHost::disconnect()
{
    if (m_auth_registered)
    {
        auth_broker.remove_signer(ModeXboxOne, this);
        m_auth_registered = false;
    }

    UsbHostInterface::disconnect();
}

void XboxOneHost::send_report_from_host(XGIPProtocol *report)
{
    // A console only talks auth again after completing when it has started over (the emulated
    // controller re-enumerated), and a controller that finished a session won't start another one.
    // A console power cycles its controllers there, so reset this one; the console retries in 3s
    bool const auth_ready = report->getDataLength() == 2 && report->getData()[0] == 0x01 && report->getData()[1] == 0x00;
    if (m_console_auth_done && !auth_ready)
    {
        printf("gip console restarted auth, reset ctrl\n");
        m_console_auth_done = false;
        uint8_t data[] = {GIP_STATE_RESET};
        send_feedback_packet(GIP_SET_STATE, true, data, sizeof(data));
        return;
    }
    m_console_auth_done = auth_ready;
    // The console is now driving auth, so any earlier local auth-complete is stale.
    // The forwarded packet itself may be the console's auth-complete.
    m_gip_device.auth_complete_sent = false;
    m_gip_device.outgoing_xgip->copyAttributes(report);
    if (m_gip_device.outgoing_xgip->getSequence() == 0)
    {
        uint8_t seq = gip_sequence_pool_next(&m_gip_device.tx_sequence_pools, m_gip_device.outgoing_xgip->getCommand());
        m_gip_device.outgoing_xgip->setSequence(seq);
    }
    uint8_t *packet = m_gip_device.outgoing_xgip->generatePacket();
    gip_report_queue_push(m_report_queue, packet, m_gip_device.outgoing_xgip->getPacketLength());
    // The rest of a fragmented message waits for the controller to acknowledge this one
    if (m_gip_device.outgoing_xgip->getPacketAck())
    {
        gip_device_set_ack_wait(&m_gip_device, to_ms_since_boot(get_absolute_time()));
    }
}

void XboxOneHost::send_power_on_sequence()
{
    if (m_power_on_sent)
    {
        return;
    }

    gip_send_power_on_sequence(&m_gip_device);
    m_power_on_sent = true;
}

void XboxOneHost::register_auth_handler(std::shared_ptr<XboxOneHost> self)
{
    if (m_auth_registered)
    {
        return;
    }

    // A signer whatever else is plugged in, the broker picks which one the console's auth goes to
    std::weak_ptr<XboxOneHost> weak_self = self;
    auth_broker.add_signer(
        ModeXboxOne, this,
        [weak_self](XGIPProtocol *packet) {
            if (auto host = weak_self.lock())
            {
                host->send_report_from_host(packet);
            }
        },
        // Removed before this is destroyed, so owner is always this
        [](const void *owner) {
            return ProfileManager::instance().xbox_one_signer_priority(static_cast<const XboxOneHost *>(owner));
        });
    m_auth_registered = true;
}

std::shared_ptr<UsbHostInterface> XboxOneHost::open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *desc_itf, uint16_t max_len, uint16_t *out_len)
{
    uint32_t size = desc_itf->bLength;
    TU_VERIFY(desc_itf->bInterfaceSubClass == 0x47 &&
                  desc_itf->bInterfaceProtocol == 0xD0 && desc_itf->bAlternateSetting == 0 && desc_itf->bInterfaceNumber == 0,
              nullptr);
    uint8_t dev_addr = list->dev_addr();

    uint8_t const *p_desc = (uint8_t const *)desc_itf;

    auto intf = std::make_shared<XboxOneHost>(dev_addr, desc_itf->bInterfaceNumber, list->m_id);
    intf->m_subtype = SubType_Gamepad;
    uint8_t endpoints = desc_itf->bNumEndpoints;
    while (endpoints--)
    {
        p_desc = tu_desc_next(p_desc);
        tusb_desc_endpoint_t const *desc_ep =
            (tusb_desc_endpoint_t const *)p_desc;
        size += desc_ep->bLength;
        TU_VERIFY(TUSB_DESC_ENDPOINT == desc_ep->bDescriptorType, nullptr);

        if (desc_ep->bEndpointAddress & 0x80)
        {
            intf->m_ep_in = desc_ep->bEndpointAddress;
            intf->m_ep_in_size = desc_ep->wMaxPacketSize;
            // Polled every frame rather than every bInterval frames, which a full speed host may do
            // (USB 2.0 5.7.4). Glam drums stream a security reply a fragment about every 5ms, holding only
            // the latest, so with their bInterval of 4 any poll that slips (the next poll is counted from
            // the last, and waits for this endpoint to be re-armed from the main loop) loses a fragment.
            // They never resend it, so the console's auth fails
            tusb_desc_endpoint_t desc_in = *desc_ep;
            desc_in.bInterval = 1;
            TU_VERIFY(tuh_edpt_open(dev_addr, &desc_in), nullptr);
        }
        else
        {
            intf->m_ep_out = desc_ep->bEndpointAddress;
            intf->m_ep_out_size = desc_ep->wMaxPacketSize;
            TU_VERIFY(tuh_edpt_open(dev_addr, desc_ep), nullptr);
        }
    }
    if (intf->m_ep_out)
    {
        list->host_devices_by_endpoint_out[intf->m_ep_out] = intf;
    }
    if (intf->m_ep_in)
    {
        list->host_devices_by_endpoint_in[intf->m_ep_in & (~0x80)] = intf;
    }
    if (desc_itf->bInterfaceNumber == 0)
    {
        usb_host_add_enumerating_interface(intf);
    }
    // Interfaces are numbered from 0, so the top of the list is free
    for (size_t itf = list->host_devices_by_itf.size() - 1; itf > 0; itf--)
    {
        if (list->host_devices_by_itf[itf])
        {
            continue;
        }
        intf->m_chatpad = std::make_shared<XboxOneChatpadHost>(dev_addr, itf, list->m_id, intf, [](UsbHostInterface &controller, const uint8_t *data, uint16_t len, bool ack) {
                                                                   auto &host = static_cast<XboxOneHost &>(controller);
                                                                   if (ack)
                                                                   {
                                                                       gip_report_queue_push_front(host.m_report_queue, data, len);
                                                                   }
                                                                   else
                                                                   {
                                                                       gip_report_queue_push(host.m_report_queue, data, len);
                                                                   } });
        list->host_devices_by_itf[itf] = intf->m_chatpad;
        break;
    }
    *out_len = size;
    return intf;
}

bool XboxOneHost::set_config()
{
    memset(m_last_inputs, 0, sizeof(m_last_inputs));

    UsbHostInterface::set_config();

    if (m_ep_in)
    {
        usbh_edpt_xfer(m_dev_addr, m_ep_in, m_ep_in_buf, m_ep_in_size);
    }
    m_configured_at = to_ms_since_boot(get_absolute_time());
    // Only one that was already plugged in when the host started may have stayed powered through it. A hotplugged
    // one just powered up and will announce itself, though a wireless dongle only once its controller links,
    // which can take longer than the reset wait, and a reset drops that link
    m_resets_left = m_configured_at - usb_host_started_at() < GIP_RESET_WINDOW_MS ? 3 : 0;
    printf("DBG gip cfg +%lu resets=%d\n", (unsigned long)(m_configured_at - usb_host_started_at()), m_resets_left);

    return true;
}

// Device descriptor callback
static void xone_on_device_descriptor_wrapper(void *context, SubType subtype)
{
    XboxOneHost *host = (XboxOneHost *)context;

    if (subtype == Unknown)
    {
        subtype = Gamepad;
    }

    host->set_subtype(subtype);
    host->m_gip_device.subtype = subtype;

    // Move from enumerating to assignable
    usb_host_remove_enumerating_interface(host);
    auto host_interface = host_devices[host->dev_addr()]->host_devices_by_itf[host->interface()];
    usb_host_add_assignable_interface(host_interface);
    host->register_auth_handler(std::static_pointer_cast<XboxOneHost>(host_interface));

    // Send power-on sequence using device interface
    host->send_power_on_sequence();
    process_delayed_init();
}

// Arrival callback
static void xone_on_arrival_wrapper(void *context)
{
    XboxOneHost *host = (XboxOneHost *)context;
    if (host)
    {
        gip_default_arrival_callback(&host->m_gip_device, xone_queue_packet_wrapper);
    }
}

// Queue packet callback
static void xone_queue_packet_wrapper(void *context, const uint8_t *data, uint16_t len)
{
    XboxOneHost *host = (XboxOneHost *)context;
    if (!host || !gip_report_queue_push(host->m_report_queue, data, len))
    {
#if GIP_TRACE_ENABLED
        printf("xone gip queue fail len=%d\r\n", len);
#endif
    }
}

// Something plugged into the controller, which only a chatpad is looked for in
static uint16_t xone_process_secondary_wrapper(void *context, const uint8_t *data, uint16_t len)
{
    XboxOneHost *host = (XboxOneHost *)context;
    return host && host->m_chatpad ? host->m_chatpad->process(data, len) : 0;
}

// Send ACK callback
static void xone_send_ack_wrapper(void *context, const uint8_t *data, uint16_t len)
{
    XboxOneHost *host = (XboxOneHost *)context;
    if (host && host->m_report_queue)
    {
        dump_gip_packet("queued ACK", data, len);
        gip_report_queue_push_front(host->m_report_queue, data, len);
    }
}

bool XboxOneHost::xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
#if GIP_TRACE_ENABLED
    printf("XboxOneHost::xfer_cb: ep=0x%02X result=%d bytes=%u\n", ep_addr, result, xferred_bytes);
#endif
    if (ep_addr & 0x80)
    {
        if (result == XFER_RESULT_SUCCESS)
        {
            if (xferred_bytes > 0)
            {
                dump_gip_packet("received", m_ep_in_buf, xferred_bytes);
                gip_device_process_incoming(&m_gip_device, m_ep_in_buf, xferred_bytes);
            }

            if (!usbh_edpt_xfer(m_dev_addr, m_ep_in, m_ep_in_buf, m_ep_in_size))
            {
#if GIP_TRACE_ENABLED
                printf("XboxOneHost::xfer_cb: re-arm failed\n");
#endif
            }
        }
    }
    return true;
}

void XboxOneHost::update(bool full_poll, bool send_events)
{
    UsbHostInterface::update(full_poll, send_events);
    uint32_t now = to_ms_since_boot(get_absolute_time());

    // Send queued reports
    if (!gip_report_queue_empty(m_report_queue))
    {
        const gip_report_queue_item_t *item = gip_report_queue_front(m_report_queue);
        if (item && send_intr_xfer(m_ep_out, item->report, item->len))
        {
            dump_gip_packet("sent", item->report, item->len);
            gip_report_queue_pop(m_report_queue);
        }
    }

    // It only announces itself when it powers up, so one that stayed powered while the host restarted
    // (the secondary pico rebooting) stays silent until it's replugged. One still in its old session
    // (a Stratocaster sends nothing but heartbeats, and ignores a reset) answers a descriptor request,
    // others need a reset to announce again
    if (!m_gip_device.vendor_id && !m_power_on_sent && m_resets_left &&
        now - m_configured_at > 1000u + 2000u * (3u - m_resets_left))
    {
        if (m_resets_left == 3)
        {
            gip_request_device_descriptor(&m_gip_device);
        }
        else
        {
            uint8_t data[] = {GIP_STATE_RESET};
            send_feedback_packet(GIP_SET_STATE, true, data, sizeof(data));
        }
        m_resets_left--;
        printf("DBG gip wake sent left=%d\n", m_resets_left);
    }

    // Update GIP device - handles ACK timeout and outgoing packets
    gip_device_update_with_queue(&m_gip_device, now, XGIP_ACK_WAIT_TIMEOUT, m_report_queue);
    if (m_chatpad)
    {
        m_chatpad->check_presence();
    }
}

bool XboxOneHost::tick_digital(proto_Output &type)
{
    // Use shared GIP button mapping with shared device raw input
    return gip_tick_digital(m_gip_device.raw_input, m_subtype, m_gip_device.capture, m_gip_device.paddles, &type);
}
uint16_t XboxOneHost::tick_analog(proto_Output &type)
{
    // Use shared GIP axis mapping with shared device raw input
    return gip_tick_analog(m_gip_device.raw_input, m_subtype, &type);
}

void XboxOneHost::set_rumble(uint8_t left, uint8_t right)
{
    GipRumble_t rumble = {};
    // Motor bitmap ([MS-GIPUSB] Table 56): right / left vibration (0x01 / 0x02) carry the levels,
    // right / left impulse (0x04 / 0x08) are left at 0
    rumble.flags = 0x0F;
    rumble.leftMotor = (uint16_t)left * 100 / 255;
    rumble.rightMotor = (uint16_t)right * 100 / 255;
    rumble.duration = (left || right) ? 0xFF : 0;

    send_feedback_packet(GIP_CMD_RUMBLE, false, (uint8_t *)&rumble, sizeof(rumble));
}

// Feedback must not touch m_gip_device.outgoing_xgip: it may hold an in-flight
// chunked auth transfer forwarded from the console, and resetting it mid-transfer
// truncates the auth exchange.
void XboxOneHost::send_feedback_packet(uint8_t command, bool system, const uint8_t *data, uint16_t len)
{
    XGIPProtocol &feedback = gip_scratch_packet();
    feedback.reset();
    feedback.setAttributes(command, gip_sequence_pool_next(&m_gip_device.tx_sequence_pools, command), system, 0, 0);
    feedback.setData(data, len);
    uint8_t *packet = feedback.generatePacket();
    gip_report_queue_push(m_report_queue, packet, feedback.getPacketLength());
}

void XboxOneHost::set_player_led(uint8_t player)
{
    uint8_t data[3] = {0x00, (uint8_t)(player ? 0x01 : 0x00), 0x14};
    // LED is a system message ([MS-GIPUSB] Table 41)
    send_feedback_packet(GIP_CMD_LED_ON, true, data, sizeof(data));
}

void XboxOneHost::power_off()
{
    uint8_t data[] = {GIP_STATE_OFF};
    // Device state is a system message ([MS-GIPUSB] 3.1.5.5.6)
    send_feedback_packet(GIP_SET_STATE, true, data, sizeof(data));
    // Pressing guide announces it again, and it stays dark until it is powered on again
    m_power_on_sent = false;
}
