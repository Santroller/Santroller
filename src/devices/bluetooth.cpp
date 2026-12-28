#include "devices/bluetooth.hpp"
#include <pico/cyw43_arch.h>
#include "hardware/watchdog.h"
#include "events.pb.h"
#include "emulation/usb/hid_device.h"
#include "config/config.hpp"
#include "managers/config_manager.hpp"
#include "managers/inactivity_manager.hpp"
#include "managers/profile_manager.hpp"
#include "managers/device_manager.hpp"
#include "devices/bt/bt_classic_rx.hpp"
#include "devices/bt/ble_rx.hpp"
#include "devices/bt/bluetooth_stack.hpp"
#include "devices/bt/bt_host.hpp"
#include "devices/bt/bluetooth_status.hpp"
#include "emulation/usb/device.hpp"
#include "usb/pio_hub/pio_usb_hub.hpp"
#include "tusb.h"
BluetoothDevice::BluetoothDevice(proto_BluetoothDevice device, uint16_t id) : Device(id), m_device(device), m_sync(device.has_syncPin ? device.syncPin : -1)
{
}
// No CYW43, so its pins are free again, but the probe drove them. A device set up before the probe on any
// of them has to set up again, which a full reload does (the stack stays up, so the probe isn't repeated)
void BluetoothDevice::set_up_cyw43_pin_users_again()
{
    if (!BluetoothStack::instance().take_cyw43_pins_released())
    {
        return;
    }
    bool clash = false;
    DeviceManager::instance().for_each_active_device([&](const std::shared_ptr<Device> &device) {
        for (uint8_t pin = 0; pin < NUM_BANK0_GPIOS; pin++)
        {
            if (device.get() != this && BluetoothStack::instance().is_cyw43_pin(pin) && device->using_pin(pin))
            {
                clash = true;
            }
        }
    });
    if (clash)
    {
        printf("bt devs on cyw43 pins, reinit\r\n");
        ConfigManager::instance().set_full_reload(true);
        reload();
    }
}

void BluetoothDevice::restart_if_pins_saved()
{
    if (!BluetoothStack::instance().cyw43_pins_pending())
    {
        return;
    }
    // The delay lets the tool's save request finish first
    printf("bt cyw43 pins saved, restart\r\n");
    ConfigManager::instance().set_bluetooth_available(false);
    watchdog_reboot(0, 0, 200);
}

Cyw43Pins BluetoothDevice::wireless_pins(const proto_BluetoothDevice &device)
{
    switch (device.has_wirelessPins ? device.wirelessPins : WirelessPinsPicoW)
    {
    case WirelessPinsWaveshareRp2350bPlusW:
        return {36, 37, 38, 39};
    case WirelessPinsCustom:
        // An unset pin is out of range, so the probe is skipped rather than driving GP0
        return {(uint8_t)(device.has_wlOnPin ? device.wlOnPin : 0xFF), (uint8_t)(device.has_wlDataPin ? device.wlDataPin : 0xFF),
                (uint8_t)(device.has_wlCsPin ? device.wlCsPin : 0xFF), (uint8_t)(device.has_wlClockPin ? device.wlClockPin : 0xFF)};
    case WirelessPinsPicoW:
    default:
        return {CYW43_DEFAULT_PIN_WL_REG_ON, CYW43_DEFAULT_PIN_WL_DATA_OUT, CYW43_DEFAULT_PIN_WL_CS, CYW43_DEFAULT_PIN_WL_CLOCK};
    }
}

void BluetoothDevice::begin()
{
    m_sync.begin();
    BluetoothStack::instance().set_device_id(m_id);
    ConfigManager::instance().set_bluetooth_config_only_allowed(!m_device.disableConfigOnly);
    if (!BluetoothStack::instance().set_cyw43_pins(wireless_pins(m_device)))
    {
        // The stack is already up on the old pins (or gave up on a CYW43 there), and BTstack can't be torn down
        // and started again. The tool applies edits before they're saved, and restarting now would drop the
        // unsaved config, so keep going on the old pins: saving restarts onto the new ones
        printf("bt cyw43 pins changed, restart on save\r\n");
    }
    if (BluetoothStack::instance().initialized())
    {
        if (!BluetoothStack::instance().is_powered())
        {
            BluetoothStack::instance().power_on();
        }
        // Something else (eg a bluetooth profile) may have started the stack first
        set_up_cyw43_pin_users_again();
        ConfigManager::instance().set_bluetooth_available(BluetoothStack::instance().controller_available());
        return;
    }
    printf("bt dev init\r\n");
    if (BluetoothStack::instance().begin())
    {
        set_up_cyw43_pin_users_again();
        BluetoothStack::instance().power_on();
        // Without a CYW43 this waits for a USB adapter, see update()
        ConfigManager::instance().set_bluetooth_available(BluetoothStack::instance().controller_available());
        printf("bt dev init ok\r\n");
    }
    else
    {
        printf("bt dev init fail\r\n");
        ConfigManager::instance().set_bluetooth_available(false);
    }
}

