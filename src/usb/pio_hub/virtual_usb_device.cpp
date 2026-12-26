#include "usb/pio_hub/virtual_usb_device.hpp"
#include <string.h>
#include <pico/unique_id.h>
#include "emulation/usb/device.hpp"
#include "emulation/usb/usb_descriptors.h"
#include "managers/config_manager.hpp"
#include "profiles/profile.hpp"
#include "pio_usb_multi_device.h"

// The native port's device descriptor, which each device fills in the same way
extern tusb_desc_device_t desc_device_init;

// For comparing descriptors when an instance is swapped in, only ever used on core 0
static uint8_t s_scratch[512];

VirtualUsbDevice::VirtualUsbDevice(uint8_t port) : m_port(port), m_pipe(port)
{
}

// Each port is one profile's controller, so its name tells the ports apart better than the
// device name they all share
static void product_name(const UsbDevice *instance, char (&out)[sizeof(Profile::name)])
{
    const char *name = nullptr;
    if (instance && !instance->profiles.empty() && instance->profiles.front()->name[0])
    {
        name = instance->profiles.front()->name;
    }
    else
    {
        name = ConfigManager::instance().get_device_name();
    }
    strncpy(out, name ? name : "Santroller", sizeof(out) - 1);
    out[sizeof(out) - 1] = '\0';
}

size_t VirtualUsbDevice::device_descriptor(UsbDevice &instance, uint8_t *out)
{
    tusb_desc_device_t desc = desc_device_init;
    instance.device_descriptor(&desc);
    desc.bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE;
    memcpy(out, &desc, sizeof(desc));
    return sizeof(desc);
}

size_t VirtualUsbDevice::config_descriptor(UsbDevice &instance, uint8_t *out, size_t size)
{
    if (size < sizeof(tusb_desc_configuration_t))
    {
        return 0;
    }
    size_t len = sizeof(tusb_desc_configuration_t);
    len += instance.config_descriptor(out + len, size - len);
    auto *config = (tusb_desc_configuration_t *)out;
    config->bLength = sizeof(tusb_desc_configuration_t);
    config->bDescriptorType = TUSB_DESC_CONFIGURATION;
    config->wTotalLength = len;
    config->bNumInterfaces = instance.interface_count();
    config->bConfigurationValue = 1;
    config->iConfiguration = 0;
    config->bmAttributes = TU_BIT(7) | TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP;
    config->bMaxPower = 50;
    return len;
}

bool VirtualUsbDevice::bind(std::shared_ptr<UsbDevice> instance)
{
    // Kept here, as a reload frees the old instance's profiles before it is replaced. A host only reads it
    // when enumerating, but a new name alone doesn't make it enumerate again: profiles switched by a
    // shortcut (as layers) would drop the controller every time
    product_name(instance.get(), m_product);
    if (!m_instance || !instance)
    {
        unbind();
        m_instance = instance;
        return true;
    }
    if (instance == m_instance)
    {
        return false;
    }
    // Taking over in place needs the host's view of the device to stay the same
    size_t old_len, new_len;
    {
        UsbPortScope scope(m_port);
        old_len = device_descriptor(*m_instance, s_scratch);
        old_len += config_descriptor(*m_instance, s_scratch + old_len, sizeof(s_scratch) - old_len);
        new_len = device_descriptor(*instance, m_desc);
        new_len += config_descriptor(*instance, m_desc + new_len, sizeof(m_desc) - new_len);
    }
    const bool same = old_len == new_len && memcmp(s_scratch, m_desc, new_len) == 0;
    if (!same)
    {
        unbind();
        m_instance = instance;
        return true;
    }
    const bool configured = m_cfg_num != 0;
    close_endpoints();
    m_instance = instance;
    if (configured && !open_interfaces())
    {
        // Couldn't take over, so let the host start over with it
        m_cfg_num = 0;
        return true;
    }
    return false;
}

