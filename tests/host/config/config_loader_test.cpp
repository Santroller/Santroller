// ConfigLoader::apply: decodes a stored image. The main section is a Config whose repeated devices and
// profiles go to config.cpp's load_device / load_profile (here, fakes that record what they were given),
// and the aux section is an AuxConfigBlock whose entries go to the decode_* callbacks in aux_config.hpp.
#include <gtest/gtest.h>
#include <cstring>
#include <string>
#include <vector>
#include "config/config_loader.hpp"
#include "config/config_storage.hpp"
#include "config/device_factory.hpp"
#include "devices/bt/bt_tlv_storage.hpp"
#include "emulation/usb/device.hpp"
#include "config_builder.hpp"
#include "config_test_support.hpp"

using namespace config_test;
using WriteResult = ConfigStorage::WriteResult;

namespace
{
ConfigSpec realistic_config()
{
    ConfigSpec spec;
    spec.devices.push_back(usb_host_device(1, 20));
    spec.devices.push_back(ws2812_device(2, 23, 5));
    spec.devices.push_back(cycle_device(3, {0, 4, -1, 1000}));

    ProfileSpec guitar;
    guitar.opts = profile_opts(0x1234, "Guitar", GuitarHeroGuitar);
    guitar.opts.has_queueInputs = true;
    guitar.opts.queueInputs = true;
    guitar.assignments.push_back({usb_type_assignment(GuitarHeroGuitar)});
    guitar.mappings.push_back(gpio_button(2, Gamepad_A));
    guitar.mappings.push_back(gpio_button(3, Gamepad_B));
    guitar.mappings.push_back(gpio_button(4, Gamepad_Start));
    guitar.leds.push_back(gpio_static_led(25));
    spec.profiles.push_back(guitar);

    ProfileSpec pad;
    pad.opts = profile_opts(7, "Pad", Gamepad);
    pad.assignments.push_back({usb_type_assignment(Gamepad), usb_type_assignment(FightStick)});
    pad.assignments.push_back({});
    pad.mappings.push_back(gpio_button(10, Gamepad_X));
    spec.profiles.push_back(pad);

    proto_InactivityConfig inactivity = proto_InactivityConfig_init_zero;
    inactivity.has_sleepTimeoutSec = true;
    inactivity.sleepTimeoutSec = 600;
    inactivity.has_wakePin = true;
    inactivity.wakePin = 15;
    spec.inactivity = inactivity;
    return spec;
}

class ConfigLoaderTest : public StorageTest
{
protected:
    void SetUp() override
    {
        StorageTest::SetUp();
        DeviceFactory::clear_cycle_states();
        DeviceFactory::clear_toggle_states();
        DeviceFactory::clear_arcade_side();
        DeviceFactory::clear_bluetooth_pairing_states();
        ConfigLoader::reset_bluetooth_loaded();
    }

    // Store main + aux the way the tool uploads them, then load the cached image like load() does
    bool store_and_apply(const std::vector<uint8_t> &main, const std::vector<uint8_t> &aux,
                         ConsoleMode current_mode = ModeHid)
    {
        EXPECT_EQ(upload(storage, main, aux), WriteResult::Done);
        ConfigImage image;
        EXPECT_TRUE(storage.read_flash(image, true));
        return ConfigLoader::apply(image, current_mode);
    }

    // Load an image straight from flash, bypassing the upload's CRC handling
    bool apply_raw(const std::vector<uint8_t> &main, const std::vector<uint8_t> &aux)
    {
        boot_with_flash_image(main, aux);
        ConfigImage image;
        EXPECT_TRUE(storage.read_flash(image, true));
        return ConfigLoader::apply(image, ModeHid);
    }
};
}

