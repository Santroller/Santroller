#include "config/device_factory.hpp"
#include <cstring>
#include "devices/bt/bt_tlv_storage.hpp"
#include "devices/accelerometer.hpp"
#include "devices/crkd.hpp"
#include "devices/crkd_drum.hpp"
#include "devices/wii.hpp"
#include "devices/ps2.hpp"
#include "devices/ps2_emulation.hpp"
#include "devices/wii_emulation.hpp"
#include "devices/snes.hpp"
#include "devices/snes_emulation.hpp"
#include "devices/joybus.hpp"
#include "devices/joybus_emulation.hpp"
#include "devices/protar_neck.hpp"
#include "devices/bhdrum.hpp"
#include "devices/wtdrum.hpp"
#include "devices/crazyneck.hpp"
#include "devices/djh.hpp"
#include "devices/gh5neck.hpp"
#include "devices/max1704x.hpp"
#include "devices/xbox_one_auth.hpp"
#include "devices/mpr121.hpp"
#include "devices/display.hpp"
#include "devices/usb.hpp"
#include "devices/ads1115.hpp"
#include "devices/debug.hpp"
#include "devices/midiserial.hpp"
#include "devices/ws2812.hpp"
#include "devices/stp16cpc.hpp"
#include "devices/gpio_led_group.hpp"
#include "devices/drum_kit.hpp"
#include "devices/single_input.hpp"
#include "devices/apa102.hpp"
#include "devices/multiplexer.hpp"
#include "devices/bluetooth.hpp"
#include "devices/vtechexpander.hpp"
#include "devices/matrix.hpp"
#include "devices/switch_network.hpp"
#include "devices/infinium_fader.hpp"
#include "devices/secondary_pico.hpp"
#include "devices/cycle.hpp"
#include "devices/toggle.hpp"
#include "devices/dmx.hpp"
#include "devices/encoder.hpp"
#include "devices/xbox360_rf.hpp"
#include "devices/power_management.hpp"
#include "devices/adc_battery.hpp"
#include "devices/usb_hub_output.hpp"

// Static storage for emulation devices and state
static std::map<int32_t, int32_t> s_cycle_states;
static std::map<int32_t, bool> s_toggle_states;
static uint8_t s_arcade_side = 1;
static proto_AuthTrace s_auth_trace;
static bool s_has_auth_trace = false;
static std::map<int32_t, DeviceFactory::BluetoothPairingStateData> s_bluetooth_pairing_states;
static std::vector<uint32_t> s_last_cycle_states;

// Cycle state management
void DeviceFactory::set_cycle_state(int32_t id, int32_t state)
{
    s_cycle_states[id] = state;
}

int32_t DeviceFactory::get_cycle_state(int32_t id)
{
    auto it = s_cycle_states.find(id);
    return it != s_cycle_states.end() ? it->second : 0;
}

void DeviceFactory::add_last_cycle_state(uint32_t state)
{
    s_last_cycle_states.push_back(state);
}

void DeviceFactory::clear_cycle_states()
{
    s_cycle_states.clear();
    s_last_cycle_states.clear();
}

void DeviceFactory::foreach_cycle_state(std::function<void(int32_t id, int32_t state)> callback)
{
    for (auto &state : s_cycle_states)
    {
        callback(state.first, state.second);
    }
}

// Toggle state management
void DeviceFactory::set_toggle_state(int32_t id, bool state)
{
    s_toggle_states[id] = state;
}

bool DeviceFactory::get_toggle_state(int32_t id)
{
    auto it = s_toggle_states.find(id);
    return it != s_toggle_states.end() ? it->second : false;
}

void DeviceFactory::set_arcade_side(uint8_t side)
{
    s_arcade_side = side;
}

uint8_t DeviceFactory::get_arcade_side()
{
    return s_arcade_side;
}

void DeviceFactory::clear_arcade_side()
{
    s_arcade_side = 1;
}

void DeviceFactory::set_auth_trace(const proto_AuthTrace &trace)
{
    s_auth_trace = trace;
    s_has_auth_trace = true;
}