void BluetoothDevice::rescan(bool first)
{
    if (first)
    {
        bt_host_add_assignable_devices(true);
    }
}

void BluetoothDevice::end(bool full)
{
    m_sync.end();
    // Whatever replaces this device decides whether they're kept out
    set_controllers_allowed(true);
    // Whatever replaces this device decides whether the pins still need a restart
    BluetoothStack::instance().clear_cyw43_pins_pending();
    if (m_timed_out)
    {
        // Whatever replaces this device decides whether bluetooth stays off
        m_timed_out = false;
        BluetoothStack::instance().power_on();
    }
    ConfigManager::instance().set_bluetooth_config_only_allowed(true);
    if (full)
    {
        BluetoothStack::instance().power_off();
        ConfigManager::instance().set_bluetooth_available(false);
    }
}
BluetoothDevice::~BluetoothDevice()
{
}

void BluetoothDevice::update(bool full_poll, bool send_events)
{
    // A USB adapter was plugged in or pulled out. Profiles only make their bluetooth instances when
    // they load, so reload for them to pick it up (or drop it)
    bool available = BluetoothStack::instance().controller_available();
    if (available != ConfigManager::instance().has_bluetooth())
    {
        printf("bt ctrl %s\r\n", available ? "available" : "gone");
        ConfigManager::instance().set_bluetooth_available(available);
        reload();
        full_poll = true;
    }
    // full polls only happen when a tool loads or the profile changes, so host connections and
    // disconnections are sent as they happen too
    bool host_connected = bluetooth_host_connected();
    if (full_poll || host_connected != m_sent_host_connected)
    {
        proto_Event event = proto_Event_init_default;
        event.which_event = proto_Event_device_tag;
        event.event.device.id = m_id;
        event.event.device.connected = ConfigManager::instance().has_bluetooth();
        event.event.device.has_hostConnected = true;
        event.event.device.hostConnected = host_connected;
        // try again next update if no tool is listening
        m_sent_host_connected = HIDConfigDevice::send_event(event, full_poll) ? host_connected : -1;
    }
    bt_host_update_interfaces(full_poll, send_events);
    if (m_sync.pressed())
    {
        InactivityManager::instance().input_activity(millis());
        start_discovery();
    }
    if (m_device.has_timeoutSec && m_device.timeoutSec)
    {
        update_timeout();
    }
    if (m_device.onlyWhileHostAwake)
    {
        update_host_awake_gate();
    }
}

void BluetoothDevice::set_controllers_allowed(bool allowed)
{
    if (m_controllers_allowed == allowed)
    {
        return;
    }
    m_controllers_allowed = allowed;
    printf("bt ctrls %s\r\n", allowed ? "allowed" : "kept out, usb host off");
    ble_set_reconnect_allowed(allowed);
    btc_set_reconnect_allowed(allowed);
}

void BluetoothDevice::update_host_awake_gate()
{
    // One already connecting as the gate closed can still turn up, so keep dropping them, but leave each
    // time to disconnect
    static constexpr uint32_t DROP_INTERVAL_MS = 1000;
    const uint32_t now = millis();
    // The hub output stays up as controllers come and go, so it's always the host that stops and starts it
    const bool hub_active = PioUsbHub::instance().host_active();
    if (hub_active && !m_hub_active)
    {
        m_hub_starts++;
    }
    m_hub_active = hub_active;
    const bool bus_active = (tud_connected() && !tud_suspended() && !UsbDevice::bus_idle()) || hub_active;
    const auto &profiles = ProfileManager::instance();
    const bool allowed = m_host_awake_gate.update(bus_active, profiles.host_in_standby(), profiles.host_lit_player_led(),
                                                  UsbDevice::host_resets + m_hub_starts, now);
    const bool closing = m_controllers_allowed && !allowed;
    set_controllers_allowed(allowed);
    if (!allowed && (closing || now - m_last_drop >= DROP_INTERVAL_MS))
    {
        m_last_drop = now;
        bt_host_disconnect_all();
    }
}