void VirtualUsbDevice::unbind()
{
    close_endpoints();
    m_cfg_num = 0;
    m_instance.reset();
}

void VirtualUsbDevice::reset()
{
    close_endpoints();
    m_cfg_num = 0;
    m_remote_wakeup_en = false;
    m_suspended = false;
    m_pipe.setup_received({});
}

void VirtualUsbDevice::close_endpoints()
{
    pio_usb_mdev_endpoint_close_all(m_port);
    for (uint8_t num = 1; num < 16; num++)
    {
        m_ep[num][0] = {};
        m_ep[num][1] = {};
    }
}

void VirtualUsbDevice::handle_setup(const tusb_control_request_t &request)
{
    m_pipe.setup_received(request);
    UsbPortScope scope(m_port);
    if (!m_instance || !process_request(request))
    {
        m_pipe.stall();
    }
}

void VirtualUsbDevice::handle_xfer_complete(uint8_t ep_addr, uint16_t len)
{
    UsbPortScope scope(m_port);
    if ((ep_addr & 0x0f) == 0)
    {
        m_pipe.xfer_complete(ep_addr, len);
        return;
    }
    ep_state(ep_addr).busy = false;
    if (m_instance)
    {
        m_instance->interrupt_xfer(ep_addr, XFER_RESULT_SUCCESS, len);
    }
}

bool VirtualUsbDevice::instance_control_cb(void *context, uint8_t stage, const tusb_control_request_t *request)
{
    auto *self = static_cast<VirtualUsbDevice *>(context);
    return self->m_instance && self->m_instance->control_transfer(stage, request);
}

bool VirtualUsbDevice::forward_to_instance(const tusb_control_request_t &request)
{
    m_pipe.set_callback(instance_control_cb, this);
    return m_instance->control_transfer(CONTROL_STAGE_SETUP, &request);
}

bool VirtualUsbDevice::process_request(const tusb_control_request_t &request)
{
    const auto type = request.bmRequestType_bit.type;
    switch (request.bmRequestType_bit.recipient)
    {
    case TUSB_REQ_RCPT_DEVICE:
        if (type != TUSB_REQ_TYPE_STANDARD)
        {
            // The native port's vendor requests are all about the PC and its config tool
            return false;
        }
        switch (request.bRequest)
        {
        case TUSB_REQ_SET_ADDRESS:
            // Takes effect once the status stage has gone through
            pio_usb_mdev_set_address(m_port, request.wValue & 0x7f);
            return m_pipe.status(&request);
        case TUSB_REQ_GET_CONFIGURATION:
            m_reply[0] = m_cfg_num;
            return m_pipe.xfer(&request, m_reply, 1);
        case TUSB_REQ_SET_CONFIGURATION:
            if (!set_configuration(request.wValue & 0xff))
            {
                return false;
            }
            return m_pipe.status(&request);
        case TUSB_REQ_GET_DESCRIPTOR:
            return get_descriptor(request);
        case TUSB_REQ_GET_STATUS:
            // Bus powered, and whether the host let us wake it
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
    case TUSB_REQ_RCPT_INTERFACE: {
        const uint8_t itf = request.wIndex & 0xff;
        if (!m_cfg_num && type == TUSB_REQ_TYPE_STANDARD && request.bRequest != TUSB_REQ_GET_DESCRIPTOR)
        {
            return false;
        }
        if (itf >= m_instance->interface_count())
        {
            return false;
        }
        if (forward_to_instance(request))
        {
            return true;
        }
        if (type != TUSB_REQ_TYPE_STANDARD)
        {
            return false;
        }
        // What tinyusb answers for itself when the class doesn't
        m_pipe.set_callback(nullptr, nullptr);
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
    }
    case TUSB_REQ_RCPT_ENDPOINT: {
        const uint8_t ep_addr = request.wIndex & 0xff;
        if (type != TUSB_REQ_TYPE_STANDARD)
        {
            return forward_to_instance(request);
        }
        switch (request.bRequest)
        {
        case TUSB_REQ_GET_STATUS:
            m_reply[0] = pio_usb_mdev_stalled(m_port, ep_addr) ? 1 : 0;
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
                pio_usb_mdev_clear_stall(m_port, ep_addr);
            }
            else
            {
                pio_usb_mdev_stall(m_port, ep_addr);
                ep_state(ep_addr).busy = false;
            }
            // Like tinyusb, the class hears about it too, but it's always acked
            m_instance->control_transfer(CONTROL_STAGE_SETUP, &request);
            m_pipe.set_callback(nullptr, nullptr);
            if (!m_pipe.in_busy())
            {
                m_pipe.status(&request);
            }
            return true;
        default:
            return false;
        }
    }
    default:
        return false;
    }
}

