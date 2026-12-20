#include "managers/config_manager.hpp"
#include "emulation/usb/hid_device.h"

ConfigManager &ConfigManager::instance()
{
    static ConfigManager manager;
    return manager;
}

bool ConfigManager::mode_recently_changed(uint32_t now, uint32_t window_ms) const
{
    return (now - m_time_since_mode) < window_ms;
}

bool ConfigManager::is_startup_trigger_latched(const StartupTriggerKey &key) const
{
    for (const auto &latched : m_latched_startup_triggers)
    {
        if (latched == key)
            return true;
    }
    return false;
}

void ConfigManager::latch_startup_trigger(const StartupTriggerKey &key)
{
    if (!is_startup_trigger_latched(key))
        m_latched_startup_triggers.push_back(key);
}
void ConfigManager::host_detected(ConsoleMode mode)
{
    // Already known, and a profile picked another mode for it (eg a keyboard can only be HID).
    // Requesting it again would just reload back into that mode.
    if (mode == m_detected_mode && m_current_mode != mode)
    {
        return;
    }
    m_detected_mode = mode;
    m_requested_mode = mode;
}

bool ConfigManager::should_reinit(uint32_t now) const
{
    return !m_updating_firmware &&
           (m_requested_mode != m_current_mode || (m_reinit_time && now > m_reinit_time));
}

void ConfigManager::begin_reinit()
{
    m_mode_changed = true;
    m_reloading = true;
    m_reinit_time = 0;
}

void ConfigManager::finish_reinit(uint32_t now)
{
    m_time_since_mode = now;
    m_reloading = false;
    m_full_reload = false;
    m_reinitialize_device_stack = false;
}

void ConfigManager::clear_all()
{
    m_current_mode = ModeHid;
    m_requested_mode = ModeHid;
    m_mode_changed = false;
    m_working = false;
    m_updating_firmware = false;
    m_last_firmware_update = 0;
    m_loaded_any = false;
    m_has_bluetooth = false;
    m_reloading = false;
    m_reinitialize_device_stack = false;
    m_restart_device_stack = false;
    m_reinit_time = 0;
    m_time_since_mode = 0;
    m_seen_masks = 0;
    m_local_inputs_owner = nullptr;
    m_forced_mode_deferred = false;
    m_mode_from_profile = false;
    m_rpcs3_detected = false;
    m_detected_mode = ModeHid;
    m_last_profile_mode = ModeHid;
    m_latched_startup_triggers.clear();
}

void ConfigManager::rpcs3_detected()
{
    m_rpcs3_detected = true;
    if (HIDConfigDevice::tool_may_be_open())
    {
        bool already = m_forced_mode_deferred && m_deferred_mode == ModePs3;
        defer_forced_mode(ModePs3);
        // Nothing reloads here, so the tool would only see the deferral on its next connect. This runs
        // from a control request, so leave the main loop to send the loaded event that has it re-read it.
        if (!already)
        {
            HIDConfigDevice::reload_missed();
        }
        return;
    }
    m_requested_mode = ModePs3;
    m_mode_from_profile = true;
}

void ConfigManager::clear_rpcs3_detected()
{
    m_rpcs3_detected = false;
    if (m_forced_mode_deferred && m_deferred_mode == ModePs3)
    {
        // Never applied, so there is no mode to go back from
        m_forced_mode_deferred = false;
        return;
    }
    m_mode_from_profile = false;
    m_requested_mode = m_detected_mode;
}
