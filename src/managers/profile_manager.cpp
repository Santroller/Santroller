#include "managers/profile_manager.hpp"
#include "config/config.hpp"
#include "config/instance_factory.hpp"
#include "managers/config_manager.hpp"
#include "devices/base.hpp"
#include "mappings/mapping.hpp"
#include "leds/led_mappings.hpp"
#include "triggers/activation_trigger.hpp"
#include "emulation/usb/xone_device.h"
#include "managers/battery_manager.hpp"
#include "emulation/bt/bt_gamepad.h"
#include "emulation/standby_lighting.hpp"
#include "emulation/usb/usb_descriptors.h"
#include "usb/pio_hub/pio_usb_hub.hpp"
#include "devices/usb_hub_output.hpp"
#include "usb/auth_broker.h"
#include <algorithm>

ProfileManager &ProfileManager::instance()
{
    static ProfileManager manager;
    return manager;
}

namespace
{
template <typename T>
inline void free_vector(std::vector<T> &v)
{
    v.clear();
    v.shrink_to_fit();
}

void release_profile_contents(std::unordered_map<uint32_t, std::vector<std::shared_ptr<Profile>>> &profiles)
{
    for (auto &profile_pair : profiles)
    {
        for (auto &profile : profile_pair.second)
        {
            if (profile)
            {
                free_vector(profile->action_mappings);
                free_vector(profile->strum_mappings);
                free_vector(profile->socd_mappings);
                free_vector(profile->mappings);
                free_vector(profile->triggers);
                free_vector(profile->leds);
                free_vector(profile->standby_wake);
                profile->devices.clear();
                profile->temp_devices.clear();
                profile->claimed_devices.clear();
                profile->temp_claimed_devices.clear();
                free_vector(profile->queued_mappings);
                free_vector(profile->queued_last_live);
            }
        }
    }
}
}
bool ProfileManager::changed_types()
{
    printf("subtypes changed=%d n=%zu was=%zu\r\n", m_subtypes_changed, m_current_subtypes.size(), m_last_subtypes.size());
    auto xbox_one = get_emulated_device(ModeXboxOne);
    for (size_t i = 0; i < std::size(m_usb_instances); ++i)
    {
        if (m_usb_instances[i] != m_previous_usb_instances[i])
        {
            return true;
        }
        // A reused instance's capabilities are in its descriptors (e.g. the Santroller identity descriptor),
        // which the host only reads when enumerating. The Xbox One device's aren't, and enumerating it again
        // would make the console authenticate it again, eg when a controller with rumble is unplugged
        if (m_usb_instances[i] && m_usb_instances[i] != xbox_one &&
            m_usb_instances[i]->capabilities != m_previous_usb_capabilities[i])
        {
            return true;
        }
    }
    // The Xbox One device was reused and has all the profiles, so only what it announces as matters
    if (get_emulated_device(ModeXboxOne))
    {
        return m_xbox_one_identity_changed;
    }
    return m_subtypes_changed || m_current_subtypes.size() < m_last_subtypes.size() ||
           m_xinput_receiver != m_was_xinput_receiver;
}
void ProfileManager::add_profile(uint32_t profile_id, std::shared_ptr<Profile> profile)
{
    if (profile)
    {
        profile->resolve_shortcuts();
        profile->resolve_keyboard_passthrough();
        profile->resolve_midi_passthrough();
    }
    m_profiles[profile_id].push_back(profile);
}

void ProfileManager::remove_profile(uint32_t profile_id)
{
    auto it = m_profile_to_instance.find(profile_id);
    if (it != m_profile_to_instance.end())
    {
        // copy first since remove_instance() mutates m_profile_to_instance
        auto instances = it->second;
        for (auto &instance : instances)
        {
            remove_instance(instance);
        }
    }
    m_profiles.erase(profile_id);
}

