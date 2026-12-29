#include "devices/bt/host/skylanders_host.hpp"
#include "devices/bt/bluetooth_stack.hpp"
#include "btstack.h"

void BleSkylandersGamepadHost::handle_report(const uint8_t *data, uint16_t len)
{
    if (len == sizeof(m_report))
    {
        memcpy(m_report, data, sizeof(m_report));
    }
}

void BleSkylandersPortalHost::handle_report(const uint8_t *data, uint16_t len)
{
    if (len)
    {
        m_received.push(skylanders_message(data, len));
    }
}

// gatt_client_is_ready says when a write is done, and a game asks again if one failed
static void portal_written(uint8_t, uint16_t, uint8_t *, uint16_t)
{
}

void BleSkylandersPortalHost::update(bool full_poll, bool send_events)
{
    BluetoothHostInterface::update(full_poll, send_events);
    BtStackLock lock;
    while (const SkylandersMessage *message = m_received.front())
    {
        m_portal.receive(*message);
        m_received.pop();
    }
    const SkylandersMessage *message = m_portal.to_portal.front();
    if (!message)
    {
        return;
    }
    if (message->data[0] == 'M')
    {
        // Audio isn't sent to it, so don't hold on to any
        m_portal.audio.requested(false);
    }
    // One at a time, and not while the last is still being read from m_out
    if (!gatt_client_is_ready(m_con_handle))
    {
        return;
    }
    memcpy(m_out, message->data, sizeof(m_out));
    if (gatt_client_write_value_of_characteristic(portal_written, m_con_handle, m_out_handle, sizeof(m_out), m_out) ==
        ERROR_CODE_SUCCESS)
    {
        m_portal.to_portal.pop();
    }
}
