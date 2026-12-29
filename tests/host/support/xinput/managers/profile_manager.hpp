#pragma once
// Fake managers/profile_manager.hpp: the emulated devices a test adds, and whether they're a receiver's slots
#include <memory>
#include <vector>
#include "emulation/usb/device.hpp"

class ProfileManager
{
public:
    static ProfileManager &instance()
    {
        static ProfileManager manager;
        return manager;
    }
    void map_usb_instance_epin(uint8_t, uint8_t) {}
    void map_usb_instance_epout(uint8_t, uint8_t) {}
    bool xinput_receiver() const { return receiver; }
    std::shared_ptr<UsbDevice> get_usb_instance(uint8_t id) const { return id < devices.size() ? devices[id] : nullptr; }
    template <typename Func>
    void for_each_usb_instance(Func func) const
    {
        for (const auto &device : devices)
            func(device);
    }
    bool receiver = false;
    std::vector<std::shared_ptr<UsbDevice>> devices;
};
