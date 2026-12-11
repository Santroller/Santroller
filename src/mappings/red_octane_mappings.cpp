#include "config/config.hpp"
#include "managers/config_manager.hpp"
#include "events.pb.h"
#include "instance.hpp"
#include "main.hpp"
#include "mappings/mapping.hpp"
#include "tusb.h"
#include "emulation/usb/usb_descriptors.h"
#include <pb_encode.h>
#include <stdint.h>
#include <algorithm>
#include <utils.h>
#include "math.h"

// wiibrew Wiimote/Extension_Controllers/Guitar_Hero_(Wii)_Guitars: the touch bar sends one code for
// a single fret (04 0A 12 17 1F) and another for two adjacent frets (07 0C 14 1A), 0F when not touched
static const uint8_t wii_touch_bar_single[] = {0x04, 0x0A, 0x12, 0x17, 0x1F};
static const uint8_t wii_touch_bar_pair[] = {0x07, 0x0C, 0x14, 0x1A};

// Adds a fret (0 = green) to the code already in the report. Two adjacent frets become their chord
// code, anything else the bar can't represent keeps the higher fret.
static uint8_t wii_touch_bar_add_fret(uint8_t code, int fret)
{
    int low = fret, high = fret;
    for (int i = 0; i < 5; i++)
    {
        if (code == wii_touch_bar_single[i])
        {
            low = std::min(low, i);
            high = std::max(high, i);
        }
        if (i < 4 && code == wii_touch_bar_pair[i])
        {
            low = std::min(low, i);
            high = std::max(high, i + 1);
        }
    }
    if (high - low == 1)
    {
        return wii_touch_bar_pair[low];
    }
    return wii_touch_bar_single[high];
}

GuitarHeroGuitarButtonMapping::GuitarHeroGuitarButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile), m_supports_slider(profile->supports_slider)
{
}

void GuitarHeroGuitarButtonMapping::update_hid(uint8_t *buf)
{
    // santroller hid uses an xinput style report descriptor for compatibility reasons
    return update_xinput(buf);
}
void GuitarHeroGuitarButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
    WiiGuitarDataFormat3_t *report = (WiiGuitarDataFormat3_t *)buf;
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->a |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->b |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->y |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->x |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        report->rightShoulder |= m_last_value;
        break;
    // the touch bar sends one code per fret, not a bit each (wiibrew Wiimote/Extension_Controllers/Guitar_Hero_(Wii)_Guitars)
    case GuitarHeroGuitar_TapGreen:
    case GuitarHeroGuitar_TapRed:
    case GuitarHeroGuitar_TapYellow:
    case GuitarHeroGuitar_TapBlue:
    case GuitarHeroGuitar_TapOrange:
        if (m_last_value && m_supports_slider)
        {
            report->slider = wii_touch_bar_add_fret(report->slider, m_mapping.mapping.mapping.ghButton - GuitarHeroGuitar_TapGreen);
        }
        break;
    }
}
void GuitarHeroGuitarButtonMapping::update_switch(uint8_t *buf)
{
    SwitchInputReport *report = (SwitchInputReport *)buf;
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->a |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->b |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->x |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->y |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_TapGreen:
    case GuitarHeroGuitar_TapRed:
    case GuitarHeroGuitar_TapYellow:
    case GuitarHeroGuitar_TapBlue:
    case GuitarHeroGuitar_TapOrange:
        break;
    }
}

void GuitarHeroGuitarButtonMapping::update_ps2(uint8_t *buf)
{
    PS2GuitarHeroGuitar_Data_t *report = (PS2GuitarHeroGuitar_Data_t *)buf;
    report->dpadLeft = true;
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->green |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->red |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->yellow |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->blue |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->orange |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        // TODO: get a ps2 wt guitar pcb and see if we can figure this one out
        // report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_TapGreen:
        if (m_supports_slider)
            report->tapGreen |= m_last_value;
        break;
    case GuitarHeroGuitar_TapRed:
        if (m_supports_slider)
            report->tapRed |= m_last_value;
        break;
    case GuitarHeroGuitar_TapYellow:
        if (m_supports_slider)
            report->tapYellow |= m_last_value;
        break;
    case GuitarHeroGuitar_TapBlue:
        if (m_supports_slider)
            report->tapBlue |= m_last_value;
        break;
    case GuitarHeroGuitar_TapOrange:
        if (m_supports_slider)
            report->tapOrange |= m_last_value;
        break;
    default:
        break;
    }
}

void GuitarHeroGuitarButtonMapping::update_ps3(uint8_t *buf)
{
    PS3GuitarHeroGuitar_Data_t *report = (PS3GuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->a |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->b |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->y |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->x |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_TapGreen:
        if (m_supports_slider)
            report->tapGreen |= m_last_value;
        break;
    case GuitarHeroGuitar_TapRed:
        if (m_supports_slider)
            report->tapRed |= m_last_value;
        break;
    case GuitarHeroGuitar_TapYellow:
        if (m_supports_slider)
            report->tapYellow |= m_last_value;
        break;
    case GuitarHeroGuitar_TapBlue:
        if (m_supports_slider)
            report->tapBlue |= m_last_value;
        break;
    case GuitarHeroGuitar_TapOrange:
        if (m_supports_slider)
            report->tapOrange |= m_last_value;
        break;
    default:
        break;
    }
}

void GuitarHeroGuitarButtonMapping::update_ps4(uint8_t *buf)
{
    PS4RockBandGuitar_Data_t *report = (PS4RockBandGuitar_Data_t *)buf;
    // Like RB4 guitars: frets as face buttons and in their own fret bitmask, tap frets as solo frets
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->a |= m_last_value;
        report->green |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->b |= m_last_value;
        report->red |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->y |= m_last_value;
        report->yellow |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->x |= m_last_value;
        report->blue |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->leftShoulder |= m_last_value;
        report->orange |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_TapGreen:
        report->a |= m_last_value;
        report->solo |= m_last_value;
        report->soloGreen |= m_last_value;
        break;
    case GuitarHeroGuitar_TapRed:
        report->b |= m_last_value;
        report->solo |= m_last_value;
        report->soloRed |= m_last_value;
        break;
    case GuitarHeroGuitar_TapYellow:
        report->y |= m_last_value;
        report->solo |= m_last_value;
        report->soloYellow |= m_last_value;
        break;
    case GuitarHeroGuitar_TapBlue:
        report->x |= m_last_value;
        report->solo |= m_last_value;
        report->soloBlue |= m_last_value;
        break;
    case GuitarHeroGuitar_TapOrange:
        report->leftShoulder |= m_last_value;
        report->solo |= m_last_value;
        report->soloOrange |= m_last_value;
        break;
    default:
        break;
    }
}

