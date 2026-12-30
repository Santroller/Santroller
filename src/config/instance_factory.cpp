#include "config/instance_factory.hpp"
#include "config/console_modes.hpp"
#include "managers/profile_manager.hpp"
#include "managers/config_manager.hpp"
#include "managers/device_manager.hpp"
#include "devices/ps2_emulation.hpp"
#include "devices/wii_emulation.hpp"
#include "devices/joybus_emulation.hpp"
#include "devices/snes_emulation.hpp"
#include "emulation/bt/bt_gamepad.h"
#include "emulation/ps2_emulation.hpp"
#include "emulation/wii_emulation.hpp"
#include "emulation/joybus_emulation.hpp"
#include "emulation/snes_emulation.hpp"
#include "emulation/standby_lighting.hpp"
#include "emulation/bt/wii_remote_emulation.hpp"
#include "emulation/usb/hid_device.h"
#include "emulation/usb/ogxbox_device.h"
#include "emulation/usb/xinput_device.h"
#include "emulation/usb/xone_device.h"
#include "emulation/usb/ps3_device.h"
#include "emulation/usb/ps4_device.h"
#include "emulation/usb/ps5_device.h"
#include "emulation/usb/switch_device.h"
#include "emulation/usb/gamecube_adapter_device.h"
#include "emulation/usb/toy_portal_device.h"
#include "emulation/usb/gh_arcade_device.h"
#include "emulation/usb/spice2x_device.h"
#include "emulation/usb/keyboardmania_device.h"
#include "emulation/usb/pdloader_device.h"
#include "emulation/usb/midi_device.h"
#include "emulation/usb/mic_device.h"
#include "emulation/usb/usb_descriptors.h"
#include "usb/pio_hub/pio_usb_hub.hpp"

static auto &profile_mgr = ProfileManager::instance();
static auto &config_mgr = ConfigManager::instance();


void InstanceFactory::setup_instance_from_profile(
    std::shared_ptr<Instance> instance,
    std::shared_ptr<Profile> profile)
{
    instance->profiles.push_back(profile);
    instance->subtype = profile->subtype;
    instance->xinput_on_windows = profile->xinput_on_windows;
    instance->invert_y_axis_hid = profile->invert_y_axis_hid;
    instance->supports_ps4 = profile->supports_ps4;
    instance->ps4_auto = profile->ps4_auto;
    // otherwise they're only worked out once a host device is claimed
    instance->update_capabilities();
}

// The Xbox One device works out what it announces as itself once every profile has loaded (see
// XboxOneGamepadDevice::update_identity), so it is reused whichever profile happened to create it
static SubType reload_subtype(ConsoleMode mode, SubType subtype)
{
    return mode == ModeXboxOne ? SubType_Gamepad : subtype;
}

bool InstanceFactory::uses_xinput_on_windows(SubType subtype, bool xinput_on_windows)
{
    // There is no xinput keyboard, MIDI device, KeyboardMania or microphone, and Windows has no driver for its drawing tablet
    return xinput_on_windows && subtype != SubType_KeyboardMouse && subtype != SubType_Midi &&
           subtype != SubType_KeyboardMania && subtype != SubType_Microphone &&
           !is_drawing_tablet(subtype);
}

