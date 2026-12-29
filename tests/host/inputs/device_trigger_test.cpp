// Device and mode based profile activation (assignmentTypeDesc in the configurator):
//  - wiiExt / ps2Cnt / usbType / usbDevice / bluetoothType / midiChannel: "Match when a ... is
//    plugged into this device" - the profile claims the matching connected controller.
//  - consoleType: "Match when this device plugged into another via USB", optionally only for a
//    "specific console" (specificConsoleDesc), optionally forcing a mode (forcedTypeDesc).
//  - bluetooth: "Match when emulating a bluetooth device".
//  - ps2Emulation / wiiEmulation: "Match when plugged into a PS1/PS2 via the PS controller port" /
//    "into a wii remote via the wii extension port".
#include "inputs_test_support.hpp"
#include "triggers/device_type_triggers.hpp"
#include "triggers/mode_triggers.hpp"
#include "config/instance_factory.hpp"
#include "protocols/midi_input.hpp"
#include <algorithm>

namespace
{
class DeviceTriggerTest : public InputsTest
{
protected:
    std::shared_ptr<Profile> profile = make_profile();

    std::shared_ptr<TestDevice> plug_in(uint16_t id)
    {
        auto device = std::make_shared<TestDevice>(id);
        DeviceManager::instance().add_assignable_device(device);
        return device;
    }
};

proto_UsbDeviceAssignment usb_assignment()
{
    proto_UsbDeviceAssignment config;
    memset(&config, 0, sizeof(config));
    return config;
}
} // namespace

TEST_F(DeviceTriggerTest, WiiExtensionMatchesOnlyThatExtension)
{
    WiiExtTypeActivationTrigger trigger(WiiGuitarHeroGuitar, profile, 1, 0, 0);
    EXPECT_FALSE(trigger.validate(false, false, false));
    auto nunchuk = plug_in(10);
    nunchuk->wii_type = WiiNunchuk;
    EXPECT_FALSE(trigger.validate(false, false, false));
    auto guitar = plug_in(11);
    guitar->wii_type = WiiGuitarHeroGuitar;
    EXPECT_TRUE(trigger.validate(false, false, false));
    // Checking doesn't take it
    EXPECT_EQ(DeviceManager::instance().assignable_device_count(), 2u);
    EXPECT_TRUE(profile->claimed_devices.empty());
}

TEST_F(DeviceTriggerTest, ClaimingTakesTheDeviceIntoItsSlot)
{
    auto instance = std::make_shared<Instance>();
    instance->player_led = 3;
    ProfileManager::instance().instances[profile->profile_id] = {instance};
    auto guitar = plug_in(11);
    guitar->wii_type = WiiGuitarHeroGuitar;
    WiiExtTypeActivationTrigger trigger(WiiGuitarHeroGuitar, profile, 1, 2, 0);
    EXPECT_TRUE(trigger.validate(true, false, false));
    EXPECT_EQ(DeviceManager::instance().assignable_device_count(), 0u);
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::WiiExtension, 2), guitar);
    // The new controller picks up the player LED etc of what it's now part of
    EXPECT_EQ(guitar->player_led, 3);
    EXPECT_EQ(instance->capability_updates, 1);
}

TEST_F(DeviceTriggerTest, ClaimedDeviceKeepsMatchingWhileConnected)
{
    auto guitar = plug_in(11);
    guitar->wii_type = WiiGuitarHeroGuitar;
    WiiExtTypeActivationTrigger trigger(WiiGuitarHeroGuitar, profile, 1, 0, 0);
    ASSERT_TRUE(trigger.validate(true, false, false));
    EXPECT_TRUE(trigger.validate(false, false, false));
    guitar->still_connected = false;
    EXPECT_FALSE(trigger.validate(false, false, false));
}

TEST_F(DeviceTriggerTest, AClaimedDeviceIsNotAvailableToAnotherProfile)
{
    auto other = make_profile();
    other->profile_id = 2;
    auto guitar = plug_in(11);
    guitar->wii_type = WiiGuitarHeroGuitar;
    WiiExtTypeActivationTrigger first(WiiGuitarHeroGuitar, profile, 1, 0, 0);
    WiiExtTypeActivationTrigger second(WiiGuitarHeroGuitar, other, 2, 0, 0);
    ASSERT_TRUE(first.validate(true, false, false));
    EXPECT_FALSE(second.validate(false, false, false));
    EXPECT_FALSE(second.validate(true, false, false));
    // A second guitar can go to the other profile
    auto guitar2 = plug_in(12);
    guitar2->wii_type = WiiGuitarHeroGuitar;
    EXPECT_TRUE(second.validate(true, false, false));
    EXPECT_EQ(other->get_claimed_device(DeviceSlotKind::WiiExtension, 0), guitar2);
}