void GuitarHeroGuitarButtonMapping::update_ps5(uint8_t *buf)
{
    PS5RockBandGuitar_Data_t *report = (PS5RockBandGuitar_Data_t *)buf;
    // Like RB4 guitars: frets as face buttons and in their own fret bitmask, tap frets as solo frets
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->a |= m_last_value;
        report->green |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->b |= m_last_value;
        report->red |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->y |= m_last_value;
        report->yellow |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->x |= m_last_value;
        report->blue |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->leftShoulder |= m_last_value;
        report->orange |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_TapGreen:
        report->a |= m_last_value;
        report->solo |= m_last_value;
        report->soloGreen |= m_last_value;
        break;
    case GuitarHeroGuitar_TapRed:
        report->b |= m_last_value;
        report->solo |= m_last_value;
        report->soloRed |= m_last_value;
        break;
    case GuitarHeroGuitar_TapYellow:
        report->y |= m_last_value;
        report->solo |= m_last_value;
        report->soloYellow |= m_last_value;
        break;
    case GuitarHeroGuitar_TapBlue:
        report->x |= m_last_value;
        report->solo |= m_last_value;
        report->soloBlue |= m_last_value;
        break;
    case GuitarHeroGuitar_TapOrange:
        report->leftShoulder |= m_last_value;
        report->solo |= m_last_value;
        report->soloOrange |= m_last_value;
        break;
    default:
        break;
    }
}

void GuitarHeroGuitarButtonMapping::update_xinput(uint8_t *buf)
{
    XInputGuitarHeroGuitar_Data_t *report = (XInputGuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->a |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->b |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->y |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->x |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_TapGreen:
        if (m_supports_slider)
            report->tapGreen |= m_last_value;
        break;
    case GuitarHeroGuitar_TapRed:
        if (m_supports_slider)
            report->tapRed |= m_last_value;
        break;
    case GuitarHeroGuitar_TapYellow:
        if (m_supports_slider)
            report->tapYellow |= m_last_value;
        break;
    case GuitarHeroGuitar_TapBlue:
        if (m_supports_slider)
            report->tapBlue |= m_last_value;
        break;
    case GuitarHeroGuitar_TapOrange:
        if (m_supports_slider)
            report->tapOrange |= m_last_value;
        break;
    default:
        break;
    }
}
void GuitarHeroGuitarButtonMapping::update_ogxbox(uint8_t *buf)
{
    OGXboxGuitarHeroGuitar_Data_t *report = (OGXboxGuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->a |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->b |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->y |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->x |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_TapGreen:
        if (m_supports_slider)
            report->tapGreen |= m_last_value;
        break;
    case GuitarHeroGuitar_TapRed:
        if (m_supports_slider)
            report->tapRed |= m_last_value;
        break;
    case GuitarHeroGuitar_TapYellow:
        if (m_supports_slider)
            report->tapYellow |= m_last_value;
        break;
    case GuitarHeroGuitar_TapBlue:
        if (m_supports_slider)
            report->tapBlue |= m_last_value;
        break;
    case GuitarHeroGuitar_TapOrange:
        if (m_supports_slider)
            report->tapOrange |= m_last_value;
        break;
    default:
        break;
    }
}
void GuitarHeroGuitarButtonMapping::update_xboxone(uint8_t *buf)
{
    XboxOneRockBandGuitar_Data_t *report = (XboxOneRockBandGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghButton)
    {
    case GuitarHeroGuitar_Green:
        report->a |= m_last_value;
        report->green |= m_last_value;
        break;
    case GuitarHeroGuitar_Red:
        report->b |= m_last_value;
        report->red |= m_last_value;
        break;
    case GuitarHeroGuitar_Yellow:
        report->y |= m_last_value;
        report->yellow |= m_last_value;
        break;
    case GuitarHeroGuitar_Blue:
        report->x |= m_last_value;
        report->blue |= m_last_value;
        break;
    case GuitarHeroGuitar_Orange:
        report->leftShoulder |= m_last_value;
        report->orange |= m_last_value;
        break;
    case GuitarHeroGuitar_Pedal:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroGuitar_TapGreen:
        report->soloGreen |= m_last_value;
        break;
    case GuitarHeroGuitar_TapRed:
        report->soloRed |= m_last_value;
        break;
    case GuitarHeroGuitar_TapYellow:
        report->soloYellow |= m_last_value;
        break;
    case GuitarHeroGuitar_TapBlue:
        report->soloBlue |= m_last_value;
        break;
    case GuitarHeroGuitar_TapOrange:
        report->soloOrange |= m_last_value;
        break;
    default:
        break;
    }
}