std::shared_ptr<Instance> InstanceFactory::create_instance(
    int assignment_mask,
    std::shared_ptr<Profile> profile,
    ConsoleMode usb_mode)
{
    std::shared_ptr<Instance> instance;

    if (assignment_mask & (ProfileAssignMask_AssignBluetoothGamepad | ProfileAssignMask_AssignBluetoothClassic))
    {
        if (!config_mgr.has_bluetooth())
        {
            return nullptr;
        }
        bool classic = assignment_mask & ProfileAssignMask_AssignBluetoothClassic;
        profile_mgr.stop_bt_config_instance();
        profile_mgr.release_previous_wiimote_instance();
        instance = profile_mgr.reuse_bt_gamepad_instance(profile, classic);
        if (!instance)
        {
            instance = std::make_shared<BTGamepadDevice>(false, classic);
        }
        profile_mgr.set_bt_gamepad_instance(instance);
    }
    else if (assignment_mask & ProfileAssignMask_AssignBluetoothWiimote)
    {
        if (!config_mgr.has_bluetooth())
        {
            return nullptr;
        }
        profile_mgr.stop_bt_config_instance();
        profile_mgr.release_previous_bt_gamepad_instance();
        instance = profile_mgr.reuse_wiimote_instance();
        if (!instance)
        {
            instance = std::make_shared<WiiRemoteEmulationDeviceInstance>();
        }
        profile_mgr.set_wiimote_instance(instance);
    }
    else if (assignment_mask & ProfileAssignMask_AssignPsx)
    {
        auto psx_dev = DeviceManager::instance().get_psx_emulation_device();
        if (!psx_dev)
        {
            return nullptr;
        }
        instance = std::make_shared<Ps2EmulationDeviceInstance>(
            psx_dev->get_config());
    }
    else if (assignment_mask & ProfileAssignMask_AssignJoybus)
    {
        auto joybus_dev = DeviceManager::instance().get_joybus_emulation_device();
        if (!joybus_dev)
        {
            return nullptr;
        }
        instance = std::make_shared<JoybusEmulationDeviceInstance>(
            joybus_dev->get_config());
    }
    else if (assignment_mask & ProfileAssignMask_AssignSnes)
    {
        auto snes_dev = DeviceManager::instance().get_snes_emulation_device();
        if (!snes_dev)
        {
            return nullptr;
        }
        instance = std::make_shared<SNESEmulationDeviceInstance>(
            snes_dev->get_config());
    }
    else if (assignment_mask & ProfileAssignMask_AssignWiimoteExtension)
    {
        auto wii_dev = DeviceManager::instance().get_wii_emulation_device();
        if (!wii_dev)
        {
            return nullptr;
        }
        instance = std::make_shared<WiiExtensionEmulationDeviceInstance>(
            wii_dev->get_config());
    }
    else if (assignment_mask & ProfileAssignMask_AssignStandbyLighting)
    {
        instance = std::make_shared<StandbyLightingInstance>();
    }
    else if (assignment_mask & ProfileAssignMask_AssignUsb)
    {
        const auto resolved_mode = usb_mode_for_subtype(usb_mode, profile->subtype);
        if (resolved_mode != usb_mode)
        {
            usb_mode = resolved_mode;
            config_mgr.request_mode(usb_mode);
        }
        if (usb_mode == ModeHid && UsbDetectionState::instance().host_is_windows() &&
            uses_xinput_on_windows(profile->subtype, profile->xinput_on_windows))
        {
            usb_mode = ModeXbox360;
        }
        const bool microphone = profile->subtype == SubType_Microphone;
        // The OG Xbox doesn't take USB audio class microphones. A 360 or an Xbox One takes the Logitech
        // one, which it only is without a controller alongside it
        if (microphone && (usb_mode == ModeOgXbox ||
                           ((usb_mode == ModeXbox360 || usb_mode == ModeXboxOne) && !UsbMicDevice::alone_in_hid())))
        {
            return nullptr;
        }
        // With the USB hub output running, each controller is its own device on one of its ports, so none
        // of the one controller per mode limits below apply
        if (!microphone && PioUsbHub::instance().running() && PioUsbHub::carries_mode(usb_mode))
        {
            return create_hub_usb_instance(usb_mode, profile);
        }
        // A microphone goes alongside the controller, so none of the one controller per mode limits apply
        if (usb_mode == ModeXboxOne && !microphone)
        {
            auto existing_dev = profile_mgr.get_emulated_device(ModeXboxOne);
            if (existing_dev)
            {
                existing_dev->profiles.push_back(profile);
                profile_mgr.register_instance(existing_dev, profile, true);
                printf("xb1 attach profile, n=%zu\n", existing_dev->profiles.size());
                return existing_dev;
            }
        }
        // One adapter, with each profile on it a port
        if (usb_mode == ModeGameCubeAdapter && !microphone)
        {
            auto existing_dev = profile_mgr.get_emulated_device(ModeGameCubeAdapter);
            if (existing_dev)
            {
                if (existing_dev->profiles.size() >= GAMECUBE_ADAPTER_PORTS)
                {
                    printf("gc adapter max %d ports\r\n", GAMECUBE_ADAPTER_PORTS);
                    return nullptr;
                }
                existing_dev->profiles.push_back(profile);
                profile_mgr.register_instance(existing_dev, profile, true);
                printf("gc adapter port %zu\r\n", existing_dev->profiles.size());
                return existing_dev;
            }
        }
        if (usb_mode == ModePs5 && !microphone)
        {
            auto existing_dev = profile_mgr.get_emulated_device(ModePs5);
            if (existing_dev)
            {
                printf("multi PS5 unsupported\r\n");
                return nullptr;
            }
        }
        if (usb_mode == ModePs4 && !microphone)
        {
            auto existing_dev = profile_mgr.get_emulated_device(ModePs4);
            if (existing_dev)
            {
                printf("multi PS4 unsupported\r\n");
                return nullptr;
            }
        }
        if (is_ps3_mode(usb_mode) && !microphone)
        {
            auto existing_dev = profile_mgr.get_emulated_device(usb_mode);
            if (existing_dev)
            {
                printf("multi PS3 unsupported\r\n");
                return nullptr;
            }
        }
        auto reused = profile_mgr.reuse_usb_instance(profile_mgr.usb_instance_count(), usb_mode, reload_subtype(usb_mode, profile->subtype), false);
        if (reused)
        {
            if (!microphone && !profile_mgr.get_emulated_device(usb_mode))
            {
                profile_mgr.set_emulated_device(usb_mode, reused);
            }
            setup_instance_from_profile(reused, profile);
            profile_mgr.register_instance(reused, profile, true);
            return reused;
        }
        instance = create_usb_instance(usb_mode, profile->subtype);
    }

    if (!instance)
    {
        return nullptr;
    }

    profile_mgr.add_instance(instance);
    setup_instance_from_profile(instance, profile);
    profile_mgr.register_instance(instance, profile, (assignment_mask & ProfileAssignMask_AssignUsb) != 0);
    instance->initialize();
    if (assignment_mask & ProfileAssignMask_AssignUsb)
    {
        profile_mgr.finish_usb_instance_initialization(std::static_pointer_cast<UsbDevice>(instance)->interface_id);
    }

    return instance;
}

