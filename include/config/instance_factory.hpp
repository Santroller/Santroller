#pragma once
#include <memory>
#include "instance.hpp"
#include "profiles/profile.hpp"
#include "config.pb.h"
#include "config/console_modes.hpp"
#include "protocols/drawing_tablet.hpp"

class UsbDevice;

class InstanceFactory
{
public:
    static std::shared_ptr<Instance> create_instance(
        int assignment_mask,
        std::shared_ptr<Profile> profile,
        ConsoleMode usb_mode);

    static std::shared_ptr<UsbDevice> create_usb_instance(
        ConsoleMode mode,
        SubType subtype);

    // A bluetooth peripheral serving only the config service, for when no profile uses bluetooth
    static std::shared_ptr<Instance> create_bt_config_instance();

    // A PC takes a mix of interface types, so each profile on windows picks xinput or HID for itself
    static bool uses_xinput_on_windows(SubType subtype, bool xinput_on_windows);

    static ConsoleMode usb_mode_for_subtype(ConsoleMode mode, SubType subtype)
    {
        // The PS3 and 360 had a drawing tablet of their own, everything else gets a PC's
        if (is_drawing_tablet(subtype))
        {
            return is_ps3_mode(mode) || mode == ModeXbox360 ? mode : ModeHid;
        }
        if (subtype == SubType_KeyboardMouse || subtype == SubType_Midi ||
            (subtype == SubType_KeyboardMania && mode != ModeKeyboardMania))
        {
            return ModeHid;
        }
        return mode;
    }

private:
    // A device on the next port of the USB hub output, see PioUsbHub
    static std::shared_ptr<Instance> create_hub_usb_instance(
        ConsoleMode usb_mode,
        std::shared_ptr<Profile> profile);
    static void setup_instance_from_profile(
        std::shared_ptr<Instance> instance,
        std::shared_ptr<Profile> profile);
};
