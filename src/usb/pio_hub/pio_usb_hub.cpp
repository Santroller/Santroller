#include "usb/pio_hub/pio_usb_hub.hpp"
#include <string.h>
#include "hardware/gpio.h"
#include "config/FlashPROM.h"
#include "emulation/usb/device.hpp"
#include "emulation/usb/usb_descriptors.h"
#include "pio_usb_multi_device.h"
#include "utils.h"

// Hub class requests and features (USB 2.0 chapter 11)
enum
{
    HUB_REQ_GET_STATUS = 0,
    HUB_REQ_CLEAR_FEATURE = 1,
    HUB_REQ_SET_FEATURE = 3,
    HUB_REQ_GET_DESCRIPTOR = 6,
};
enum
{
    PORT_FEATURE_CONNECTION = 0,
    PORT_FEATURE_ENABLE = 1,
    PORT_FEATURE_SUSPEND = 2,
    PORT_FEATURE_OVER_CURRENT = 3,
    PORT_FEATURE_RESET = 4,
    PORT_FEATURE_POWER = 8,
    PORT_FEATURE_LOW_SPEED = 9,
    PORT_FEATURE_C_CONNECTION = 16,
    PORT_FEATURE_C_ENABLE = 17,
    PORT_FEATURE_C_SUSPEND = 18,
    PORT_FEATURE_C_OVER_CURRENT = 19,
    PORT_FEATURE_C_RESET = 20,
    PORT_FEATURE_TEST = 21,
    PORT_FEATURE_INDICATOR = 22,
};
enum : uint16_t
{
    PORT_STAT_CONNECTION = 1 << 0,
    PORT_STAT_ENABLE = 1 << 1,
    PORT_STAT_SUSPEND = 1 << 2,
    PORT_STAT_RESET = 1 << 4,
    PORT_STAT_POWER = 1 << 8,
};
static constexpr uint8_t HUB_DESC_TYPE = 0x29;
static constexpr uint8_t HUB_EP_STATUS = 0x81;
static constexpr uint8_t HUB_PORTS = usb_port::HUB_PORTS;
// How long a port reset lasts. The host waits for it to end, 10ms is what the spec has a hub drive it for.
static constexpr uint32_t PORT_RESET_MS = 10;
// Gone for this long, the host sees a device that was swapped as unplugged first
static constexpr uint32_t RECONNECT_MS = 100;
// Change bits still set get reported again this often: the PS3 ignores a
// connect report that comes while it is still powering the other ports
static constexpr uint32_t CHANGE_REPEAT_MS = 100;
// No frames for this long is a suspended bus (a device has to suspend after 3ms)
static constexpr uint32_t BUS_IDLE_MS = 5;

static const tusb_desc_device_t hub_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0110,
    .bDeviceClass = TUSB_CLASS_HUB,
    .bDeviceSubClass = 0,
    .bDeviceProtocol = 0,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VID,
    .idProduct = USB_PID,
    // Its own revision, so Windows doesn't confuse it with the native port's device
    .bcdDevice = 0x0900,
    .iManufacturer = 0,
    .iProduct = 0,
    .iSerialNumber = 0,
    .bNumConfigurations = 1,
};

static const uint8_t hub_config_descriptor[] = {
    // Configuration: bus powered, can wake the host, 100mA
    9, TUSB_DESC_CONFIGURATION, 9 + 9 + 7, 0, 1, 1, 0, 0xA0, 50,
    // Interface: hub class, one endpoint
    9, TUSB_DESC_INTERFACE, 0, 0, 1, TUSB_CLASS_HUB, 0, 0, 0,
    // Status change endpoint: interrupt IN, a byte for the hub and four ports, every 12ms
    7, TUSB_DESC_ENDPOINT, HUB_EP_STATUS, TUSB_XFER_INTERRUPT, 1, 0, 12};

static const uint8_t hub_class_descriptor[] = {
    9, HUB_DESC_TYPE, HUB_PORTS,
    // wHubCharacteristics: power switched and over current reported per port
    0x09, 0x00,
    // bPwrOn2PwrGood (2ms units), bHubContrCurrent (mA)
    1, 50,
    // DeviceRemovable (all of them), PortPwrCtrlMask (USB 1.1)
    0x00, 0xFF};

