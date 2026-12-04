#include "usb/pio_hub/control_pipe.hpp"
#include <algorithm>
#include <string.h>
#include "pio_usb_multi_device.h"

void ControlPipe::setup_received(const tusb_control_request_t &request)
{
    m_request = request;
    m_buffer = nullptr;
    m_data_len = 0;
    m_total_xferred = 0;
    m_callback = nullptr;
    m_context = nullptr;
}

void ControlPipe::set_callback(Callback callback, void *context)
{
    m_callback = callback;
    m_context = context;
}

bool ControlPipe::in_busy() const
{
    return pio_usb_mdev_busy(m_slot, 0x80);
}

bool ControlPipe::data_stage_xact()
{
    uint16_t const xact_len = std::min<uint16_t>(m_data_len - m_total_xferred, CFG_TUD_ENDPOINT0_SIZE);
    uint8_t ep_addr = 0x00;
    if (m_request.bmRequestType_bit.direction == TUSB_DIR_IN)
    {
        ep_addr = 0x80;
        if (xact_len)
        {
            memcpy(m_ep_buf, m_buffer + m_total_xferred, xact_len);
        }
    }
    return pio_usb_mdev_transfer(m_slot, ep_addr, xact_len ? m_ep_buf : nullptr, xact_len);
}

bool ControlPipe::status_stage_xact()
{
    // The other way to the data stage, or IN when there wasn't one
    uint8_t const ep_addr = m_request.bmRequestType_bit.direction == TUSB_DIR_IN && m_request.wLength ? 0x00 : 0x80;
    return pio_usb_mdev_transfer(m_slot, ep_addr, nullptr, 0);
}

bool ControlPipe::xfer(const tusb_control_request_t *request, void *buffer, uint16_t len)
{
    if (request)
    {
        m_request = *request;
    }
    m_buffer = (uint8_t *)buffer;
    m_total_xferred = 0;
    m_data_len = std::min<uint16_t>(len, m_request.wLength);
    if (m_request.wLength > 0)
    {
        if (m_data_len > 0 && !buffer)
        {
            return false;
        }
        return data_stage_xact();
    }
    return status_stage_xact();
}

bool ControlPipe::status(const tusb_control_request_t *request)
{
    if (request)
    {
        m_request = *request;
    }
    m_buffer = nullptr;
    m_data_len = 0;
    m_total_xferred = 0;
    return status_stage_xact();
}

void ControlPipe::stall()
{
    pio_usb_mdev_stall(m_slot, 0x00);
    pio_usb_mdev_stall(m_slot, 0x80);
    m_callback = nullptr;
}

void ControlPipe::xfer_complete(uint8_t ep_addr, uint16_t len)
{
    const bool data_dir_in = m_request.bmRequestType_bit.direction == TUSB_DIR_IN;
    const bool ep_in = (ep_addr & 0x80) != 0;
    // The status stage goes the other way to the data stage, and is IN when there was no data stage
    const bool status_stage = m_request.wLength == 0 ? ep_in : (ep_in != data_dir_in);
    if (status_stage)
    {
        if (m_callback)
        {
            m_callback(m_context, CONTROL_STAGE_ACK, &m_request);
        }
        return;
    }

    if (!data_dir_in && len)
    {
        // Never past the end of what the handler asked for
        uint16_t const copy = std::min<uint16_t>(len, m_data_len - m_total_xferred);
        if (m_buffer && copy)
        {
            memcpy(m_buffer + m_total_xferred, m_ep_buf, copy);
        }
    }
    m_total_xferred += len;

    if (m_request.wLength == m_total_xferred || len < CFG_TUD_ENDPOINT0_SIZE)
    {
        bool ok = true;
        if (m_callback)
        {
            ok = m_callback(m_context, CONTROL_STAGE_DATA, &m_request);
        }
        if (ok)
        {
            status_stage_xact();
        }
        else
        {
            stall();
        }
    }
    else
    {
        data_stage_xact();
    }
}