TEST_F(DeviceTriggerTest, Ps2ControllerType)
{
    PS2ControllerTypeActivationTrigger trigger(PS2ControllerTypeGuitar, profile, 1, 0, 0);
    auto pad = plug_in(10);
    pad->ps2_type = PS2ControllerTypeDualshock2;
    EXPECT_FALSE(trigger.validate(false, false, false));
    pad->ps2_type = PS2ControllerTypeGuitar;
    EXPECT_TRUE(trigger.validate(true, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::PS2, 0), pad);
}

TEST_F(DeviceTriggerTest, SnesControllerType)
{
    SNESControllerTypeActivationTrigger trigger(SNESControllerNES, profile, 1, 0, 0);
    auto pad = plug_in(10);
    pad->snes_type = SNESControllerSNES;
    EXPECT_FALSE(trigger.validate(false, false, false));
    pad->snes_type = SNESControllerNES;
    EXPECT_TRUE(trigger.validate(true, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::SNES, 0), pad);
}

TEST_F(DeviceTriggerTest, JoybusControllerType)
{
    JoybusControllerTypeActivationTrigger trigger(JoybusControllerN64, profile, 1, 0, 0);
    auto pad = plug_in(10);
    pad->joybus_type = JoybusControllerGameCube;
    EXPECT_FALSE(trigger.validate(false, false, false));
    pad->joybus_type = JoybusControllerN64;
    EXPECT_TRUE(trigger.validate(true, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::Joybus, 0), pad);
}

TEST_F(DeviceTriggerTest, UsbTypeHoldsTheDeviceOnlyUntilReset)
{
    // While checking, a USB match is held as a temporary claim (so inputs can preview it), which
    // the list's reset() drops
    UsbTypeActivationTrigger trigger(GuitarHeroGuitar, profile, 1, 1, 0);
    auto guitar = plug_in(10);
    guitar->usb_type = GuitarHeroGuitar;
    EXPECT_TRUE(trigger.validate(false, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::USB, 1, true), guitar);
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::USB, 1), nullptr);
    trigger.reset();
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::USB, 1, true), nullptr);
    EXPECT_TRUE(trigger.validate(true, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::USB, 1), guitar);
}

TEST_F(DeviceTriggerTest, SpecificUsbDeviceMatchesVidAndPid)
{
    proto_SpecificUsbDevice wanted = {0x1430, 0x4748};
    SpecificUsbDeviceActivationTrigger trigger(wanted, profile, 1, 0, 0);
    auto device = plug_in(10);
    device->vid = 0x1430;
    device->pid = 0x0001;
    EXPECT_FALSE(trigger.validate(false, false, false));
    device->pid = 0x4748;
    EXPECT_TRUE(trigger.validate(true, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::USB, 0), device);
}

TEST_F(DeviceTriggerTest, BluetoothTypeAndDevice)
{
    BluetoothTypeActivationTrigger by_type(RockBandGuitar, profile, 1, 0, 0);
    auto device = plug_in(10);
    device->bt_type = RockBandGuitar;
    EXPECT_TRUE(by_type.validate(false, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::Bluetooth, 0, true), device);
    by_type.reset();

    proto_SpecificBluetoothDevice wanted = {0x054c, 0x0268};
    SpecificBluetoothDeviceActivationTrigger by_device(wanted, profile, 2, 3, 0);
    EXPECT_FALSE(by_device.validate(false, false, false));
    device->vid = 0x054c;
    device->pid = 0x0268;
    EXPECT_TRUE(by_device.validate(true, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::Bluetooth, 3), device);
}

