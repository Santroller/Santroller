#include "managers/device_manager.hpp"
#include "managers/config_manager.hpp"
#include "devices/base.hpp"
#include "devices/ps2_emulation.hpp"
#include "devices/joybus_emulation.hpp"
#include "devices/snes_emulation.hpp"
#include "devices/wii_emulation.hpp"
#include <algorithm>

DeviceManager &DeviceManager::instance()
{
    static DeviceManager manager;
    return manager;
}

void DeviceManager::add_active_device(std::shared_ptr<Device> device)
{
    m_active_devices.push_back(device);
}

void DeviceManager::remove_active_device(std::shared_ptr<Device> device)
{
    m_active_devices.erase(
        std::remove(m_active_devices.begin(), m_active_devices.end(), device),
        m_active_devices.end());
}

void DeviceManager::clear_active_devices()
{
    m_active_devices.clear();
}

std::shared_ptr<Device> DeviceManager::get_root_device(uint32_t id)
{
    auto it = m_root_devices.find(id);
    return (it != m_root_devices.end()) ? it->second : nullptr;
}

void DeviceManager::set_root_device(uint32_t id, std::shared_ptr<Device> device)
{
    m_root_devices[id] = device;
}

void DeviceManager::remove_root_device(uint32_t id)
{
    m_root_devices.erase(id);
}

void DeviceManager::mark_root_devices_disconnected()
{
    for (auto &device : m_root_devices)
    {
        device.second->still_connected = false;
    }
}

void DeviceManager::remove_root_devices_not_in(const std::vector<uint32_t> &ids)
{
    auto it = m_root_devices.begin();
    while (it != m_root_devices.end())
    {
        if (std::find(ids.begin(), ids.end(), it->first) == ids.end())
        {
            it->second->end(true);
            it = m_root_devices.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void DeviceManager::end_devices_for_firmware_update(bool over_bluetooth)
{
    m_active_devices.clear();
    m_assignable_devices.clear();
    m_auth_devices.clear();
    auto it = m_root_devices.begin();
    while (it != m_root_devices.end())
    {
        if (it->second->needed_for_firmware_update(over_bluetooth))
        {
            ++it;
            continue;
        }
        it->second->end(true);
        it = m_root_devices.erase(it);
    }
    m_psx_emulation_device.reset();
    m_wii_emulation_device.reset();
    m_joybus_emulation_device.reset();
    m_snes_emulation_device.reset();
}

void DeviceManager::remove_disconnected_root_devices()
{
    auto it = m_root_devices.begin();
    while (it != m_root_devices.end())
    {
        if (!it->second->still_connected)
        {
            it->second->end(true);
            it = m_root_devices.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void DeviceManager::add_assignable_device(std::shared_ptr<Device> device)
{
    if (!device)
    {
        return;
    }
    if (!device->is_midi_device())
    {
        for (const auto &existing : m_assignable_devices)
        {
            if (existing.get() == device.get())
            {
                return;
            }
        }
    }
    m_assignable_devices.push_back(device);
}

size_t DeviceManager::assignable_device_count() const
{
    return m_assignable_devices.size();
}

void DeviceManager::clear_assignable_devices()
{
    m_assignable_devices.clear();
}

std::shared_ptr<Device> DeviceManager::last_assignable_device() const
{
    return m_assignable_devices.empty() ? nullptr : m_assignable_devices.back();
}

std::shared_ptr<UsbHostInterface> DeviceManager::get_auth_device(ConsoleMode mode)
{
    auto it = m_auth_devices.find(mode);
    return (it != m_auth_devices.end()) ? it->second : nullptr;
}

void DeviceManager::set_auth_device(ConsoleMode mode, std::shared_ptr<UsbHostInterface> device)
{
    m_auth_devices[mode] = device;
}

void DeviceManager::update(bool profile_changed, bool send_events)
{
    for (const auto &device : m_active_devices)
    {
        if (ConfigManager::instance().is_updating_firmware())
        {
            return;
        }
        device->update(profile_changed, send_events);
    }
    for (const auto &device : m_assignable_devices)
    {
        if (ConfigManager::instance().is_updating_firmware())
        {
            return;
        }
        device->update(profile_changed, send_events);
    }
}

void DeviceManager::update_all_devices(bool profile_changed, bool send_events)
{
    update(profile_changed, send_events);
}

void DeviceManager::clear_auth_devices()
{
    m_auth_devices.clear();
}

void DeviceManager::remove_device(Device *device)
{
    if (!device)
    {
        return;
    }

    auto is_device = [device](const std::shared_ptr<Device> &candidate) {
        return candidate.get() == device;
    };

    m_active_devices.erase(std::remove_if(m_active_devices.begin(), m_active_devices.end(), is_device),
                           m_active_devices.end());
    m_assignable_devices.erase(std::remove_if(m_assignable_devices.begin(), m_assignable_devices.end(), is_device),
                               m_assignable_devices.end());

    for (auto it = m_auth_devices.begin(); it != m_auth_devices.end();)
    {
        if (reinterpret_cast<void *>(it->second.get()) == reinterpret_cast<void *>(device))
        {
            it = m_auth_devices.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void DeviceManager::clear_all()
{
    m_active_devices.clear();
    m_root_devices.clear();
    m_assignable_devices.clear();
    m_auth_devices.clear();
    m_psx_emulation_device.reset();
    m_wii_emulation_device.reset();
    m_joybus_emulation_device.reset();
    m_snes_emulation_device.reset();
}

bool DeviceManager::is_psx_communicating() const
{
    return m_psx_emulation_device ? m_psx_emulation_device->is_communicating() : false;
}

bool DeviceManager::is_wii_communicating() const
{
    return m_wii_emulation_device ? m_wii_emulation_device->is_communicating() : false;
}

bool DeviceManager::is_joybus_communicating() const
{
    return m_joybus_emulation_device ? m_joybus_emulation_device->is_communicating() : false;
}

bool DeviceManager::is_snes_communicating() const
{
    return m_snes_emulation_device ? m_snes_emulation_device->is_communicating() : false;
}
