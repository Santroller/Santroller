#pragma once
#include "base.hpp"
#include "device.pb.h"
#include "sync_button.hpp"
#include "devices/bt/bluetooth_stack.hpp"
#include "devices/bt/host_awake_gate.hpp"
class BluetoothDevice : public Device
{
public:
    ~BluetoothDevice();
    BluetoothDevice(proto_BluetoothDevice device, uint16_t id);
    void begin();
    void end(bool full);
    void rescan(bool first);
    bool matches_reload_config(const proto_Device &config) const override
    {
        return config.which_device == proto_Device_bt_tag &&
               config.device.bt.has_syncPin == m_device.has_syncPin &&
               (!m_device.has_syncPin || config.device.bt.syncPin == m_device.syncPin) &&
               config.device.bt.has_timeoutSec == m_device.has_timeoutSec &&
               (!m_device.has_timeoutSec || config.device.bt.timeoutSec == m_device.timeoutSec) &&
               config.device.bt.disableConfigOnly == m_device.disableConfigOnly &&
               config.device.bt.onlyWhileHostAwake == m_device.onlyWhileHostAwake &&
               wireless_pins(config.device.bt) == wireless_pins(m_device);
    }
    // The CYW43 pins the config picks
    static Cyw43Pins wireless_pins(const proto_BluetoothDevice &device);
    // Restarts onto the CYW43 pins of a config that was just saved, if the stack is running on others
    static void restart_if_pins_saved();
    void update(bool full_poll, bool send_events);
    bool using_pin(uint8_t pin);
    void handle_command(proto_Command command);
    bool needed_for_firmware_update(bool over_bluetooth) const override { return over_bluetooth; }
    bool valid()
    {
        return false;
    }

private:
    void start_discovery();
    void update_timeout();
    void update_host_awake_gate();
    void set_controllers_allowed(bool allowed);
    void set_up_cyw43_pin_users_again();
    proto_BluetoothDevice m_device;
    SyncButton m_sync;
    bool m_timed_out = false;
    // For onlyWhileHostAwake
    HostAwakeGate m_host_awake_gate;
    bool m_controllers_allowed = true;
    uint32_t m_last_drop = 0;
    bool m_hub_active = false;
    uint32_t m_hub_starts = 0;
    // the host connection state last sent to the tool, -1 when it still needs sending
    int8_t m_sent_host_connected = -1;
};

void bt_discovery_stop();
// Whether a reboot to recover bluetooth would lose nothing: the tool may have edits that aren't saved
bool bt_reboot_allowed();
void bt_discovery_on_device_found();
void bt_classic_on_inquiry_complete_empty();