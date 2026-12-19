#pragma once
#include <vector>
#include <memory>
#include <stdint.h>
#include "config.pb.h"

class ActivationTrigger;
class Profile;

class ActivationTriggerList
{
public:
    ~ActivationTriggerList();
    uint32_t profile_id;
    uint32_t list_id;
    std::vector<std::unique_ptr<ActivationTrigger>> triggers;
    bool validate(bool claim_devices, bool full_poll, bool send_events);
    // For a preview: if all of the list's controllers are connected, puts them in the profile's slots,
    // including ones other profiles have claimed, without claiming them
    bool borrow_devices(Profile &profile);
    // Puts input triggers after the rest, once the list has been loaded
    void order_triggers();
    int assignedDevices();
    bool forcedConsoleMode(ConsoleMode &mode) const;
    bool xinputOnWindows(bool &enabled) const;
    bool ps4OrPs5Mode(bool &enabled) const;
    bool ps4OrPs5Auto(bool &enabled) const;
    // Matched without its controllers, as Xbox One auth held it up
    bool held() const { return m_held; }
    bool claimed() const { return m_claimed; }

private:
    bool validate_triggers(bool claim_devices, bool full_poll, bool send_events, bool held, bool &claimable);
    bool m_claimed = false;
    bool m_held = false;
    bool m_last_val = false;
};
