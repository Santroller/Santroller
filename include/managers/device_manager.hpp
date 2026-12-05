#pragma once
#include <vector>
#include <unordered_map>
#include <map>
#include <memory>
#include <cstddef>
#include <stdint.h>
#include "config.pb.h"

class Device;
class UsbHostInterface;

class DeviceManager
{
public:
    // Defined in one place: inline, every file that used it got its own copy of the static's exit-time
    // destructor (~1.3KB in all), which never runs anyway
    static DeviceManager &instance();

    // Active devices management
    void add_active_device(std::shared_ptr<Device> device);
    void remove_active_device(std::shared_ptr<Device> device);
    void clear_active_devices();
    template <typename Func>
    void for_each_active_device(Func func)
    {
        for (const auto &device : m_active_devices)
        {
            func(device);
        }
    }

    // Root devices (by ID)
    std::shared_ptr<Device> get_root_device(uint32_t id);
    void set_root_device(uint32_t id, std::shared_ptr<Device> device);
    void remove_root_device(uint32_t id);
    void mark_root_devices_disconnected();
    void remove_disconnected_root_devices();
    // End and drop the root devices whose ids aren't in ids, before the new config builds its own
    void remove_root_devices_not_in(const std::vector<uint32_t> &ids);
    // End and drop every root device an app firmware update doesn't need (see Device::needed_for_firmware_update)
    void end_devices_for_firmware_update(bool over_bluetooth);

    // Assignable devices
    void add_assignable_device(std::shared_ptr<Device> device);
    void clear_assignable_devices();
    size_t assignable_device_count() const;
    std::shared_ptr<Device> last_assignable_device() const;
    template <typename Predicate>
    std::shared_ptr<Device> find_assignable_device_if(Predicate predicate) const
    {
        for (const auto &device : m_assignable_devices)
        {
            if (predicate(device))
            {
                return device;
            }
        }
        return nullptr;
    }
    template <typename Predicate>
    std::shared_ptr<Device> claim_assignable_device_if(Predicate predicate)
    {
        auto it = m_assignable_devices.begin();
        while (it != m_assignable_devices.end())
        {
            auto device = *it;
            if (predicate(device))
            {
                m_assignable_devices.erase(it);
                return device;
            }
            ++it;
        }
        return nullptr;
    }
    template <typename Func>
    void for_each_assignable_device(Func func)
    {
        for (const auto &device : m_assignable_devices)
        {
            func(device);
        }
    }

    // Auth devices (by console mode)
    std::shared_ptr<UsbHostInterface> get_auth_device(ConsoleMode mode);
    void set_auth_device(ConsoleMode mode, std::shared_ptr<UsbHostInterface> device);
    void clear_auth_devices();
    void remove_device(Device *device);

    void update(bool profile_changed, bool send_events);
    void update_all_devices(bool profile_changed, bool send_events);
    void clear_all();

    std::shared_ptr<class PSXEmulationDevice> get_psx_emulation_device() const { return m_psx_emulation_device; }
    std::shared_ptr<class WiiExtensionEmulationDevice> get_wii_emulation_device() const { return m_wii_emulation_device; }
    void set_psx_emulation_device(std::shared_ptr<class PSXEmulationDevice> device) { m_psx_emulation_device = device; }
    void set_wii_emulation_device(std::shared_ptr<class WiiExtensionEmulationDevice> device) { m_wii_emulation_device = device; }
    std::shared_ptr<class JoybusEmulationDevice> get_joybus_emulation_device() const { return m_joybus_emulation_device; }
    std::shared_ptr<class SNESEmulationDevice> get_snes_emulation_device() const { return m_snes_emulation_device; }
    void set_joybus_emulation_device(std::shared_ptr<class JoybusEmulationDevice> device) { m_joybus_emulation_device = device; }
    void set_snes_emulation_device(std::shared_ptr<class SNESEmulationDevice> device) { m_snes_emulation_device = device; }
    bool is_psx_communicating() const;
    bool is_wii_communicating() const;
    bool is_joybus_communicating() const;
    bool is_snes_communicating() const;

private:
    DeviceManager() = default;
    ~DeviceManager() = default;
    DeviceManager(const DeviceManager &) = delete;
    DeviceManager &operator=(const DeviceManager &) = delete;

    std::vector<std::shared_ptr<Device>> m_active_devices;
    std::unordered_map<uint32_t, std::shared_ptr<Device>> m_root_devices;
    std::vector<std::shared_ptr<Device>> m_assignable_devices;
    std::map<ConsoleMode, std::shared_ptr<UsbHostInterface>> m_auth_devices;
    std::shared_ptr<class PSXEmulationDevice> m_psx_emulation_device;
    std::shared_ptr<class WiiExtensionEmulationDevice> m_wii_emulation_device;
    std::shared_ptr<class JoybusEmulationDevice> m_joybus_emulation_device;
    std::shared_ptr<class SNESEmulationDevice> m_snes_emulation_device;
};
