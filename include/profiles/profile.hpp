#pragma once
#include <array>
#include <map>
#include <utility>
#include <vector>
#include <memory>
#include "protocols/toy_portal.hpp"
#include "input.pb.h"
#include "config.pb.h"
#include "devices/base.hpp"
#include "input/input.hpp"
#include "triggers/activation_trigger_list.hpp"
#include "profiles/input_queue.hpp"
#include "protocols/midi_output.hpp"
#include "protocols/santroller_v2.hpp"

// Forward declarations to avoid circular dependencies
class Mapping;
class ButtonMapping;
class ActionMapping;
class LedMapping;
class InputActivationTrigger;

using DeviceSlotKey = std::pair<DeviceSlotKind, uint16_t>;

// What a profile tracks while it builds reports. Only a loaded profile needs it, and a config can hold
// dozens of inactive profiles that only watch their triggers, so it's allocated on first use and freed
// by release_to_triggers rather than costing every profile ~460 bytes of heap
struct ProfileState
{
    InputQueue input_queue;
    DrumState drum_state;
    KeyboardState keyboard_state;
    MouseState mouse_state;
    TabletState tablet_state;
    ConsumerState consumer_state;
    MidiState midi_state;
};

class Profile
{
public:
    virtual ~Profile();
    void resolve_shortcuts();
    // Leaves the keys other mappings read out of the keyboard passthroughs reading the same keyboard
    void resolve_keyboard_passthrough();
    // Leaves what other mappings read from a MIDI device out of the MIDI passthroughs reading it
    void resolve_midi_passthrough();
    // Drop mappings and LEDs, leaving just what is needed to notice the profile activating
    void release_to_triggers();
    void reset_drum_state();
    // Sample the queued fret / strum mappings and advance the input queue
    void sample_input_queue();
    char name[32];
    SubType subtype;
    bool xinput_on_windows;
    bool invert_y_axis_hid;
    // HID reports send stick Y axes up at the max (XInput's convention), see CapabilityXInputYAxis
    bool hid_uses_xinput_y_axis() const
    {
        return santroller_v2_uses_xinput_y_axis(subtype, invert_y_axis_hid);
    }
    bool supports_ps4;
    bool ps4_auto = false;
    bool supports_slider;
    bool cymbal_glitch_fix;
    bool full_range_turntable_on_pc = false;
    bool ps3_on_rpcs3 = true;
    bool gamecube_adapter_winusb = false;
    bool disconnect_bluetooth_on_suspend = false;
    // Legacy: Gamepad_Back mappings load as Gamepad_StarPower, see ProfileOpts.selectToDpadLeft
    bool select_is_star_power = false;
    // The least time between reports sent over USB, 0 for no limit, see minReportIntervalMs
    uint32_t min_report_interval_us = 0;
    uint8_t socd_held = 0;
    // Per axis (vertical, horizontal), the direction pressed most recently, 0 if both were pressed at once
    uint8_t socd_newest[2] = {0, 0};
    // Gamepad face buttons are mapped by position instead of by legend, see protocols/face_buttons.hpp
    bool position_based_face_buttons = false;
    bool per_kind_slot_ids = false;
    uint32_t profile_id;
    // Inactive profiles only load their opts and triggers; the config tool loads the rest on demand
    bool triggers_only = false;
    // Loaded only so the config tool can test it, while another profile is the active one
    bool preview = false;
    // Activated by a list holding Xbox One auth rather than by its devices, so there's nothing to report yet
    bool xbox_one_auth_held = false;
    std::vector<std::unique_ptr<Mapping>> mappings;
    std::vector<std::unique_ptr<ActivationTriggerList>> triggers;
    bool standby_lighting = false;
    bool standby_while_suspended = false;
    // See ProfileOpts.globalProfile and skipGlobalProfile
    bool global_profile = false;
    bool skip_global_profile = false;
    // Standby lighting loaded alongside other active profiles: its rules read the controllers they claimed
    // rather than claiming their own
    bool standby_borrows = false;
    // Standby lighting: the inputs that wake a powered off Xbox 360, see standbyWake
    std::vector<std::shared_ptr<InputActivationTrigger>> standby_wake;
    std::vector<std::unique_ptr<LedMapping>> leds;
    std::map<uint16_t, std::shared_ptr<Device>> devices;
    std::map<uint16_t, std::shared_ptr<Device>> temp_devices;
    std::map<DeviceSlotKey, std::shared_ptr<Device>> claimed_devices;
    // The toy portal this profile passes on, if one is plugged in. Games only understand their own
    ToyPortalLink *toy_portal() const
    {
        for (const auto &claimed : claimed_devices)
        {
            auto *portal = claimed.second && claimed.second->still_connected ? claimed.second->toy_portal() : nullptr;
            if (portal && portal->type() == subtype)
            {
                return portal;
            }
        }
        return nullptr;
    }
    std::map<DeviceSlotKey, std::shared_ptr<Device>> temp_claimed_devices;