bool VirtualUsbDevice::get_descriptor(const tusb_control_request_t &request)
{
    const uint8_t desc_type = request.wValue >> 8;
    const uint8_t desc_index = request.wValue & 0xff;
    if (request.bmRequestType_bit.recipient == TUSB_REQ_RCPT_INTERFACE)
    {
        return false;
    }
    switch (desc_type)
    {
    case TUSB_DESC_DEVICE: {
        size_t len = device_descriptor(*m_instance, m_desc);
        return m_pipe.xfer(&request, m_desc, len);
    }
    case TUSB_DESC_CONFIGURATION: {
        if (desc_index != 0)
        {
            return false;
        }
        size_t len = config_descriptor(*m_instance, m_desc, sizeof(m_desc));
        return m_pipe.xfer(&request, m_desc, len);
    }
    case TUSB_DESC_STRING:
        return string_descriptor(desc_index);
    default:
        // Full speed only, so no qualifier, and no BOS
        return false;
    }
}

bool VirtualUsbDevice::string_descriptor(uint8_t index)
{
    const auto &request = m_pipe.request();
    char text[sizeof(m_str) / sizeof(m_str[0])];
    const char *str = nullptr;
    size_t chr_count;
    if (index == STRID_LANGID)
    {
        m_str[1] = 0x0409;
        chr_count = 1;
    }
    else
    {
        auto &config = ConfigManager::instance();
        switch (index)
        {
        case STRID_MANUFACTURER:
            str = config.get_manufacturer_name() ? config.get_manufacturer_name() : "sanjay900";
            break;
        case STRID_PRODUCT:
            str = m_product;
            break;
        case STRID_SERIAL: {
            // Each port its own serial, as a console can tell controllers apart by it
            char id[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];
            pico_get_unique_board_id_string(id, sizeof(id));
            snprintf(text, sizeof(text), "%s-%u", id, m_port);
            str = text;
            break;
        }
        default:
            if (index >= STRID_COUNT && m_instance->device_name(index, text))
            {
                str = text;
            }
            break;
        }
        if (!str)
        {
            return false;
        }
        chr_count = strlen(str);
        const size_t max_count = sizeof(m_str) / sizeof(m_str[0]) - 1;
        if (chr_count > max_count)
        {
            chr_count = max_count;
        }
        for (size_t i = 0; i < chr_count; i++)
        {
            m_str[1 + i] = str[i];
        }
    }
    m_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * chr_count + 2));
    return m_pipe.xfer(&request, m_str, 2 * chr_count + 2);
}

bool VirtualUsbDevice::open_interfaces()
{
    UsbPortScope scope(m_port);
    const size_t total = config_descriptor(*m_instance, m_desc, sizeof(m_desc));
    const uint8_t *p = m_desc + sizeof(tusb_desc_configuration_t);
    const uint8_t *end = m_desc + total;
    while (p + 1 < end && p[0])
    {
        if (p[1] == TUSB_DESC_INTERFACE && ((const tusb_desc_interface_t *)p)->bAlternateSetting == 0)
        {
            const uint16_t len = m_instance->open((const tusb_desc_interface_t *)p, end - p);
            if (len)
            {
                p += len;
                continue;
            }
        }
        p += p[0];
    }
    return true;
}

