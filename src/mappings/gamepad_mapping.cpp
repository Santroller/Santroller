#include "mappings/mapping.hpp"
#include <algorithm>
#include "instance.hpp"
#include "tusb.h"
#include "emulation/usb/usb_descriptors.h"
#include "events.pb.h"
#include "main.hpp"
#include <pb_encode.h>
#include <utils.h>
#include <stdint.h>
#include <config/config.hpp>
#include "protocols/switch_arcade.hpp"
#include "protocols/santroller_v2.hpp"
#include "protocols/face_buttons.hpp"

GamepadAxisMapping::GamepadAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, mapping.mapping.mapping.gamepadAxis == Gamepad_LeftTrigger || mapping.mapping.mapping.gamepadAxis == Gamepad_RightTrigger)
{
}

GamepadAxisMapping::GamepadAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile, bool trigger) : AxisMapping(mapping, std::move(input), id, profile, trigger)
{
}

static int16_t invert_signed_axis(int16_t value)
{
    return static_cast<int16_t>(~static_cast<uint16_t>(value));
}

// Which sticks (bit 0 left, bit 1 right) an output's report for this subtype keeps something
// else in. From the report layouts: the 360 / OG Xbox / HID instrument reports fill both stick
// areas (drum velocities, whammy and tilt, frets, turntable velocities...), GIP instruments aren't
// gamepad shaped at all, PS3 instruments mostly use the right stick bytes (whammy, the GH slider,
// the GH kit's MIDI byte), GHL keeps its strum bar and whammy in the sticks everywhere, and PS2
// guitars keep the slider, whammy and their dpad there. A PowerGig guitar has a real joystick, which
// is the right stick on PS3.
static uint8_t conflicting_sticks(GamepadAxisMapping::StickOutput output, SubType subtype)
{
    using StickOutput = GamepadAxisMapping::StickOutput;
    constexpr uint8_t LEFT = 1;
    constexpr uint8_t RIGHT = 2;
    switch (output)
    {
    case StickOutput::XInput:
    case StickOutput::XboxOne:
        switch (subtype)
        {
        case GuitarHeroGuitar:
        case RockBandGuitar:
        case GuitarFreaks:
        case RockRevolutionGuitar:
        case PowerGigGuitar:
        case LiveGuitar:
        case GuitarHeroDrums:
        case RockBandDrums:
        case PowerGigDrum:
        case DjHeroTurntable:
        case ProKeys:
        case ProGuitarMustang:
        case ProGuitarSquier:
            return LEFT | RIGHT;
        default:
            return 0;
        }
    case StickOutput::PS3:
        switch (subtype)
        {
        case LiveGuitar:
            return LEFT | RIGHT;
        case GuitarHeroGuitar:
        case RockBandGuitar:
        case GuitarHeroDrums:
        case DjHeroTurntable:
        case ProKeys:
        case ProGuitarMustang:
        case ProGuitarSquier:
            return RIGHT;
        default:
            return 0;
        }
    case StickOutput::PS4:
    case StickOutput::PS5:
        return subtype == LiveGuitar ? LEFT | RIGHT : 0;
    case StickOutput::PS2:
        return (subtype == GuitarHeroGuitar || subtype == RockBandGuitar) ? LEFT | RIGHT : 0;
    }
    return 0;
}

// dpad bits, in the order dpad_bindings uses
static constexpr uint8_t STICK_DPAD_UP = 1;
static constexpr uint8_t STICK_DPAD_DOWN = 2;
static constexpr uint8_t STICK_DPAD_LEFT = 4;
static constexpr uint8_t STICK_DPAD_RIGHT = 8;

template <typename Report>
static void press_stick_dpad(Report *report, uint8_t dpad)
{
    report->dpadUp |= (dpad & STICK_DPAD_UP) != 0;
    report->dpadDown |= (dpad & STICK_DPAD_DOWN) != 0;
    report->dpadLeft |= (dpad & STICK_DPAD_LEFT) != 0;
    report->dpadRight |= (dpad & STICK_DPAD_RIGHT) != 0;
}

