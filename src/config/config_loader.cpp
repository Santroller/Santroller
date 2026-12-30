#include "config/config_loader.hpp"

#include "config/aux_config.hpp"
#include "config/config.hpp"
#include "config/device_factory.hpp"
#include "config/device_gate.hpp"
#include "devices/usb.hpp"
#include "emulation/usb/gh_arcade_device.h"
#include "emulation/usb/hid_device.h"
#include "emulation/usb/xinput_device.h"
#include "managers/device_manager.hpp"
#include "managers/profile_manager.hpp"
#include "managers/config_manager.hpp"
#include "managers/inactivity_manager.hpp"
#include "managers/battery_manager.hpp"
#include "devices/bt/bluetooth_stack.hpp"
#include "secondary_pico.hpp"
#include "main.hpp"
#include "usb/pio_hub/pio_usb_hub.hpp"

#include <memory>

bool load_device(pb_istream_t *stream, const pb_field_t *field, void **arg);
bool load_profile(pb_istream_t *stream, const pb_field_t *field, void **arg);

// Collects the ids of the config's devices without building them, leaving out the ones whose gate
// is closed
static bool collect_device_id(pb_istream_t *stream, const pb_field_t *field, void **arg)
{
    auto *ids = static_cast<std::vector<uint32_t> *>(*arg);
    pb_wire_type_t wire_type;
    uint32_t tag;
    bool eof;
    uint64_t id = 0;
    bool has_gate = false;
    proto_DeviceGate gate = proto_DeviceGate_init_zero;
    while (pb_decode_tag(stream, &wire_type, &tag, &eof))
    {
        if (tag == proto_Device_deviceid_tag && wire_type == PB_WT_VARINT)
        {
            if (!pb_decode_varint(stream, &id))
            {
                return false;
            }
        }
        else if (tag == proto_Device_gate_tag && wire_type == PB_WT_STRING)
        {
            pb_istream_t gate_stream;
            if (!pb_make_string_substream(stream, &gate_stream))
            {
                return false;
            }
            has_gate = pb_decode(&gate_stream, proto_DeviceGate_fields, &gate);
            if (!pb_close_string_substream(stream, &gate_stream))
            {
                return false;
            }
        }
        else if (!pb_skip_field(stream, wire_type))
        {
            return false;
        }
    }
    if (!has_gate || DeviceGates::instance().check(static_cast<uint32_t>(id), gate))
    {
        ids->push_back(static_cast<uint32_t>(id));
    }
    return eof;
}