std::shared_ptr<Profile> ProfileManager::get_profile(uint32_t profile_id, size_t instance_id)
{
    auto instance_it = m_profile_to_instance.find(profile_id);
    if (instance_it != m_profile_to_instance.end() && !instance_it->second.empty())
    {
        if (instance_id >= instance_it->second.size())
        {
            instance_id = 0;
        }
        auto &instance = instance_it->second[instance_id];
        for (const auto &profile : instance->profiles)
        {
            if (profile && profile->profile_id == profile_id)
            {
                return profile;
            }
        }
    }

    // A profile_id can back multiple physical instances; return the requested or first as a representative.
    auto it = m_profiles.find(profile_id);
    if (it == m_profiles.end() || it->second.empty())
    {
        return nullptr;
    }
    if (instance_id < it->second.size())
    {
        return it->second[instance_id];
    }
    return it->second.front();
}

std::shared_ptr<Profile> ProfileManager::load_tool_profile(uint32_t profile_id, size_t instance_id)
{
    auto profile = get_profile(profile_id, instance_id);
    if (profile && !profile->triggers_only)
    {
        if (m_tool_profile_id != profile_id)
        {
            release_tool_profile();
        }
        return profile;
    }
    // Already tried this one, don't rescan the config every loop
    if (m_tool_profile_id == profile_id)
    {
        return nullptr;
    }
    release_tool_profile();
    m_tool_profile_id = profile_id;
    profile = load_preview_profile(profile_id);
    if (!profile)
    {
        return nullptr;
    }
    printf("tool inactive p=%u\r\n", profile_id);
    profile->resolve_shortcuts();
    profile->resolve_keyboard_passthrough();
    profile->resolve_midi_passthrough();
    m_profiles[profile_id] = {profile};
    return profile;
}

void ProfileManager::release_tool_profile()
{
    if (!m_tool_profile_id)
    {
        return;
    }
    uint32_t profile_id = *m_tool_profile_id;
    m_tool_profile_id.reset();
    // It may have been activated by a reload since
    if (is_profile_active(profile_id))
    {
        return;
    }
    auto it = m_profiles.find(profile_id);
    if (it == m_profiles.end())
    {
        return;
    }
    for (auto &profile : it->second)
    {
        profile->release_to_triggers();
    }
}

void ProfileManager::register_instance(std::shared_ptr<Instance> instance, std::shared_ptr<Profile> profile, bool usb_instance)
{
    // Only USB instances affect descriptors; PS2/Wii/Bluetooth assignments must not reset the PC link.
    if (usb_instance)
    {
        m_current_subtypes.push_back(instance->subtype);
        if (m_current_subtypes.size() > m_last_subtypes.size() || m_last_subtypes[m_current_subtypes.size() - 1] != instance->subtype)
        {
            m_subtypes_changed = true;
        }
    }
    if (std::find(m_active_instances.begin(), m_active_instances.end(), instance) == m_active_instances.end())
    {
        m_active_instances.push_back(instance);
    }
    m_profile_to_instance[profile->profile_id].push_back(instance);
}

void ProfileManager::remove_instance(std::shared_ptr<Instance> instance)
{
    for (const auto &profile : instance->profiles)
    {
        auto it = m_profile_to_instance.find(profile->profile_id);
        if (it != m_profile_to_instance.end())
        {
            auto &instances = it->second;
            instances.erase(std::remove(instances.begin(), instances.end(), instance), instances.end());
            if (instances.empty())
            {
                m_profile_to_instance.erase(it);
            }
        }

        for (auto &device_pair : profile->devices)
        {
            device_pair.second->still_connected = false;
        }
        profile->devices.clear();
        for (auto &device_pair : profile->claimed_devices)
        {
            device_pair.second->still_connected = false;
        }
        profile->claimed_devices.clear();
        profile->temp_claimed_devices.clear();
    }

    m_active_instances.erase(
        std::remove(m_active_instances.begin(), m_active_instances.end(), instance),
        m_active_instances.end());
}

