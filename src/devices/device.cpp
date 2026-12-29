#include "devices/base.hpp"
#include "managers/device_manager.hpp"

bool Device::is_wii_extension(WiiExtType type)
{
    return false;
}
bool Device::is_usb_device(proto_SpecificUsbDevice type)
{
    return false;
}
bool Device::is_usb_type(SubType type)
{
    return false;
}
bool Device::is_bluetooth_device(proto_SpecificBluetoothDevice type)
{
    return false;
}
bool Device::is_bluetooth_type(SubType type)
{
    return false;
}
bool Device::is_ps2_device(PS2ControllerType type)
{
    return false;
}
bool Device::has_midi_channel(uint8_t channel)
{
    return false;
}
void Device::rescan(bool first) {}
void Device::rescan_root(bool first)
{
    if (first)
    {
        DeviceManager::instance().add_assignable_device(DeviceManager::instance().get_root_device(m_id));
    }
}