GuitarHeroGuitarGamepadButtonMapping::GuitarHeroGuitarGamepadButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : GamepadButtonMapping(mapping, std::move(input), id, profile)
{
}
void GuitarHeroGuitarGamepadButtonMapping::update_ps2(uint8_t *buf)
{
    PS2GuitarHeroGuitar_Data_t *report = (PS2GuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->green |= m_last_value;
        break;
    case Gamepad_B:
        report->red |= m_last_value;
        break;
    case Gamepad_X:
        report->blue |= m_last_value;
        break;
    case Gamepad_Y:
        report->yellow |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        report->back |= m_last_value;
        break;
    case Gamepad_Capture:
        break;
    case Gamepad_LeftShoulder:
        report->leftShoulder |= m_last_value;
        break;
    case Gamepad_RightShoulder:
        report->rightShoulder |= m_last_value;
        break;
    case Gamepad_LeftThumbClick:
        report->leftThumbClick |= m_last_value;
        break;
    case Gamepad_RightThumbClick:
        report->rightThumbClick |= m_last_value;
        break;
    case Gamepad_DpadUp:
        report->psDpadUp |= m_last_value;
        report->dpadUp |= m_last_value;
        break;
    case Gamepad_DpadDown:
        report->psDpadDown |= m_last_value;
        report->dpadDown |= m_last_value;
        break;
    case Gamepad_DpadLeft:
        report->psDpadLeft |= m_last_value;
        break;
    case Gamepad_DpadRight:
        report->psDpadRight |= m_last_value;
        break;
    default:
        break;
    }
}
void GuitarHeroGuitarGamepadButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
    (void)format;
    WiiGuitarDataFormat3_t *report = (WiiGuitarDataFormat3_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        break;
    case Gamepad_LeftShoulder:
        report->leftShoulder |= m_last_value;
        break;
    case Gamepad_RightShoulder:
        report->rightShoulder |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        report->back |= m_last_value;
        break;
    case Gamepad_Guide:
        report->guide |= m_last_value;
        break;
    case Gamepad_DpadUp:
        report->dpadUp |= m_last_value;
        break;
    case Gamepad_DpadDown:
        report->dpadDown |= m_last_value;
        break;
    case Gamepad_DpadLeft:
        report->dpadLeft |= m_last_value;
        break;
    case Gamepad_DpadRight:
        report->dpadRight |= m_last_value;
        break;
    default:
        break;
    }
}

GuitarHeroDrumsGamepadButtonMapping::GuitarHeroDrumsGamepadButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : GamepadButtonMapping(mapping, std::move(input), id, profile)
{
}
// The drums' report has no d-pad bits (velocity uses them), so the d-pad drives the stick,
// which is how the kit navigates menus. Face buttons are the pads, as in GuitarHeroDrumsAxisMapping.
void GuitarHeroDrumsGamepadButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
    (void)format;
    if (!m_last_value)
    {
        return;
    }
    WiiDrumDataFormat3_t *report = (WiiDrumDataFormat3_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a = true;
        break;
    case Gamepad_B:
        report->b = true;
        break;
    case Gamepad_Y:
        report->y = true;
        break;
    case Gamepad_X:
        report->x = true;
        break;
    case Gamepad_LeftShoulder:
        report->leftShoulder = true;
        break;
    case Gamepad_RightShoulder:
        report->rightShoulder = true;
        break;
    case Gamepad_Start:
        report->start = true;
        break;
    case Gamepad_Back:
        report->back = true;
        break;
    case Gamepad_Guide:
        report->guide = true;
        break;
    case Gamepad_DpadUp:
        report->leftStickY = 63;
        break;
    case Gamepad_DpadDown:
        report->leftStickY = 0;
        break;
    case Gamepad_DpadLeft:
        report->leftStickX = 0;
        break;
    case Gamepad_DpadRight:
        report->leftStickX = 63;
        break;
    default:
        break;
    }
}

DJHTurntableGamepadButtonMapping::DJHTurntableGamepadButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : GamepadButtonMapping(mapping, std::move(input), id, profile)
{
}
// A/B/X go to the right table's buttons, Y is euphoria
void DJHTurntableGamepadButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
    (void)format;
    WiiTurntableDataFormat3_t *report = (WiiTurntableDataFormat3_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->rightGreen |= m_last_value;
        break;
    case Gamepad_B:
        report->rightRed |= m_last_value;
        break;
    case Gamepad_X:
        report->rightBlue |= m_last_value;
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        report->back |= m_last_value;
        break;
    case Gamepad_Guide:
        report->guide |= m_last_value;
        break;
    case Gamepad_DpadUp:
        report->dpadUp |= m_last_value;
        break;
    case Gamepad_DpadDown:
        report->dpadDown |= m_last_value;
        break;
    case Gamepad_DpadLeft:
        report->dpadLeft |= m_last_value;
        break;
    case Gamepad_DpadRight:
        report->dpadRight |= m_last_value;
        break;
    default:
        break;
    }
}

GuitarHeroGuitarAxisMapping::GuitarHeroGuitarAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, mapping.mapping.mapping.ghAxis == GuitarHeroGuitar_Whammy), m_supports_slider(profile->supports_slider)
{
}