void ProfileManager::update_device_assignments(bool full_poll, bool send_events)
{
    for (auto &profile_pair : m_profiles)
    {
        for (auto &profile : profile_pair.second)
        {
            // Standby lighting's rules only claim while it loads (a controller turning up reloads anyway), and
            // each of them can, so they're only checked for the config tool here
            if (profile->standby_lighting)
            {
                for (auto &trigger_list : profile->triggers)
                {
                    trigger_list->validate(false, full_poll, send_events);
                }
                continue;
            }
            bool has_claimed_list = false;
            for (auto &trigger_list : profile->triggers)
            {
                if (trigger_list->claimed())
                {
                    has_claimed_list = true;
                    break;
                }
            }

            for (auto &trigger_list : profile->triggers)
            {
                bool matched = trigger_list->validate(false, full_poll, send_events);

                // A preview only stands in for an inactive profile, its controllers come with a reload
                if (matched && !has_claimed_list && !profile->preview)
                {
                    trigger_list->validate(true, full_poll, send_events);
                    has_claimed_list = true;
                }
            }
        }
    }
}

bool ProfileManager::assign_profile_to_devices(
    std::shared_ptr<Profile> profile,
    int assigned_devices,
    ConsoleMode usb_mode)
{
    bool assigned = false;
    auto &config_mgr = ConfigManager::instance();
    const int assignment_types[] = {
        ProfileAssignMask_AssignStandbyLighting,
        ProfileAssignMask_AssignBluetoothGamepad,
        ProfileAssignMask_AssignBluetoothClassic,
        ProfileAssignMask_AssignBluetoothWiimote,
        ProfileAssignMask_AssignPsx,
        ProfileAssignMask_AssignJoybus,
        ProfileAssignMask_AssignSnes,
        ProfileAssignMask_AssignWiimoteExtension,
        ProfileAssignMask_AssignUsb};

    for (int assignment_type : assignment_types)
    {
        // USB is composite (multiple interfaces), so unlike the single-resource
        // assignments below it can be granted to more than one profile per boot.
        bool exclusive = assignment_type != ProfileAssignMask_AssignUsb;
        // The classic gamepad is the bluetooth gamepad over another transport, so only one of the two runs
        int slot = assignment_type == ProfileAssignMask_AssignBluetoothClassic ? ProfileAssignMask_AssignBluetoothGamepad
                                                                               : assignment_type;
        if (!(assigned_devices & assignment_type) || (exclusive && config_mgr.has_seen_assignment(slot)))
        {
            continue;
        }

        if ((slot == ProfileAssignMask_AssignBluetoothGamepad ||
             assignment_type == ProfileAssignMask_AssignBluetoothWiimote) &&
            !config_mgr.has_bluetooth())
        {
            continue;
        }

        auto instance = InstanceFactory::create_instance(assignment_type, profile, usb_mode);
        if (instance)
        {
            printf("assign p=%u t=%d\r\n", profile->profile_id, assignment_type);
            if (exclusive)
            {
                config_mgr.mark_seen_assignment(slot);
            }
            assigned = true;
        }
    }

    return assigned;
}

void ProfileManager::update(bool full_poll, bool send_events)
{
    if (ConfigManager::instance().is_updating_firmware())
    {
        return;
    }
    // Queued inputs are sampled every loop, not just when an output is ready to report
    for (const auto &instance : m_active_instances)
    {
        for (const auto &profile : instance->profiles)
        {
            profile->sample_input_queue();
            profile->update_actions();
        }
    }
    const bool host_suspended = UsbDevice::update_host_suspended();
    const auto &hub = PioUsbHub::instance();
    for (const auto &instance : m_instances)
    {
        // A device on the USB hub output talks to its own port, and sleeps when that port does
        const uint8_t port = hub.running() ? hub.port_of(instance.get()) : usb_port::NATIVE;
        UsbPortScope scope(port);
        const bool suspended = port == usb_port::NATIVE ? host_suspended : hub.port_suspended(port);
        if (suspended && instance->suspends_with_host())
        {
            instance->process_suspended(full_poll, send_events);
        }
        else
        {
            instance->process(full_poll, send_events);
        }
        // Processing an instance can service USB and start an upload.
        if (ConfigManager::instance().is_updating_firmware())
        {
            return;
        }
    }
    const bool host_in_standby = !host_suspended && this->host_in_standby();
    update_suspended_standby(host_suspended || host_in_standby, full_poll, send_events);
    // Only the standby profile's wake buttons wake the host, so without any it stays asleep
    const bool wake_pressed = m_suspended_standby && m_suspended_standby->wake_pressed();
    if (host_suspended)
    {
        UsbDevice::wake_host(wake_pressed);
    }
    else
    {
        UsbDevice::wake_console_in_standby(host_in_standby, wake_pressed);
    }

    update_device_assignments(full_poll, send_events);
    update_bt_config_instance(full_poll, send_events);
}