TEST_F(ConfigLoaderTest, ARealisticConfigRoundTrips)
{
    ASSERT_TRUE(store_and_apply(encode_config(realistic_config()), {}));
    const auto &state = fake_loader::state;

    ASSERT_EQ(state.devices.size(), 3u);
    EXPECT_EQ(state.devices[0].device.deviceid, 1);
    ASSERT_EQ(state.devices[0].device.which_device, proto_Device_usbHost_tag);
    EXPECT_EQ(state.devices[0].device.device.usbHost.firstPin, 20);
    EXPECT_TRUE(state.devices[0].device.device.usbHost.enable5v);
    EXPECT_EQ(state.devices[0].device.device.usbHost.mappingMode, PerInput);
    EXPECT_EQ(state.devices[1].device.deviceid, 2);
    ASSERT_EQ(state.devices[1].device.which_device, proto_Device_ws2812_tag);
    EXPECT_EQ(state.devices[1].device.device.ws2812.pin, 23);
    EXPECT_EQ(state.devices[1].device.device.ws2812.type, Ws2812Grb);
    EXPECT_EQ(state.devices[1].device.device.ws2812.count, 5);
    ASSERT_EQ(state.devices[2].device.which_device, proto_Device_cycle_tag);
    EXPECT_EQ(state.devices[2].cycle_values, (std::vector<int32_t>{0, 4, -1, 1000}));

    ASSERT_EQ(state.profiles.size(), 2u);
    const auto &guitar = state.profiles[0];
    ASSERT_TRUE(guitar.has_opts);
    EXPECT_EQ(guitar.opts.uid, 0x1234u);
    EXPECT_STREQ(guitar.opts.name, "Guitar");
    EXPECT_EQ(guitar.opts.deviceToEmulate, GuitarHeroGuitar);
    EXPECT_TRUE(guitar.opts.has_queueInputs && guitar.opts.queueInputs);
    EXPECT_FALSE(guitar.opts.has_ps3OnRpcs3);
    EXPECT_EQ(guitar.assignment_lists, 1u);
    ASSERT_EQ(guitar.assignments.size(), 1u);
    EXPECT_EQ(guitar.assignments[0].which_assignment, proto_ProfileAssignmentInfo_usbType_tag);
    EXPECT_EQ(guitar.assignments[0].assignment.usbType, GuitarHeroGuitar);
    ASSERT_EQ(guitar.mappings.size(), 3u);
    EXPECT_EQ(guitar.mappings[0].mapping.which_mapping, proto_Output_gamepadButton_tag);
    EXPECT_EQ(guitar.mappings[0].mapping.mapping.gamepadButton, Gamepad_A);
    EXPECT_EQ(guitar.mappings[0].input.which_input, proto_Input_gpio_tag);
    EXPECT_EQ(guitar.mappings[0].input.input.gpio.pin, 2);
    EXPECT_EQ(guitar.mappings[0].input.input.gpio.pinMode, PullUp);
    EXPECT_EQ(guitar.mappings[2].mapping.mapping.gamepadButton, Gamepad_Start);
    ASSERT_EQ(guitar.leds.size(), 1u);
    EXPECT_EQ(guitar.leds[0].device.which_device, proto_LedDevice_gpio_tag);
    EXPECT_EQ(guitar.leds[0].device.device.gpio.pin, 25);
    EXPECT_EQ(guitar.leds[0].mapping.which_led, proto_LedMapping_staticMapping_tag);

    const auto &pad = state.profiles[1];
    EXPECT_EQ(pad.opts.uid, 7u);
    EXPECT_STREQ(pad.opts.name, "Pad");
    EXPECT_EQ(pad.assignment_lists, 2u);
    ASSERT_EQ(pad.assignments.size(), 2u);
    EXPECT_EQ(pad.assignments[1].assignment.usbType, FightStick);
    ASSERT_EQ(pad.mappings.size(), 1u);
    EXPECT_EQ(pad.mappings[0].mapping.mapping.gamepadButton, Gamepad_X);
    EXPECT_TRUE(pad.leds.empty());

    EXPECT_TRUE(state.inactivity_configured);
    ASSERT_TRUE(state.inactivity_had_config);
    EXPECT_EQ(state.inactivity.sleepTimeoutSec, 600u);
    EXPECT_EQ(state.inactivity.wakePin, 15);
    EXPECT_EQ(state.secondary_pico_inits, 0);
}

