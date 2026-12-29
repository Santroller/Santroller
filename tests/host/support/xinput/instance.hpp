#pragma once
// Fake instance.hpp: the parts of Instance the emulated XInput device uses
#include <memory>
#include <vector>
#include "profiles/profile.hpp"

inline bool subtype_supports_stagekit(SubType subtype) { return subtype == StageKit; }

class Instance
{
public:
    virtual ~Instance() {}
    virtual void initialize() = 0;
    virtual void process(bool full_poll, bool send_events) = 0;
    virtual bool suspends_with_host() const { return false; }
    virtual void process_suspended(bool, bool) {}
    virtual bool host_in_standby() const { return false; }
    SubType subtype = Gamepad;
    std::vector<std::shared_ptr<Profile>> profiles;
    uint8_t player_led = 1;
    bool player_led_set = false;
    int rumble_calls = 0;
    void set_rumble(uint8_t, uint8_t) { rumble_calls++; }
    void set_player_led(uint8_t player)
    {
        player_led = player;
        player_led_set = true;
    }
    void set_euphoria_led(uint8_t) {}
    void process_stagekit_command(uint8_t, uint8_t) {}
    void update_stagekit() {}
};