std::shared_ptr<Instance> InstanceFactory::create_bt_config_instance()
{
    auto instance = std::make_shared<BTGamepadDevice>(true);
    instance->subtype = SubType_Gamepad;
    instance->initialize();
    return instance;
}

// Builds the device for a mode, without putting it anywhere
static std::shared_ptr<UsbDevice> make_usb_instance(ConsoleMode mode, SubType subtype)
{
    std::shared_ptr<UsbDevice> instance;
    // the same audio class microphone in every mode, and never the mode's emulated controller
    if (subtype == SubType_Microphone)
    {
        instance = std::make_shared<UsbMicDevice>();
    }
    // One portal does for all of these. A PC gets it from a rule forcing PS3 mode, or RPCS3 asking for that
    else if (is_toy_portal(subtype) && (is_ps3_mode(mode) || mode == ModePs4 || mode == ModePs5 || mode == ModeWiiRb))
    {
        instance = std::make_shared<ToyPortalDevice>();
    }
    else
        switch (mode)
        {
        case ModeHid:
            if (subtype == SubType_KeyboardMouse)
            {
                instance = std::make_shared<HIDKeyboardDevice>();
            }
            else if (subtype == SubType_Midi)
            {
                instance = std::make_shared<UsbMidiDevice>();
            }
            else if (is_drawing_tablet(subtype))
            {
                instance = std::make_shared<HIDTabletDevice>();
            }
            else if (subtype == SubType_KeyboardMania)
            {
                instance = std::make_shared<KeyboardManiaDevice>(false);
            }
            else
            {
                instance = std::make_shared<HIDGamepadDevice>();
            }
            break;

        case ModeOgXbox:
            instance = std::make_shared<OGXboxGamepadDevice>();
            break;

        case ModeXbox360:
            instance = std::make_shared<XInputGamepadDevice>();
            break;

        case ModeXboxOne:
            instance = std::make_shared<XboxOneGamepadDevice>();
            break;

        case ModeWiiRb:
            instance = std::make_shared<PS3GamepadDevice>(true);
            break;

        case ModePs3:
            instance = std::make_shared<PS3GamepadDevice>(false);
            break;

        case ModePs2OnPs3:
            instance = std::make_shared<PS3GamepadDevice>(false, subtype == SubType_GuitarHeroGuitar);
            break;

        case ModePs4:
            instance = std::make_shared<PS4GamepadDevice>();
            break;

        case ModePs5:
            instance = std::make_shared<PS5GamepadDevice>();
            break;

        case ModeSwitch:
            if (subtype == SubType_ProjectDiva || subtype == SubType_Taiko)
            {
                instance = std::make_shared<SwitchArcadeDevice>(subtype == SubType_Taiko);
            }
            else
            {
                instance = std::make_shared<SwitchGamepadDevice>();
            }
            break;

        case ModeGameCubeAdapter:
            instance = std::make_shared<GameCubeAdapterDevice>();
            break;

        case ModeSpice2x:
            instance = std::make_shared<Spice2xDevice>();
            break;

        case ModePdLoader:
            instance = std::make_shared<PDLoaderDevice>();
            break;

        case ModeKeyboardMania:
            instance = std::make_shared<KeyboardManiaDevice>(true);
            break;

        case ModeGuitarHeroArcade:
            instance = std::make_shared<GHArcadeGamepadDevice>();
            break;

        default:
            return nullptr;
        }
    return instance;
}