bool ConfigLoader::apply(const ConfigImage &image, ConsoleMode current_mode)
{
    proto_Config config proto_Config_init_zero;
    DeviceManager &device_mgr = DeviceManager::instance();
    ProfileManager &profile_mgr = ProfileManager::instance();
    ConfigManager &config_mgr = ConfigManager::instance();

    // Pairings and bonds are learned by the device itself, so after the first load the copy in memory is
    // the real one. The tool's copy in an uploaded config can be older, and would forget new pairings
    const bool load_bluetooth = !s_bluetooth_loaded;
    s_bluetooth_loaded = true;

    DeviceFactory::clear_cycle_states();
    DeviceFactory::clear_toggle_states();
    DeviceFactory::clear_arcade_side();
    if (load_bluetooth)
    {
        DeviceFactory::clear_bluetooth_pairing_states();
    }
    pb_istream_t inputStream = pb_istream_from_buffer(image.data, image.main_size);
    device_mgr.clear_assignable_devices();

    config.devices.funcs.decode = &load_device;
    config.profiles.funcs.decode = &load_profile;
    config.guiConfig.funcs.decode = nullptr;
    config_mgr.clear_seen_masks();
    // The mode profiles are likely to force again, for devices that depend on it (they load first). One
    // deferred while the tool was open is applied by this load once the tool has gone.
    ConsoleMode last_profile_mode = ModeHid;
    if (config_mgr.is_mode_from_profile())
    {
        last_profile_mode = config_mgr.get_requested_mode();
    }
    else if (config_mgr.is_forced_mode_deferred() && !HIDConfigDevice::tool_may_be_open())
    {
        last_profile_mode = config_mgr.get_deferred_mode();
    }
    config_mgr.set_last_profile_mode(last_profile_mode);
    config_mgr.clear_deferred_forced_mode();
    if (config_mgr.is_mode_from_profile() && !HIDConfigDevice::tool_may_be_open())
    {
        // A profile forced the current mode. Go back to the detected host's mode in case none of the active
        // profiles force it now, any that still do put it back. Left alone while the tool is open, as
        // switching modes would drop its connection.
        config_mgr.set_mode_from_profile(false);
        config_mgr.request_mode(config_mgr.get_detected_mode());
    }
    BatteryManager::instance().begin_config_reload();
    DeviceGates::instance().clear();
    device_mgr.clear_active_devices();
    device_mgr.mark_root_devices_disconnected();
    profile_mgr.prepare_for_config_reload();
    UsbDevice::reset_ep();

    pb_istream_t auxInputStream = pb_istream_from_buffer(image.data + image.main_size, image.aux_size);
    proto_AuxConfigBlock block proto_AuxConfigBlock_init_zero;
    block.states.funcs.decode = decode_cycle_input_states;
    block.toggleStates.funcs.decode = decode_toggle_input_states;
    if (load_bluetooth)
    {
        block.bluetoothStates.funcs.decode = decode_bluetooth_states;
        block.tlvEntries.funcs.decode = decode_bluetooth_tlv_entries;
    }
    pb_decode(&auxInputStream, proto_AuxConfigBlock_fields, &block);
    if (block.has_ghArcadeSide && (block.ghArcadeSide == 1 || block.ghArcadeSide == 2))
    {
        DeviceFactory::set_arcade_side(block.ghArcadeSide);
    }
    // Like the pairings, only read at boot: after that the one in memory is newer (its save may be waiting)
    if (load_bluetooth && block.has_authTrace)
    {
        DeviceFactory::set_auth_trace(block.authTrace);
    }
    {
        // Devices the new config doesn't have go before it builds its own. One whose id changed would
        // otherwise run alongside its replacement on the same hardware until the end of the reload,
        // eg still polling a bus from its alarms while the replacement resets it. So do devices whose
        // gate closed, as the device on the connector plugged in instead is likely on the same pins
        // (reusing config for the scan, it's big and core0's stack is tight during a reload)
        std::vector<uint32_t> ids;
        config = proto_Config_init_zero;
        config.devices.funcs.decode = &collect_device_id;
        config.devices.arg = &ids;
        // and the global profile, as it is added to the profiles before it too
        clear_global_profile();
        config.profiles.funcs.decode = &scan_global_profile;
        pb_istream_t scanStream = pb_istream_from_buffer(image.data, image.main_size);
        if (pb_decode(&scanStream, proto_Config_fields, &config))
        {
            device_mgr.remove_root_devices_not_in(ids);
        }
        config = proto_Config_init_zero;
        config.devices.funcs.decode = &load_device;
        config.profiles.funcs.decode = &load_profile;
        config.guiConfig.funcs.decode = nullptr;
    }
    auto ret = pb_decode(&inputStream, proto_Config_fields, &config);
    const bool nothing_matched = !profile_mgr.has_active_instances();
    // Nothing matched, so the device only shows its config interface and the standby lighting profile takes
    // over. Otherwise it may still light up while the other profiles are asleep with their host.
    if (ret && config_mgr.wants_standby_pass(nothing_matched))
    {
        // The rest of config decodes the same again, the devices are left alone
        config = proto_Config_init_zero;
        config.profiles.funcs.decode = &load_profile;
        pb_istream_t standbyStream = pb_istream_from_buffer(image.data, image.main_size);
        config_mgr.set_standby_pass(true);
        ret = pb_decode(&standbyStream, proto_Config_fields, &config);
        config_mgr.set_standby_pass(false);
    }
    if (ret)
    {
        load_global_standby();
    }
    // It points into the image
    clear_global_profile();
    InactivityManager::instance().configure(config.has_inactivity ? &config.inactivity : nullptr);
    ConfigManager::instance().set_device_name(config.has_deviceName ? config.deviceName : nullptr);
    ConfigManager::instance().set_manufacturer_name(config.has_manufacturerName ? config.manufacturerName : nullptr);
    ConfigManager::instance().set_xbox_one_legacy_adapter(config.has_xboxOneLegacyAdapter && config.xboxOneLegacyAdapter);
    const bool legacy_gamepad = config.has_xboxOneLegacyAdapterGamepadSupport && config.xboxOneLegacyAdapterGamepadSupport;
    // The legacy adapter's descriptor depends on it, so the host has to see it again
    if (config_mgr.has_loaded_any() && legacy_gamepad != config_mgr.xbox_one_legacy_adapter_gamepad())
    {
        config_mgr.request_device_stack_reinit();
    }
    config_mgr.set_xbox_one_legacy_adapter_gamepad(legacy_gamepad);
    config_mgr.set_save_auth_trace(config.has_saveAuthTrace && config.saveAuthTrace);
    profile_mgr.refresh_bt_config_name();
    if (config.has_peripheralBoot)
    {
        i2c_inst_t *i2c_block = config.peripheralBoot.i2c.block == 1 ? i2c1 : i2c0;
        secondary_pico_slave_init(i2c_block, config.peripheralBoot.i2c.sda, config.peripheralBoot.i2c.scl, config.peripheralBoot.idPin);
    }
    const ConsoleMode resolved_mode = config_mgr.get_requested_mode();
    if (resolved_mode == ModeXboxOne && !config_mgr.is_mode_from_profile() &&
        config_mgr.xbox_one_legacy_adapter() &&
        !profile_mgr.get_emulated_device(ModeXboxOne))
    {
        // Keep the authenticated adapter and its endpoints alive between attached controllers.
        auto adapter = profile_mgr.reuse_usb_instance(profile_mgr.usb_instance_count(), ModeXboxOne, SubType_Gamepad, false);
        if (adapter)
        {
            profile_mgr.set_emulated_device(ModeXboxOne, adapter);
        }
    }
    const bool idle_xbox_one_adapter = resolved_mode == ModeXboxOne && profile_mgr.get_emulated_device(ModeXboxOne);
    // A microphone without a controller on a 360 is the Logitech one, which is all the 360 should see
    size_t usb_instances = 0;
    bool only_microphones = true;
    profile_mgr.for_each_usb_instance([&](const auto &instance) {
        usb_instances++;
        only_microphones &= instance->subtype == SubType_Microphone; });
    const bool xbox360_microphone = resolved_mode == ModeXbox360 && usb_instances && only_microphones;
    // With the USB hub output running the controllers are all on it, which leaves the native port for the
    // config tool whatever the mode
    if ((nothing_matched && !idle_xbox_one_adapter) || resolved_mode == ModeHid ||
        (resolved_mode == ModeXbox360 && !xbox360_microphone) || PioUsbHub::instance().running())
    {
        auto confDevice = HIDConfigDevice::instance;
        confDevice->interface_id = profile_mgr.usb_instance_count();
        profile_mgr.add_instance(confDevice);
        profile_mgr.set_usb_instance(confDevice->interface_id, confDevice);
        confDevice->initialize();
    }
    switch (resolved_mode)
    {
    case ModeOgXbox:
    case ModeXboxOne:
    case ModeWiiRb:
    case ModePs3:
    case ModePs2OnPs3:
    case ModePs4:
    case ModePs5:
    case ModeSwitch:
    case ModeSpice2x:
    case ModeGameCubeAdapter:
    case ModePdLoader:
    case ModeKeyboardMania:
        break;
    case ModeHid:
    case ModeXbox360: {
        if (xbox360_microphone)
        {
            break;
        }
        const auto id = profile_mgr.usb_instance_count();
        auto secDevice = profile_mgr.reuse_usb_instance(id, resolved_mode, static_cast<SubType>(0), true);
        if (!secDevice)
        {
            secDevice = std::make_shared<XInputSecurityDevice>();
            secDevice->interface_id = id;
            profile_mgr.add_instance(secDevice);
            profile_mgr.set_usb_instance(id, secDevice);
            profile_mgr.set_usb_reload_identity(id, resolved_mode, static_cast<SubType>(0), true);
            secDevice->initialize();
            profile_mgr.finish_usb_instance_initialization(id);
        }
        break;
    }
    case ModeGuitarHeroArcade: {
        const auto id = profile_mgr.usb_instance_count();
        auto venDevice = profile_mgr.reuse_usb_instance(id, resolved_mode, static_cast<SubType>(0), true);
        if (!venDevice)
        {
            venDevice = std::make_shared<GHArcadeVendorDevice>();
            venDevice->interface_id = id;
            profile_mgr.add_instance(venDevice);
            profile_mgr.set_usb_instance(id, venDevice);
            profile_mgr.set_usb_reload_identity(id, resolved_mode, static_cast<SubType>(0), true);
            venDevice->initialize();
            profile_mgr.finish_usb_instance_initialization(id);
        }
        break;
    }
    }
    device_mgr.remove_disconnected_root_devices();
    profile_mgr.update_xinput_receiver();
    profile_mgr.update_xbox_one_identity();
    // A single controller on the native port is named after its profile, as it is on the hub output, so
    // it keeps the name (which SDL maps by) whichever way it's plugged in. A host only reads it when
    // enumerating, but changing it doesn't make it enumerate again: profiles switched by a shortcut (as
    // layers) would drop the controller every time
    config_mgr.set_product_name(profile_mgr.single_usb_profile_name());
    // the HID descriptor gains or loses its battery report, so the host has to see it again
    if (BatteryManager::instance().present_changed())
    {
        config_mgr.request_device_stack_reinit();
    }
    if (config_mgr.should_reinitialize_device_stack() || resolved_mode != current_mode || profile_mgr.changed_types())
    {
        reinitialize_device_stack();
    }
    profile_mgr.finish_config_reload();
    config_mgr.sync_requested_mode_to_current();
    // RPCS3 was detected with one profile active, but more are now. Its passthrough only takes a single
    // controller per device, so without a hub output leave PS3 mode. The mode no longer matching makes
    // the main loop load again.
    if (config_mgr.is_rpcs3_detected() && !profile_mgr.rpcs3_takes_all_pads())
    {
        printf("rpcs3 mode dropped, %zu pads\r\n", profile_mgr.usb_gamepad_count());
        config_mgr.clear_rpcs3_detected();
    }
    // The hub output started for the mode a profile forced last time, but none forces it now. Load
    // again, which stops it as nothing forced a carried mode this time. Only then, or a mode the hub
    // doesn't carry that isn't forced (eg a HID only subtype on a detected console) would reload forever
    if (PioUsbHub::instance().running() && PioUsbHub::carries_mode(config_mgr.get_last_profile_mode()) &&
        !PioUsbHub::carries_mode(config_mgr.get_current_mode()))
    {
        printf("hub out unwanted mode=%d\r\n", config_mgr.get_current_mode());
        reload();
    }
    return ret;
}