void GuitarHeroGuitarAxisMapping::update_hid(uint8_t *buf)
{
    // santroller hid uses an xinput style report descriptor for compatibility reasons
    return update_xinput(buf);
}
void GuitarHeroGuitarAxisMapping::update_wii(uint8_t format, uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    WiiGuitarDataFormat3_t *report = (WiiGuitarDataFormat3_t *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        report->whammy =  0x10 + (m_calibrated_value >> 12);
        break;
    case GuitarHeroGuitar_Tilt:
        // report->tilt = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}
void GuitarHeroGuitarAxisMapping::update_motion(MotionState &motion)
{
    if (!motion.tilt_as_motion || m_mapping.mapping.mapping.ghAxis != GuitarHeroGuitar_Tilt || !m_input->valid())
    {
        return;
    }
    m_tilt_motion.update(m_calibrated_value, time_us_64());
    m_tilt_motion.apply(motion);
}
void GuitarHeroGuitarAxisMapping::update_switch(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    SwitchInputReport *report = (SwitchInputReport *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        // whammy rests at center and pushes down to the minimum
        report->rightStickX = SWITCH_STICK_CENTER - m_calibrated_value * SWITCH_STICK_TRAVEL / UINT16_MAX;
        break;
    case GuitarHeroGuitar_Tilt:
        // a Switch reads tilt from motion, see update_motion
        break;
    default:
        break;
    }
}

void GuitarHeroGuitarAxisMapping::update_ps2(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    PS2GuitarHeroGuitar_Data_t *report = (PS2GuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        report->whammy = 0x7f - (m_calibrated_value >> 9);
        break;
    case GuitarHeroGuitar_Tilt:
        report->tilt = m_calibrated_value > 60000;
        break;
    default:
        break;
    }
}

void GuitarHeroGuitarAxisMapping::update_ps3(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    // tilt is accelX, which rests at 0x200 and only spans 0x180 (pointed up) to 0x280 (pointed down)
    int tilt = 0x180 + ((65535 - m_calibrated_value) >> 8);
    PS3GuitarHeroGuitar_Data_t *report = (PS3GuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        // whammy rests at 0x80 and goes up to 0xFF
        report->whammy = 0x80 + (m_calibrated_value >> 9);
        break;
    case GuitarHeroGuitar_Tilt:
        report->tilt = tilt;
        break;
    }
}

void GuitarHeroGuitarAxisMapping::update_ps4(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    PS4RockBandGuitar_Data_t *report = (PS4RockBandGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        report->whammy = m_calibrated_value >> 8;
        break;
    case GuitarHeroGuitar_Tilt:
        report->tilt = clamp(abs(int32_t(m_calibrated_value) - 32768) >> 7, 0, UINT8_MAX);
        break;
    default:
        break;
    }
}
void GuitarHeroGuitarAxisMapping::update_ps5(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    PS5RockBandGuitar_Data_t *report = (PS5RockBandGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        report->whammy = m_calibrated_value >> 8;
        break;
    case GuitarHeroGuitar_Tilt:
        report->tilt = clamp(abs(int32_t(m_calibrated_value) - 32768) >> 7, 0, UINT8_MAX);
        break;
    default:
        break;
    }
}

void GuitarHeroGuitarAxisMapping::update_xinput(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    XInputGuitarHeroGuitar_Data_t *report = (XInputGuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        report->whammy = m_calibrated_value - 32768;
        break;
    case GuitarHeroGuitar_Tilt:
        report->tilt = m_calibrated_value - 32768;
        break;
    default:
        break;
    }
}
void GuitarHeroGuitarAxisMapping::update_ogxbox(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    OGXboxGuitarHeroGuitar_Data_t *report = (OGXboxGuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        report->whammy = m_calibrated_value - 32768;
        break;
    case GuitarHeroGuitar_Tilt:
        report->tilt = m_calibrated_value - 32768;
        break;
    default:
        break;
    }
}
void GuitarHeroGuitarAxisMapping::update_xboxone(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    XboxOneRockBandGuitar_Data_t *report = (XboxOneRockBandGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghAxis)
    {
    case GuitarHeroGuitar_Whammy:
        report->whammy = m_calibrated_value >> 8;
        break;
    case GuitarHeroGuitar_Tilt:
        report->tilt = clamp(abs(int32_t(m_calibrated_value) - 32768) >> 7, 0, UINT8_MAX);
        break;
    default:
        break;
    }
}

GuitarHeroDrumsAxisMapping::GuitarHeroDrumsAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, true)
{
}

void GuitarHeroDrumsAxisMapping::update_hid(uint8_t *buf)
{
    // santroller hid uses an xinput style report descriptor for compatibility reasons
    return update_xinput(buf);
}
void GuitarHeroDrumsAxisMapping::update_wii(uint8_t format, uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    // TODO: this one is a bit fun because we can only send one velocity at a time.
    // TODO: deal with stick now that gamepad isnt here
    WiiDrumDataFormat3_t *report = (WiiDrumDataFormat3_t *)buf;
    switch (m_mapping.mapping.mapping.ghDrumAxis)
    {
    case GuitarHeroDrums_RedPad:
        report->b = true;
        break;
    case GuitarHeroDrums_YellowPad:
        report->y = true;
        break;
    case GuitarHeroDrums_BluePad:
        report->x = true;
        break;
    // wiibrew: byte 5 is O R Y G B Bass 1 1
    case GuitarHeroDrums_OrangePad:
        report->leftShoulder = true;
        break;
    case GuitarHeroDrums_GreenPad:
        report->a = true;
        break;
    case GuitarHeroDrums_KickPedal:
        report->rightShoulder = true;
        break;
    // case GuitarHeroDrums_LeftStickX:
    //     report->leftStickX = m_calibrated_value >> 10;
    //     break;
    // case GuitarHeroDrums_LeftStickY:
    //     report->leftStickY = m_calibrated_value >> 10;
    //     break;
    default:
        break;
    }
}
void GuitarHeroDrumsAxisMapping::update_switch(uint8_t *buf)
{
    // not a thing on switch
}

void GuitarHeroDrumsAxisMapping::update_ps2(uint8_t *buf)
{
    // not a thing on ps2
}

void GuitarHeroDrumsAxisMapping::update_ps3(uint8_t *buf)
{
    // Guitar Hero kits report standard 7 bit MIDI velocities here
    if (m_centered)
    {
        return;
    }
    PS3GuitarHeroDrums_Data_t *report = (PS3GuitarHeroDrums_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghDrumAxis)
    {
    case GuitarHeroDrums_RedPad:
        report->redVelocity = m_calibrated_value >> 9;
        report->b = true;
        break;
    case GuitarHeroDrums_YellowPad:
        report->yellowVelocity = m_calibrated_value >> 9;
        report->y = true;
        break;
    case GuitarHeroDrums_BluePad:
        report->blueVelocity = m_calibrated_value >> 9;
        report->x = true;
        break;
    case GuitarHeroDrums_OrangePad:
        report->orangeVelocity = m_calibrated_value >> 9;
        report->rightShoulder = true;
        break;
    case GuitarHeroDrums_GreenPad:
        report->greenVelocity = m_calibrated_value >> 9;
        report->a = true;
        break;
    case GuitarHeroDrums_KickPedal:
        report->kickVelocity = m_calibrated_value >> 9;
        report->leftShoulder = true;
        break;
    }
}

void GuitarHeroDrumsAxisMapping::update_ps4(uint8_t *buf)
{
    // not a thing on ps4
}

void GuitarHeroDrumsAxisMapping::update_ps5(uint8_t *buf)
{
    // not a thing on ps4
}

void GuitarHeroDrumsAxisMapping::update_xinput(uint8_t *buf)
{
    // Guitar Hero kits report standard 7 bit MIDI velocities here
    if (m_centered)
    {
        return;
    }
    XInputGuitarHeroDrums_Data_t *report = (XInputGuitarHeroDrums_Data_t *)buf;

    switch (m_mapping.mapping.mapping.ghDrumAxis)
    {
    case GuitarHeroDrums_RedPad:
        report->redVelocity = m_calibrated_value >> 9;
        report->b = true;
        break;
    case GuitarHeroDrums_YellowPad:
        report->yellowVelocity = m_calibrated_value >> 9;
        report->y = true;
        break;
    case GuitarHeroDrums_BluePad:
        report->blueVelocity = m_calibrated_value >> 9;
        report->x = true;
        break;
    case GuitarHeroDrums_OrangePad:
        report->orangeVelocity = m_calibrated_value >> 9;
        report->rightShoulder = true;
        break;
    case GuitarHeroDrums_GreenPad:
        report->greenVelocity = m_calibrated_value >> 9;
        report->a = true;
        break;
    case GuitarHeroDrums_KickPedal:
        report->kickVelocity = m_calibrated_value >> 9;
        report->leftShoulder = true;
        break;
    }
}
void GuitarHeroDrumsAxisMapping::update_ogxbox(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    OGXboxGuitarHeroDrums_Data_t *report = (OGXboxGuitarHeroDrums_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghDrumAxis)
    {
    case GuitarHeroDrums_RedPad:
        report->redVelocity = m_calibrated_value >> 9;
        report->b = true;
        break;
    case GuitarHeroDrums_YellowPad:
        report->yellowVelocity = m_calibrated_value >> 9;
        report->y = true;
        break;
    case GuitarHeroDrums_BluePad:
        report->blueVelocity = m_calibrated_value >> 9;
        report->x = true;
        break;
    case GuitarHeroDrums_OrangePad:
        report->orangeVelocity = m_calibrated_value >> 9;
        report->rightShoulder = true;
        break;
    case GuitarHeroDrums_GreenPad:
        report->greenVelocity = m_calibrated_value >> 9;
        report->a = true;
        break;
    case GuitarHeroDrums_KickPedal:
        report->kickVelocity = m_calibrated_value >> 9;
        report->leftShoulder = true;
        break;
    }
}
void GuitarHeroDrumsAxisMapping::update_xboxone(uint8_t *buf)
{
}

GuitarHeroArcadeButtonMapping::GuitarHeroArcadeButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void GuitarHeroArcadeButtonMapping::update_hid(uint8_t *buf)
{
    ArcadeGuitarHeroGuitar_Data_t *report = (ArcadeGuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghaButton)
    {
    case GuitarHeroArcade_Green:
        report->a |= m_last_value;
        break;
    case GuitarHeroArcade_Red:
        report->b |= m_last_value;
        break;
    case GuitarHeroArcade_Yellow:
        report->y |= m_last_value;
        break;
    case GuitarHeroArcade_Blue:
        report->x |= m_last_value;
        break;
    case GuitarHeroArcade_Orange:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroArcade_Side:
        // overrides the side the cabinet picked: held is the right side
        if (m_last_value)
        {
            report->side = 2;
        }
        break;
    }
}
void GuitarHeroArcadeButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
}
void GuitarHeroArcadeButtonMapping::update_switch(uint8_t *buf)
{
}