std::shared_ptr<UsbDevice> InstanceFactory::create_usb_instance(
    ConsoleMode mode,
    SubType subtype)
{
    mode = usb_mode_for_subtype(mode, subtype);
    printf("usbd new mode=%d sub=%d\r\n", mode, subtype);
    auto instance = make_usb_instance(mode, subtype);
    if (!instance)
    {
        return nullptr;
    }
    if (subtype != SubType_Microphone && !profile_mgr.get_emulated_device(mode))
    {
        profile_mgr.set_emulated_device(mode, instance);
    }

    instance->interface_id = profile_mgr.usb_instance_count();
    for (uint8_t i = 0; i < instance->interface_count(); i++)
    {
        profile_mgr.set_usb_instance(instance->interface_id + i, instance);
    }
    profile_mgr.set_usb_reload_identity(instance->interface_id, mode, reload_subtype(mode, subtype), false);

    return instance;
}

std::shared_ptr<Instance> InstanceFactory::create_hub_usb_instance(
    ConsoleMode usb_mode,
    std::shared_ptr<Profile> profile)
{
    auto &hub = PioUsbHub::instance();
    // Each controller keeps its port across reloads, so the others stay put when one goes. A profile is
    // loaded once for each set of devices it matches, so it's told apart by the first device it claimed.
    // A device keeps its id when it's plugged back into the same place
    uint32_t device_id = 0;
    if (!profile->claimed_devices.empty() && profile->claimed_devices.begin()->second)
    {
        device_id = profile->claimed_devices.begin()->second->m_id;
    }
    const uint64_t key = (static_cast<uint64_t>(profile->profile_id) << 32) | device_id;
    const uint8_t port = hub.claim_port(key);
    if (!port)
    {
        printf("hub out max %u ports\r\n", usb_port::HUB_PORTS);
        return nullptr;
    }
    printf("usbd hub port=%u mode=%d sub=%d p=%u dev=%u\r\n", port, usb_mode, profile->subtype, profile->profile_id, device_id);
    std::shared_ptr<UsbDevice> instance;
    {
        // Its own device, so it numbers its interfaces, endpoints and strings from the start, and it isn't
        // part of the native port's device
        const auto native_allocation = UsbDevice::allocation_state();
        UsbDevice::reset_ep();
        UsbPortScope scope(port);
        instance = make_usb_instance(usb_mode, profile->subtype);
        if (instance)
        {
            instance->interface_id = 0;
            profile_mgr.add_instance(instance);
            setup_instance_from_profile(instance, profile);
            // Not a native instance, so changing it doesn't restart the native port's device stack
            profile_mgr.register_instance(instance, profile, false);
            instance->initialize();
        }
        UsbDevice::restore_allocation_state(native_allocation);
    }
    if (instance)
    {
        hub.bind(port, instance);
    }
    return instance;
}
