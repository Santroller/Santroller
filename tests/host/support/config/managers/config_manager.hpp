#pragma once
// Fake managers/config_manager.hpp: records what ConfigLoader asks of it
#include "config_fakes.hpp"

class ConfigManager
{
public:
    static ConfigManager &instance()
    {
        static ConfigManager manager;
        return manager;
    }
    void clear_seen_masks() { fake_loader::state.calls.push_back("clear_seen_masks"); }
    void clear_deferred_forced_mode() {}
    bool is_forced_mode_deferred() const { return false; }
    ConsoleMode get_deferred_mode() const { return ModeHid; }
    ConsoleMode get_last_profile_mode() const { return m_last_profile_mode; }
    void set_last_profile_mode(ConsoleMode mode) { m_last_profile_mode = mode; }
    ConsoleMode get_current_mode() const { return fake_loader::state.requested_mode; }
    bool wants_standby_pass(bool) const { return false; }
    void set_standby_pass(bool pass) { fake_loader::state.calls.push_back(pass ? "standby_pass" : "end_standby_pass"); }
    bool is_mode_from_profile() const { return fake_loader::state.mode_from_profile; }
    void set_mode_from_profile(bool forced) { fake_loader::state.mode_from_profile = forced; }
    void request_mode(ConsoleMode mode)
    {
        fake_loader::state.calls.push_back("request_mode");
        fake_loader::state.requested_mode = mode;
    }
    ConsoleMode get_requested_mode() const { return fake_loader::state.requested_mode; }
    ConsoleMode get_detected_mode() const { return fake_loader::state.detected_mode; }
    bool should_reinitialize_device_stack() const { return fake_loader::state.should_reinitialize_device_stack; }
    void request_device_stack_reinit() { fake_loader::state.should_reinitialize_device_stack = true; }
    void set_device_name(const char *name)
    {
        fake_loader::state.device_name_set = name != nullptr;
        fake_loader::state.device_name = name ? name : "";
    }
    void set_manufacturer_name(const char *name)
    {
        fake_loader::state.manufacturer_name_set = name != nullptr;
        fake_loader::state.manufacturer_name = name ? name : "";
    }
    void set_xbox_one_legacy_adapter(bool legacy) { fake_loader::state.xbox_one_legacy_adapter = legacy; }
    bool xbox_one_legacy_adapter() const { return fake_loader::state.xbox_one_legacy_adapter; }
    bool xbox_one_legacy_adapter_gamepad() const { return fake_loader::state.xbox_one_legacy_adapter_gamepad; }
    void set_xbox_one_legacy_adapter_gamepad(bool gamepad) { fake_loader::state.xbox_one_legacy_adapter_gamepad = gamepad; }
    bool save_auth_trace() const { return fake_loader::state.save_auth_trace; }
    void set_save_auth_trace(bool save) { fake_loader::state.save_auth_trace = save; }
    bool has_loaded_any() const { return fake_loader::state.loaded_any; }
    void set_product_name(const char *) {}
    bool is_rpcs3_detected() const { return false; }
    void clear_rpcs3_detected() {}
    void sync_requested_mode_to_current() { fake_loader::state.calls.push_back("sync_requested_mode_to_current"); }

private:
    ConsoleMode m_last_profile_mode = ModeHid;
};