bool ProfileManager::host_in_standby() const
{
    bool any = false;
    for (const auto &instance : m_instances)
    {
        if (!instance->suspends_with_host())
        {
            continue;
        }
        if (!instance->host_in_standby())
        {
            return false;
        }
        any = true;
    }
    return any;
}

bool ProfileManager::host_lit_player_led() const
{
    return std::any_of(m_instances.begin(), m_instances.end(), [](const auto &instance) {
        return instance->suspends_with_host() && instance->mode == ModeXbox360 && instance->player_led_set &&
               instance->player_led != 0;
    });
}

void ProfileManager::update_suspended_standby(bool host_asleep, bool full_poll, bool send_events)
{
    if (!m_suspended_standby)
    {
        return;
    }
    // Only once every active profile is asleep, a bluetooth one would still be using its LEDs. It runs after
    // them, so its LEDs win over theirs being turned off. It may only be loaded for its wake buttons.
    bool lit = host_asleep && m_suspended_standby->lights_while_suspended() && !m_active_instances.empty() &&
               std::all_of(m_active_instances.begin(), m_active_instances.end(),
                           [](const auto &instance) { return instance->suspends_with_host(); });
    if (lit)
    {
        m_suspended_standby->update_leds(full_poll, send_events);
    }
    else if (m_suspended_standby_lit)
    {
        // The other profiles' LEDs only cover what they drive, so turn off the rest
        m_suspended_standby->leds_off();
    }
    m_suspended_standby_lit = lit;
}

void ProfileManager::update_bt_config_instance(bool full_poll, bool send_events)
{
    auto &config_mgr = ConfigManager::instance();
    // The profiles have had their first chance at them since the reload, so a gamepad or wii remote from before it
    // that wasn't reused goes, even when bluetooth is now off
    if (!config_mgr.has_seen_assignment(ProfileAssignMask_AssignBluetoothGamepad))
    {
        release_previous_bt_gamepad_instance();
    }
    if (!config_mgr.has_seen_assignment(ProfileAssignMask_AssignBluetoothWiimote))
    {
        release_previous_wiimote_instance();
    }
    bool wanted = config_mgr.has_bluetooth() && config_mgr.bluetooth_config_only_allowed() &&
                  !config_mgr.has_seen_assignment(ProfileAssignMask_AssignBluetoothGamepad) &&
                  !config_mgr.has_seen_assignment(ProfileAssignMask_AssignBluetoothWiimote);
    if (!wanted)
    {
        stop_bt_config_instance();
        return;
    }
    if (!m_bt_config_instance)
    {
        m_bt_config_instance = InstanceFactory::create_bt_config_instance();
    }
    m_bt_config_instance->process(full_poll, send_events);
}

std::shared_ptr<Instance> ProfileManager::reuse_bt_gamepad_instance(const std::shared_ptr<Profile> &profile, bool classic)
{
    // When it isn't reused it's destroyed on the way out, before the caller starts a new one
    auto previous = std::move(m_previous_bt_gamepad_instance);
    if (!previous || previous->subtype != profile->subtype ||
        std::static_pointer_cast<BTGamepadDevice>(previous)->is_classic() != classic)
    {
        return nullptr;
    }
    // Hosts only read the capabilities (e.g. the "invert Y axis" HID option) when they connect, so a change needs
    // a fresh instance too, which drops the host so it reconnects and reads them again
    uint8_t capabilities = Instance::capabilities_for({profile}, profile->subtype, profile->invert_y_axis_hid);
    if (capabilities != previous->capabilities)
    {
        printf("bt no reuse, caps %02x->%02x\r\n", previous->capabilities, capabilities);
        return nullptr;
    }
    printf("bt reuse sub=%d\r\n", profile->subtype);
    return previous;
}