bool DeviceFactory::get_auth_trace(proto_AuthTrace &out)
{
    if (s_has_auth_trace)
    {
        out = s_auth_trace;
    }
    return s_has_auth_trace;
}

void DeviceFactory::clear_auth_trace()
{
    s_has_auth_trace = false;
}

void DeviceFactory::clear_toggle_states()
{
    s_toggle_states.clear();
}

void DeviceFactory::foreach_toggle_state(std::function<void(int32_t id, bool state)> callback)
{
    for (auto &state : s_toggle_states)
    {
        callback(state.first, state.second);
    }
}

// Bluetooth pairing state management
void DeviceFactory::set_bluetooth_pairing_state(int32_t id, const uint8_t mac[6], const char *name, bool ble,
                                                SubType subtype, BtControllerType controller_type,
                                                uint16_t vid, uint16_t pid,
                                                const uint8_t *link_key)
{
    BluetoothPairingStateData &state = s_bluetooth_pairing_states[id];
    memcpy(state.mac, mac, sizeof(state.mac));
    if (name)
    {
        strncpy(state.name, name, sizeof(state.name) - 1);
        state.name[sizeof(state.name) - 1] = '\0';
    }
    else
    {
        state.name[0] = '\0';
    }
    state.ble = ble;
    state.subtype = subtype;
    state.controller_type = controller_type;
    state.vid = vid;
    state.pid = pid;
    if (link_key)
    {
        state.has_link_key = true;
        memcpy(state.link_key, link_key, sizeof(state.link_key));
    }
    else if (!state.has_link_key)
    {
        state.has_link_key = false;
        memset(state.link_key, 0, sizeof(state.link_key));
    }
}

void DeviceFactory::set_bluetooth_pairing_link_key(int32_t id, const uint8_t key[16])
{
    auto it = s_bluetooth_pairing_states.find(id);
    if (it != s_bluetooth_pairing_states.end())
    {
        if (key)
        {
            it->second.has_link_key = true;
            memcpy(it->second.link_key, key, 16);
        }
        else
        {
            it->second.has_link_key = false;
            memset(it->second.link_key, 0, sizeof(it->second.link_key));
        }
    }
}

bool DeviceFactory::get_bluetooth_pairing_state(int32_t id, BluetoothPairingStateData &out)
{
    auto it = s_bluetooth_pairing_states.find(id);
    if (it == s_bluetooth_pairing_states.end())
    {
        return false;
    }
    out = it->second;
    return true;
}

int32_t DeviceFactory::find_bluetooth_pairing_id_by_mac(const uint8_t mac[6])
{
    // Negative IDs are fixed slots (-2 is the Wiimote emulator's host), which sort first. The same
    // address can end up in one of those and as a controller pairing, and the controller one is
    // what everything looking up a controller wants.
    int32_t special = -1;
    for (const auto &pair : s_bluetooth_pairing_states)
    {
        if (memcmp(pair.second.mac, mac, 6) == 0)
        {
            if (pair.first >= 0)
                return pair.first;
            if (special == -1)
                special = pair.first;
        }
    }
    return special;
}

bool DeviceFactory::find_bluetooth_pairing_state_by_mac(const uint8_t mac[6], BluetoothPairingStateData &out)
{
    int32_t id = find_bluetooth_pairing_id_by_mac(mac);
    if (id < 0)
    {
        return false;
    }
    return get_bluetooth_pairing_state(id, out);
}

int32_t DeviceFactory::allocate_bluetooth_pairing_id()
{
    int32_t next_id = 0;
    while (s_bluetooth_pairing_states.find(next_id) != s_bluetooth_pairing_states.end())
    {
        next_id++;
    }
    return next_id;
}

void DeviceFactory::remove_bluetooth_pairing_state(int32_t id)
{
    auto it = s_bluetooth_pairing_states.find(id);
    if (it != s_bluetooth_pairing_states.end())
    {
        BtTlvStorage::instance().delete_tags_for_mac(it->second.mac);
        s_bluetooth_pairing_states.erase(it);
    }
}

void DeviceFactory::clear_bluetooth_pairing_states()
{
    s_bluetooth_pairing_states.clear();
    BtTlvStorage::instance().clear();
}