void GuitarHeroArcadeButtonMapping::update_ps2(uint8_t *buf)
{
}

void GuitarHeroArcadeButtonMapping::update_ps3(uint8_t *buf)
{
}

void GuitarHeroArcadeButtonMapping::update_ps4(uint8_t *buf)
{
}

void GuitarHeroArcadeButtonMapping::update_ps5(uint8_t *buf)
{
}

void GuitarHeroArcadeButtonMapping::update_xinput(uint8_t *buf)
{
}
void GuitarHeroArcadeButtonMapping::update_ogxbox(uint8_t *buf)
{
}
void GuitarHeroArcadeButtonMapping::update_xboxone(uint8_t *buf)
{
}

GuitarHeroArcadeAxisMapping::GuitarHeroArcadeAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, true)
{
}

void GuitarHeroArcadeAxisMapping::update_hid(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    ArcadeGuitarHeroGuitar_Data_t *report = (ArcadeGuitarHeroGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghaAxis)
    {
    case GuitarHeroArcade_Tilt:
        // a signed byte from -127 to 127, like the real guitar's accelerometer
        report->tilt = std::max(-127, (int)(m_calibrated_value >> 8) - 128);
        break;
    }
}
void GuitarHeroArcadeAxisMapping::update_wii(uint8_t format, uint8_t *buf)
{
}
void GuitarHeroArcadeAxisMapping::update_switch(uint8_t *buf)
{
}

void GuitarHeroArcadeAxisMapping::update_ps2(uint8_t *buf)
{
}

void GuitarHeroArcadeAxisMapping::update_ps3(uint8_t *buf)
{
}

void GuitarHeroArcadeAxisMapping::update_ps4(uint8_t *buf)
{
}

void GuitarHeroArcadeAxisMapping::update_ps5(uint8_t *buf)
{
}

void GuitarHeroArcadeAxisMapping::update_xinput(uint8_t *buf)
{
}
void GuitarHeroArcadeAxisMapping::update_ogxbox(uint8_t *buf)
{
}
void GuitarHeroArcadeAxisMapping::update_xboxone(uint8_t *buf)
{
}

LiveGuitarButtonMapping::LiveGuitarButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void LiveGuitarButtonMapping::update_hid(uint8_t *buf)
{
    // santroller hid uses an xinput style report descriptor for compatibility reasons
    return update_xinput(buf);
}
void LiveGuitarButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
    // not a thing
}
void LiveGuitarButtonMapping::update_switch(uint8_t *buf)
{
    // not a thing
}