bool GamepadAxisMapping::stick_to_dpad(StickOutput output, uint8_t *buf) const
{
    uint8_t side;
    bool vertical;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        side = 1;
        vertical = false;
        break;
    case Gamepad_LeftStickY:
        side = 1;
        vertical = true;
        break;
    case Gamepad_RightStickX:
        side = 2;
        vertical = false;
        break;
    case Gamepad_RightStickY:
        side = 2;
        vertical = true;
        break;
    default:
        return false;
    }
    if (!m_profile || !(conflicting_sticks(output, m_profile->subtype) & side))
    {
        return false;
    }
    if (m_centered)
    {
        return true;
    }
    // Half way out, so stick noise around the centre doesn't press anything
    constexpr int32_t threshold = 16384;
    const int32_t value = static_cast<int32_t>(m_calibrated_value) - 32768;
    uint8_t dpad = 0;
    if (value >= threshold)
    {
        dpad = vertical ? STICK_DPAD_UP : STICK_DPAD_RIGHT;
    }
    else if (value <= -threshold)
    {
        dpad = vertical ? STICK_DPAD_DOWN : STICK_DPAD_LEFT;
    }
    if (!dpad)
    {
        return true;
    }
    switch (output)
    {
    case StickOutput::XInput:
        // the OG Xbox and HID reports keep the dpad in the same bits as the 360's
        press_stick_dpad((XInputGamepad_Data_t *)buf, dpad);
        break;
    case StickOutput::XboxOne:
        press_stick_dpad((XboxOneGamepad_Data_t *)buf, dpad);
        break;
    case StickOutput::PS3:
        press_stick_dpad((PS3ThirdPartyGamepad_Data_t *)buf, dpad);
        break;
    case StickOutput::PS4:
        press_stick_dpad((PS4Gamepad_Data_t *)buf, dpad);
        break;
    case StickOutput::PS5:
        press_stick_dpad((PS5Gamepad_Data_t *)buf, dpad);
        break;
    case StickOutput::PS2:
    {
        // the same bits GuitarHeroGuitarGamepadButtonMapping presses
        PS2GuitarHeroGuitar_Data_t *report = (PS2GuitarHeroGuitar_Data_t *)buf;
        report->psDpadUp |= (dpad & STICK_DPAD_UP) != 0;
        report->dpadUp |= (dpad & STICK_DPAD_UP) != 0;
        report->psDpadDown |= (dpad & STICK_DPAD_DOWN) != 0;
        report->dpadDown |= (dpad & STICK_DPAD_DOWN) != 0;
        report->psDpadLeft |= (dpad & STICK_DPAD_LEFT) != 0;
        report->psDpadRight |= (dpad & STICK_DPAD_RIGHT) != 0;
        break;
    }
    }
    return true;
}

