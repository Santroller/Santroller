#pragma once
#include <stdint.h>
#include <memory>
#include "config.pb.h"

class Profile;

class ActivationTrigger
{
public:
    ActivationTrigger(Profile *profile, uint32_t id, uint32_t list_id) : m_profile(profile), m_id(id), m_list_id(list_id) {}
    ActivationTrigger(const std::shared_ptr<Profile> &profile, uint32_t id, uint32_t list_id) : ActivationTrigger(profile.get(), id, list_id) {}
    ActivationTrigger(Profile *profile, uint32_t id, uint32_t slot_id, uint32_t list_id) : m_profile(profile), m_id(id), m_slot_id(slot_id), m_list_id(list_id) {}
    ActivationTrigger(const std::shared_ptr<Profile> &profile, uint32_t id, uint32_t slot_id, uint32_t list_id) : ActivationTrigger(profile.get(), id, slot_id, list_id) {}
    virtual ~ActivationTrigger() {}
    virtual bool validate(bool claim_device, bool full_poll, bool send_events) = 0;
    virtual void reset() {};
    virtual int assignedDevices() = 0;
    virtual bool reads_input() const { return false; }
    virtual bool forcedConsoleMode(ConsoleMode &mode) const { return false; }
    virtual bool xinputOnWindows(bool &enabled) const { return false; }
    virtual bool ps4OrPs5Mode(bool &enabled) const { return false; }
    virtual bool ps4OrPs5Auto(bool &enabled) const { return false; }
    // A "Hold Button at Startup" that can still match, so the list should look at its devices even
    // when another profile has claimed them (they may have claimed it before the button was reported)
    virtual bool awaiting_startup_input() const { return false; }
    // Matches by holding Xbox One auth rather than by a device, see XboxOneAuthActivationTrigger
    virtual bool holds_xbox_one_auth() const { return false; }
    // Matches a controller plugged into this device, which Xbox One auth can stand in for
    virtual bool claims_device() const { return false; }
    // Whether what this trigger claims is still free. Checked for the whole list before it claims anything,
    // so a list that can't get everything it matched doesn't claim part of it
    virtual bool claim_available() const { return true; }
    void set_reads_claimed(bool reads_claimed) { m_reads_claimed = reads_claimed; }
    // Matched with a device another profile has claimed, so the list can't claim it until a reload
    bool matched_claimed() const { return m_matched_claimed; }

protected:
    Profile *m_profile;
    bool m_reads_claimed = false;
    bool m_matched_claimed = false;
    bool m_initialised = false;
    bool m_last_val = false;
    uint16_t m_last_analog_val = 0;
    // A full poll's event can find the queue full, keep it until it is queued
    bool m_full_poll_pending = false;
    uint16_t m_id;
    uint16_t m_slot_id = 0;
    uint16_t m_list_id;
};
