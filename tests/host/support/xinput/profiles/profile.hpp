#pragma once
// Fake profiles/profile.hpp: what xinput_device.cpp uses of a profile, with mappings that count their updates
#include <stdint.h>
#include <map>
#include <memory>
#include <optional>
#include <vector>
#include "enums.pb.h"
#include "protocols/toy_portal.hpp"

struct FakeXInputMapping
{
    int updates = 0;
    void update(bool, bool) { updates++; }
    // Presses A, so an input report is never empty
    void update_xinput(uint8_t *report) { report[3] |= 0x10; }
};
struct FakeLed
{
    void update(bool, bool) {}
    void off() {}
};
struct FakeDevice
{
    std::optional<uint64_t> hardware_id() const { return std::nullopt; }
};
class Profile
{
public:
    SubType subtype = Gamepad;
    char name[32] = "Portal";
    bool supports_slider = false;
    ToyPortalLink *portal = nullptr;
    std::vector<std::shared_ptr<FakeXInputMapping>> mappings;
    std::vector<std::shared_ptr<FakeLed>> leds;
    std::map<int, std::shared_ptr<FakeDevice>> claimed_devices;
    ToyPortalLink *toy_portal() const { return portal; }
    void reset_drum_state() {}
};