void GamepadAxisMapping::update_hid(uint8_t *buf)
{
    if (stick_to_dpad(StickOutput::XInput, buf))
    {
        return;
    }
    if (m_centered)
    {
        return;
    }
    // santroller hid uses an xinput style report descriptor for compatibility reasons
    update_xinput(buf);
    if (m_profile && m_profile->hid_uses_xinput_y_axis())
    {
        return;
    }
    PCGamepadDpad_Data_t *data = (PCGamepadDpad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickY:
        data->leftStickY = invert_signed_axis(data->leftStickY);
        break;
    case Gamepad_RightStickY:
        data->rightStickY = invert_signed_axis(data->rightStickY);
        break;
    default:
        break;
    }
}
void GamepadAxisMapping::update_wii(uint8_t format, uint8_t *buf)
{
    if (m_mapping.mapping.mapping.gamepadAxis == Gamepad_LeftTrigger ||
        m_mapping.mapping.mapping.gamepadAxis == Gamepad_RightTrigger)
    {
        const bool pressed = m_input->tick_digital() || !m_centered;
        if (format == 1)
        {
            WiiClassicDataFormat1_t *report = (WiiClassicDataFormat1_t *)buf;
            if (m_mapping.mapping.mapping.gamepadAxis == Gamepad_LeftTrigger)
                report->l2 |= pressed;
            else
                report->r2 |= pressed;
        }
        else if (format == 2)
        {
            WiiClassicDataFormat2_t *report = (WiiClassicDataFormat2_t *)buf;
            if (m_mapping.mapping.mapping.gamepadAxis == Gamepad_LeftTrigger)
                report->l2 |= pressed;
            else
                report->r2 |= pressed;
        }
        else if (format == 3)
        {
            WiiClassicDataFormat3_t *report = (WiiClassicDataFormat3_t *)buf;
            if (m_mapping.mapping.mapping.gamepadAxis == Gamepad_LeftTrigger)
                report->l2 |= pressed;
            else
                report->r2 |= pressed;
        }
    }
    if (m_centered)
    {
        return;
    }
    if (format == 1)
    {
        WiiIntermediateClassicDataFormat_t test;
        WiiClassicDataFormat1_t *report = (WiiClassicDataFormat1_t *)buf;
        switch (m_mapping.mapping.mapping.gamepadAxis)
        {
        case Gamepad_LeftStickX:
            report->leftStickX = m_calibrated_value >> 10;
            break;
        case Gamepad_LeftStickY:
            report->leftStickY = m_calibrated_value >> 10;
            break;
        case Gamepad_RightStickX:
            test.rightStickX = m_calibrated_value >> 11;
            report->rightStickX0 = test.rightStickX0;
            report->rightStickX21 = test.rightStickX21;
            report->rightStickX43 = test.rightStickX43;
            break;
        case Gamepad_RightStickY:
            report->rightStickY = m_calibrated_value >> 11;
            break;
        case Gamepad_LeftTrigger:
            test.leftTrigger = m_calibrated_value >> 11;
            report->leftTrigger20 = test.leftTrigger20;
            report->leftTrigger43 = test.leftTrigger43;
            break;
        case Gamepad_RightTrigger:
            report->rightTrigger = m_calibrated_value >> 11;
            break;
        default:
            break;
        }
    }
    if (format == 2)
    {
        WiiIntermediateClassicDataFormat2_t test;
        WiiClassicDataFormat2_t *report = (WiiClassicDataFormat2_t *)buf;
        switch (m_mapping.mapping.mapping.gamepadAxis)
        {
        case Gamepad_LeftStickX:
            test.leftStickX = m_calibrated_value >> 6;
            report->leftStickX10 = test.leftStickX10;
            report->leftStickX92 = test.leftStickX92;
            break;
        case Gamepad_LeftStickY:
            test.leftStickY = m_calibrated_value >> 6;
            report->leftStickY10 = test.leftStickY10;
            report->leftStickY92 = test.leftStickY92;
            break;
        case Gamepad_RightStickX:
            test.rightStickX = m_calibrated_value >> 6;
            report->rightStickX10 = test.rightStickX10;
            report->rightStickX92 = test.rightStickX92;
            break;
        case Gamepad_RightStickY:
            test.rightStickY = m_calibrated_value >> 6;
            report->rightStickY10 = test.rightStickY10;
            report->rightStickY92 = test.rightStickY92;
            break;
        case Gamepad_LeftTrigger:
            report->leftTrigger = m_calibrated_value >> 8;
            break;
        case Gamepad_RightTrigger:
            report->rightTrigger = m_calibrated_value >> 8;
            break;
        default:
            break;
        }
    }
    if (format == 3)
    {
        WiiClassicDataFormat3_t *report = (WiiClassicDataFormat3_t *)buf;
        switch (m_mapping.mapping.mapping.gamepadAxis)
        {
        case Gamepad_LeftStickX:
            report->leftStickX = m_calibrated_value >> 8;
            break;
        case Gamepad_LeftStickY:
            report->leftStickY = m_calibrated_value >> 8;
            break;
        case Gamepad_RightStickX:
            report->rightStickX = m_calibrated_value >> 8;
            break;
        case Gamepad_RightStickY:
            report->rightStickY = m_calibrated_value >> 8;
            break;
        case Gamepad_LeftTrigger:
            report->leftTrigger = m_calibrated_value >> 8;
            break;
        case Gamepad_RightTrigger:
            report->rightTrigger = m_calibrated_value >> 8;
            break;
        default:
            break;
        }
    }
}
void GamepadAxisMapping::update_switch(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    SwitchInputReport *report = (SwitchInputReport *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = switch_stick(m_calibrated_value);
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = switch_stick(m_calibrated_value);
        break;
    case Gamepad_RightStickX:
        report->rightStickX = switch_stick(m_calibrated_value);
        break;
    case Gamepad_RightStickY:
        report->rightStickY = switch_stick(m_calibrated_value);
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value > 60000;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value > 60000;
        break;
    default:
        break;
    }
}

void GamepadAxisMapping::update_ps2(uint8_t *buf)
{
    if (stick_to_dpad(StickOutput::PS2, buf))
    {
        return;
    }
    PS2Gamepad_Data_t *report = (PS2Gamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftTrigger:
        report->l2 |= m_input->tick_digital() || !m_centered;
        break;
    case Gamepad_RightTrigger:
        report->r2 |= m_input->tick_digital() || !m_centered;
        break;
    default:
        break;
    }
    if (m_centered)
    {
        return;
    }
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_RightStickX:
        report->rightStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_RightStickY:
        report->rightStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value >> 8;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}

