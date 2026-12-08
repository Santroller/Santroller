#include "devices/xbox360_rf.hpp"
#include "commands.pb.h"

Xbox360RfDevice::Xbox360RfDevice(proto_Xbox360RfDevice device, uint16_t id) : LedDevice(id, LED_COUNT, false, false), m_device(device), m_rf(device.dataPin, device.clockPin, device.type == Xbox360RfSlim), m_sync(device.has_syncPin ? device.syncPin : -1)
{
    led_state = &m_led_bits;
    prev_led_state = &m_prev_led_bits;
}

void Xbox360RfDevice::begin()
{
    m_sync.begin();
    m_rf.begin();
}

void Xbox360RfDevice::end(bool full)
{
    m_rf.end();
    m_sync.end();
}

void Xbox360RfDevice::update(bool full_poll, bool send_events)
{
    if (m_sync.pressed())
    {
        m_rf.send_sync();
    }
    m_rf.set_leds(m_led_bits & 0x0F, (m_led_bits >> 4) & 0x0F);
    m_rf.tick();
}

bool Xbox360RfDevice::matches_reload_config(const proto_Device &config) const
{
    if (config.which_device != proto_Device_xbox360Rf_tag)
    {
        return false;
    }
    const proto_Xbox360RfDevice &device = config.device.xbox360Rf;
    return m_device.type == device.type && m_device.dataPin == device.dataPin &&
           m_device.clockPin == device.clockPin && m_device.has_syncPin == device.has_syncPin &&
           (!device.has_syncPin || m_device.syncPin == device.syncPin);
}

bool Xbox360RfDevice::using_pin(uint8_t pin)
{
    return pin == m_device.dataPin || pin == m_device.clockPin || m_sync.using_pin(pin);
}

void Xbox360RfDevice::handle_command(proto_Command command)
{
    if (command.which_command == proto_Command_scan_tag)
    {
        m_rf.send_sync();
    }
}