TEST_F(ConfigLoaderTest, AnEmptyImageLoadsAsAnEmptyConfig)
{
    ASSERT_TRUE(storage.initialize_empty());
    ConfigImage image;
    ASSERT_TRUE(storage.read_flash(image, true));
    EXPECT_TRUE(ConfigLoader::apply(image, ModeHid));
    EXPECT_TRUE(fake_loader::state.devices.empty());
    EXPECT_TRUE(fake_loader::state.profiles.empty());
    EXPECT_TRUE(fake_loader::state.inactivity_configured);
    EXPECT_FALSE(fake_loader::state.inactivity_had_config);
}

TEST_F(ConfigLoaderTest, TheDeviceNameIsPassedOnOnlyWhenSet)
{
    ConfigSpec spec;
    spec.device_name = "My Guitar";
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));
    EXPECT_TRUE(fake_loader::state.device_name_set);
    EXPECT_EQ(fake_loader::state.device_name, "My Guitar");

    fake_loader::reset();
    ASSERT_TRUE(store_and_apply(encode_config(ConfigSpec{}), {}));
    EXPECT_FALSE(fake_loader::state.device_name_set);
}

TEST_F(ConfigLoaderTest, TheManufacturerNameIsIndependentOfTheDeviceName)
{
    ConfigSpec spec;
    spec.manufacturer_name = "My Workshop";
    spec.device_name = "My Guitar";
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));
    EXPECT_TRUE(fake_loader::state.manufacturer_name_set);
    EXPECT_EQ(fake_loader::state.manufacturer_name, "My Workshop");
    EXPECT_EQ(fake_loader::state.device_name, "My Guitar");
}

TEST_F(ConfigLoaderTest, AnAbsentManufacturerNameClearsThePreviousNameOnReload)
{
    ConfigSpec spec;
    spec.manufacturer_name = "My Workshop";
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));
    ASSERT_EQ(fake_loader::state.manufacturer_name, "My Workshop");

    ASSERT_TRUE(store_and_apply(encode_config(ConfigSpec{}), {}));
    EXPECT_FALSE(fake_loader::state.manufacturer_name_set);
    EXPECT_TRUE(fake_loader::state.manufacturer_name.empty());
}

TEST_F(ConfigLoaderTest, AnEmptyManufacturerNameIsPassedOnToClearTheOverride)
{
    ConfigSpec spec;
    spec.manufacturer_name = "My Workshop";
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));

    spec.manufacturer_name = "";
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));
    EXPECT_TRUE(fake_loader::state.manufacturer_name_set);
    EXPECT_TRUE(fake_loader::state.manufacturer_name.empty());
}

TEST_F(ConfigLoaderTest, TheManufacturerNameAllows31BytesAndATerminator)
{
    EXPECT_EQ(sizeof(proto_Config::manufacturerName), 32u);
    ConfigSpec spec;
    spec.manufacturer_name = std::string(31, 'M');
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));
    EXPECT_EQ(fake_loader::state.manufacturer_name, *spec.manufacturer_name);
    EXPECT_FALSE(fake_loader::state.device_name_set);
}

TEST_F(ConfigLoaderTest, TheMainSectionStopsWhereTheAuxSectionStarts)
{
    // AuxConfigBlock.toggleStates is field 2, the same as Config.devices: decoding past main_size would
    // turn the toggle states into devices
    ConfigSpec spec;
    spec.devices.push_back(usb_host_device(1, 20));
    AuxSpec aux;
    aux.toggles = {{5, true}, {6, false}};
    ASSERT_TRUE(store_and_apply(encode_config(spec), encode_aux(aux)));
    EXPECT_EQ(fake_loader::state.devices.size(), 1u);
    EXPECT_TRUE(DeviceFactory::get_toggle_state(5));
}