PioUsbHub &PioUsbHub::instance()
{
    static PioUsbHub hub;
    return hub;
}

PioUsbHub::PioUsbHub() : m_pipe(0)
{
}

bool PioUsbHub::has_ports() const
{
    return m_ports[0] != nullptr;
}

void PioUsbHub::create_ports()
{
    // Only once there's a hub, everything else asks running() every loop
    if (has_ports())
    {
        return;
    }
    for (uint8_t i = 0; i < HUB_PORTS; i++)
    {
        m_ports[i] = std::make_unique<Port>(i + 1);
        set_usb_port_backend(i + 1, &m_ports[i]->device);
    }
}

// Sets the PIO port up on core 1, so its interrupt runs there
static pio_usb_configuration_t s_start_config;
static void core1_start()
{
    pio_usb_mdev_init(&s_start_config);
}
static void core1_stop()
{
    pio_usb_mdev_deinit();
}

bool PioUsbHub::start(const pio_usb_configuration_t &config, int8_t pullup_pin)
{
    if (m_running)
    {
        stop();
    }
    create_ports();
    s_start_config = config;
    core1_run(core1_start);
    if (!pio_usb_mdev_initialized())
    {
        return false;
    }
    m_running = true;
    m_cfg_num = 0;
    m_reported = 0;
    m_last_frame_count = pio_usb_mdev_frame_count();
    m_last_frame_at = millis();
    m_pullup_pin = pullup_pin;
    if (m_pullup_pin >= 0)
    {
        gpio_init(m_pullup_pin);
        gpio_set_dir(m_pullup_pin, true);
        gpio_put(m_pullup_pin, 1);
    }
    return true;
}

void PioUsbHub::stop()
{
    if (!m_running)
    {
        return;
    }
    if (m_pullup_pin >= 0)
    {
        // Leaving the bus first, so the host doesn't see the hub go silent
        gpio_put(m_pullup_pin, 0);
        gpio_set_dir(m_pullup_pin, false);
        m_pullup_pin = -1;
    }
    core1_run(core1_stop);
    for (uint8_t number = 1; number <= HUB_PORTS; number++)
    {
        auto &p = port(number);
        p.device.unbind();
        p.has_key = false;
        p.status = p.change = 0;
        p.powered = p.resetting = p.connect_pending = false;
    }
    m_running = false;
    m_cfg_num = 0;
}

uint8_t PioUsbHub::port_of(const void *instance) const
{
    if (!instance || !has_ports())
    {
        return usb_port::NATIVE;
    }
    for (uint8_t number = 1; number <= HUB_PORTS; number++)
    {
        if (port(number).device.instance().get() == instance)
        {
            return number;
        }
    }
    return usb_port::NATIVE;
}

bool PioUsbHub::port_suspended(uint8_t number) const
{
    if (number < 1 || number > HUB_PORTS || !has_ports())
    {
        return false;
    }
    return m_bus_idle || (port(number).status & PORT_STAT_SUSPEND);
}

//--------------------------------------------------------------------+
// Ports
//--------------------------------------------------------------------+

void PioUsbHub::begin_rebuild()
{
    if (!has_ports())
    {
        return;
    }
    for (auto &p : m_ports)
    {
        p->bound_this_rebuild = false;
        p->claimed_this_rebuild = false;
    }
}

uint8_t PioUsbHub::claim_port(uint64_t key)
{
    if (!m_running || !has_ports())
    {
        return 0;
    }
    uint8_t found = 0;
    // The port it had, then an empty one, then one whose controller hasn't come back (yet)
    for (uint8_t number = 1; number <= HUB_PORTS && !found; number++)
    {
        const auto &p = port(number);
        if (!p.claimed_this_rebuild && p.has_key && p.key == key)
        {
            found = number;
        }
    }
    for (uint8_t number = 1; number <= HUB_PORTS && !found; number++)
    {
        const auto &p = port(number);
        if (!p.claimed_this_rebuild && !p.device.instance())
        {
            found = number;
        }
    }
    for (uint8_t number = 1; number <= HUB_PORTS && !found; number++)
    {
        if (!port(number).claimed_this_rebuild)
        {
            found = number;
        }
    }
    if (found)
    {
        auto &p = port(found);
        p.claimed_this_rebuild = true;
        p.key = key;
        p.has_key = true;
    }
    return found;
}