    std::shared_ptr<Device> get_claimed_device(DeviceSlotKind kind, uint16_t slot_id, bool temporary = false) const
    {
        const auto &claimed = temporary ? temp_claimed_devices : claimed_devices;
        auto it = claimed.find({kind, slot_id});
        return it == claimed.end() ? nullptr : it->second;
    }

    // The device of this kind that device_id refers to in a config, or nullptr. For None that's the
    // configured device with that id, whatever it is
    __attribute__((noinline)) std::shared_ptr<Device> find_input_device(DeviceSlotKind kind, uint32_t device_id) const
    {
        if (kind != DeviceSlotKind::None)
        {
            if (auto claimed = get_claimed_device(kind, static_cast<uint16_t>(device_id)))
            {
                return claimed->is_kind(kind) ? claimed : nullptr;
            }
            // Legacy profiles store the root device id rather than a slot id, so fall back to
            // whatever of this kind the profile claimed, as firmware before slots did
            if (!per_kind_slot_ids)
            {
                for (const auto &claimed : claimed_devices)
                {
                    if (claimed.first.first == kind && claimed.second && claimed.second->is_kind(kind))
                    {
                        return claimed.second;
                    }
                }
            }
        }
        auto it = devices.find(device_id);
        return it != devices.end() && it->second && it->second->is_kind(kind) ? it->second : nullptr;
    }

    // The device an input on device_id reads: the one claimed into that slot, or else the root device
    // with that id
    template <typename T>
    std::shared_ptr<T> find_slot_device(uint16_t device_id, bool claim_devices) const
    {
        auto device = get_claimed_device(T::SLOT_KIND, device_id, !claim_devices);
        if (!device)
        {
            auto it = devices.find(device_id);
            if (it != devices.end())
                device = it->second;
        }
        return device_cast<T>(device);
    }

    std::shared_ptr<Device> get_midi_source_device(
        uint16_t slot_id,
        DeviceSlotKind source_kind,
        bool temporary = false) const
    {
        auto supports_midi = [](const std::shared_ptr<Device> &device) {
            return device && device->is_midi_device();
        };

        if (source_kind != DeviceSlotKind::None)
        {
            auto device = get_claimed_device(source_kind, slot_id, temporary);
            return supports_midi(device) ? device : nullptr;
        }

        std::shared_ptr<Device> matched_device;
        for (auto kind : {DeviceSlotKind::MIDI, DeviceSlotKind::USB, DeviceSlotKind::Bluetooth, DeviceSlotKind::WiiExtension})
        {
            auto device = get_claimed_device(kind, slot_id, temporary);
            if (!supports_midi(device))
                continue;
            if (matched_device && matched_device != device)
                return nullptr;
            matched_device = device;
        }
        if (matched_device)
            return matched_device;

        auto it = devices.find(slot_id);
        return it != devices.end() && supports_midi(it->second) ? it->second : nullptr;
    }

    // From the profile's opts, which inactive profiles load too, so they live outside ProfileState
    bool queue_inputs = false;
    uint32_t dequeue_interval_us = 1000;
    InputQueue &input_queue() { return state().input_queue; }
    std::vector<ButtonMapping *> queued_mappings;
    std::vector<bool> queued_last_live;
    std::vector<ActionMapping *> action_mappings;
    bool combined_strum_debounce = false;
    std::vector<ButtonMapping *> strum_mappings;
    // Whether a strum in a direction other than strum_bit is held or still debouncing
    bool other_strum_live(int8_t strum_bit) const;
    void update_actions();
    // Gamepads and fight sticks: the D-pad mappings socd_mode cleans, in mapping order
    SocdMode socd_mode = SocdOff;
    std::vector<ButtonMapping *> socd_mappings;
    static constexpr uint8_t SOCD_UP = 1;
    static constexpr uint8_t SOCD_DOWN = 2;
    static constexpr uint8_t SOCD_LEFT = 4;
    static constexpr uint8_t SOCD_RIGHT = 8;
    // The SOCD direction bit for a mapping's output, or 0 when it isn't cleaned
    uint8_t socd_bit_for_output(const proto_Output &output) const;
    // Update every SOCD cleaned mapping, then release the directions socd_mode drops
    void update_socd(bool full_poll, bool send_events);
    DrumState &drum_state() { return state().drum_state; }
    KeyboardState &keyboard_state() { return state().keyboard_state; }
    MouseState &mouse_state() { return state().mouse_state; }
    TabletState &tablet_state() { return state().tablet_state; }
    ConsumerState &consumer_state() { return state().consumer_state; }
    MidiState &midi_state() { return state().midi_state; }
    // Allocates the state if this profile hasn't needed it yet
    ProfileState &state();

private:
    std::unique_ptr<ProfileState> m_state;
};