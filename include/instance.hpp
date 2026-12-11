#pragma once
#include <map>
#include <vector>
#include <memory>
#include "mappings/mapping.hpp"
#include "devices/base.hpp"
#include "input/gpio.hpp"
#include "input/input.hpp"
#include "leds/leds.hpp"
#include "profiles/profile.hpp"

#include "config.pb.h"
#include <stdio.h>

class Instance
{
public:
    virtual ~Instance() {}
    virtual void initialize() = 0;
    virtual void deinitialize() {}
    virtual bool is_bluetooth() const { return false; }
    // Bluetooth instances are restarted along with the USB device stack, unless this says otherwise
    virtual bool restarts_with_usb() const { return true; }
    // What a MIDI instrument played on its last process, for MIDI out jacks to send as well
    virtual const MidiState *midi_output_state() const { return nullptr; }
    // And what its MIDI passthroughs passed on, for MIDI out jacks to read from as well
    virtual const MidiMessageRing *midi_passthrough_ring() const { return nullptr; }
    virtual void process(bool full_poll, bool send_events) = 0;
    // While the USB host is suspended, ProfileManager calls process_suspended instead of process for
    // instances that sleep along with it
    virtual bool suspends_with_host() const { return false; }
    virtual void process_suspended(bool full_poll, bool send_events) { process(full_poll, send_events); }
    // The host is in standby without suspending the bus (a 360 keeps polling its pads)
    virtual bool host_in_standby() const { return false; }
    SubType subtype;
    ConsoleMode mode;
    bool xinput_on_windows = 0;
    bool invert_y_axis_hid = 0;
    bool supports_ps4 = 0;
    // Use PS4/5 mode only when an auth device is plugged in, see ps4OrPs5Auto
    bool ps4_auto = 0;
    std::vector<std::shared_ptr<Profile>> profiles;
    uint8_t rumble_left = 0;
    uint8_t rumble_right = 0;
    uint8_t player_led = 1;
    bool player_led_set = false;
    uint8_t euphoria_led = 0;
    uint8_t lightbar_red = 0;
    uint8_t lightbar_green = 0;
    uint8_t lightbar_blue = 0;
    uint8_t stagekit_param = 0;
    uint8_t stagekit_command = 0;
    uint8_t stagekit_fog = 0;
    uint16_t stagekit_strobe_speed = 0;
    uint8_t stagekit_strobe = 0;
    uint8_t stagekit_blue = 0;
    uint8_t stagekit_green = 0;
    uint8_t stagekit_yellow = 0;
    uint8_t stagekit_red = 0;
    uint32_t stagekit_last_strobe = 0;
    uint8_t capabilities = 0;
    GameFeedback game_feedback;
    uint8_t keyboard_leds = 0;

    void set_rumble(uint8_t left, uint8_t right);
    void set_player_led(uint8_t player);
    void set_lightbar(uint8_t r, uint8_t g, uint8_t b);
    void set_euphoria_led(uint8_t val);
    void process_stagekit_command(uint8_t command, uint8_t param);
    // The batched Santroller LED report (0x5B), starting at its type byte
    void process_feedback_report(const uint8_t *data, uint16_t len);
    void set_keyboard_leds(uint8_t leds);
    void update_stagekit();
    void update_feedback(bool force = false);
    // The rumble for one of the profiles, by its index in profiles. All of them share the instance's,
    // except where one instance is several controllers (a GameCube adapter's ports)
    virtual void profile_rumble(size_t index, uint8_t &left, uint8_t &right) const
    {
        (void)index;
        (void)left;
        (void)right;
    }
    void update_capabilities();
    // What update_capabilities() works out, for an instance with these profiles
    static uint8_t capabilities_for(const std::vector<std::shared_ptr<Profile>> &profiles, SubType subtype,
                                    bool invert_y_axis_hid);
};