bool VirtualUsbDevice::set_configuration(uint8_t cfg_num)
{
    if (m_cfg_num)
    {
        close_endpoints();
        m_cfg_num = 0;
    }
    if (!cfg_num)
    {
        return true;
    }
    if (cfg_num != 1 || !open_interfaces())
    {
        return false;
    }
    m_cfg_num = cfg_num;
    return true;
}

bool VirtualUsbDevice::control_xfer(const tusb_control_request_t *request, void *buffer, uint16_t len)
{
    return m_pipe.xfer(request, buffer, len);
}

bool VirtualUsbDevice::control_status(const tusb_control_request_t *request)
{
    return m_pipe.status(request);
}

bool VirtualUsbDevice::edpt_open(const tusb_desc_endpoint_t *desc_ep)
{
    if (!pio_usb_mdev_endpoint_open(m_port, (const uint8_t *)desc_ep))
    {
        return false;
    }
    ep_state(desc_ep->bEndpointAddress) = {};
    return true;
}

bool VirtualUsbDevice::open_edpt_pair(const uint8_t *p_desc, uint8_t ep_count, uint8_t xfer_type, uint8_t *ep_out, uint8_t *ep_in)
{
    for (uint8_t i = 0; i < ep_count; i++)
    {
        const auto *desc_ep = (const tusb_desc_endpoint_t *)p_desc;
        if (desc_ep->bDescriptorType != TUSB_DESC_ENDPOINT || desc_ep->bmAttributes.xfer != xfer_type)
        {
            return false;
        }
        if (!edpt_open(desc_ep))
        {
            return false;
        }
        if (tu_edpt_dir(desc_ep->bEndpointAddress) == TUSB_DIR_IN)
        {
            *ep_in = desc_ep->bEndpointAddress;
        }
        else
        {
            *ep_out = desc_ep->bEndpointAddress;
        }
        p_desc = tu_desc_next(p_desc);
    }
    return true;
}

bool VirtualUsbDevice::edpt_xfer(uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes)
{
    auto &state = ep_state(ep_addr);
    if (state.busy)
    {
        return false;
    }
    state.busy = true;
    state.claimed = false;
    if (!pio_usb_mdev_transfer(m_port, ep_addr, buffer, total_bytes))
    {
        state.busy = false;
        return false;
    }
    return true;
}

bool VirtualUsbDevice::edpt_busy(uint8_t ep_addr)
{
    return ep_state(ep_addr).busy;
}

bool VirtualUsbDevice::edpt_claim(uint8_t ep_addr)
{
    auto &state = ep_state(ep_addr);
    if (state.busy || state.claimed)
    {
        return false;
    }
    state.claimed = true;
    return true;
}

bool VirtualUsbDevice::edpt_release(uint8_t ep_addr)
{
    auto &state = ep_state(ep_addr);
    if (state.busy || !state.claimed)
    {
        return false;
    }
    state.claimed = false;
    return true;
}

void VirtualUsbDevice::edpt_stall(uint8_t ep_addr)
{
    if ((ep_addr & 0x0f) == 0)
    {
        m_pipe.stall();
        return;
    }
    pio_usb_mdev_stall(m_port, ep_addr);
    ep_state(ep_addr).busy = false;
}

bool VirtualUsbDevice::edpt_stalled(uint8_t ep_addr)
{
    return pio_usb_mdev_stalled(m_port, ep_addr);
}

void VirtualUsbDevice::edpt_abort(uint8_t ep_addr)
{
    // The stall drops the transfer and the clear leaves the endpoint idle. This resets the data toggle too
    pio_usb_mdev_stall(m_port, ep_addr);
    pio_usb_mdev_clear_stall(m_port, ep_addr);
    ep_state(ep_addr) = {};
}