TEST_F(DeviceTriggerTest, MidiChannelIsOneBased)
{
    // The configurator's MIDI channel is 1 - 16; channel 1 is 0 on the wire
    auto keyboard = plug_in(10);
    keyboard->midi_channels = 1u << 0;
    MidiChannelActivationTrigger channel1(1, nullptr, profile, 1, 0, 0);
    MidiChannelActivationTrigger channel2(2, nullptr, profile, 2, 0, 0);
    EXPECT_TRUE(channel1.validate(false, false, false));
    EXPECT_FALSE(channel2.validate(false, false, false));
    keyboard->midi_channels = 1u << 15;
    MidiChannelActivationTrigger channel16(16, nullptr, profile, 3, 0, 0);
    EXPECT_TRUE(channel16.validate(true, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::MIDI, 0), keyboard);
}

TEST_F(DeviceTriggerTest, MidiChannelCanBeLimitedToOneDevice)
{
    // Two kits on the same channel, each going to its own slot
    auto kit_a = plug_in(10);
    kit_a->midi_channels = 1u << 9;
    auto kit_b = plug_in(11);
    kit_b->midi_channels = 1u << 9;
    kit_b->vid = 0x1234;
    kit_b->pid = 0x5678;

    proto_MidiSourceDevice usb = proto_MidiSourceDevice_init_zero;
    usb.which_device = proto_MidiSourceDevice_usbDevice_tag;
    usb.device.usbDevice = {0x1234, 0x5678};
    MidiChannelActivationTrigger by_usb(10, &usb, profile, 1, 0, 0);
    EXPECT_TRUE(by_usb.validate(false, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::MIDI, 0, true), kit_b);
    by_usb.reset();

    proto_MidiSourceDevice configured = proto_MidiSourceDevice_init_zero;
    configured.which_device = proto_MidiSourceDevice_deviceid_tag;
    configured.device.deviceid = 10;
    MidiChannelActivationTrigger by_id(10, &configured, profile, 2, 0, 0);
    EXPECT_TRUE(by_id.validate(false, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::MIDI, 0, true), kit_a);
    by_id.reset();

    // Still needs the channel
    MidiChannelActivationTrigger wrong_channel(1, &configured, profile, 3, 0, 0);
    EXPECT_FALSE(wrong_channel.validate(false, false, false));

    proto_MidiSourceDevice bluetooth = proto_MidiSourceDevice_init_zero;
    bluetooth.which_device = proto_MidiSourceDevice_bluetoothDevice_tag;
    bluetooth.device.bluetoothDevice = {0x1111, 0x2222};
    MidiProGuitarActivationTrigger squier(ProGuitarSquier, &bluetooth, profile, 4, 0, 0);
    kit_a->midi_channels = 1u << MIDI_CHANNEL_PROGUITAR_SQUIER;
    EXPECT_FALSE(squier.validate(false, false, false));
    kit_a->vid = 0x1111;
    kit_a->pid = 0x2222;
    EXPECT_TRUE(squier.validate(false, false, false));
}

TEST_F(DeviceTriggerTest, MidiChannelCanBeLimitedToUsbHostOrBluetooth)
{
    auto serial = plug_in(10);
    serial->midi_channels = 1u << 9;
    auto usb = plug_in(11);
    usb->midi_channels = 1u << 9;
    usb->usb_host = true;
    auto bt = plug_in(12);
    bt->midi_channels = 1u << 9;
    bt->bt_host = true;

    proto_MidiSourceDevice any_usb = proto_MidiSourceDevice_init_zero;
    any_usb.which_device = proto_MidiSourceDevice_usbHost_tag;
    MidiChannelActivationTrigger by_usb(10, &any_usb, profile, 1, 0, 0);
    EXPECT_TRUE(by_usb.validate(false, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::MIDI, 0, true), usb);
    by_usb.reset();

    proto_MidiSourceDevice any_bt = proto_MidiSourceDevice_init_zero;
    any_bt.which_device = proto_MidiSourceDevice_bluetooth_tag;
    MidiChannelActivationTrigger by_bt(10, &any_bt, profile, 2, 0, 0);
    EXPECT_TRUE(by_bt.validate(false, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::MIDI, 0, true), bt);
}

