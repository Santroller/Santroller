#pragma once
// Fake managers/profile_manager.hpp: records what ConfigLoader asks of it
#include <memory>
#include "emulation/usb/device.hpp"
#include "config_fakes.hpp"

class ProfileManager
{
public:
    static ProfileManager &instance()
    {
        static ProfileManager manager;
        return manager;
    }
    void prepare_for_config_reload()
    {
        fake_loader::state.calls.push_back("prepare_for_config_reload");
        fake_loader::state.previous_xbox_one_adapter = std::move(fake_loader::state.xbox_one_adapter);
        fake_loader::state.usb_instances_added = 0;
        fake_loader::state.usb_instances.clear();
    }
    void refresh_bt_config_name() {}
    void finish_config_reload() { fake_loader::state.calls.push_back("finish_config_reload"); }
    bool has_active_instances() const { return fake_loader::state.has_active_instances; }
    uint8_t usb_instance_count() const { return uint8_t(fake_loader::state.usb_instances_added); }
    void add_instance(std::shared_ptr<Instance>) { fake_loader::state.usb_instances_added++; }
    void set_usb_instance(uint8_t, std::shared_ptr<UsbDevice> instance) { fake_loader::state.usb_instances.push_back(instance); }
    template <typename Func>
    void for_each_usb_instance(Func func) const
    {
        for (const auto &instance : fake_loader::state.profile_usb_instances)
        {
            func(instance);
        }
        for (const auto &instance : fake_loader::state.usb_instances)
        {
            func(instance);
        }
    }
    std::shared_ptr<UsbDevice> reuse_usb_instance(uint8_t id, ConsoleMode mode, SubType subtype, bool auxiliary)
    {
        if (id == 0 && mode == ModeXboxOne && subtype == SubType_Gamepad && !auxiliary &&
            fake_loader::state.previous_xbox_one_adapter)
        {
            fake_loader::state.usb_instances_added++;
            return fake_loader::state.previous_xbox_one_adapter;
        }
        return nullptr;
    }
    std::shared_ptr<UsbDevice> get_emulated_device(ConsoleMode mode)
    {
        return mode == ModeXboxOne ? fake_loader::state.xbox_one_adapter : nullptr;
    }
    void set_emulated_device(ConsoleMode mode, std::shared_ptr<UsbDevice> device)
    {
        if (mode == ModeXboxOne)
        {
            fake_loader::state.xbox_one_adapter = std::move(device);
        }
    }
    void set_usb_reload_identity(uint8_t, ConsoleMode, SubType, bool) {}
    void finish_usb_instance_initialization(uint8_t) {}
    bool changed_types() const { return fake_loader::state.changed_types; }
    void update_xinput_receiver() {}
    void update_xbox_one_identity() {}
    size_t usb_gamepad_count() const { return 0; }
    bool rpcs3_takes_all_pads() const { return true; }
    const char *single_usb_profile_name() const { return nullptr; }
};
