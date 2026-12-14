#include "devices/xbox360_rf.hpp"
#include "commands.pb.h"
#include "devices/usb/host/xinput_wireless_status.hpp"
#include "utils.h"
#include <stdio.h>

Xbox360RfDevice::Xbox360RfDevice(proto_Xbox360RfDevice device, uint16_t id) : LedDevice(id, LED_COUNT, false, false), m_device(device), m_rf(device.dataPin, device.clockPin, device.type == Xbox360RfSlim), m_sync(device.has_syncPin ? device.syncPin : -1)
{
    led_state = &m_led_bits;
    prev_led_state = &m_prev_led_bits;
}

void Xbox360RfDevice::begin()
{
    m_sync.begin();
    // init only once the module has had time to power up, see update
    m_rf.begin(false);
    m_receiver_generation = xinput_wireless_receiver_generation();
    m_init_at = millis() + INIT_DELAY_MS;
    m_init_pending = true;
    m_link_events = xinput_wireless_link_events();
}

void Xbox360RfDevice::end(bool full)
{
    m_rf.end();
    m_sync.end();
}

void Xbox360RfDevice::update(bool full_poll, bool send_events)
{
    // The module clocks in init sent within a few seconds of powering up and ignores it, leaving sync and the
    // ring dead (pads it already knows still link): X821257 did at ~2.5s, took it at 10s. Its receiver
    // enumerating means it just got power, so init once, a while after that. Without a receiver (or one already
    // up) it's a while after begin.
    const uint32_t generation = xinput_wireless_receiver_generation();
    const uint32_t now = millis();
    if (generation != m_receiver_generation)
    {
        m_receiver_generation = generation;
        m_receiver_up_at = now;
        m_init_at = now + INIT_DELAY_MS;
        m_init_pending = true;
    }
    if (m_init_pending && (int32_t)(now - m_init_at) >= 0)
    {
        m_init_pending = false;
        printf("xbox360 rf: receiver up @%lu, init\r\n", (unsigned long)m_receiver_up_at);
        m_rf.send_init();
    }
    const uint32_t link_events = xinput_wireless_link_events();
    if (link_events != m_link_events)
    {
        m_link_events = link_events;
        m_rf.end_sync();
    }
    if (m_sync.pressed())
    {
        m_rf.send_sync();
    }
    if (m_device.customLeds)
    {
        m_rf.set_leds(m_led_bits & 0x0F, (m_led_bits >> 4) & 0x0F);
    }
    else
    {
        m_rf.set_leds(xinput_wireless_player_quadrants(), 0);
    }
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

void Xbox360RfDevice::apply_reload_config(const proto_Device &config)
{
    m_device.has_customLeds = config.device.xbox360Rf.has_customLeds;
    m_device.customLeds = config.device.xbox360Rf.customLeds;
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