std::shared_ptr<Instance> ProfileManager::reuse_wiimote_instance()
{
    if (m_previous_wiimote_instance)
    {
        printf("wiimote reuse\r\n");
    }
    return std::move(m_previous_wiimote_instance);
}

void ProfileManager::refresh_bt_config_name()
{
    if (m_bt_config_instance)
    {
        std::static_pointer_cast<BTGamepadDevice>(m_bt_config_instance)->refresh_name();
    }
}

void ProfileManager::stop_bt_config_instance()
{
    if (m_bt_config_instance)
    {
        // deinitializes it, the bluetooth gamepad shares the stack's static registrations
        m_bt_config_instance.reset();
    }
}

bool ProfileManager::is_profile_active(uint32_t profile_id) const
{
    return m_profile_to_instance.find(profile_id) != m_profile_to_instance.end();
}

bool ProfileManager::has_active_instances() const
{
    return !m_active_instances.empty();
}

bool ProfileManager::has_output_instances() const
{
    for (const auto &instance : m_active_instances)
    {
        for (const auto &profile : instance->profiles)
        {
            if (!profile->standby_lighting)
            {
                return true;
            }
        }
    }
    return false;
}

void ProfileManager::prepare_for_config_reload()
{
    // Profiles claim the hub's ports again as they load, see finish_config_reload
    PioUsbHub::instance().begin_rebuild();
    m_last_subtypes = m_current_subtypes;
    m_current_subtypes.clear();
    m_subtypes_changed = false;
    m_was_xinput_receiver = m_xinput_receiver;
    m_xbox_one_identity_changed = false;
    m_xbox_one_auth_pending.reset();
    std::copy(std::begin(m_usb_instances), std::end(m_usb_instances), std::begin(m_previous_usb_instances));
    for (size_t i = 0; i < std::size(m_usb_instances); ++i)
    {
        m_previous_usb_capabilities[i] = m_usb_instances[i] ? m_usb_instances[i]->capabilities : 0;
    }
    std::copy(std::begin(m_usb_instances_by_epin), std::end(m_usb_instances_by_epin), std::begin(m_previous_usb_instances_by_epin));
    std::copy(std::begin(m_usb_instances_by_epout), std::end(m_usb_instances_by_epout), std::begin(m_previous_usb_instances_by_epout));
    std::copy(std::begin(m_usb_reload_identities), std::end(m_usb_reload_identities), std::begin(m_previous_usb_reload_identities));
    std::fill(std::begin(m_usb_reload_identities), std::end(m_usb_reload_identities), UsbReloadIdentity{});

    for (size_t i = 0; i < std::size(m_previous_usb_instances); ++i)
    {
        if (m_previous_usb_instances[i])
        {
            free_vector(m_previous_usb_instances[i]->profiles);
        }
    }

    for (auto &instance : m_instances)
    {
        if (instance)
        {
            free_vector(instance->profiles);
        }
    }
    m_suspended_standby.reset();
    m_suspended_standby_lit = false;
    m_previous_bt_gamepad_instance = std::move(m_bt_gamepad_instance);
    m_previous_wiimote_instance = std::move(m_wiimote_instance);
    free_vector(m_instances);
    free_vector(m_active_instances);
    release_profile_contents(m_profiles);
    m_profiles.clear();
    m_profile_to_instance.clear();
    m_tool_profile_id.reset();
    m_emulated_devices.clear();
    std::fill(std::begin(m_usb_instances), std::end(m_usb_instances), nullptr);
    std::fill(std::begin(m_usb_instances_by_epin), std::end(m_usb_instances_by_epin), nullptr);
    std::fill(std::begin(m_usb_instances_by_epout), std::end(m_usb_instances_by_epout), nullptr);
}