void GamepadAxisMapping::update_gamecube(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    GameCubeGamepad_Data_t *report = (GameCubeGamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = m_calibrated_value >> 8;
        break;
    case Gamepad_RightStickX:
        report->cStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_RightStickY:
        report->cStickY = m_calibrated_value >> 8;
        break;
    // The triggers are analog, with a digital click at the end of their travel
    case Gamepad_LeftTrigger:
        report->leftTrigger = std::max<uint8_t>(report->leftTrigger, m_calibrated_value >> 8);
        report->l |= m_calibrated_value > 60000;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = std::max<uint8_t>(report->rightTrigger, m_calibrated_value >> 8);
        report->r |= m_calibrated_value > 60000;
        break;
    default:
        break;
    }
}

static int8_t n64_stick(uint32_t value)
{
    // symmetric, so both directions reach exactly +-N64_STICK_RANGE
    return ((int32_t)value - 32768) * N64_STICK_RANGE / 32767;
}

void GamepadAxisMapping::update_n64(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    N64Gamepad_Data_t *report = (N64Gamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->stickX = n64_stick(m_calibrated_value);
        break;
    case Gamepad_LeftStickY:
        report->stickY = n64_stick(m_calibrated_value);
        break;
    // The C buttons sit where the right stick would be
    case Gamepad_RightStickX:
        report->cRight |= m_calibrated_value > 0xC000;
        report->cLeft |= m_calibrated_value < 0x4000;
        break;
    case Gamepad_RightStickY:
        report->cUp |= m_calibrated_value > 0xC000;
        report->cDown |= m_calibrated_value < 0x4000;
        break;
    // Z is the N64's only trigger
    case Gamepad_LeftTrigger:
    case Gamepad_RightTrigger:
        report->z |= m_calibrated_value > 60000;
        break;
    default:
        break;
    }
}

void GamepadAxisMapping::update_ps3(uint8_t *buf)
{
    if (stick_to_dpad(StickOutput::PS3, buf))
    {
        return;
    }
    PS3Dpad_Data_t *report = (PS3Dpad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftTrigger:
        report->l2 |= m_input->tick_digital() || !m_centered;
        break;
    case Gamepad_RightTrigger:
        report->r2 |= m_input->tick_digital() || !m_centered;
        break;
    default:
        break;
    }
    if (m_centered)
    {
        return;
    }
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_RightStickX:
        report->rightStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_RightStickY:
        report->rightStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value >> 8;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}