TEST_F(ConfigLoaderTest, TheAuxSectionIsApplied)
{
    AuxSpec aux;
    aux.cycles = {{3, 2}, {9, -4}};
    aux.toggles = {{4, true}};
    aux.bluetooth.push_back(bluetooth_pairing(0, {1, 2, 3, 4, 5, 6}, "Pad", true));
    proto_BluetoothTlvEntry tlv = proto_BluetoothTlvEntry_init_zero;
    tlv.tag = 0x42544c00;
    tlv.value.size = 3;
    tlv.value.bytes[0] = 7;
    tlv.value.bytes[1] = 8;
    tlv.value.bytes[2] = 9;
    aux.tlv.push_back(tlv);
    ASSERT_TRUE(store_and_apply(encode_config(realistic_config()), encode_aux(aux)));

    EXPECT_EQ(DeviceFactory::get_cycle_state(3), 2);
    EXPECT_EQ(DeviceFactory::get_cycle_state(9), -4);
    EXPECT_TRUE(DeviceFactory::get_toggle_state(4));
    DeviceFactory::BluetoothPairingStateData pairing{};
    ASSERT_TRUE(DeviceFactory::get_bluetooth_pairing_state(0, pairing));
    EXPECT_EQ(std::vector<uint8_t>(pairing.mac, pairing.mac + 6), (std::vector<uint8_t>{1, 2, 3, 4, 5, 6}));
    EXPECT_STREQ(pairing.name, "Pad");
    uint8_t value[8] = {};
    ASSERT_EQ(BtTlvStorage::instance().get_tag(0x42544c00, value, sizeof(value)), 3);
    EXPECT_EQ(value[2], 9);
    // and the main config alongside it
    EXPECT_EQ(fake_loader::state.devices.size(), 3u);
    EXPECT_EQ(fake_loader::state.profiles.size(), 2u);
}

TEST_F(ConfigLoaderTest, StateFromThePreviousConfigIsClearedOnReload)
{
    AuxSpec aux;
    aux.cycles = {{3, 2}};
    aux.toggles = {{4, true}};
    aux.bluetooth.push_back(bluetooth_pairing(1, {9, 9, 9, 9, 9, 9}, "Old", false));
    ASSERT_TRUE(store_and_apply(encode_config({}), encode_aux(aux)));
    ASSERT_EQ(DeviceFactory::get_cycle_state(3), 2);

    ASSERT_TRUE(store_and_apply(encode_config({}), {}));
    EXPECT_EQ(DeviceFactory::get_cycle_state(3), 0);
    EXPECT_FALSE(DeviceFactory::get_toggle_state(4));
}

TEST_F(ConfigLoaderTest, PairingsInMemorySurviveAReloadOverTheUploadedOnes)
{
    AuxSpec boot;
    boot.bluetooth.push_back(bluetooth_pairing(1, {9, 9, 9, 9, 9, 9}, "Old", false));
    ASSERT_TRUE(store_and_apply(encode_config({}), encode_aux(boot)));
    // Paired after boot, so only in memory
    const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};
    DeviceFactory::set_bluetooth_pairing_state(2, mac, "New", true, Gamepad,
                                               BtControllerType_BtControllerTypeGeneric, 0, 0, nullptr);

    // The tool's copy is older and has a pairing the device has since forgotten
    AuxSpec uploaded;
    uploaded.bluetooth.push_back(bluetooth_pairing(3, {7, 7, 7, 7, 7, 7}, "Stale", false));
    ASSERT_TRUE(store_and_apply(encode_config({}), encode_aux(uploaded)));

    DeviceFactory::BluetoothPairingStateData pairing{};
    EXPECT_TRUE(DeviceFactory::get_bluetooth_pairing_state(1, pairing));
    ASSERT_TRUE(DeviceFactory::get_bluetooth_pairing_state(2, pairing));
    EXPECT_STREQ(pairing.name, "New");
    EXPECT_FALSE(DeviceFactory::get_bluetooth_pairing_state(3, pairing));
}

TEST_F(ConfigLoaderTest, ACorruptAuxSectionStillLoadsTheMainConfig)
{
    // The aux block is the device's own runtime state; losing it shouldn't lose the config
    const std::vector<uint8_t> aux = {0x0A, 0x50, 0x08};
    EXPECT_TRUE(store_and_apply(encode_config(realistic_config()), aux));
    EXPECT_EQ(fake_loader::state.devices.size(), 3u);
    EXPECT_EQ(fake_loader::state.profiles.size(), 2u);
}