void ProfileManager::finish_config_reload()
{
    // Hub ports no profile claimed this time are left empty
    PioUsbHub::instance().end_rebuild();
    // The old endpoint buffers must remain alive until the device stack has stopped using them.
    std::fill(std::begin(m_previous_usb_instances), std::end(m_previous_usb_instances), nullptr);
    std::fill(std::begin(m_previous_usb_instances_by_epin), std::end(m_previous_usb_instances_by_epin), nullptr);
    std::fill(std::begin(m_previous_usb_instances_by_epout), std::end(m_previous_usb_instances_by_epout), nullptr);
}

void ProfileManager::set_usb_reload_identity(uint8_t id, ConsoleMode mode, SubType subtype, bool auxiliary)
{
    if (id < std::size(m_usb_reload_identities))
    {
        m_usb_reload_identities[id] = {mode, subtype, auxiliary, true, UsbDevice::allocation_state(), {}};
    }
}

void ProfileManager::update_xinput_receiver()
{
    size_t pads = 0;
    for (const auto &identity : m_usb_reload_identities)
    {
        if (identity.valid && !identity.auxiliary && identity.mode == ModeXbox360)
        {
            pads++;
        }
    }
    // A 360 console never reads the strings or OS descriptors, so this stays wired there
    // Steam does not like having the config interface on the same USB device as wired XInput gamepads
    // But wireless is fine, so we just always use wireless receivers for XInput gamepads.
    m_xinput_receiver = UsbDetectionState::instance().host_is_windows();
}

void ProfileManager::update_xbox_one_identity()
{
    auto dev = get_emulated_device(ModeXboxOne);
    m_xbox_one_identity_changed = dev && std::static_pointer_cast<XboxOneGamepadDevice>(dev)->update_identity();
    if (!dev)
    {
        return;
    }
    // A portal has a second interface for its speaker, which it only now knows it needs
    const uint8_t audio = dev->interface_id + 1;
    const auto existing = get_usb_instance(audio);
    if (dev->interface_count() > 1 ? !existing : existing == dev)
    {
        set_usb_instance(audio, dev->interface_count() > 1 ? dev : nullptr);
    }
}

void ProfileManager::finish_usb_instance_initialization(uint8_t id)
{
    if (id < std::size(m_usb_reload_identities) && m_usb_reload_identities[id].valid)
    {
        m_usb_reload_identities[id].after = UsbDevice::allocation_state();
    }
}

std::shared_ptr<UsbDevice> ProfileManager::reuse_usb_instance(uint8_t id, ConsoleMode mode, SubType subtype, bool auxiliary)
{
    if (id >= std::size(m_previous_usb_instances))
    {
        return nullptr;
    }
    const auto &identity = m_previous_usb_reload_identities[id];
    // descriptors depend on whether there is a battery
    if (BatteryManager::instance().present_changed())
    {
        return nullptr;
    }
    if (!identity.valid || identity.mode != mode || identity.subtype != subtype ||
        identity.auxiliary != auxiliary || !m_previous_usb_instances[id])
    {
        return nullptr;
    }
    const auto current = UsbDevice::allocation_state();
    if (current.epin != identity.before.epin || current.epout != identity.before.epout ||
        current.strid != identity.before.strid)
    {
        return nullptr;
    }
    auto instance = m_previous_usb_instances[id];
    printf("usbd reuse itf=%u mode=%d sub=%d\r\n", id, mode, subtype);
    m_instances.push_back(instance);
    for (uint8_t i = 0; i < instance->interface_count() && id + i < std::size(m_usb_instances); i++)
    {
        m_usb_instances[id + i] = instance;
    }
    m_usb_reload_identities[id] = identity;
    UsbDevice::restore_allocation_state(identity.after);
    for (size_t ep = 0; ep < std::size(m_usb_instances_by_epin); ++ep)
    {
        if (m_previous_usb_instances_by_epin[ep] == instance)
        {
            m_usb_instances_by_epin[ep] = instance;
        }
        if (m_previous_usb_instances_by_epout[ep] == instance)
        {
            m_usb_instances_by_epout[ep] = instance;
        }
    }
    return instance;
}

