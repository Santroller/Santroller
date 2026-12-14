#pragma once
#include "base.hpp"
#include "device.pb.h"
#include "libxbox360_rf.hpp"
#include "sync_button.hpp"

// An Xbox 360 RF module wired up as a wireless receiver. Controller inputs arrive over
// USB host like any other receiver, this just initialises the module and sends sync.
// Unless customLeds is set, the ring lights a green quadrant for each linked controller's player, like
// the console. With it set, LED mappings drive the ring instead.
// Its ring's quadrant LEDs are on / off LEDs: 0 - 3 are green and 4 - 7 red, each in the order
// top left, top right, bottom left, bottom right. Lighting a quadrant's green and red shows
// amber. Slim modules have no red quadrants: there 4 lights the power LED red, 5 - 7 do nothing.
class Xbox360RfDevice : public LedDevice
{
public:
    ~Xbox360RfDevice() {}
    Xbox360RfDevice(proto_Xbox360RfDevice device, uint16_t id);
    void begin();
    void end(bool full);
    void update(bool full_poll, bool send_events);
    bool using_pin(uint8_t pin);
    // Kept across reloads with the same wiring: rebuilding it would init the module again, replaying its
    // boot animation and cutting off a sync in progress
    bool matches_reload_config(const proto_Device &config) const override;
    // customLeds changes without touching the module
    void apply_reload_config(const proto_Device &config) override;
    // The config tool's scan button syncs, like it starts pairing for Bluetooth
    void handle_command(proto_Command command);
    static constexpr uint8_t LED_COUNT = 8;

private:
    proto_Xbox360RfDevice m_device;
    Xbox360Rf m_rf;
    SyncButton m_sync;
    // a bit per LED, as LedDevice::set_led keeps them for LEDs without colour or brightness
    uint32_t m_led_bits = 0;
    uint32_t m_prev_led_bits = 0;
    // the receiver generation the module was last inited for, see xinput_wireless_receiver_generation
    uint32_t m_receiver_generation = 0;
    // see xinput_wireless_link_events
    uint32_t m_link_events = 0;
    // init this long after begin, or after the receiver enumerates
    static constexpr uint32_t INIT_DELAY_MS = 5000;
    uint32_t m_init_at = 0;
    uint32_t m_receiver_up_at = 0;
    bool m_init_pending = false;
};