void BluetoothDevice::update_timeout()
{
    auto &stack = BluetoothStack::instance();
    if (!stack.initialized())
    {
        return;
    }
    bool idle = InactivityManager::instance().idle_ms(millis()) >= m_device.timeoutSec * 1000;
    if (!idle)
    {
        if (m_timed_out)
        {
            printf("bt timeout over, pwr on\r\n");
            m_timed_out = false;
            stack.power_on();
        }
        return;
    }
    if (m_timed_out)
    {
        return;
    }
    // Only time out when acting as a bluetooth controller, as inputs on this controller are
    // what turn bluetooth back on, and connected controllers would be cut off
    bool bluetooth_output = false;
    ProfileManager::instance().for_each_instance([&](const std::shared_ptr<Instance> &instance) {
        bluetooth_output |= instance->is_bluetooth();
    });
    if (!bluetooth_output || bt_host_assignable_interface_count())
    {
        return;
    }
    printf("bt timeout, pwr off\r\n");
    m_timed_out = true;
    stack.power_off();
}

bool BluetoothDevice::using_pin(uint8_t pin)
{
    return BluetoothStack::instance().using_cyw43_pin(pin) || m_sync.using_pin(pin);
}

#include "bluetooth.h"
#include "btstack_defines.h"
#include "btstack_run_loop.h"

namespace
{
enum ScanPhase
{
    SCAN_PHASE_IDLE,
    SCAN_PHASE_BLE,
    SCAN_PHASE_CLASSIC_GIAC,
    SCAN_PHASE_CLASSIC_LIAC,
};

static ScanPhase s_scan_phase = SCAN_PHASE_IDLE;
static btstack_timer_source_t s_scan_timer;

static void scan_timer_callback(btstack_timer_source_t *ts)
{
    bt_discovery_stop();
}
}

void bt_discovery_stop()
{
    btstack_run_loop_remove_timer(&s_scan_timer);
    s_scan_phase = SCAN_PHASE_IDLE;
    ble_stop_scan();
    btc_stop_scan();
}

bool bt_reboot_allowed()
{
    const auto &config = ConfigManager::instance();
    return !config.is_working() && !config.is_updating_firmware() && !HIDConfigDevice::tool_may_be_open();
}

void bt_discovery_on_device_found()
{
    bt_discovery_stop();
}

void bt_classic_on_inquiry_complete_empty()
{
    if (s_scan_phase == SCAN_PHASE_CLASSIC_GIAC)
    {
        s_scan_phase = SCAN_PHASE_CLASSIC_LIAC;
        printf("giac done no conn, try liac\r\n");
        btc_start_scan(GAP_IAC_LIMITED_INQUIRY);
    }
    else if (s_scan_phase == SCAN_PHASE_CLASSIC_LIAC)
    {
        s_scan_phase = SCAN_PHASE_CLASSIC_GIAC;
        printf("liac done no conn, stop\r\n");
        bt_discovery_stop();
    }
}

void BluetoothDevice::handle_command(proto_Command command)
{
    if (command.which_command == proto_Command_scan_tag)
    {
        start_discovery();
    }
}

void BluetoothDevice::start_discovery()
{
    printf("bt scan start pwr=%d\r\n", (int)BluetoothStack::instance().is_powered());
    bt_discovery_stop();
    if (m_device.onlyWhileHostAwake)
    {
        m_host_awake_gate.pairing_started(millis());
        set_controllers_allowed(true);
    }

    s_scan_phase = SCAN_PHASE_CLASSIC_GIAC;
    btc_start_scan(GAP_IAC_GENERAL_INQUIRY);
    ble_start_scan();

    btstack_run_loop_set_timer(&s_scan_timer, 25000);
    btstack_run_loop_set_timer_handler(&s_scan_timer, scan_timer_callback);
    btstack_run_loop_add_timer(&s_scan_timer);
}