void ProfileManager::update_all_profile_devices(bool profile_changed, bool send_events)
{
    for (const auto &entry : m_profiles)
    {
        for (const auto &profile : entry.second)
        {
            for (const auto &device : profile->devices)
            {
                if (device.second)
                {
                    device.second->update(profile_changed, send_events);
                }
            }
            for (const auto &device : profile->claimed_devices)
            {
                if (device.second)
                {
                    device.second->update(profile_changed, send_events);
                }
            }
        }
    }
}

void ProfileManager::update_profile_components(uint32_t profile_id, size_t instance_id, bool profile_changed, bool send_events)
{
    auto profile = get_profile(profile_id, instance_id);
    if (!profile)
    {
        return;
    }

    // Update mappings
    for (const auto &mapping : profile->mappings)
    {
        mapping->update(profile_changed, send_events);
    }

    // Validate triggers
    for (const auto &trigger : profile->triggers)
    {
        trigger->validate(false, profile_changed, send_events);
    }

    // Update LEDs
    for (const auto &led : profile->leds)
    {
        led->update(profile_changed, send_events);
    }
}

void ProfileManager::clear_all()
{
    stop_bt_config_instance();
    m_suspended_standby.reset();
    m_suspended_standby_lit = false;
    m_bt_gamepad_instance.reset();
    m_previous_bt_gamepad_instance.reset();
    m_wiimote_instance.reset();
    m_previous_wiimote_instance.reset();
    m_instances.clear();
    m_active_instances.clear();
    release_profile_contents(m_profiles);
    m_profiles.clear();
    m_profile_to_instance.clear();
    m_tool_profile_id.reset();
    m_last_subtypes.clear();
    m_current_subtypes.clear();
    m_subtypes_changed = false;
    m_xinput_receiver = false;
    m_was_xinput_receiver = false;
    m_xbox_one_auth_holder.reset();
    m_xbox_one_auth_pending.reset();
    m_xbox_one_identity_changed = false;
    m_emulated_devices.clear();
    std::fill(std::begin(m_usb_instances), std::end(m_usb_instances), nullptr);
    std::fill(std::begin(m_usb_instances_by_epin), std::end(m_usb_instances_by_epin), nullptr);
    std::fill(std::begin(m_usb_instances_by_epout), std::end(m_usb_instances_by_epout), nullptr);
    std::fill(std::begin(m_usb_reload_identities), std::end(m_usb_reload_identities), UsbReloadIdentity{});
    // Nothing claims a hub port, so finish_config_reload empties them all
    PioUsbHub::instance().begin_rebuild();
    finish_config_reload();
}

void ProfileManager::initialize_device_bluetooth()
{
    for (const auto &instance : m_instances)
    {
        if (instance && instance->is_bluetooth() && instance->restarts_with_usb())
        {
            instance->initialize();
        }
    }
}

void ProfileManager::deinitialize_device_bluetooth()
{
    for (const auto &instance : m_instances)
    {
        if (instance && instance->is_bluetooth() && instance->restarts_with_usb())
        {
            instance->deinitialize();
        }
    }
}

// Instance management methods
void ProfileManager::add_instance(std::shared_ptr<Instance> instance)
{
    m_instances.push_back(instance);
}

size_t ProfileManager::instance_count() const
{
    return m_instances.size();
}

bool ProfileManager::rpcs3_takes_all_pads() const
{
    return usb_gamepad_count() <= 1 || UsbHubOutputDevice::configured();
}