TEST_F(DeviceTriggerTest, MidiProGuitarMatchesItsSysexId)
{
    // A Squier and a Mustang are told apart by the sysex they send, not by a MIDI channel
    auto guitar = plug_in(10);
    guitar->midi_channels = 1u << MIDI_CHANNEL_PROGUITAR_SQUIER;
    MidiProGuitarActivationTrigger squier(ProGuitarSquier, nullptr, profile, 1, 0, 0);
    MidiProGuitarActivationTrigger mustang(ProGuitarMustang, nullptr, profile, 2, 0, 0);
    EXPECT_TRUE(squier.validate(false, false, false));
    EXPECT_FALSE(mustang.validate(false, false, false));
    guitar->midi_channels = 1u << MIDI_CHANNEL_PROGUITAR_MUSTANG;
    EXPECT_FALSE(squier.validate(false, false, false));
    EXPECT_TRUE(mustang.validate(true, false, false));
    EXPECT_EQ(profile->get_claimed_device(DeviceSlotKind::MIDI, 0), guitar);
}

TEST_F(DeviceTriggerTest, ReportsChangesToTheTool)
{
    WiiExtTypeActivationTrigger trigger(WiiGuitarHeroGuitar, profile, 5, 0, 6);
    trigger.validate(false, false, true);
    EXPECT_TRUE(HIDConfigDevice::sent_events.empty());
    auto guitar = plug_in(11);
    guitar->wii_type = WiiGuitarHeroGuitar;
    trigger.validate(false, false, true);
    trigger.validate(false, false, true);
    ASSERT_EQ(HIDConfigDevice::sent_events.size(), 1u);
    EXPECT_EQ(HIDConfigDevice::sent_events[0].which_event, proto_Event_trigger_tag);
    EXPECT_EQ(HIDConfigDevice::sent_events[0].event.trigger.id, 5u);
    EXPECT_EQ(HIDConfigDevice::sent_events[0].event.trigger.listId, 6u);
    EXPECT_TRUE(HIDConfigDevice::sent_events[0].event.trigger.state);
}

TEST_F(DeviceTriggerTest, UsbModeWithoutAConsoleAlwaysMatches)
{
    UsbModeActivationTrigger trigger(usb_assignment(), profile, 1, 0);
    for (int mode = ModeHid; mode <= ModeGameCubeAdapter; mode++)
    {
        ConfigManager::instance().host_detected(ConsoleMode(mode));
        EXPECT_TRUE(trigger.validate(false, false, false)) << mode;
    }
    EXPECT_EQ(trigger.assignedDevices(), AssignUsb);
}

TEST_F(DeviceTriggerTest, UsbModeForASpecificConsole)
{
    struct Case
    {
        ConsoleType console;
        std::vector<ConsoleMode> modes;
    };
    const Case cases[] = {
        {ConsolePC, {ModeHid, ModeGuitarHeroArcade, ModeSpice2x, ModePdLoader}},
        {ConsoleOgXbox, {ModeOgXbox}},
        {ConsoleXbox360, {ModeXbox360}},
        {ConsoleXboxOne, {ModeXboxOne}},
        {ConsolePS3, {ModePs3}},
        {ConsolePS4_PS5, {ModePs4, ModePs5}},
        {ConsoleWii_WiiU, {ModeWiiRb}},
        {ConsoleSwitch_Switch2, {ModeSwitch, ModeGameCubeAdapter}},
        {ConsolePS2, {ModeKeyboardMania}},
    };
    for (const auto &c : cases)
    {
        auto config = usb_assignment();
        config.has_consoleType = true;
        config.consoleType = c.console;
        UsbModeActivationTrigger trigger(config, profile, 1, 0);
        for (int mode = ModeHid; mode <= ModeGameCubeAdapter; mode++)
        {
            ConfigManager::instance().host_detected(ConsoleMode(mode));
            bool expected = std::find(c.modes.begin(), c.modes.end(), ConsoleMode(mode)) != c.modes.end();
            EXPECT_EQ(trigger.validate(false, false, false), expected) << c.console << " in mode " << mode;
        }
    }
}