void GamepadAxisMapping::update_ps4(uint8_t *buf)
{
    if (stick_to_dpad(StickOutput::PS4, buf))
    {
        return;
    }
    if (m_centered)
    {
        return;
    }
    PS4Gamepad_Data_t *report = (PS4Gamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_RightStickX:
        report->rightStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_RightStickY:
        report->rightStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value >> 8;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}

void GamepadAxisMapping::update_ps5(uint8_t *buf)
{
    if (stick_to_dpad(StickOutput::PS5, buf))
    {
        return;
    }
    if (m_centered)
    {
        return;
    }
    PS5Gamepad_Data_t *report = (PS5Gamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_RightStickX:
        report->rightStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_RightStickY:
        report->rightStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value >> 8;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}

void GamepadAxisMapping::update_xinput(uint8_t *buf)
{
    if (stick_to_dpad(StickOutput::XInput, buf))
    {
        return;
    }
    if (m_centered)
    {
        return;
    }
    XInputGamepad_Data_t *report = (XInputGamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_RightStickX:
        report->rightStickX = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_RightStickY:
        report->rightStickY = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value >> 8;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}
void GamepadAxisMapping::update_ogxbox(uint8_t *buf)
{
    if (stick_to_dpad(StickOutput::XInput, buf))
    {
        return;
    }
    if (m_centered)
    {
        return;
    }
    OGXboxGamepad_Data_t *report = (OGXboxGamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_RightStickX:
        report->rightStickX = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_RightStickY:
        report->rightStickY = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value >> 8;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
}
void GamepadAxisMapping::update_xboxone(uint8_t *buf)
{
    if (stick_to_dpad(StickOutput::XboxOne, buf))
    {
        return;
    }
    if (m_centered)
    {
        return;
    }
    XboxOneGamepad_Data_t *report = (XboxOneGamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_RightStickX:
        report->rightStickX = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_RightStickY:
        report->rightStickY = static_cast<int32_t>(m_calibrated_value) - 32768;
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value >> 6;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value >> 6;
        break;
    default:
        break;
    }
}
void GamepadAxisMapping::update_motion(MotionState &motion)
{
    if (!m_input->valid())
    {
        return;
    }
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_AccelX:
        motion.write(MotionAccelX, motion_from_axis(m_calibrated_value));
        break;
    case Gamepad_AccelY:
        motion.write(MotionAccelY, motion_from_axis(m_calibrated_value));
        break;
    case Gamepad_AccelZ:
        motion.write(MotionAccelZ, motion_from_axis(m_calibrated_value));
        break;
    case Gamepad_GyroX:
        motion.write(MotionGyroX, motion_from_axis(m_calibrated_value));
        break;
    case Gamepad_GyroY:
        motion.write(MotionGyroY, motion_from_axis(m_calibrated_value));
        break;
    case Gamepad_GyroZ:
        motion.write(MotionGyroZ, motion_from_axis(m_calibrated_value));
        break;
    default:
        break;
    }
}
void GamepadAxisMapping::update_touch(TouchState &touch)
{
    // wheel axes are written as gamepad axes too
    GamepadAxisType axis = m_mapping.mapping.mapping.gamepadAxis;
    if (m_mapping.mapping.which_mapping != proto_Output_gamepadAxis_tag || !is_touch_axis(axis) || !m_input->valid())
    {
        return;
    }
    TouchFinger finger = touch_axis_finger(axis);
    (touch_axis_is_y(axis) ? touch.y : touch.x)[finger] = m_calibrated_value;
}

PS3GamepadAxisMapping::PS3GamepadAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : GamepadAxisMapping(mapping, std::move(input), id, profile)
{
}

void PS3GamepadAxisMapping::update_ps3(uint8_t *buf)
{
    PS3Gamepad_Data_t *report = (PS3Gamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftTrigger:
        report->l2 |= m_input->tick_digital() || !m_centered;
        break;
    case Gamepad_RightTrigger:
        report->r2 |= m_input->tick_digital() || !m_centered;
        break;
    default:
        break;
    }
    if (m_centered)
    {
        return;
    }
    switch (m_mapping.mapping.mapping.gamepadAxis)
    {
    case Gamepad_LeftStickX:
        report->leftStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_LeftStickY:
        report->leftStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_RightStickX:
        report->rightStickX = m_calibrated_value >> 8;
        break;
    case Gamepad_RightStickY:
        report->rightStickY = (UINT16_MAX - m_calibrated_value) >> 8;
        break;
    case Gamepad_LeftTrigger:
        report->leftTrigger = m_calibrated_value >> 8;
        break;
    case Gamepad_RightTrigger:
        report->rightTrigger = m_calibrated_value >> 8;
        break;
    default:
        break;
    }
    return;
}

// One per combination of the four bits, as the dpad nibble can hold any of them. A hat can't hold opposite
// directions, so those cancel out on their axis, leaving the other axis's direction (like SocdNeutral).
const uint8_t GamepadButtonMapping::dpad_bindings[16] = {
    0x08, // none
    0x00, // up
    0x04, // down
    0x08, // up + down
    0x06, // left
    0x07, // up + left
    0x05, // down + left
    0x06, // up + down + left
    0x02, // right
    0x01, // up + right
    0x03, // down + right
    0x02, // up + down + right
    0x08, // left + right
    0x00, // up + left + right
    0x04, // down + left + right
    0x08, // all four
};
GamepadButtonMapping::GamepadButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
    // Star power is select everywhere that doesn't check m_star_power
    if (m_mapping.mapping.which_mapping == proto_Output_gamepadButton_tag &&
        m_mapping.mapping.mapping.gamepadButton == Gamepad_StarPower)
    {
        m_star_power = true;
        m_mapping.mapping.mapping.gamepadButton = Gamepad_Back;
    }
}

// The legend to press on a Nintendo pad. In legend based mode that is the mapped legend, while in
// position based mode it is whichever legend sits at the mapped position.
GamepadButtonType GamepadButtonMapping::nintendo_button() const
{
    auto button = m_mapping.mapping.mapping.gamepadButton;
    return m_profile && m_profile->position_based_face_buttons ? swap_nintendo_face_button(button) : button;
}

GamepadButtonType GamepadButtonMapping::gamecube_button() const
{
    auto button = m_mapping.mapping.mapping.gamepadButton;
    return m_profile && m_profile->position_based_face_buttons ? gamecube_button_at(button) : button;
}

void GamepadButtonMapping::update_hid(uint8_t *buf)
{
    // santroller hid uses an xinput style report descriptor for compatibility reasons
    return update_xinput(buf);
}
void GamepadButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
    if (format == 1)
    {
        WiiClassicDataFormat1_t *report = (WiiClassicDataFormat1_t *)buf;
        switch (nintendo_button())
        {
        case Gamepad_A:
            report->a |= m_last_value;
            break;
        case Gamepad_B:
            report->b |= m_last_value;
            break;
        case Gamepad_X:
            report->x |= m_last_value;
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
        case Gamepad_Capture:
            // report->capture |= m_last_value;
            break;
        case Gamepad_Guide:
            report->guide |= m_last_value;
            break;
        case Gamepad_LeftShoulder:
            report->leftShoulder |= m_last_value;
            break;
        case Gamepad_RightShoulder:
            report->rightShoulder |= m_last_value;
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
    if (format == 2)
    {
        WiiClassicDataFormat2_t *report = (WiiClassicDataFormat2_t *)buf;
        switch (nintendo_button())
        {
        case Gamepad_A:
            report->a |= m_last_value;
            break;
        case Gamepad_B:
            report->b |= m_last_value;
            break;
        case Gamepad_X:
            report->x |= m_last_value;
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
        case Gamepad_Capture:
            // report->capture |= m_last_value;
            break;
        case Gamepad_Guide:
            report->guide |= m_last_value;
            break;
        case Gamepad_LeftShoulder:
            report->leftShoulder |= m_last_value;
            break;
        case Gamepad_RightShoulder:
            report->rightShoulder |= m_last_value;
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
    if (format == 3)
    {
        WiiClassicDataFormat3_t *report = (WiiClassicDataFormat3_t *)buf;
        switch (nintendo_button())
        {
        case Gamepad_A:
            report->a |= m_last_value;
            break;
        case Gamepad_B:
            report->b |= m_last_value;
            break;
        case Gamepad_X:
            report->x |= m_last_value;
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
        case Gamepad_Capture:
            // report->capture |= m_last_value;
            break;
        case Gamepad_Guide:
            report->guide |= m_last_value;
            break;
        case Gamepad_LeftShoulder:
            report->leftShoulder |= m_last_value;
            break;
        case Gamepad_RightShoulder:
            report->rightShoulder |= m_last_value;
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
}

void GamepadButtonMapping::update_wiimote_core(wiimote_buttons *buttons)
{
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        buttons->a |= m_last_value;
        break;
    case Gamepad_B:
        buttons->b |= m_last_value;
        break;
    case Gamepad_Back:
        buttons->minus |= m_last_value;
        break;
    case Gamepad_Start:
        buttons->plus |= m_last_value;
        break;
    case Gamepad_Guide:
        buttons->home |= m_last_value;
        break;
    case Gamepad_DpadUp:
        buttons->up |= m_last_value;
        break;
    case Gamepad_DpadDown:
        buttons->down |= m_last_value;
        break;
    case Gamepad_DpadLeft:
        buttons->left |= m_last_value;
        break;
    case Gamepad_DpadRight:
        buttons->right |= m_last_value;
        break;
    default:
        break;
    }
}

void GamepadButtonMapping::update_switch(uint8_t *buf)
{
    SwitchInputReport *report = (SwitchInputReport *)buf;
    switch (nintendo_button())
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        if (m_star_power)
        {
            report->dpadLeft |= m_last_value;
            break;
        }
        report->back |= m_last_value;
        break;
    case Gamepad_Guide:
        report->guide |= m_last_value;
        break;
    case Gamepad_Capture:
        report->capture |= m_last_value;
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

void GamepadButtonMapping::update_ps2(uint8_t *buf)
{
    PS2Gamepad_Data_t *report = (PS2Gamepad_Data_t *)buf;
    uint8_t pressure = m_last_pressure >> 8;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        report->pressureCross = std::max(report->pressureCross, pressure);
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        report->pressureCircle = std::max(report->pressureCircle, pressure);
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        report->pressureSquare = std::max(report->pressureSquare, pressure);
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        report->pressureTriangle = std::max(report->pressureTriangle, pressure);
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        report->back |= m_last_value;
        break;
    case Gamepad_Capture:
        // report->capture |= m_last_value;
        break;
    case Gamepad_LeftShoulder:
        report->leftShoulder |= m_last_value;
        report->pressureL1 = std::max(report->pressureL1, pressure);
        break;
    case Gamepad_RightShoulder:
        report->rightShoulder |= m_last_value;
        report->pressureR1 = std::max(report->pressureR1, pressure);
        break;
    case Gamepad_LeftThumbClick:
        report->leftThumbClick |= m_last_value;
        break;
    case Gamepad_RightThumbClick:
        report->rightThumbClick |= m_last_value;
        break;
    case Gamepad_DpadUp:
        report->dpadUp |= m_last_value;
        report->pressureDpadUp = std::max(report->pressureDpadUp, pressure);
        break;
    case Gamepad_DpadDown:
        report->dpadDown |= m_last_value;
        report->pressureDpadDown = std::max(report->pressureDpadDown, pressure);
        break;
    case Gamepad_DpadLeft:
        report->dpadLeft |= m_last_value;
        report->pressureDpadLeft = std::max(report->pressureDpadLeft, pressure);
        break;
    case Gamepad_DpadRight:
        report->dpadRight |= m_last_value;
        report->pressureDpadRight = std::max(report->pressureDpadRight, pressure);
        break;
    default:
        break;
    }
}
void GamepadButtonMapping::update_gamecube(uint8_t *buf)
{
    GameCubeGamepad_Data_t *report = (GameCubeGamepad_Data_t *)buf;
    switch (gamecube_button())
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_LeftShoulder:
    case Gamepad_RightShoulder:
        report->z |= m_last_value;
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

void GamepadButtonMapping::update_n64(uint8_t *buf)
{
    N64Gamepad_Data_t *report = (N64Gamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
    case Gamepad_X:
        report->b |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_LeftShoulder:
        report->l |= m_last_value;
        break;
    case Gamepad_RightShoulder:
        report->r |= m_last_value;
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

void GamepadButtonMapping::update_snes(uint8_t *buf)
{
    SNESGamepad_Data_t *report = (SNESGamepad_Data_t *)buf;
    switch (nintendo_button())
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        report->select |= m_last_value;
        break;
    case Gamepad_LeftShoulder:
        report->l |= m_last_value;
        break;
    case Gamepad_RightShoulder:
        report->r |= m_last_value;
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

void GamepadButtonMapping::update_nes(uint8_t *buf)
{
    NESGamepad_Data_t *report = (NESGamepad_Data_t *)buf;
    switch (nintendo_button())
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        report->select |= m_last_value;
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
void GamepadButtonMapping::update_ps3(uint8_t *buf)
{
    PS3ThirdPartyGamepad_Data_t *report = (PS3ThirdPartyGamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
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
    case Gamepad_Capture:
        report->capture |= m_last_value;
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

void GamepadButtonMapping::update_ps4(uint8_t *buf)
{
    PS4Gamepad_Data_t *report = (PS4Gamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        if (m_star_power)
        {
            report->dpadLeft |= m_last_value;
            break;
        }
        if (m_profile->subtype == LiveGuitar)
        {
            // GHL guitars report hero power (their select) on R3 rather than share; see PS4GHLGuitar_Data_t
            report->rightThumbClick |= m_last_value;
            break;
        }
        report->back |= m_last_value;
        break;
    case Gamepad_Guide:
        report->guide |= m_last_value;
        break;
    case Gamepad_Capture:
        report->capture |= m_last_value;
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
void GamepadButtonMapping::update_ps5(uint8_t *buf)
{
    PS5Gamepad_Data_t *report = (PS5Gamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        if (m_star_power)
        {
            report->dpadLeft |= m_last_value;
            break;
        }
        report->back |= m_last_value;
        break;
    case Gamepad_Guide:
        report->guide |= m_last_value;
        break;
    case Gamepad_Capture:
        report->touchpad |= m_last_value;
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
void GamepadButtonMapping::update_xinput(uint8_t *buf)
{
    XInputGamepad_Data_t *report = (XInputGamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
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
    case Gamepad_Capture:
        report->capture |= m_last_value;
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
void GamepadButtonMapping::update_ogxbox(uint8_t *buf)
{
    OGXboxGamepad_Data_t *report = (OGXboxGamepad_Data_t *)buf;
    uint8_t pressure = m_last_pressure >> 8;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a = std::max(report->a, pressure);
        break;
    case Gamepad_B:
        report->b = std::max(report->b, pressure);
        break;
    case Gamepad_X:
        report->x = std::max(report->x, pressure);
        break;
    case Gamepad_Y:
        report->y = std::max(report->y, pressure);
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        report->back |= m_last_value;
        break;
    case Gamepad_LeftShoulder:
        report->leftShoulder = std::max(report->leftShoulder, pressure);
        break;
    case Gamepad_RightShoulder:
        report->rightShoulder = std::max(report->rightShoulder, pressure);
        break;
    case Gamepad_LeftThumbClick:
        report->leftThumbClick |= m_last_value;
        break;
    case Gamepad_RightThumbClick:
        report->rightThumbClick |= m_last_value;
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
void GamepadButtonMapping::update_touch(TouchState &touch)
{
    GamepadButtonType button = m_mapping.mapping.mapping.gamepadButton;
    if (m_mapping.mapping.which_mapping == proto_Output_gamepadButton_tag && is_touch_button(button))
    {
        touch.down[touch_button_finger(button)] |= m_last_value;
    }
}

void GamepadButtonMapping::update_xboxone(uint8_t *buf)
{
    XboxOneGamepad_Data_t *report = (XboxOneGamepad_Data_t *)buf;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        break;
    case Gamepad_Start:
        report->start |= m_last_value;
        break;
    case Gamepad_Back:
        if (m_star_power)
        {
            report->dpadLeft |= m_last_value;
            break;
        }
        report->back |= m_last_value;
        break;
    case Gamepad_Guide:
        report->guide |= m_last_value;
        break;
    case Gamepad_Capture:
        if (m_last_value)
        {
            // IConsoleFunctionMap sits directly after each device type's standard payload
            switch (m_profile->subtype)
            {
            case GuitarHeroDrums:
            case RockBandDrums:
            case PowerGigDrum:
                ((XboxOneRockBandDrums_Data_t *)buf)->consoleFunctions[0] = 0x01;
                break;
            default:
                report->consoleFunctions[0] = 0x01;
                break;
            }
        }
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
PS3GamepadButtonMapping::PS3GamepadButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : GamepadButtonMapping(mapping, std::move(input), id, profile)
{
}
void PS3GamepadButtonMapping::update_ps3(uint8_t *buf)
{
    PS3Gamepad_Data_t *report = (PS3Gamepad_Data_t *)buf;
    uint8_t pressure = m_last_pressure >> 8;
    switch (m_mapping.mapping.mapping.gamepadButton)
    {
    case Gamepad_A:
        report->a |= m_last_value;
        report->pressureCross = std::max(report->pressureCross, pressure);
        break;
    case Gamepad_B:
        report->b |= m_last_value;
        report->pressureCircle = std::max(report->pressureCircle, pressure);
        break;
    case Gamepad_X:
        report->x |= m_last_value;
        report->pressureSquare = std::max(report->pressureSquare, pressure);
        break;
    case Gamepad_Y:
        report->y |= m_last_value;
        report->pressureTriangle = std::max(report->pressureTriangle, pressure);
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
    case Gamepad_Capture:
        report->capture |= m_last_value;
        break;
    case Gamepad_LeftShoulder:
        report->leftShoulder |= m_last_value;
        report->pressureL1 = std::max(report->pressureL1, pressure);
        break;
    case Gamepad_RightShoulder:
        report->rightShoulder |= m_last_value;
        report->pressureR1 = std::max(report->pressureR1, pressure);
        break;
    case Gamepad_LeftThumbClick:
        report->leftThumbClick |= m_last_value;
        break;
    case Gamepad_RightThumbClick:
        report->rightThumbClick |= m_last_value;
        break;
    case Gamepad_DpadUp:
        report->dpadUp |= m_last_value;
        report->pressureDpadUp = std::max(report->pressureDpadUp, pressure);
        break;
    case Gamepad_DpadDown:
        report->dpadDown |= m_last_value;
        report->pressureDpadDown = std::max(report->pressureDpadDown, pressure);
        break;
    case Gamepad_DpadLeft:
        report->dpadLeft |= m_last_value;
        report->pressureDpadLeft = std::max(report->pressureDpadLeft, pressure);
        break;
    case Gamepad_DpadRight:
        report->dpadRight |= m_last_value;
        report->pressureDpadRight = std::max(report->pressureDpadRight, pressure);
        break;
    default:
        break;
    }
    return;
}