void DeviceFactory::foreach_bluetooth_pairing_state(std::function<void(int32_t id, const BluetoothPairingStateData &state)> callback)
{
    for (auto &state : s_bluetooth_pairing_states)
    {
        callback(state.first, state.second);
    }
}

const std::vector<uint32_t> &DeviceFactory::get_last_cycle_states()
{
    return s_last_cycle_states;
}

std::shared_ptr<Device> DeviceFactory::create_device(
    const proto_Device &proto_device,
    uint32_t device_id,
    const DeviceReloadState *previous_state)
{
    std::shared_ptr<Device> device;

    switch (proto_device.which_device)
    {
    case proto_Device_accelerometer_tag:
        device = std::make_shared<AccelerometerDevice>(proto_device.device.accelerometer, device_id);
        break;

    case proto_Device_crkdNeck_tag:
        device = std::make_shared<CrkdDevice>(proto_device.device.crkdNeck, device_id);
        break;

    case proto_Device_crkdDrum_tag:
        device = std::make_shared<CrkdDrumDevice>(proto_device.device.crkdDrum, device_id);
        break;

    case proto_Device_infiniumFader_tag:
        device = std::make_shared<InfiniumFaderDevice>(proto_device.device.infiniumFader, device_id);
        break;

    case proto_Device_wii_tag:
        // Preserve state from previous device
        device = std::make_shared<WiiDevice>(
            previous_state,
            proto_device.device.wii,
            device_id);
        break;
    case proto_Device_psx_tag:
        // Preserve state from previous device
        device = std::make_shared<PS2Device>(
            previous_state,
            proto_device.device.psx,
            device_id);
        break;
    case proto_Device_psxEmulation_tag:
        device = std::make_shared<PSXEmulationDevice>(previous_state, proto_device.device.psxEmulation, device_id);
        break;

    case proto_Device_wiiEmulation_tag:
        device = std::make_shared<WiiExtensionEmulationDevice>(previous_state, proto_device.device.wiiEmulation, device_id);
        break;

    case proto_Device_snes_tag:
        device = std::make_shared<SNESDevice>(proto_device.device.snes, device_id);
        break;

    case proto_Device_joybus_tag:
        device = std::make_shared<JoybusDevice>(proto_device.device.joybus, device_id);
        break;

    case proto_Device_joybusEmulation_tag:
        device = std::make_shared<JoybusEmulationDevice>(previous_state, proto_device.device.joybusEmulation, device_id);
        break;

    case proto_Device_snesEmulation_tag:
        device = std::make_shared<SNESEmulationDevice>(previous_state, proto_device.device.snesEmulation, device_id);
        break;

    case proto_Device_peripheral_tag:
        device = std::make_shared<SecondaryPicoDevice>(proto_device.device.peripheral, device_id);
        break;

    case proto_Device_protarNeck_tag:
        device = std::make_shared<ProtarNeckDevice>(proto_device.device.protarNeck, device_id);
        break;

    case proto_Device_bhDrum_tag:
        device = std::make_shared<BandHeroDrumDevice>(
            previous_state,
            proto_device.device.bhDrum,
            device_id);
        break;

    case proto_Device_worldTourDrum_tag:
        device = std::make_shared<WorldTourDrumDevice>(
            previous_state,
            proto_device.device.worldTourDrum,
            device_id);
        break;

    case proto_Device_crazyGuitarNeck_tag:
        device = std::make_shared<CrazyGuitarNeckDevice>(proto_device.device.crazyGuitarNeck, device_id);
        break;

    case proto_Device_djhTurntable_tag:
        device = std::make_shared<DjHeroTurntableDevice>(proto_device.device.djhTurntable, device_id);
        break;

    case proto_Device_gh5Neck_tag:
        device = std::make_shared<GH5NeckDevice>(proto_device.device.gh5Neck, device_id);
        break;

    case proto_Device_max1704x_tag:
        device = std::make_shared<Max1704XDevice>(proto_device.device.max1704x, device_id);
        break;

    case proto_Device_xboxOneAuth_tag:
        device = std::make_shared<XboxOneAuthDevice>(proto_device.device.xboxOneAuth, device_id);
        break;

    case proto_Device_mpr121_tag:
        device = std::make_shared<MPR121Device>(proto_device.device.mpr121, device_id);
        break;

    case proto_Device_display_tag:
        device = std::make_shared<DisplayDevice>(proto_device.device.display, device_id);
        break;

    case proto_Device_usbHost_tag:
        device = std::make_shared<USBHostHardwareDevice>(proto_device.device.usbHost, device_id);
        break;
    case proto_Device_usbHubOutput_tag:
        device = std::make_shared<UsbHubOutputDevice>(proto_device.device.usbHubOutput, device_id);
        break;

    case proto_Device_ads1115_tag:
        device = std::make_shared<ADS1115Device>(proto_device.device.ads1115, device_id);
        break;

    case proto_Device_debug_tag:
        device = std::make_shared<DebugDevice>(proto_device.device.debug, device_id);
        break;

    case proto_Device_midiSerial_tag:
        device = std::make_shared<MidiSerialDevice>(
            previous_state,
            proto_device.device.midiSerial,
            device_id);
        break;

    case proto_Device_ws2812_tag:
        device = std::make_shared<WS2812Device>(proto_device.device.ws2812, device_id);
        break;

    case proto_Device_stp16cpc_tag:
        device = std::make_shared<STP16CPCDevice>(proto_device.device.stp16cpc, device_id);
        break;

    case proto_Device_gpioLedGroup_tag:
        device = std::make_shared<GpioLedGroupDevice>(proto_device.device.gpioLedGroup, device_id);
        break;

    case proto_Device_drumKit_tag:
        // load_device gives it its pads
        device = std::make_shared<DrumKitDevice>(device_id);
        break;

    case proto_Device_singleInput_tag:
        // load_device gives it its input
        device = std::make_shared<SingleInputDevice>(device_id);
        break;

    case proto_Device_apa102_tag:
        device = std::make_shared<APA102Device>(proto_device.device.apa102, device_id);
        break;

    case proto_Device_multiplexer_tag:
        device = std::make_shared<MultiplexerDevice>(proto_device.device.multiplexer, device_id);
        break;

    case proto_Device_bt_tag:
        device = std::make_shared<BluetoothDevice>(proto_device.device.bt, device_id);
        break;

    case proto_Device_vtechExpander_tag:
        device = std::make_shared<VTechGuitarIOExpanderDevice>(proto_device.device.vtechExpander, device_id);
        break;

    case proto_Device_matrix_tag:
        device = std::make_shared<MatrixDevice>(proto_device.device.matrix, device_id);
        break;

    case proto_Device_switchNetwork_tag:
        device = std::make_shared<SwitchNetworkDevice>(proto_device.device.switchNetwork, device_id);
        break;

    case proto_Device_cycle_tag:
        device = std::make_shared<CycleDevice>(
            previous_state,
            proto_device.device.cycle,
            device_id,
            s_cycle_states[device_id],
            s_last_cycle_states);
        s_last_cycle_states.clear();
        break;

    case proto_Device_toggle_tag:
        device = std::make_shared<ToggleDevice>(
            previous_state,
            proto_device.device.toggle,
            device_id,
            s_toggle_states[device_id]);
        break;

    case proto_Device_dmx_tag:
        device = std::make_shared<DMXDevice>(proto_device.device.dmx, device_id);
        break;

    case proto_Device_encoder_tag:
        device = std::make_shared<EncoderDevice>(proto_device.device.encoder, device_id);
        break;

    case proto_Device_xbox360Rf_tag:
        device = std::make_shared<Xbox360RfDevice>(proto_device.device.xbox360Rf, device_id);
        break;

    case proto_Device_powerManagement_tag:
        device = std::make_shared<PowerManagementDevice>(proto_device.device.powerManagement, device_id);
        break;

    case proto_Device_adcBattery_tag:
        device = std::make_shared<AdcBatteryDevice>(proto_device.device.adcBattery, device_id);
        break;
    }

    return device;
}