TEST_F(DeviceTriggerTest, PlayStationKeyboardKeepsMatchingAfterSwitchingToHid)
{
    auto config = usb_assignment();
    config.has_consoleType = true;
    config.consoleType = ConsolePS4_PS5;
    auto keyboard = make_profile(SubType_KeyboardMouse);
    UsbModeActivationTrigger trigger(config, keyboard, 1, 0);
    auto pc_config = config;
    pc_config.consoleType = ConsolePC;
    UsbModeActivationTrigger pc_trigger(pc_config, keyboard, 2, 0);
    auto &config_mgr = ConfigManager::instance();

    EXPECT_FALSE(trigger.validate(false, false, false));
    for (auto host : {ModePs4, ModePs5})
    {
        config_mgr.host_detected(host);
        ASSERT_TRUE(trigger.validate(true, false, false));
        auto output_mode = InstanceFactory::usb_mode_for_subtype(host, keyboard->subtype);
        ASSERT_EQ(output_mode, ModeHid);
        config_mgr.request_mode(output_mode);
        config_mgr.sync_requested_mode_to_current();

        for (int reload = 0; reload < 3; ++reload)
        {
            EXPECT_TRUE(trigger.validate(false, false, false));
            EXPECT_TRUE(trigger.validate(true, false, false));
            EXPECT_FALSE(pc_trigger.validate(false, false, false));
            config_mgr.host_detected(host);
            EXPECT_EQ(config_mgr.get_requested_mode(), ModeHid);
            EXPECT_FALSE(config_mgr.should_reinit(0));
        }
    }
}

TEST_F(DeviceTriggerTest, HidOnlySubtypesResolveBeforeCreatingUsbDevices)
{
    for (int mode = ModeHid; mode <= ModeGameCubeAdapter; ++mode)
    {
        auto console_mode = ConsoleMode(mode);
        EXPECT_EQ(InstanceFactory::usb_mode_for_subtype(console_mode, SubType_KeyboardMouse), ModeHid);
        EXPECT_EQ(InstanceFactory::usb_mode_for_subtype(console_mode, SubType_Midi), ModeHid);
        // a PC's pen, or the uDraw on the consoles that had it over USB
        const auto tablet_mode = console_mode == ModePs3 || console_mode == ModeXbox360 ? console_mode : ModeHid;
        EXPECT_EQ(InstanceFactory::usb_mode_for_subtype(console_mode, SubType_DrawingTablet), tablet_mode);
        EXPECT_EQ(InstanceFactory::usb_mode_for_subtype(console_mode, SubType_DrawsomeTablet), tablet_mode);
        EXPECT_EQ(InstanceFactory::usb_mode_for_subtype(console_mode, SubType_KeyboardMania),
                  console_mode == ModeKeyboardMania ? ModeKeyboardMania : ModeHid);
        EXPECT_EQ(InstanceFactory::usb_mode_for_subtype(console_mode, RockBandDrums), console_mode);
        EXPECT_EQ(InstanceFactory::usb_mode_for_subtype(console_mode, Gamepad), console_mode);
    }
}

TEST_F(DeviceTriggerTest, UsbModeForcedModeAndOptions)
{
    auto config = usb_assignment();
    UsbModeActivationTrigger plain(config, profile, 1, 0);
    ConsoleMode mode = ModeHid;
    bool enabled = false;
    EXPECT_FALSE(plain.forcedConsoleMode(mode));
    EXPECT_FALSE(plain.xinputOnWindows(enabled));
    EXPECT_FALSE(plain.ps4OrPs5Mode(enabled));

    config.has_forcedType = true;
    config.forcedType = ModePs3;
    config.has_xinputOnWindows = true;
    config.xinputOnWindows = false;
    config.has_ps4OrPs5Mode = true;
    config.ps4OrPs5Mode = true;
    UsbModeActivationTrigger forced(config, profile, 1, 0);
    EXPECT_TRUE(forced.forcedConsoleMode(mode));
    EXPECT_EQ(mode, ModePs3);
    enabled = true;
    EXPECT_TRUE(forced.xinputOnWindows(enabled));
    EXPECT_FALSE(enabled);
    EXPECT_TRUE(forced.ps4OrPs5Mode(enabled));
    EXPECT_TRUE(enabled);

    // Nothing detects the GameCube adapter, so forcing is the only way to get it
    config.forcedType = ModeGameCubeAdapter;
    UsbModeActivationTrigger adapter(config, profile, 1, 0);
    EXPECT_TRUE(adapter.forcedConsoleMode(mode));
    EXPECT_EQ(mode, ModeGameCubeAdapter);

    // A mode number the firmware doesn't know is ignored rather than forced
    config.forcedType = ConsoleMode(99);
    UsbModeActivationTrigger bad(config, profile, 1, 0);
    mode = ModeHid;
    EXPECT_FALSE(bad.forcedConsoleMode(mode));
    EXPECT_EQ(mode, ModeHid);
}