void LiveGuitarButtonMapping::update_ps2(uint8_t *buf)
{
    // not a thing
}

void LiveGuitarButtonMapping::update_ps3(uint8_t *buf)
{
    PS3GHLGuitar_Data_t *report = (PS3GHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlButton)
    {
    case GuitarHeroLiveGuitar_White1:
        report->x |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White2:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White3:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black1:
        report->a |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black2:
        report->b |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black3:
        report->y |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_GHTV:
        report->leftThumbClick |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_StrumUp:
        report->dpadUp |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = 0;
        }
        break;
    case GuitarHeroLiveGuitar_StrumDown:
        report->dpadDown |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = 0xFF;
        }
        break;
    default:
        break;
    }
}

void LiveGuitarButtonMapping::update_ps4(uint8_t *buf)
{
    PS4GHLGuitar_Data_t *report = (PS4GHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlButton)
    {
    case GuitarHeroLiveGuitar_White1:
        report->x |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White2:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White3:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black1:
        report->a |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black2:
        report->b |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black3:
        report->y |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_GHTV:
        report->leftThumbClick |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_StrumUp:
        report->dpadUp |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = 0;
        }
        break;
    case GuitarHeroLiveGuitar_StrumDown:
        report->dpadDown |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = 0xFF;
        }
        break;
    default:
        break;
    }
}

void LiveGuitarButtonMapping::update_ps5(uint8_t *buf)
{
    PS5GHLGuitar_Data_t *report = (PS5GHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlButton)
    {
    case GuitarHeroLiveGuitar_White1:
        report->x |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White2:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White3:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black1:
        report->a |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black2:
        report->b |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black3:
        report->y |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_GHTV:
        report->p1 |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_StrumUp:
        report->dpadUp |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = 0;
        }
        break;
    case GuitarHeroLiveGuitar_StrumDown:
        report->dpadDown |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = 0xFF;
        }
        break;
    default:
        break;
    }
}

void LiveGuitarButtonMapping::update_xinput(uint8_t *buf)
{
    XInputGHLGuitar_Data_t *report = (XInputGHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlButton)
    {
    case GuitarHeroLiveGuitar_White1:
        report->x |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White2:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White3:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black1:
        report->a |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black2:
        report->b |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black3:
        report->y |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_GHTV:
        report->leftThumbClick |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_StrumUp:
        report->dpadUp |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = INT16_MAX;
        }
        break;
    case GuitarHeroLiveGuitar_StrumDown:
        report->dpadDown |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = INT16_MIN;
        }
        break;
    default:
        break;
    }
}
void LiveGuitarButtonMapping::update_ogxbox(uint8_t *buf)
{
    OGXboxGHLGuitar_Data_t *report = (OGXboxGHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlButton)
    {
    case GuitarHeroLiveGuitar_White1:
        report->x |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White2:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White3:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black1:
        report->a |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black2:
        report->b |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black3:
        report->y |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_StrumUp:
        report->dpadUp |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = INT16_MAX;
        }
        break;
    case GuitarHeroLiveGuitar_StrumDown:
        report->dpadDown |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = INT16_MIN;
        }
        break;
    default:
        break;
    }
}
void LiveGuitarButtonMapping::update_xboxone(uint8_t *buf)
{
    XboxOneGHLGuitar_Data_t *ghl = (XboxOneGHLGuitar_Data_t *)buf;
    PS3GHLGuitar_Data_t *report = &ghl->report;
    switch (m_mapping.mapping.mapping.ghlButton)
    {
    case GuitarHeroLiveGuitar_White1:
        report->x |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White2:
        report->leftShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_White3:
        report->rightShoulder |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black1:
        report->a |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black2:
        report->b |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_Black3:
        report->y |= m_last_value;
        break;
    case GuitarHeroLiveGuitar_StrumUp:
        report->dpadUp |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = 0;
        }
        break;
    case GuitarHeroLiveGuitar_StrumDown:
        report->dpadDown |= m_last_value;
        if (m_last_value)
        {
            report->strumBar = 0xFF;
        }
        break;
    default:
        break;
    }
}

LiveGuitarAxisMapping::LiveGuitarAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, mapping.mapping.mapping.ghlAxis == GuitarHeroLiveGuitar_Whammy)
{
}

void LiveGuitarAxisMapping::update_hid(uint8_t *buf)
{
    // santroller hid uses an xinput style report descriptor for compatibility reasons
    return update_xinput(buf);
}
void LiveGuitarAxisMapping::update_wii(uint8_t format, uint8_t *buf)
{
    // not a thing
}
void LiveGuitarAxisMapping::update_switch(uint8_t *buf)
{
    // not a thing
}

void LiveGuitarAxisMapping::update_ps2(uint8_t *buf)
{
    // not a thing
}

void LiveGuitarAxisMapping::update_ps3(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    PS3GHLGuitar_Data_t *report = (PS3GHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlAxis)
    {
    case GuitarHeroLiveGuitar_Whammy:
        // whammy rests at 0x80 and goes up to 0xFF
        report->whammy = 0x80 + (m_calibrated_value >> 9);
        break;
    case GuitarHeroLiveGuitar_Tilt:
        report->tilt = m_calibrated_value >> 8;
        break;
    }
}