TEST_F(ConfigLoaderTest, ATruncatedMainSectionFailsToLoad)
{
    const auto main = encode_config(realistic_config());
    for (size_t cut : {size_t(1), main.size() / 2, main.size() - 1})
    {
        SCOPED_TRACE(cut);
        fake_loader::reset();
        EXPECT_FALSE(apply_raw(std::vector<uint8_t>(main.begin(), main.begin() + cut), {}));
    }
}

TEST_F(ConfigLoaderTest, GarbageFailsToLoadWithoutReadingPastTheImage)
{
    for (uint8_t seed : {1, 2, 3, 0x80, 0xFF})
    {
        SCOPED_TRACE(int(seed));
        fake_loader::reset();
        // ASan catches any read outside the image
        apply_raw(pattern(64, seed), pattern(16, uint8_t(seed + 1)));
    }
    fake_loader::reset();
    EXPECT_FALSE(apply_raw(std::vector<uint8_t>(100, 0xFF), {}));
}

TEST_F(ConfigLoaderTest, PeripheralBootStartsTheSecondaryPico)
{
    ConfigSpec spec;
    proto_PeripheralBootConfig boot = proto_PeripheralBootConfig_init_zero;
    boot.i2c.block = 1;
    boot.i2c.sda = 18;
    boot.i2c.scl = 19;
    boot.idPin = 22;
    spec.peripheral_boot = boot;
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));
    EXPECT_EQ(fake_loader::state.secondary_pico_inits, 1);
}

TEST_F(ConfigLoaderTest, TheConfigInterfaceIsAddedWhenNothingElseIsActive)
{
    fake_loader::state.has_active_instances = false;
    fake_loader::state.requested_mode = ModePs3;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModePs3));
    EXPECT_EQ(fake_loader::state.usb_instances_added, 1);
}

// The global profile is added to every profile as it loads, so it has to be found before any of them, even
// one listed before it. Its bytes are in the image, so it is forgotten once the load is done
TEST_F(ConfigLoaderTest, TheGlobalProfileIsFoundBeforeAnyProfileLoads)
{
    ConfigSpec spec;
    ProfileSpec pad;
    pad.opts = profile_opts(7, "Pad", Gamepad);
    pad.assignments.push_back({usb_type_assignment(Gamepad)});
    spec.profiles.push_back(pad);
    ProfileSpec global;
    global.opts = profile_opts(9, "Global", Gamepad);
    global.opts.has_globalProfile = true;
    global.opts.globalProfile = true;
    global.leds.push_back(gpio_static_led(25));
    spec.profiles.push_back(global);
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));
    EXPECT_EQ(fake_loader::state.global_profile_seen_by_load_profile, (std::vector<bool>{true, true}));
    EXPECT_EQ(fake_loader::state.global_profile_uid, 9u);
    EXPECT_EQ(fake_loader::state.global_standby_calls, 1);
    EXPECT_TRUE(fake_loader::state.global_profile_seen_by_standby);
    EXPECT_FALSE(fake_loader::state.has_global_profile);
}

TEST_F(ConfigLoaderTest, ProfilesLoadWithoutAGlobalProfileWhenThereIsNone)
{
    ASSERT_TRUE(store_and_apply(encode_config(realistic_config()), {}));
    EXPECT_EQ(fake_loader::state.global_profile_seen_by_load_profile, (std::vector<bool>{false, false}));
}

TEST_F(ConfigLoaderTest, Xbox360ModeAddsTheConfigAndSecurityInterfaces)
{
    fake_loader::state.requested_mode = ModeXbox360;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModeXbox360));
    EXPECT_EQ(fake_loader::state.usb_instances_added, 2);
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 0);
}

TEST_F(ConfigLoaderTest, AMicrophoneOnItsOwnOnA360IsAllThe360Sees)
{
    // It is the Logitech microphone there, which has no config or security interface
    auto microphone = std::make_shared<UsbDevice>();
    microphone->subtype = SubType_Microphone;
    fake_loader::state.profile_usb_instances.push_back(microphone);
    fake_loader::state.requested_mode = ModeXbox360;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModeXbox360));
    EXPECT_EQ(fake_loader::state.usb_instances_added, 0);
}