TEST_F(DeviceTriggerTest, BluetoothModeAlwaysMatches)
{
    BluetoothModeActivationTrigger standard(BTStandard, profile, 1, 0);
    BluetoothModeActivationTrigger wiimote(BTWiimote, profile, 2, 0);
    BluetoothModeActivationTrigger classic(BTClassic, profile, 3, 0);
    EXPECT_TRUE(standard.validate(false, false, false));
    EXPECT_TRUE(wiimote.validate(true, false, false));
    EXPECT_TRUE(classic.validate(true, false, false));
    EXPECT_EQ(standard.assignedDevices(), AssignBluetoothGamepad);
    EXPECT_EQ(wiimote.assignedDevices(), AssignBluetoothWiimote);
    EXPECT_EQ(classic.assignedDevices(), AssignBluetoothClassic);
    standard.validate(false, false, true);
    standard.validate(false, false, true);
    EXPECT_EQ(HIDConfigDevice::sent_events.size(), 1u);
}

TEST_F(DeviceTriggerTest, WiiExtensionEmulationNeedsAWiiRemoteTalking)
{
    proto_WiimoteAssignment config = proto_WiimoteAssignment_init_default;
    WiiExtensionEmulationActivationTrigger trigger(config, profile, 1, 0);
    EXPECT_EQ(trigger.assignedDevices(), AssignWiimoteExtension);
    EXPECT_FALSE(trigger.validate(false, false, false));
    fake_devices::wii_communicating = true;
    EXPECT_TRUE(trigger.validate(false, false, false));
    EXPECT_TRUE(trigger.validate(true, false, false));
    // There's one extension port: once a profile has it, no other profile can claim it
    ConfigManager::instance().mark_seen_assignment(AssignWiimoteExtension);
    EXPECT_FALSE(trigger.validate(true, false, false));
    EXPECT_TRUE(trigger.validate(false, false, false));
}

TEST_F(DeviceTriggerTest, Ps2EmulationNeedsAConsoleTalking)
{
    proto_PSXAssignment config = proto_PSXAssignment_init_default;
    PS2ControllerEmulationActivationTrigger trigger(config, profile, 1, 0);
    EXPECT_EQ(trigger.assignedDevices(), AssignPsx);
    EXPECT_FALSE(trigger.validate(false, false, false));
    fake_devices::psx_communicating = true;
    EXPECT_TRUE(trigger.validate(true, false, false));
    ConfigManager::instance().mark_seen_assignment(AssignPsx);
    EXPECT_FALSE(trigger.validate(true, false, false));
    // Seen on another port type doesn't matter
    ConfigManager::instance().clear_seen_masks();
    ConfigManager::instance().mark_seen_assignment(AssignWiimoteExtension);
    EXPECT_TRUE(trigger.validate(true, false, false));
}

TEST_F(DeviceTriggerTest, JoybusEmulationNeedsAConsoleTalking)
{
    proto_JoybusAssignment config = proto_JoybusAssignment_init_default;
    JoybusEmulationActivationTrigger trigger(config, profile, 1, 0);
    EXPECT_EQ(trigger.assignedDevices(), AssignJoybus);
    EXPECT_FALSE(trigger.validate(false, false, false));
    fake_devices::psx_communicating = true;
    EXPECT_FALSE(trigger.validate(false, false, false));
    fake_devices::joybus_communicating = true;
    EXPECT_TRUE(trigger.validate(true, false, false));
    ConfigManager::instance().mark_seen_assignment(AssignJoybus);
    EXPECT_FALSE(trigger.validate(true, false, false));
    EXPECT_TRUE(trigger.validate(false, false, false));
}

TEST_F(DeviceTriggerTest, SnesEmulationNeedsAConsoleTalking)
{
    proto_SNESAssignment config = proto_SNESAssignment_init_default;
    SNESEmulationActivationTrigger trigger(config, profile, 1, 0);
    EXPECT_EQ(trigger.assignedDevices(), AssignSnes);
    EXPECT_FALSE(trigger.validate(false, false, false));
    fake_devices::joybus_communicating = true;
    EXPECT_FALSE(trigger.validate(false, false, false));
    fake_devices::snes_communicating = true;
    EXPECT_TRUE(trigger.validate(true, false, false));
    ConfigManager::instance().mark_seen_assignment(AssignSnes);
    EXPECT_FALSE(trigger.validate(true, false, false));
    // Seen on another port type doesn't matter
    ConfigManager::instance().clear_seen_masks();
    ConfigManager::instance().mark_seen_assignment(AssignJoybus);
    EXPECT_TRUE(trigger.validate(true, false, false));
}