void LiveGuitarAxisMapping::update_ps4(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    PS4GHLGuitar_Data_t *report = (PS4GHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlAxis)
    {
    case GuitarHeroLiveGuitar_Whammy:
        // whammy rests at 0x80 and goes up to 0xFF, as on PS3
        report->whammy = 0x80 + (m_calibrated_value >> 9);
        break;
    case GuitarHeroLiveGuitar_Tilt:
        report->tilt = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}

void LiveGuitarAxisMapping::update_ps5(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    PS5GHLGuitar_Data_t *report = (PS5GHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlAxis)
    {
    case GuitarHeroLiveGuitar_Whammy:
        // whammy rests at 0x80 and goes up to 0xFF, as on PS3
        report->whammy = 0x80 + (m_calibrated_value >> 9);
        break;
    case GuitarHeroLiveGuitar_Tilt:
        report->tilt = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}

void LiveGuitarAxisMapping::update_xinput(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    XInputGHLGuitar_Data_t *report = (XInputGHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlAxis)
    {
    case GuitarHeroLiveGuitar_Whammy:
        // A real Xbox 360 GHL guitar's whammy rests at 0 and goes up to INT16_MAX
        report->whammy = m_calibrated_value >> 1;
        break;
    case GuitarHeroLiveGuitar_Tilt:
        report->tilt = m_calibrated_value - 32768;
        break;
    }
}
void LiveGuitarAxisMapping::update_ogxbox(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    OGXboxGHLGuitar_Data_t *report = (OGXboxGHLGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.ghlAxis)
    {
    case GuitarHeroLiveGuitar_Whammy:
        report->whammy = m_calibrated_value - 32768;
        break;
    case GuitarHeroLiveGuitar_Tilt:
        report->tilt = m_calibrated_value - 32768;
        break;
    }
}
void LiveGuitarAxisMapping::update_xboxone(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    XboxOneGHLGuitar_Data_t *ghl = (XboxOneGHLGuitar_Data_t *)buf;
    PS3GHLGuitar_Data_t *report = &ghl->report;
    switch (m_mapping.mapping.mapping.ghlAxis)
    {
    case GuitarHeroLiveGuitar_Whammy:
        report->whammy = m_calibrated_value >> 8;
        break;
    case GuitarHeroLiveGuitar_Tilt:
        report->tilt = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}

DJHTurntableButtonMapping::DJHTurntableButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void DJHTurntableButtonMapping::update_hid(uint8_t *buf)
{
    // santroller hid uses an xinput style report descriptor for compatibility reasons
    return update_xinput(buf);
}
void DJHTurntableButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
    // TODO: we have to deal with data formats probably
    WiiTurntableDataFormat3_t *report = (WiiTurntableDataFormat3_t *)buf;
    switch (m_mapping.mapping.mapping.djhButton)
    {
    case DJHTurntable_LeftGreen:
        report->leftGreen |= m_last_value;
        break;
    case DJHTurntable_LeftRed:
        report->leftRed |= m_last_value;
        break;
    case DJHTurntable_LeftBlue:
        report->leftBlue |= m_last_value;
        break;
    case DJHTurntable_RightGreen:
        report->rightGreen |= m_last_value;
        break;
    case DJHTurntable_RightRed:
        report->rightRed |= m_last_value;
        break;
    case DJHTurntable_RightBlue:
        report->rightBlue |= m_last_value;
        break;
    }
}
void DJHTurntableButtonMapping::update_switch(uint8_t *buf)
{
    // no switch turntable
}

void DJHTurntableButtonMapping::update_ps2(uint8_t *buf)
{
    // no ps2 turntable
}

void DJHTurntableButtonMapping::update_ps3(uint8_t *buf)
{
    PS3DJHTurntable_Data_t *report = (PS3DJHTurntable_Data_t *)buf;
    switch (m_mapping.mapping.mapping.djhButton)
    {
    case DJHTurntable_LeftGreen:
        report->a |= m_last_value;
        report->leftGreen |= m_last_value;
        break;
    case DJHTurntable_LeftRed:
        report->b |= m_last_value;
        report->leftRed |= m_last_value;
        break;
    case DJHTurntable_LeftBlue:
        report->x |= m_last_value;
        report->leftBlue |= m_last_value;
        break;
    case DJHTurntable_RightGreen:
        report->a |= m_last_value;
        report->rightGreen |= m_last_value;
        break;
    case DJHTurntable_RightRed:
        report->b |= m_last_value;
        report->rightRed |= m_last_value;
        break;
    case DJHTurntable_RightBlue:
        report->x |= m_last_value;
        report->rightBlue |= m_last_value;
        break;
    default:
        break;
    }
}

void DJHTurntableButtonMapping::update_ps4(uint8_t *buf)
{
    // no ps4 turntable
}

void DJHTurntableButtonMapping::update_ps5(uint8_t *buf)
{
    // no ps5 turntable
}

void DJHTurntableButtonMapping::update_xinput(uint8_t *buf)
{
    XInputDJHTurntable_Data_t *report = (XInputDJHTurntable_Data_t *)buf;
    switch (m_mapping.mapping.mapping.djhButton)
    {
    case DJHTurntable_LeftGreen:
        report->a |= m_last_value;
        report->leftGreen |= m_last_value;
        break;
    case DJHTurntable_LeftRed:
        report->b |= m_last_value;
        report->leftRed |= m_last_value;
        break;
    case DJHTurntable_LeftBlue:
        report->x |= m_last_value;
        report->leftBlue |= m_last_value;
        break;
    case DJHTurntable_RightGreen:
        report->a |= m_last_value;
        report->rightGreen |= m_last_value;
        break;
    case DJHTurntable_RightRed:
        report->b |= m_last_value;
        report->rightRed |= m_last_value;
        break;
    case DJHTurntable_RightBlue:
        report->x |= m_last_value;
        report->rightBlue |= m_last_value;
        break;
    default:
        break;
    }
}
void DJHTurntableButtonMapping::update_ogxbox(uint8_t *buf)
{
    OGXboxDJHTurntable_Data_t *report = (OGXboxDJHTurntable_Data_t *)buf;
    switch (m_mapping.mapping.mapping.djhButton)
    {
    case DJHTurntable_LeftGreen:
        report->a |= m_last_value;
        report->leftGreen |= m_last_value;
        break;
    case DJHTurntable_LeftRed:
        report->b |= m_last_value;
        report->leftRed |= m_last_value;
        break;
    case DJHTurntable_LeftBlue:
        report->x |= m_last_value;
        report->leftBlue |= m_last_value;
        break;
    case DJHTurntable_RightGreen:
        report->a |= m_last_value;
        report->rightGreen |= m_last_value;
        break;
    case DJHTurntable_RightRed:
        report->b |= m_last_value;
        report->rightRed |= m_last_value;
        break;
    case DJHTurntable_RightBlue:
        report->x |= m_last_value;
        report->rightBlue |= m_last_value;
        break;
    default:
        break;
    }
}
void DJHTurntableButtonMapping::update_xboxone(uint8_t *buf)
{
    // not a thing
}

DJHTurntableAxisMapping::DJHTurntableAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, false)
{
}

void DJHTurntableAxisMapping::update_hid(uint8_t *buf)
{
    // santroller hid uses an xinput style report layout, but its descriptor reports full
    // range axes, so unlike real xinput the table velocities aren't scaled down
    if (m_centered)
    {
        return;
    }
    XInputDJHTurntable_Data_t *report = (XInputDJHTurntable_Data_t *)buf;
    switch (m_mapping.mapping.mapping.djhAxis)
    {
    case DJHTurntable_LeftVelocity:
        report->leftTableVelocity = m_calibrated_value - 32768;
        break;
    case DJHTurntable_RightVelocity:
        report->rightTableVelocity = m_calibrated_value - 32768;
        break;
    case DJHTurntable_EffectsKnob:
        report->effectsKnob = m_calibrated_value - 32768;
        break;
    case DJHTurntable_Crossfader:
        report->crossfader = m_calibrated_value - 32768;
        break;
    default:
        break;
    }
}
void DJHTurntableAxisMapping::update_wii(uint8_t format, uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    WiiTurntableIntermediateFormat3_t intermediate;
    WiiTurntableDataFormat3_t *report = (WiiTurntableDataFormat3_t *)buf;
    switch (m_mapping.mapping.mapping.djhAxis)
    {
    // velocities are signed 6 bit, centred on 0 rather than the axis centre
    case DJHTurntable_LeftVelocity:
        intermediate.leftTableVelocity = (int32_t)(m_calibrated_value >> 10) - 32;
        report->leftTableVelocity40 = intermediate.leftTableVelocity40;
        report->leftTableVelocity5 = intermediate.leftTableVelocity5;
        break;
    case DJHTurntable_RightVelocity:
        intermediate.rightTableVelocity = (int32_t)(m_calibrated_value >> 10) - 32;
        report->rightTableVelocity0 = intermediate.rightTableVelocity0;
        report->rightTableVelocity21 = intermediate.rightTableVelocity21;
        report->rightTableVelocity43 = intermediate.rightTableVelocity43;
        report->rightTableVelocity5 = intermediate.rightTableVelocity5;
        break;
    case DJHTurntable_EffectsKnob:
        intermediate.effectsKnob = m_calibrated_value >> 11;
        report->effectsKnob20 = intermediate.effectsKnob20;
        report->effectsKnob43 = intermediate.effectsKnob43;
        break;
    case DJHTurntable_Crossfader:
        report->crossfader = m_calibrated_value >> 12;
        break;
    default:
        break;
    }
}
void DJHTurntableAxisMapping::update_switch(uint8_t *buf)
{
    // no switch turntable
}

void DJHTurntableAxisMapping::update_ps2(uint8_t *buf)
{
    // no ps2 turntable
}

void DJHTurntableAxisMapping::update_ps3(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    PS3DJHTurntable_Data_t *report = (PS3DJHTurntable_Data_t *)buf;
    switch (m_mapping.mapping.mapping.djhAxis)
    {
    case DJHTurntable_LeftVelocity:
        report->leftTableVelocity = m_calibrated_value >> 8;
        break;
    case DJHTurntable_RightVelocity:
        report->rightTableVelocity = m_calibrated_value >> 8;
        break;
    case DJHTurntable_EffectsKnob:
        report->effectsKnob = m_calibrated_value >> 6;
        break;
    case DJHTurntable_Crossfader:
        report->crossfader = m_calibrated_value >> 6;
        break;
    }
}

void DJHTurntableAxisMapping::update_ps4(uint8_t *buf)
{
    // no ps4 turntable
}

void DJHTurntableAxisMapping::update_ps5(uint8_t *buf)
{
    // no ps5 turntable
}

void DJHTurntableAxisMapping::update_xinput(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    XInputDJHTurntable_Data_t *report = (XInputDJHTurntable_Data_t *)buf;
    // Real 360 turntables only use -64 to +64 for the tables, presumably so scratching
    // doesn't register as stick movement in the 360 menus. XInput on a PC deadzones that
    // out by default, so optionally use the full range there.
    int32_t velocity_scale = m_profile->full_range_turntable_on_pc &&
                                     ConfigManager::instance().get_current_mode() != ModeXbox360
                                 ? 1
                                 : XINPUT_TURNTABLE_VELOCITY_SCALE;
    switch (m_mapping.mapping.mapping.djhAxis)
    {
    case DJHTurntable_LeftVelocity:
        report->leftTableVelocity = ((int32_t)m_calibrated_value - 32768) / velocity_scale;
        break;
    case DJHTurntable_RightVelocity:
        report->rightTableVelocity = ((int32_t)m_calibrated_value - 32768) / velocity_scale;
        break;
    case DJHTurntable_EffectsKnob:
        report->effectsKnob = m_calibrated_value - 32768;
        break;
    case DJHTurntable_Crossfader:
        report->crossfader = m_calibrated_value - 32768;
        break;
    default:
        break;
    }
}
void DJHTurntableAxisMapping::update_ogxbox(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    OGXboxDJHTurntable_Data_t *report = (OGXboxDJHTurntable_Data_t *)buf;
    switch (m_mapping.mapping.mapping.djhAxis)
    {
    case DJHTurntable_LeftVelocity:
        report->leftTableVelocity = m_calibrated_value - 32768;
        break;
    case DJHTurntable_RightVelocity:
        report->rightTableVelocity = m_calibrated_value - 32768;
        break;
    case DJHTurntable_EffectsKnob:
        report->effectsKnob = m_calibrated_value - 32768;
        break;
    case DJHTurntable_Crossfader:
        report->crossfader = m_calibrated_value - 32768;
        break;
    default:
        break;
    }
}
void DJHTurntableAxisMapping::update_xboxone(uint8_t *buf)
{
    // not a thing
}