void PioUsbHub::bind(uint8_t number, std::shared_ptr<UsbDevice> instance)
{
    if (number < 1 || number > HUB_PORTS || !has_ports())
    {
        return;
    }
    auto &p = port(number);
    p.bound_this_rebuild = true;
    const bool was_attached = p.status & PORT_STAT_CONNECTION;
    if (!p.device.bind(instance))
    {
        // Took over in place, the host never notices
        return;
    }
    if (was_attached || p.connect_pending)
    {
        detach(number);
        p.connect_pending = true;
        p.connect_at = millis() + RECONNECT_MS;
    }
    else
    {
        attach(number);
    }
}

void PioUsbHub::end_rebuild()
{
    if (!has_ports())
    {
        return;
    }
    for (uint8_t number = 1; number <= HUB_PORTS; number++)
    {
        auto &p = port(number);
        if (!p.bound_this_rebuild && p.device.instance())
        {
            detach(number);
            p.connect_pending = false;
            p.device.unbind();
        }
    }
}

void PioUsbHub::attach(uint8_t number)
{
    auto &p = port(number);
    p.connect_pending = false;
    // Shows up once the host powers the port
    if (p.powered && p.device.instance() && !(p.status & PORT_STAT_CONNECTION))
    {
        p.status |= PORT_STAT_CONNECTION;
        p.change |= PORT_STAT_CONNECTION;
    }
}

void PioUsbHub::detach(uint8_t number)
{
    auto &p = port(number);
    pio_usb_mdev_slot_disable(number);
    p.device.reset();
    p.resetting = false;
    if (p.status & PORT_STAT_CONNECTION)
    {
        p.status &= ~(PORT_STAT_CONNECTION | PORT_STAT_ENABLE | PORT_STAT_SUSPEND | PORT_STAT_RESET);
        p.change |= PORT_STAT_CONNECTION;
    }
}

void PioUsbHub::power_off(uint8_t number)
{
    auto &p = port(number);
    pio_usb_mdev_slot_disable(number);
    p.device.reset();
    p.powered = false;
    p.resetting = false;
    p.status = 0;
}

bool PioUsbHub::set_port_feature(uint8_t number, uint16_t feature)
{
    auto &p = port(number);
    switch (feature)
    {
    case PORT_FEATURE_POWER:
        p.powered = true;
        p.status |= PORT_STAT_POWER;
        if (!p.connect_pending)
        {
            attach(number);
        }
        return true;
    case PORT_FEATURE_RESET:
        if (p.status & PORT_STAT_CONNECTION)
        {
            // Off the bus while it's reset, then it comes back at address 0
            pio_usb_mdev_slot_disable(number);
            p.device.reset();
            p.status |= PORT_STAT_RESET;
            p.status &= ~(PORT_STAT_ENABLE | PORT_STAT_SUSPEND);
            p.resetting = true;
            p.reset_at = millis();
        }
        return true;
    case PORT_FEATURE_SUSPEND:
        if (p.status & PORT_STAT_ENABLE)
        {
            p.status |= PORT_STAT_SUSPEND;
        }
        return true;
    case PORT_FEATURE_TEST:
    case PORT_FEATURE_INDICATOR:
        return true;
    default:
        return false;
    }
}