namespace
{
// No host turns up after powering on
void no_host(uint32_t from = 0)
{
    auto &presence = UsbHostPresence::instance();
    presence.update(false, false, false, from);
    presence.update(false, false, false, from + UsbHostPresence::ABSENT_MS);
}
void host_talks(uint32_t now)
{
    UsbHostPresence::instance().update(true, false, false, now);
}
} // namespace

TEST_F(DeviceTriggerTest, HostPresenceWaitsForAHostAfterPoweringOn)
{
    auto &presence = UsbHostPresence::instance();
    // Assumed present at boot, until a host has had time to enumerate us
    EXPECT_TRUE(presence.present());
    EXPECT_FALSE(presence.update(false, false, false, 100));
    EXPECT_FALSE(presence.update(false, false, false, 100 + UsbHostPresence::ABSENT_MS - 1));
    EXPECT_TRUE(presence.update(false, false, false, 100 + UsbHostPresence::ABSENT_MS));
    EXPECT_FALSE(presence.present());
    EXPECT_FALSE(presence.update(false, false, false, 5000));

    EXPECT_TRUE(presence.update(true, false, false, 6000));
    EXPECT_TRUE(presence.present());
}

TEST_F(DeviceTriggerTest, HostPresenceSurvivesTheHostSleeping)
{
    auto &presence = UsbHostPresence::instance();
    EXPECT_FALSE(presence.update(true, false, false, 100));
    // Suspended, or the device stack restarting: the host is still there
    EXPECT_FALSE(presence.update(false, false, false, 200));
    EXPECT_FALSE(presence.update(false, false, false, 100000));
    EXPECT_TRUE(presence.present());
    // Same with VBUS sensing, as long as there is power
    EXPECT_FALSE(presence.update(false, true, true, 200000));
    EXPECT_TRUE(presence.present());
}

TEST_F(DeviceTriggerTest, HostPresenceGoesWithVbus)
{
    auto &presence = UsbHostPresence::instance();
    presence.update(true, true, true, 100);
    EXPECT_FALSE(presence.update(false, true, false, 1000));
    EXPECT_FALSE(presence.update(false, true, false, 1000 + UsbHostPresence::NO_VBUS_MS - 1));
    EXPECT_TRUE(presence.update(false, true, false, 1000 + UsbHostPresence::NO_VBUS_MS));
    EXPECT_FALSE(presence.present());

    // A charger: power but nobody talking
    EXPECT_FALSE(presence.update(false, true, true, 5000));
    EXPECT_FALSE(presence.update(false, true, true, 50000));
    EXPECT_FALSE(presence.present());

    EXPECT_TRUE(presence.update(true, true, true, 60000));
    EXPECT_TRUE(presence.present());

    // A bounce as the cable goes in isn't an unplug
    EXPECT_FALSE(presence.update(false, true, false, 70000));
    EXPECT_FALSE(presence.update(true, true, true, 70010));
    EXPECT_FALSE(presence.update(true, true, true, 80000));
    EXPECT_TRUE(presence.present());
}

TEST_F(DeviceTriggerTest, UsbModeNeedsAHost)
{
    auto config = usb_assignment();
    UsbModeActivationTrigger trigger(config, profile, 1, 0);
    EXPECT_TRUE(trigger.validate(false, false, false));

    no_host();
    EXPECT_FALSE(trigger.validate(false, false, false));
    EXPECT_FALSE(trigger.validate(true, false, false));

    host_talks(10000);
    EXPECT_TRUE(trigger.validate(false, false, false));

    // Still needs the right console as well
    config.has_consoleType = true;
    config.consoleType = ConsolePS3;
    UsbModeActivationTrigger ps3(config, profile, 2, 0);
    ConfigManager::instance().host_detected(ModePs3);
    EXPECT_TRUE(ps3.validate(false, false, false));
    // Powered on again without one
    UsbHostPresence::instance().reset(30000);
    no_host(30000);
    EXPECT_FALSE(ps3.validate(false, false, false));

    // The tool sees it as unmatched
    ps3.validate(false, true, true);
    ASSERT_EQ(HIDConfigDevice::sent_events.size(), 1u);
    EXPECT_FALSE(HIDConfigDevice::sent_events[0].event.trigger.state);
}