TEST_F(ConfigLoaderTest, AMicrophoneWithAControllerOnA360KeepsTheConfigAndSecurityInterfaces)
{
    auto controller = std::make_shared<UsbDevice>();
    auto microphone = std::make_shared<UsbDevice>();
    microphone->subtype = SubType_Microphone;
    fake_loader::state.profile_usb_instances = {controller, microphone};
    fake_loader::state.requested_mode = ModeXbox360;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModeXbox360));
    EXPECT_EQ(fake_loader::state.usb_instances_added, 2);
}

TEST_F(ConfigLoaderTest, AnIdleLegacyAdapterSurvivesReloadsWithoutAddingAConfigInterface)
{
    fake_loader::state.has_active_instances = false;
    fake_loader::state.requested_mode = ModeXboxOne;
    auto adapter = std::make_shared<UsbDevice>();
    fake_loader::state.xbox_one_adapter = adapter;
    ConfigSpec spec;
    spec.xbox_one_legacy_adapter = true;

    for (int reload = 0; reload < 2; ++reload)
    {
        ASSERT_TRUE(store_and_apply(encode_config(spec), {}, ModeXboxOne));
        EXPECT_EQ(fake_loader::state.xbox_one_adapter, adapter);
        EXPECT_EQ(fake_loader::state.usb_instances_added, 1);
        EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 0);
    }
}

TEST_F(ConfigLoaderTest, AnIdleAdapterIsNotRetainedOutsideLegacyXboxOneMode)
{
    for (auto mode : {ModeXboxOne, ModePs3})
    {
        fake_loader::reset();
        fake_loader::state.has_active_instances = false;
        fake_loader::state.requested_mode = mode;
        fake_loader::state.xbox_one_adapter = std::make_shared<UsbDevice>();
        ConfigSpec spec;
        spec.xbox_one_legacy_adapter = mode != ModeXboxOne;
        ASSERT_TRUE(store_and_apply(encode_config(spec), {}, mode));
        EXPECT_FALSE(fake_loader::state.xbox_one_adapter);
        EXPECT_EQ(fake_loader::state.usb_instances_added, 1);
    }
}

TEST_F(ConfigLoaderTest, RetiredGamepadSupportSettingDoesNotChangeTheUsbLayout)
{
    fake_loader::state.requested_mode = ModeXboxOne;
    ConfigSpec spec;
    spec.xbox_one_legacy_adapter = true;
    for (uint8_t enabled : {0, 1})
    {
        auto main = encode_config(spec);
        main.insert(main.end(), {0x58, enabled}); // Retired field 11, varint.
        ASSERT_TRUE(store_and_apply(main, {}, ModeXboxOne));
        EXPECT_FALSE(fake_loader::state.xbox_one_legacy_adapter_gamepad);
        EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 0);
    }
}

TEST_F(ConfigLoaderTest, EnablingLegacyAdapterGamepadReinitialisesTheDeviceStackWhenChanged)
{
    fake_loader::state.requested_mode = ModeXboxOne;
    ConfigSpec spec;
    spec.xbox_one_legacy_adapter = true;
    spec.xbox_one_legacy_adapter_gamepad_support = true;

    // Initial load applies the setting without forcing a second reinit.
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}, ModeXboxOne));
    EXPECT_TRUE(fake_loader::state.xbox_one_legacy_adapter_gamepad);
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 0);

    // Reloading with the same value does not reinitialise the USB stack.
    fake_loader::state.loaded_any = true;
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}, ModeXboxOne));
    EXPECT_TRUE(fake_loader::state.xbox_one_legacy_adapter_gamepad);
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 0);

    // Turning gamepad support back off changes the WLA descriptor, so the stack reinitialises.
    spec.xbox_one_legacy_adapter_gamepad_support = false;
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}, ModeXboxOne));
    EXPECT_FALSE(fake_loader::state.xbox_one_legacy_adapter_gamepad);
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 1);
}

// Saving the console auth trace writes flash, so only a config that asks for it does
TEST_F(ConfigLoaderTest, SavingTheAuthTraceIsOffUnlessTheConfigTurnsItOn)
{
    fake_loader::state.save_auth_trace = true;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModeHid));
    EXPECT_FALSE(fake_loader::state.save_auth_trace);

    ConfigSpec spec;
    spec.save_auth_trace = true;
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}, ModeHid));
    EXPECT_TRUE(fake_loader::state.save_auth_trace);
}

