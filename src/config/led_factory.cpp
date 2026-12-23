#include "config/led_factory.hpp"
#include "config/input_factory.hpp"
#include "profiles/profile.hpp"
#include "leds/leds.hpp"
#include "devices/dmx.hpp"
#include "devices/stp16cpc.hpp"
#include "devices/vtechexpander.hpp"
#include "devices/display.hpp"
#include "devices/xbox360_rf.hpp"

std::unique_ptr<LedMappingDevice> LedFactory::create_led_device(
    const proto_LedDevice &proto_led_device,
    std::shared_ptr<Profile> profile,
    DisplayElementData display_data)
{
    switch (proto_led_device.which_device)
    {
    case proto_LedDevice_rgb_tag:
        if (profile->devices.find(proto_led_device.device.rgb.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
        return std::make_unique<RgbLedDevice>(
            proto_led_device.device.rgb,
            std::static_pointer_cast<LedDevice>(profile->devices[proto_led_device.device.rgb.deviceId]));

    case proto_LedDevice_gpio_tag:
        return std::make_unique<GpioLedDevice>(proto_led_device.device.gpio);

    case proto_LedDevice_gpioGroup_tag:
        if (profile->devices.find(proto_led_device.device.gpioGroup.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
    {
        auto group = std::static_pointer_cast<GpioLedGroupDevice>(profile->devices[proto_led_device.device.gpioGroup.deviceId]);
        std::shared_ptr<SecondaryPicoDevice> peripheral;
        if (group->peripheral_id() >= 0)
        {
            auto it = profile->devices.find(group->peripheral_id());
            // Its secondary Pico is missing, which only loses this LED
            if (it == profile->devices.end())
            {
                return nullptr;
            }
            peripheral = std::static_pointer_cast<SecondaryPicoDevice>(it->second);
        }
        return std::make_unique<GpioGroupLedDevice>(proto_led_device.device.gpioGroup, std::move(group),
                                                    std::move(peripheral));
    }

    case proto_LedDevice_dmx_tag:
        if (profile->devices.find(proto_led_device.device.dmx.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
        return std::make_unique<DMXLedDevice>(
            proto_led_device.device.dmx,
            std::static_pointer_cast<DMXDevice>(profile->devices[proto_led_device.device.dmx.deviceId]));

    case proto_LedDevice_mpr121_tag:
        if (profile->devices.find(proto_led_device.device.mpr121.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
        return std::make_unique<MPR121LedDevice>(
            proto_led_device.device.mpr121,
            std::static_pointer_cast<MPR121Device>(profile->devices[proto_led_device.device.mpr121.deviceId]));

    case proto_LedDevice_stp16_tag:
        if (profile->devices.find(proto_led_device.device.stp16.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
        return std::make_unique<STP16CPCLedDevice>(
            proto_led_device.device.stp16,
            std::static_pointer_cast<STP16CPCDevice>(profile->devices[proto_led_device.device.stp16.deviceId]));

    case proto_LedDevice_xbox360Rf_tag:
        if (profile->devices.find(proto_led_device.device.xbox360Rf.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
        return std::make_unique<Xbox360RfLedDevice>(
            proto_led_device.device.xbox360Rf,
            std::static_pointer_cast<Xbox360RfDevice>(profile->devices[proto_led_device.device.xbox360Rf.deviceId]));

    case proto_LedDevice_peripheral_tag:
        if (profile->devices.find(proto_led_device.device.peripheral.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
        return std::make_unique<PeripheralLedDevice>(
            proto_led_device.device.peripheral,
            std::static_pointer_cast<SecondaryPicoDevice>(profile->devices[proto_led_device.device.peripheral.deviceId]));

    case proto_LedDevice_vtechExpander_tag:
        if (profile->devices.find(proto_led_device.device.vtechExpander.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
        return std::make_unique<VTechGuitarIoExpanderLedDevice>(
            proto_led_device.device.vtechExpander,
            std::static_pointer_cast<VTechGuitarIOExpanderDevice>(profile->devices[proto_led_device.device.vtechExpander.deviceId]));

    case proto_LedDevice_display_tag:
        if (profile->devices.find(proto_led_device.device.display.deviceId) == profile->devices.end())
        {
            return nullptr;
        }
        {
            // A joystick's axes, composite inputs (held, toggles etc) aren't supported here
            const proto_DisplayLedDevice &display = proto_led_device.device.display;
            bool stick = display.type == DisplayElementStick;
            return std::make_unique<DisplayLedDevice>(
                display,
                std::move(display_data),
                stick && display.has_stickX ? InputFactory::create_input(display.stickX, profile) : nullptr,
                stick && display.has_stickY ? InputFactory::create_input(display.stickY, profile) : nullptr,
                std::static_pointer_cast<DisplayDevice>(profile->devices[display.deviceId]));
        }

    default:
        return nullptr;
    }
}

std::unique_ptr<LedMapping> LedFactory::create_led_mapping(
    const proto_LedMapping &proto_led_mapping,
    std::shared_ptr<Profile> profile,
    std::unique_ptr<LedMappingDevice> device,
    std::unique_ptr<Input> input,
    uint32_t led_id)
{
    if (!device)
    {
        return nullptr;
    }

    switch (proto_led_mapping.which_led)
    {
    case proto_LedMapping_inputMapping_tag:
        if (!input)
            return nullptr;
        return std::make_unique<InputLedMapping>(
            std::move(device),
            proto_led_mapping.led.inputMapping,
            std::move(input),
            profile,
            led_id);

    case proto_LedMapping_staticMapping_tag:
        return std::make_unique<StaticLedMapping>(
            std::move(device),
            proto_led_mapping.led.staticMapping,
            profile,
            led_id);

    case proto_LedMapping_patternMapping_tag:
        return std::make_unique<PatternLedMapping>(
            std::move(device),
            proto_led_mapping.led.patternMapping,
            profile,
            led_id);

    case proto_LedMapping_rumbleMapping_tag:
        return std::make_unique<RumbleLedMapping>(std::move(device), proto_led_mapping.led.rumbleMapping, profile, led_id);

    case proto_LedMapping_stageKitMapping_tag:
        return std::make_unique<StageKitLedMapping>(std::move(device), proto_led_mapping.led.stageKitMapping, profile, led_id);

    case proto_LedMapping_playstationMapping_tag:
        return std::make_unique<PlaystationLedMapping>(std::move(device), proto_led_mapping.led.playstationMapping, profile, led_id);

    case proto_LedMapping_euphoriaMapping_tag:
        return std::make_unique<EuphoriaLedMapping>(std::move(device), proto_led_mapping.led.euphoriaMapping, profile, led_id);

    case proto_LedMapping_playerMapping_tag:
        return std::make_unique<PlayerLedMapping>(std::move(device), proto_led_mapping.led.playerMapping, profile, led_id);

    case proto_LedMapping_keyboardMapping_tag:
        return std::make_unique<KeyboardLedMapping>(std::move(device), proto_led_mapping.led.keyboardMapping, profile, led_id);

    case proto_LedMapping_gameFeedbackMapping_tag:
        return std::make_unique<GameFeedbackLedMapping>(std::move(device), proto_led_mapping.led.gameFeedbackMapping, profile, led_id);

    case proto_LedMapping_statusMapping_tag:
        return std::make_unique<StatusLedMapping>(std::move(device), proto_led_mapping.led.statusMapping, profile, led_id);

    default:
        return nullptr;
    }
}