// Two profiles matching PS2 emulation (eg one with a USB guitar, one without): once the first has it, the
// second neither matches nor claims the rest of what it matched
TEST_F(DeviceTriggerTest, Ps2EmulationTakenByAnEarlierProfileClaimsNothing)
{
    auto other = make_profile();
    other->profile_id = 2;
    fake_devices::psx_communicating = true;
    auto guitar = plug_in(10);
    guitar->usb_type = GuitarHeroGuitar;
    proto_PSXAssignment config = proto_PSXAssignment_init_default;

    ActivationTriggerList first;
    first.triggers.emplace_back(new PS2ControllerEmulationActivationTrigger(config, profile, 1, 0));
    ASSERT_TRUE(first.validate(true, false, false));
    // What assigning the first profile's PS2 instance does
    ConfigManager::instance().mark_seen_assignment(AssignPsx);

    // The USB trigger comes first, so it would claim the guitar before the PS2 trigger failed
    ActivationTriggerList second;
    second.triggers.emplace_back(new UsbTypeActivationTrigger(GuitarHeroGuitar, other, 1, 1, 0));
    second.triggers.emplace_back(new PS2ControllerEmulationActivationTrigger(config, other, 2, 0));
    EXPECT_FALSE(second.validate(true, false, false));
    EXPECT_EQ(other->get_claimed_device(DeviceSlotKind::USB, 1), nullptr);
    EXPECT_NE(DeviceManager::instance().find_assignable_device_if([](const auto &device) { return device->is_usb_type(GuitarHeroGuitar); }), nullptr);
}

TEST_F(DeviceTriggerTest, LocalInputsGoToTheFirstProfileThatClaimsThem)
{
    auto other = make_profile();
    other->profile_id = 2;
    LocalInputsActivationTrigger first(profile, 1, 0);
    LocalInputsActivationTrigger second(other, 1, 0);
    EXPECT_EQ(first.assignedDevices(), 0);

    // Checking doesn't take them
    EXPECT_TRUE(first.validate(false, false, false));
    EXPECT_TRUE(second.validate(false, false, false));

    EXPECT_TRUE(first.validate(true, false, false));
    EXPECT_FALSE(second.validate(false, false, false));
    EXPECT_FALSE(second.validate(true, false, false));
    // The owner keeps matching
    EXPECT_TRUE(first.validate(false, false, false));

    // Free again for the next load
    ConfigManager::instance().clear_seen_masks();
    EXPECT_TRUE(second.validate(true, false, false));
    EXPECT_FALSE(first.validate(false, false, false));
}

// A guitar with a USB profile, then a bluetooth one, both claiming the onboard inputs: only one of
// them is picked, depending on whether there is a host
TEST_F(DeviceTriggerTest, LocalInputsFallBackFromUsbToBluetooth)
{
    auto bt_profile = make_profile();
    bt_profile->profile_id = 2;
    auto config = usb_assignment();

    // What loading the config does: each profile's list, in order, claiming if it matches
    auto load = [&]() {
        ConfigManager::instance().clear_seen_masks();
        ActivationTriggerList usb;
        usb.triggers.emplace_back(new UsbModeActivationTrigger(config, profile, 1, 0));
        usb.triggers.emplace_back(new LocalInputsActivationTrigger(profile, 2, 0));
        ActivationTriggerList bt;
        bt.triggers.emplace_back(new BluetoothModeActivationTrigger(BTStandard, bt_profile, 1, 0));
        bt.triggers.emplace_back(new LocalInputsActivationTrigger(bt_profile, 2, 0));
        bool usb_active = usb.validate(true, false, false);
        bool bt_active = bt.validate(true, false, false);
        return std::make_pair(usb_active, bt_active);
    };

    EXPECT_EQ(load(), std::make_pair(true, false));
    no_host();
    EXPECT_EQ(load(), std::make_pair(false, true));
    host_talks(10000);
    EXPECT_EQ(load(), std::make_pair(true, false));
}
