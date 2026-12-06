#include "devices/xbox_one_auth.hpp"
#include "usb/auth_broker.h"
#include "events.pb.h"
#include "emulation/usb/hid_device.h"

static constexpr uint16_t gip_max_chunk = 0x3A;

XboxOneAuthDevice::XboxOneAuthDevice(proto_XboxOneAuthDevice device, uint16_t id)
    : Device(id),
      m_chip(device.i2c.block, device.i2c.sda, device.i2c.scl, device.i2c.clock, device.has_resetPin && device.resetPin >= 0 ? device.resetPin : -1),
      m_device(device)
{
}

void XboxOneAuthDevice::begin()
{
    m_lastConnected = false;
    m_chip.begin();
}

void XboxOneAuthDevice::end(bool full)
{
    if (m_registered)
    {
        auth_broker.remove_signer(ModeXboxOne, this);
        m_registered = false;
    }
    m_chip.end();
}

void XboxOneAuthDevice::handle_auth(XGIPProtocol *packet)
{
    // Control packets (data[0] == 1) and unsupported types are rejected by request()
    if (!m_chip.request(packet->getData(), packet->getDataLength()))
        return;
    m_req_command = packet->getCommand();
    m_req_sequence = packet->getSequence();
    m_req_ack = packet->getPacketAck();
}

void XboxOneAuthDevice::update(bool full_poll, bool send_events)
{
    m_chip.tick();
    bool connected = m_chip.is_ready();
    if (m_lastConnected != connected || full_poll)
    {
        m_lastConnected = connected;
        proto_Event event = {which_event : proto_Event_device_tag, event : {device : {m_id, m_lastConnected}}};
        HIDConfigDevice::send_event(event, true);
    }
    // Only a signer once the chip has answered. It does nothing else, so it takes over from any controller
    if (m_chip.is_ready() && !m_registered)
    {
        auth_broker.add_signer(
            ModeXboxOne, this, [this](XGIPProtocol *packet) { handle_auth(packet); },
            [](const void *) { return AuthBroker::SIGNER_DEDICATED; });
        m_registered = true;
    }
    if (m_chip.has_response())
    {
        m_chip.clear_response();
        uint16_t len = m_chip.response_length();
        m_reply.reset();
        m_reply.setAttributes(m_req_command, m_req_sequence, 1, len > gip_max_chunk, m_req_ack);
        m_reply.setData(m_chip.response(), len);
        auth_broker.forward_auth_response(ModeXboxOne, &m_reply);
    }
}

bool XboxOneAuthDevice::using_pin(uint8_t pin)
{
    return pin == m_device.i2c.scl || pin == m_device.i2c.sda || (m_device.has_resetPin && m_device.resetPin >= 0 && pin == m_device.resetPin);
}