TEST_F(ConfigLoaderTest, ForcedModeDoesNotRetainAnIdleLegacyAdapter)
{
    fake_loader::state.has_active_instances = false;
    fake_loader::state.requested_mode = ModeXboxOne;
    fake_loader::state.mode_from_profile = true;
    fake_loader::state.tool_closed = false;
    fake_loader::state.xbox_one_adapter = std::make_shared<UsbDevice>();
    ConfigSpec spec;
    spec.xbox_one_legacy_adapter = true;
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}, ModeXboxOne));
    EXPECT_FALSE(fake_loader::state.xbox_one_adapter);
    EXPECT_EQ(fake_loader::state.usb_instances_added, 1);
}

TEST_F(ConfigLoaderTest, LegacyModeWithoutAPreviousAdapterStillExposesTheConfigInterface)
{
    fake_loader::state.has_active_instances = false;
    fake_loader::state.requested_mode = ModeXboxOne;
    ConfigSpec spec;
    spec.xbox_one_legacy_adapter = true;
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}, ModeXboxOne));
    EXPECT_FALSE(fake_loader::state.xbox_one_adapter);
    EXPECT_EQ(fake_loader::state.usb_instances_added, 1);
}

TEST_F(ConfigLoaderTest, AModeChangeReinitialisesTheDeviceStack)
{
    fake_loader::state.requested_mode = ModePs4;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModeHid));
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 1);
}

TEST_F(ConfigLoaderTest, AnUnchangedModeDoesNotReinitialiseTheDeviceStack)
{
    fake_loader::state.requested_mode = ModePs4;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModePs4));
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 0);
}

TEST_F(ConfigLoaderTest, AModeForcedByAProfileGoesBackToHidDetection)
{
    // Nothing in the new config forces it, so the host is detected again
    fake_loader::state.requested_mode = ModePs4;
    fake_loader::state.mode_from_profile = true;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModePs4));
    EXPECT_EQ(fake_loader::state.requested_mode, ModeHid);
    EXPECT_FALSE(fake_loader::state.mode_from_profile);
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 1);
}

TEST_F(ConfigLoaderTest, AModeForcedByAProfileGoesBackToTheDetectedHost)
{
    // The host was already detected, so there's no need to come up in ModeHid and detect it again
    fake_loader::state.requested_mode = ModePs4;
    fake_loader::state.detected_mode = ModeSwitch;
    fake_loader::state.mode_from_profile = true;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModePs4));
    EXPECT_EQ(fake_loader::state.requested_mode, ModeSwitch);
    EXPECT_FALSE(fake_loader::state.mode_from_profile);
}

TEST_F(ConfigLoaderTest, AModeForcedByAProfileIsKeptWhileTheToolIsOpen)
{
    fake_loader::state.requested_mode = ModePs4;
    fake_loader::state.mode_from_profile = true;
    fake_loader::state.tool_closed = false;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModePs4));
    EXPECT_EQ(fake_loader::state.requested_mode, ModePs4);
    EXPECT_TRUE(fake_loader::state.mode_from_profile);
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 0);
}

TEST_F(ConfigLoaderTest, ADetectedModeIsKept)
{
    fake_loader::state.requested_mode = ModePs4;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModePs4));
    EXPECT_EQ(fake_loader::state.requested_mode, ModePs4);
}

TEST_F(ConfigLoaderTest, ABatteryAppearingReinitialisesTheDeviceStack)
{
    fake_loader::state.requested_mode = ModePs4;
    fake_loader::state.battery_present_changed = true;
    ASSERT_TRUE(store_and_apply(encode_config({}), {}, ModePs4));
    EXPECT_EQ(fake_loader::state.reinitialize_device_stack_calls, 1);
}