bool PioUsbHub::clear_port_feature(uint8_t number, uint16_t feature)
{
    auto &p = port(number);
    switch (feature)
    {
    case PORT_FEATURE_ENABLE:
        if (p.status & PORT_STAT_ENABLE)
        {
            pio_usb_mdev_slot_disable(number);
            p.device.reset();
            p.status &= ~(PORT_STAT_ENABLE | PORT_STAT_SUSPEND);
        }
        return true;
    case PORT_FEATURE_SUSPEND:
        if (p.status & PORT_STAT_SUSPEND)
        {
            p.status &= ~PORT_STAT_SUSPEND;
            p.change |= PORT_STAT_SUSPEND;
        }
        return true;
    case PORT_FEATURE_POWER:
        power_off(number);
        return true;
    case PORT_FEATURE_C_CONNECTION:
        p.change &= ~PORT_STAT_CONNECTION;
        break;
    case PORT_FEATURE_C_ENABLE:
        p.change &= ~PORT_STAT_ENABLE;
        break;
    case PORT_FEATURE_C_SUSPEND:
        p.change &= ~PORT_STAT_SUSPEND;
        break;
    case PORT_FEATURE_C_OVER_CURRENT:
        break;
    case PORT_FEATURE_C_RESET:
        p.change &= ~PORT_STAT_RESET;
        break;
    case PORT_FEATURE_INDICATOR:
        return true;
    default:
        return false;
    }
    // A change the host has seen to can be reported again
    if (!p.change)
    {
        m_reported &= ~(1u << number);
    }
    return true;
}

void PioUsbHub::finish_resets(uint32_t now)
{
    for (uint8_t number = 1; number <= HUB_PORTS; number++)
    {
        auto &p = port(number);
        if (p.connect_pending && static_cast<int32_t>(now - p.connect_at) >= 0)
        {
            attach(number);
        }
        if (!p.resetting || now - p.reset_at < PORT_RESET_MS)
        {
            continue;
        }
        p.resetting = false;
        if (!(p.status & PORT_STAT_CONNECTION))
        {
            continue;
        }
        // Only the device that was just reset may answer on address 0
        for (uint8_t other = 0; other < PIO_USB_MDEV_SLOT_CNT; other++)
        {
            if (other != number && pio_usb_mdev_slot_address(other) == 0)
            {
                pio_usb_mdev_slot_disable(other);
            }
        }
        p.device.reset();
        pio_usb_mdev_slot_enable(number, 0);
        p.status &= ~PORT_STAT_RESET;
        p.status |= PORT_STAT_ENABLE;
        p.change |= PORT_STAT_RESET;
    }
}

void PioUsbHub::update_suspend(uint32_t now)
{
    const uint32_t frames = pio_usb_mdev_frame_count();
    if (frames != m_last_frame_count)
    {
        m_last_frame_count = frames;
        m_last_frame_at = now;
    }
    m_bus_idle = now - m_last_frame_at > BUS_IDLE_MS;
    for (uint8_t number = 1; number <= HUB_PORTS; number++)
    {
        port(number).device.set_suspended(port_suspended(number));
    }
}

void PioUsbHub::send_status_change(uint32_t now)
{
    if (!m_cfg_num || pio_usb_mdev_busy(0, HUB_EP_STATUS))
    {
        return;
    }
    uint8_t changes = 0;
    for (uint8_t number = 1; number <= HUB_PORTS; number++)
    {
        if (port(number).change)
        {
            changes |= 1u << number;
        }
    }
    // Something the host hasn't been told about yet, or hasn't cleared for a while
    if (!changes || (!(changes & ~m_reported) && now - m_reported_at < CHANGE_REPEAT_MS))
    {
        return;
    }
    m_change_report = changes;
    if (pio_usb_mdev_transfer(0, HUB_EP_STATUS, &m_change_report, 1))
    {
        m_reported |= changes;
        m_reported_at = now;
    }
}

//--------------------------------------------------------------------+
// Hub device
//--------------------------------------------------------------------+

void PioUsbHub::handle_bus_reset()
{
    // A reset hub starts over with its ports unpowered. Whatever was bound stays
    // bound, and shows up again once the host powers the ports.
    m_cfg_num = 0;
    m_remote_wakeup_en = false;
    m_reported = 0;
    m_pipe.setup_received({});
    for (uint8_t number = 1; number <= HUB_PORTS; number++)
    {
        power_off(number);
        port(number).change = 0;
    }
}