const char *ProfileManager::single_usb_profile_name() const
{
    // A 360 receiver (XUSB20 slots) or Xbox One legacy adapter is what enumerates, with players coming
    // and going behind it, so it keeps the device name even with one
    if (m_xinput_receiver)
    {
        for (const auto &identity : m_usb_reload_identities)
        {
            if (identity.valid && !identity.auxiliary && identity.mode == ModeXbox360)
            {
                return nullptr;
            }
        }
    }
    auto xbox_one = m_emulated_devices.find(ModeXboxOne);
    if (xbox_one != m_emulated_devices.end() && xbox_one->second &&
        static_cast<const XboxOneGamepadDevice &>(*xbox_one->second).is_legacy_adapter())
    {
        return nullptr;
    }
    const char *name = nullptr;
    size_t controllers = 0;
    for_each_usb_instance([&](const auto &instance) {
        if (instance->profiles.empty() || instance->subtype == SubType_Microphone)
        {
            return;
        }
        controllers += instance->profiles.size();
        name = instance->profiles.front()->name;
    });
    return controllers == 1 && name[0] ? name : nullptr;
}

bool ProfileManager::ps3_on_rpcs3() const
{
    if (!rpcs3_takes_all_pads())
    {
        return false;
    }
    for (const auto &instance : m_usb_instances)
    {
        if (!instance)
        {
            continue;
        }
        for (const auto &profile : instance->profiles)
        {
            if (profile->ps3_on_rpcs3)
            {
                return true;
            }
        }
    }
    return false;
}

uint8_t ProfileManager::xbox_one_signer_priority(const Device *device) const
{
    bool held = false;
    bool playing = false;
    for_each_active_profile([&](uint32_t, const std::shared_ptr<Profile> &profile) {
        for (const auto &claimed : profile->claimed_devices)
        {
            if (claimed.second.get() == device)
            {
                (profile->xbox_one_auth_held ? held : playing) = true;
            }
        }
    });
    if (held)
    {
        return AuthBroker::SIGNER_HELD;
    }
    return playing ? AuthBroker::SIGNER_PLAYING : AuthBroker::SIGNER_IDLE;
}

size_t ProfileManager::usb_instance_count() const
{
    size_t count = 0;
    for (const auto &instance : m_usb_instances)
    {
        if (instance)
        {
            count++;
        }
    }
    return count;
}

std::shared_ptr<UsbDevice> ProfileManager::get_usb_instance(uint8_t id)
{
    return (id < 32) ? m_usb_instances[id] : nullptr;
}

void ProfileManager::set_usb_instance(uint8_t id, std::shared_ptr<UsbDevice> instance)
{
    if (id < 32)
        m_usb_instances[id] = instance;
}

std::shared_ptr<UsbDevice> ProfileManager::get_usb_instance_by_epin(uint8_t ep)
{
    return (ep < 16) ? m_usb_instances_by_epin[ep] : nullptr;
}

void ProfileManager::set_usb_instance_by_epin(uint8_t ep, std::shared_ptr<UsbDevice> instance)
{
    if (ep < 16)
        m_usb_instances_by_epin[ep] = instance;
}

std::shared_ptr<UsbDevice> ProfileManager::get_usb_instance_by_epout(uint8_t ep)
{
    return (ep < 16) ? m_usb_instances_by_epout[ep] : nullptr;
}

void ProfileManager::set_usb_instance_by_epout(uint8_t ep, std::shared_ptr<UsbDevice> instance)
{
    if (ep < 16)
        m_usb_instances_by_epout[ep] = instance;
}

void ProfileManager::map_usb_instance_epin(uint8_t ep, uint8_t interface_id)
{
    // A device on the USB hub output owns its port's endpoints, they aren't the native port's
    if (usb_port::current() != usb_port::NATIVE)
    {
        return;
    }
    set_usb_instance_by_epin(ep & (~0x80), get_usb_instance(interface_id));
}

void ProfileManager::map_usb_instance_epout(uint8_t ep, uint8_t interface_id)
{
    if (usb_port::current() != usb_port::NATIVE)
    {
        return;
    }
    set_usb_instance_by_epout(ep, get_usb_instance(interface_id));
}

std::shared_ptr<UsbDevice> ProfileManager::get_emulated_device(ConsoleMode mode)
{
    auto it = m_emulated_devices.find(mode);
    return (it != m_emulated_devices.end()) ? it->second : nullptr;
}

void ProfileManager::set_emulated_device(ConsoleMode mode, std::shared_ptr<UsbDevice> device)
{
    m_emulated_devices[mode] = device;
}