TEST_F(ConfigLoaderTest, DevicesAreResetBeforeDecodingAndPrunedAfter)
{
    ASSERT_TRUE(store_and_apply(encode_config(realistic_config()), {}));
    const auto &calls = fake_loader::state.calls;
    auto index = [&](const std::string &name) {
        for (size_t i = 0; i < calls.size(); i++)
        {
            if (calls[i] == name)
            {
                return int(i);
            }
        }
        return -1;
    };
    ASSERT_GE(index("mark_root_devices_disconnected"), 0);
    ASSERT_GE(index("remove_disconnected_root_devices"), 0);
    ASSERT_GE(index("load_device"), 0);
    ASSERT_GE(index("load_profile"), 0);
    EXPECT_LT(index("mark_root_devices_disconnected"), index("load_device"));
    EXPECT_LT(index("clear_assignable_devices"), index("load_device"));
    EXPECT_LT(index("prepare_for_config_reload"), index("load_profile"));
    EXPECT_LT(index("load_device"), index("load_profile"));
    EXPECT_LT(index("load_profile"), index("remove_disconnected_root_devices"));
    EXPECT_LT(index("clear_active_devices"), index("remove_disconnected_root_devices"));
    EXPECT_LT(index("prepare_for_config_reload"), index("finish_config_reload"));
    EXPECT_LT(index("mark_root_devices_disconnected"), index("remove_disconnected_root_devices"));
    EXPECT_EQ(calls.back(), "sync_requested_mode_to_current");
}

// A device whose id changed would otherwise run alongside its replacement on the same hardware until the
// end of the reload, eg an old drum polling an SPI bus from its alarm while the new one resets it
TEST_F(ConfigLoaderTest, DevicesMissingFromTheConfigAreDroppedBeforeAnyAreBuilt)
{
    ASSERT_TRUE(store_and_apply(encode_config(realistic_config()), {}));
    const auto &calls = fake_loader::state.calls;
    auto first = [&](const std::string &name) {
        for (size_t i = 0; i < calls.size(); i++)
        {
            if (calls[i] == name)
            {
                return int(i);
            }
        }
        return -1;
    };
    ASSERT_GE(first("remove_root_devices_not_in"), 0);
    EXPECT_LT(first("remove_root_devices_not_in"), first("load_device"));
    EXPECT_EQ(fake_loader::state.kept_root_device_ids, (std::vector<uint32_t>{1, 2, 3}));
    // and the scan doesn't build anything itself
    EXPECT_EQ(fake_loader::state.devices.size(), 3u);
}

// A device whose connector isn't plugged in goes like one the config doesn't have, as whatever is
// plugged in instead is likely on the same pins
TEST_F(ConfigLoaderTest, DevicesWithAClosedGateAreDroppedBeforeAnyAreBuilt)
{
    ConfigSpec spec = realistic_config();
    for (auto &device : spec.devices)
    {
        if (device.device.deviceid != 3)
        {
            device.device.has_gate = true;
            device.device.gate.pin = 10;
            device.device.gate.pinMode = PinMode_PullUp;
        }
    }
    fake_loader::state.closed_gate_device_ids = {2};
    ASSERT_TRUE(store_and_apply(encode_config(spec), {}));
    // Only the gated devices are checked
    EXPECT_EQ(fake_loader::state.checked_gate_device_ids, (std::vector<uint32_t>{1, 2}));
    EXPECT_EQ(fake_loader::state.kept_root_device_ids, (std::vector<uint32_t>{1, 3}));
}

TEST_F(ConfigLoaderTest, TheSavedArcadeSideIsRestored)
{
    AuxSpec aux;
    aux.arcade_side = 2;
    ASSERT_TRUE(store_and_apply(encode_config({}), encode_aux(aux)));
    EXPECT_EQ(DeviceFactory::get_arcade_side(), 2);

    // without one saved the guitar is on the left, as before it was ever told
    ASSERT_TRUE(store_and_apply(encode_config({}), {}));
    EXPECT_EQ(DeviceFactory::get_arcade_side(), 1);
}

TEST_F(ConfigLoaderTest, AnArcadeSideThatIsNotLeftOrRightIsIgnored)
{
    AuxSpec aux;
    aux.arcade_side = 7;
    ASSERT_TRUE(store_and_apply(encode_config({}), encode_aux(aux)));
    EXPECT_EQ(DeviceFactory::get_arcade_side(), 1);
}