bool PioUsbHub::hub_class_request(const tusb_control_request_t &request)
{
    const uint8_t recipient = request.bmRequestType_bit.recipient;
    const uint8_t number = request.wIndex & 0xff;
    switch (request.bRequest)
    {
    case HUB_REQ_GET_DESCRIPTOR:
        if (recipient != TUSB_REQ_RCPT_DEVICE || (request.wValue >> 8) != HUB_DESC_TYPE)
        {
            return false;
        }
        return m_pipe.xfer(&request, (void *)hub_class_descriptor, sizeof(hub_class_descriptor));
    case HUB_REQ_GET_STATUS:
        if (recipient == TUSB_REQ_RCPT_DEVICE)
        {
            // Never over current, and local power never changes
            memset(m_reply, 0, sizeof(m_reply));
            return m_pipe.xfer(&request, m_reply, 4);
        }
        if (recipient == TUSB_REQ_RCPT_OTHER && number >= 1 && number <= HUB_PORTS)
        {
            const auto &p = port(number);
            m_reply[0] = p.status & 0xff;
            m_reply[1] = p.status >> 8;
            m_reply[2] = p.change & 0xff;
            m_reply[3] = p.change >> 8;
            return m_pipe.xfer(&request, m_reply, 4);
        }
        return false;
    case HUB_REQ_SET_FEATURE:
    case HUB_REQ_CLEAR_FEATURE: {
        bool ok;
        if (recipient == TUSB_REQ_RCPT_DEVICE)
        {
            // C_HUB_LOCAL_POWER and C_HUB_OVER_CURRENT, neither of which ever happens
            ok = true;
        }
        else if (recipient == TUSB_REQ_RCPT_OTHER && number >= 1 && number <= HUB_PORTS)
        {
            ok = request.bRequest == HUB_REQ_SET_FEATURE ? set_port_feature(number, request.wValue)
                                                         : clear_port_feature(number, request.wValue);
        }
        else
        {
            return false;
        }
        return ok && m_pipe.status(&request);
    }
    default:
        return false;
    }
}

bool PioUsbHub::process_request(const tusb_control_request_t &request)
{
    if (request.bmRequestType_bit.type == TUSB_REQ_TYPE_CLASS)
    {
        return hub_class_request(request);
    }
    if (request.bmRequestType_bit.type != TUSB_REQ_TYPE_STANDARD)
    {
        return false;
    }
    switch (request.bmRequestType_bit.recipient)
    {
    case TUSB_REQ_RCPT_DEVICE:
        switch (request.bRequest)
        {
        case TUSB_REQ_SET_ADDRESS:
            pio_usb_mdev_set_address(0, request.wValue & 0x7f);
            return m_pipe.status(&request);
        case TUSB_REQ_GET_DESCRIPTOR: {
            const uint8_t type = request.wValue >> 8;
            if (type == TUSB_DESC_DEVICE)
            {
                return m_pipe.xfer(&request, (void *)&hub_device_descriptor, sizeof(hub_device_descriptor));
            }
            if (type == TUSB_DESC_CONFIGURATION && (request.wValue & 0xff) == 0)
            {
                return m_pipe.xfer(&request, (void *)hub_config_descriptor, sizeof(hub_config_descriptor));
            }
            if (type == HUB_DESC_TYPE)
            {
                // Some hosts ask for it as a standard request
                return m_pipe.xfer(&request, (void *)hub_class_descriptor, sizeof(hub_class_descriptor));
            }
            return false;
        }
        case TUSB_REQ_GET_CONFIGURATION:
            m_reply[0] = m_cfg_num;
            return m_pipe.xfer(&request, m_reply, 1);
        case TUSB_REQ_SET_CONFIGURATION: {
            const uint8_t cfg = request.wValue & 0xff;
            if (cfg > 1)
            {
                return false;
            }
            pio_usb_mdev_endpoint_close_all(0);
            m_reported = 0;
            if (cfg)
            {
                const uint8_t *ep_desc = hub_config_descriptor + 9 + 9;
                if (!pio_usb_mdev_endpoint_open(0, ep_desc))
                {
                    return false;
                }
            }
            m_cfg_num = cfg;
            return m_pipe.status(&request);
        }
        case TUSB_REQ_GET_STATUS:
            m_reply[0] = m_remote_wakeup_en ? 2 : 0;
            m_reply[1] = 0;
            return m_pipe.xfer(&request, m_reply, 2);
        case TUSB_REQ_SET_FEATURE:
        case TUSB_REQ_CLEAR_FEATURE:
            if (request.wValue != TUSB_REQ_FEATURE_REMOTE_WAKEUP)
            {
                return false;
            }
            m_remote_wakeup_en = request.bRequest == TUSB_REQ_SET_FEATURE;
            return m_pipe.status(&request);
        default:
            return false;
        }
    case TUSB_REQ_RCPT_INTERFACE:
        if ((request.wIndex & 0xff) != 0 || !m_cfg_num)
        {
            return false;
        }
        switch (request.bRequest)
        {
        case TUSB_REQ_GET_INTERFACE:
            m_reply[0] = 0;
            return m_pipe.xfer(&request, m_reply, 1);
        case TUSB_REQ_SET_INTERFACE:
            return request.wValue == 0 && m_pipe.status(&request);
        case TUSB_REQ_GET_STATUS:
            m_reply[0] = m_reply[1] = 0;
            return m_pipe.xfer(&request, m_reply, 2);
        default:
            return false;
        }
    case TUSB_REQ_RCPT_ENDPOINT: {
        const uint8_t ep_addr = request.wIndex & 0xff;
        switch (request.bRequest)
        {
        case TUSB_REQ_GET_STATUS:
            m_reply[0] = pio_usb_mdev_stalled(0, ep_addr) ? 1 : 0;
            m_reply[1] = 0;
            return m_pipe.xfer(&request, m_reply, 2);
        case TUSB_REQ_CLEAR_FEATURE:
        case TUSB_REQ_SET_FEATURE:
            if (request.wValue != TUSB_REQ_FEATURE_EDPT_HALT)
            {
                return false;
            }
            if (request.bRequest == TUSB_REQ_CLEAR_FEATURE)
            {
                pio_usb_mdev_clear_stall(0, ep_addr);
            }
            else
            {
                pio_usb_mdev_stall(0, ep_addr);
            }
            return m_pipe.status(&request);
        default:
            return false;
        }
    }
    default:
        return false;
    }
}

void PioUsbHub::handle_setup(const tusb_control_request_t &request)
{
    m_pipe.setup_received(request);
    if (!process_request(request))
    {
        m_pipe.stall();
    }
}

void PioUsbHub::handle_xfer_complete(uint8_t ep_addr, uint16_t len)
{
    if ((ep_addr & 0x0f) == 0)
    {
        m_pipe.xfer_complete(ep_addr, len);
    }
    // A finished status change report needs nothing, the next goes out when there's something new
}

void PioUsbHub::task()
{
    if (!m_running)
    {
        return;
    }
    pio_usb_mdev_event_t event;
    while (pio_usb_mdev_pop_event(&event))
    {
        switch (event.type)
        {
        case PIO_USB_MDEV_EVENT_BUS_RESET:
            handle_bus_reset();
            break;
        case PIO_USB_MDEV_EVENT_SETUP: {
            tusb_control_request_t request;
            memcpy(&request, event.setup, sizeof(request));
            if (event.slot == 0)
            {
                handle_setup(request);
            }
            else if (event.slot <= HUB_PORTS)
            {
                port(event.slot).device.handle_setup(request);
            }
            break;
        }
        case PIO_USB_MDEV_EVENT_XFER_COMPLETE:
            if (event.slot == 0)
            {
                handle_xfer_complete(event.ep_addr, event.len);
            }
            else if (event.slot <= HUB_PORTS)
            {
                port(event.slot).device.handle_xfer_complete(event.ep_addr, event.len);
            }
            break;
        }
    }
    const uint32_t now = millis();
    finish_resets(now);
    update_suspend(now);
    send_status_change(now);
}
