#include "protocols/gh_drums.hpp"
#include "devices/usb/host/xinput_tick_helpers.h"
#include "protocols/drawing_tablet.hpp"
#include "protocols/pro_keys.hpp"
#include "devices/usb/host/gh_slider_helpers.h"
#include "utils.h"

uint16_t xinput_rb_drum_velocity(int16_t velocity)
{
    uint16_t distance = velocity < 0 ? (uint16_t)~velocity : (uint16_t)velocity;
    return UINT16_MAX - (distance << 1);
}

XInputRockBandDrumHits xinput_decode_rb_drums(const XInputRockBandDrums_Data_t *data, bool rb2)
{
    RockBandDrumReport report = {};
    report.green = data->a;
    report.red = data->b;
    report.yellow = data->y;
    report.blue = data->x;
    report.pad = data->padFlag;
    report.cymbal = data->cymbalFlag;
    report.up = data->dpadUp;
    report.down = data->dpadDown;
    report.red_velocity = xinput_rb_drum_velocity(data->redVelocity);
    report.yellow_velocity = xinput_rb_drum_velocity(data->yellowVelocity);
    report.blue_velocity = xinput_rb_drum_velocity(data->blueVelocity);
    report.green_velocity = xinput_rb_drum_velocity(data->greenVelocity);
    return rb_decode_drum_hits(report, rb2);
}

uint16_t xinput_rb_drum_axis(const uint8_t *ep_in_buf, RockBandDrumsAxisType axis, bool rb2)
{
    return rb_drum_hit(xinput_decode_rb_drums((const XInputRockBandDrums_Data_t *)ep_in_buf, rb2), axis);
}

uint16_t xinput_gh_drum_axis(const uint8_t *ep_in_buf, GuitarHeroDrumsAxisType axis)
{
    auto data = (const XInputGuitarHeroDrums_Data_t *)ep_in_buf;
    switch (axis)
    {
    case GuitarHeroDrums_RedPad:
        return data->redVelocity << 9;
    case GuitarHeroDrums_YellowPad:
        return data->yellowVelocity << 9;
    case GuitarHeroDrums_BluePad:
        return data->blueVelocity << 9;
    case GuitarHeroDrums_OrangePad:
        return data->orangeVelocity << 9;
    case GuitarHeroDrums_GreenPad:
        return data->greenVelocity << 9;
    case GuitarHeroDrums_KickPedal:
        return gh_drum_kick_velocity(data->kickVelocity, data->midiPacket[0], data->midiPacket[1],
                                     data->midiPacket[2])
               << 9;
    default:
        return 0;
    }
}

bool xinput_tick_digital_impl(const uint8_t *ep_in_buf, SubType subtype, proto_Output &type, bool is_wt, bool rb2, WtSliderFilter *wt_filter)
{
    if (type.which_mapping == proto_Output_gamepadButton_tag)
    {
        auto data = (XInputGamepad_Data_t *)ep_in_buf;
        // RB2 kits press the face buttons and d-pad when hitting pads and cymbals, only
        // treat them as navigation when no hit is flagged
        if (subtype == RockBandDrums)
        {
            auto drums = (const XInputRockBandDrums_Data_t *)ep_in_buf;
            if (drums->padFlag || drums->cymbalFlag)
            {
                switch (type.mapping.gamepadButton)
                {
                case Gamepad_A:
                case Gamepad_B:
                case Gamepad_X:
                case Gamepad_Y:
                case Gamepad_DpadUp:
                case Gamepad_DpadDown:
                case Gamepad_DpadLeft:
                case Gamepad_DpadRight:
                    return false;
                default:
                    break;
                }
            }
        }
        switch (type.mapping.gamepadButton)
        {
        case Gamepad_A:
            return data->a;
        case Gamepad_B:
            return data->b;
        case Gamepad_X:
            return data->x;
        case Gamepad_Y:
            return data->y;
        case Gamepad_LeftShoulder:
            return data->leftShoulder;
        case Gamepad_RightShoulder:
            return data->rightShoulder;
        case Gamepad_Back:
            return data->back;
        case Gamepad_Start:
            return data->start;
        case Gamepad_LeftThumbClick:
            return data->leftThumbClick;
        case Gamepad_RightThumbClick:
            return data->rightThumbClick;
        case Gamepad_Guide:
            return data->guide;
        case Gamepad_DpadUp:
            return data->dpadUp;
        case Gamepad_DpadDown:
            return data->dpadDown;
        case Gamepad_DpadLeft:
            return data->dpadLeft;
        case Gamepad_DpadRight:
            return data->dpadRight;
        default:
            return false;
        }
    }
    switch (subtype)
    {
    case DrawingTablet:
        return type.which_mapping == proto_Output_tabletButton_tag &&
               tablet_pen_button(udraw_pen(*reinterpret_cast<const XInputUDraw_Data_t *>(ep_in_buf)), type.mapping.tabletButton);
    case GuitarHeroGuitar:
        if (type.which_mapping == proto_Output_ghButton_tag)
        {
            auto data = (XInputGuitarHeroGuitar_Data_t *)ep_in_buf;
            // WT reports analog ranges in the high byte, GH5 reports n * -257 so the low byte is exact
            uint16_t slider = (uint16_t)data->slider;
            uint8_t frets;
            if (!is_wt)
                frets = decode_gh5_slider((slider ^ 0x80) & 0xFF);
            else if (wt_filter)
                frets = wt_filter->update((slider >> 8) ^ 0x80, millis());
            else
                frets = decode_ghwt_slider((slider >> 8) ^ 0x80);
            switch (type.mapping.ghButton)
            {
            case GuitarHeroGuitar_Green:
                return data->a;
            case GuitarHeroGuitar_Red:
                return data->b;
            case GuitarHeroGuitar_Yellow:
                return data->y;
            case GuitarHeroGuitar_Blue:
                return data->x;
            case GuitarHeroGuitar_Orange:
                return data->leftShoulder;
            case GuitarHeroGuitar_Pedal:
                return data->rightShoulder;
            case GuitarHeroGuitar_TapGreen:
                return frets & 0b00001;
            case GuitarHeroGuitar_TapRed:
                return frets & 0b00010;
            case GuitarHeroGuitar_TapYellow:
                return frets & 0b00100;
            case GuitarHeroGuitar_TapBlue:
                return frets & 0b01000;
            case GuitarHeroGuitar_TapOrange:
                return frets & 0b10000;
            default:
                return false;
            }
        }
        return false;
    case RockBandGuitar:
        if (type.which_mapping == proto_Output_rbButton_tag)
        {
            auto data = (XInputRockBandGuitar_Data_t *)ep_in_buf;
            // There's one solo flag for every fret, so while it's set every held fret is a solo fret, as
            // RB4 guitars report them in a bitmask of their own. A guitar with a fret and its solo fret on
            // the same pin sends every press of it as the solo fret (the config tool warns about that).
            switch (type.mapping.rbButton)
            {
            case RockBandGuitar_Green:
                return data->a && !data->solo;
            case RockBandGuitar_Red:
                return data->b && !data->solo;
            case RockBandGuitar_Yellow:
                return data->y && !data->solo;
            case RockBandGuitar_Blue:
                return data->x && !data->solo;
            case RockBandGuitar_Orange:
                return data->leftShoulder && !data->solo;
            case RockBandGuitar_SoloGreen:
                return data->a && data->solo;
            case RockBandGuitar_SoloRed:
                return data->b && data->solo;
            case RockBandGuitar_SoloYellow:
                return data->y && data->solo;
            case RockBandGuitar_SoloBlue:
                return data->x && data->solo;
            case RockBandGuitar_SoloOrange:
                return data->leftShoulder && data->solo;
            case RockBandGuitar_Pedal:
                return data->rightShoulder;
            default:
                return false;
            }
        }
        return false;
    case ProGuitarMustang:
    case ProGuitarSquier:
        if (type.which_mapping == proto_Output_proButton_tag)
        {
            const auto *data = reinterpret_cast<const XInputRockBandProGuitar_Data_t *>(ep_in_buf);
            switch (type.mapping.proButton)
            {
            // One solo flag for every fret, like the Rock Band guitar above
            case ProGuitar_Green:
                return data->green && !data->soloFlag;
            case ProGuitar_Red:
                return data->red && !data->soloFlag;
            case ProGuitar_Yellow:
                return data->yellow && !data->soloFlag;
            case ProGuitar_Blue:
                return data->blue && !data->soloFlag;
            case ProGuitar_Orange:
                return data->orange && !data->soloFlag;
            case ProGuitar_SoloGreen:
                return data->green && data->soloFlag;
            case ProGuitar_SoloRed:
                return data->red && data->soloFlag;
            case ProGuitar_SoloYellow:
                return data->yellow && data->soloFlag;
            case ProGuitar_SoloBlue:
                return data->blue && data->soloFlag;
            case ProGuitar_SoloOrange:
                return data->orange && data->soloFlag;
            case ProGuitar_Pedal:
                return data->pedal;
            default:
                return false;
            }
        }
        return false;
    case LiveGuitar:
        if (type.which_mapping == proto_Output_ghlButton_tag)
        {
            auto data = (XInputGHLGuitar_Data_t *)ep_in_buf;
            switch (type.mapping.ghlButton)
            {
            case GuitarHeroLiveGuitar_Black1:
                return data->a;
            case GuitarHeroLiveGuitar_Black2:
                return data->b;
            case GuitarHeroLiveGuitar_Black3:
                return data->y;
            case GuitarHeroLiveGuitar_White1:
                return data->x;
            case GuitarHeroLiveGuitar_White2:
                return data->leftShoulder;
            case GuitarHeroLiveGuitar_White3:
                return data->rightShoulder;
            case GuitarHeroLiveGuitar_StrumUp:
                return data->strumBar > 0;
            case GuitarHeroLiveGuitar_StrumDown:
                return data->strumBar < 0;
            default:
                return false;
            }
        }
        return false;
    case ProKeys:
        if (type.which_mapping == proto_Output_proKeyboardButton_tag)
        {
            const auto *data = reinterpret_cast<const XInputRockBandKeyboard_Data_t *>(ep_in_buf);
            switch (type.mapping.proKeyboardButton)
            {
            case ProKeyboardOverdrive:
                return data->overdrive;
            default:
                return false;
            }
        }
        if (type.which_mapping == proto_Output_proKeySingle_tag ||
            type.which_mapping == proto_Output_proKeyMultiple_tag)
        {
            auto data = (XInputRockBandKeyboard_Data_t *)ep_in_buf;
            if (type.which_mapping == proto_Output_proKeySingle_tag)
                return pro_keyboard_key_pressed(data->key1, data->key2, data->key3,
                                                data->velocities, type.mapping.proKeySingle);
            return pro_keyboard_any_key_pressed(data->key1, data->key2, data->key3,
                                                data->velocities, type.mapping.proKeyMultiple);
        }
        return false;
    case DjHeroTurntable:
        if (type.which_mapping == proto_Output_djhButton_tag)
        {
            auto data = (XInputDJHTurntable_Data_t *)ep_in_buf;
            switch (type.mapping.djhButton)
            {
            case DJHTurntable_LeftGreen:
                return data->leftGreen;
            case DJHTurntable_LeftRed:
                return data->leftRed;
            case DJHTurntable_LeftBlue:
                return data->leftBlue;
            case DJHTurntable_RightGreen:
                return data->rightGreen;
            case DJHTurntable_RightRed:
                return data->rightRed;
            case DJHTurntable_RightBlue:
                return data->rightBlue;
            default:
                return false;
            }
        }
        return false;
    case RockBandDrums:
        if (type.which_mapping == proto_Output_rbDrumButton_tag)
        {
            auto data = (const XInputRockBandDrums_Data_t *)ep_in_buf;
            switch (type.mapping.rbDrumButton)
            {
            case RockBandDrums_Kick1Pedal:
                return data->kick1;
            case RockBandDrums_Kick2Pedal:
                return data->kick2;
            default:
                return false;
            }
        }
        if (type.which_mapping == proto_Output_rbDrumAxis_tag)
            return xinput_rb_drum_axis(ep_in_buf, type.mapping.rbDrumAxis, rb2) != 0;
        return false;
    case GuitarHeroDrums:
        if (type.which_mapping == proto_Output_ghDrumAxis_tag)
            return xinput_gh_drum_axis(ep_in_buf, type.mapping.ghDrumAxis) != 0;
        return false;
    default:
        return false;
    }

    return false;
}

uint16_t xinput_turntable_velocity(int16_t velocity)
{
    int32_t value = (int32_t)velocity * XINPUT_TURNTABLE_VELOCITY_SCALE + 32768;
    return value < 0 ? 0 : value > UINT16_MAX ? UINT16_MAX
                                              : value;
}

uint16_t xinput_tick_analog_impl(const uint8_t *ep_in_buf, SubType subtype, proto_Output &type, bool rb2)
{
    if (type.which_mapping == proto_Output_gamepadAxis_tag)
    {
        // its pen is where a gamepad has its sticks and triggers
        if (subtype == DrawingTablet)
        {
            const auto &report = *reinterpret_cast<const XInputUDraw_Data_t *>(ep_in_buf);
            return is_motion_axis(type.mapping.gamepadAxis) ? udraw_motion_axis(report, type.mapping.gamepadAxis)
                                                            : tablet_pen_gamepad_axis(udraw_pen(report), type.mapping.gamepadAxis);
        }
        auto data = (XInputGamepad_Data_t *)ep_in_buf;
        switch (type.mapping.gamepadAxis)
        {
        case Gamepad_LeftTrigger:
            return data->leftTrigger << 8;
        case Gamepad_RightTrigger:
            return data->rightTrigger << 8;
        case Gamepad_LeftStickX:
            return (uint16_t)data->leftStickX ^ 0x8000;
        case Gamepad_LeftStickY:
            return (uint16_t)data->leftStickY ^ 0x8000;
        case Gamepad_RightStickX:
            return (uint16_t)data->rightStickX ^ 0x8000;
        case Gamepad_RightStickY:
            return (uint16_t)data->rightStickY ^ 0x8000;
        default:
            return 0;
        }
    }
    switch (subtype)
    {
    case DrawingTablet:
        return type.which_mapping == proto_Output_tabletAxis_tag
                   ? tablet_pen_axis(udraw_pen(*reinterpret_cast<const XInputUDraw_Data_t *>(ep_in_buf)), type.mapping.tabletAxis)
                   : 0;
    case DjHeroTurntable:
        if (type.which_mapping == proto_Output_djhAxis_tag)
        {
            auto data = (XInputDJHTurntable_Data_t *)ep_in_buf;
            switch (type.mapping.djhAxis)
            {
            case DJHTurntable_LeftVelocity:
                return xinput_turntable_velocity(data->leftTableVelocity);
            case DJHTurntable_RightVelocity:
                return xinput_turntable_velocity(data->rightTableVelocity);
            case DJHTurntable_EffectsKnob:
                return (uint16_t)data->effectsKnob ^ 0x8000;
            case DJHTurntable_Crossfader:
                return (uint16_t)data->crossfader ^ 0x8000;
            default:
                return 0;
            }
        }
        break;
    case GuitarHeroGuitar:
        if (type.which_mapping == proto_Output_ghAxis_tag)
        {
            auto data = (XInputGuitarHeroGuitar_Data_t *)ep_in_buf;
            switch (type.mapping.ghAxis)
            {
            case GuitarHeroGuitar_Whammy:
                return (uint16_t)data->whammy ^ 0x8000;
            case GuitarHeroGuitar_Tilt:
                return (uint16_t)data->tilt ^ 0x8000;
            default:
                return 0;
            }
        }
        break;
    case LiveGuitar:
        if (type.which_mapping == proto_Output_ghlAxis_tag)
        {
            auto data = (XInputGHLGuitar_Data_t *)ep_in_buf;
            switch (type.mapping.ghlAxis)
            {
            case GuitarHeroLiveGuitar_Whammy:
                // Rests at 0 and goes up to INT16_MAX
                return data->whammy <= 0 ? 0 : (uint16_t)(data->whammy << 1);
            case GuitarHeroLiveGuitar_Tilt:
                return (uint16_t)data->tilt ^ 0x8000;
            default:
                return 0;
            }
        }
        break;
    case RockBandGuitar:
        if (type.which_mapping == proto_Output_rbAxis_tag)
        {
            auto data = (XInputRockBandGuitar_Data_t *)ep_in_buf;
            switch (type.mapping.rbAxis)
            {
            case RockBandGuitar_Whammy:
                return (uint16_t)data->whammy ^ 0x8000;
            case RockBandGuitar_Tilt:
                return (uint16_t)data->tilt ^ 0x8000;
            case RockBandGuitar_Pickup:
                return data->pickup << 8;
            default:
                return 0;
            }
        }
        break;
    case ProGuitarMustang:
    case ProGuitarSquier:
        if (type.which_mapping == proto_Output_proAxis_tag)
        {
            auto data = (XInputRockBandProGuitar_Data_t *)ep_in_buf;
            switch (type.mapping.proAxis)
            {
            case ProGuitar_LowEFret:
                return data->lowEFret << 11;
            case ProGuitar_AFret:
                return data->aFret << 11;
            case ProGuitar_DFret:
                return data->dFret << 11;
            case ProGuitar_GFret:
                return data->gFret << 11;
            case ProGuitar_BFret:
                return data->bFret << 11;
            case ProGuitar_HighEFret:
                return data->highEFret << 11;
            case ProGuitar_LowEFretVelocity:
                return data->lowEFretVelocity << 9;
            case ProGuitar_AFretVelocity:
                return data->aFretVelocity << 9;
            case ProGuitar_DFretVelocity:
                return data->dFretVelocity << 9;
            case ProGuitar_GFretVelocity:
                return data->gFretVelocity << 9;
            case ProGuitar_BFretVelocity:
                return data->bFretVelocity << 9;
            case ProGuitar_HighEFretVelocity:
                return data->highEFretVelocity << 9;
            case ProGuitar_Tilt:
                return data->tilt << 9;
            case ProGuitar_AutoCalibrationMicrophone:
                return data->autoCal_Microphone << 8;
            case ProGuitar_AutoCalibrationLight:
                return data->autoCal_Light << 8;
            default:
                return 0;
            }
        }
        break;
    case ProKeys:
        if (type.which_mapping == proto_Output_proKeyboardAxis_tag)
        {
            auto data = (XInputRockBandKeyboard_Data_t *)ep_in_buf;
            switch (type.mapping.proKeyboardAxis)
            {
            case ProKeyboardPedal:
                // Switch pedals (e.g. a RB1 kick pedal) only flip the digital bit, the analog value stays at rest.
                // Every bit is set with nothing plugged in, so the digital bit only counts with a pedal connected.
                if (data->pedalConnection && data->pedalDigital)
                    return UINT16_MAX;
                return (0x7f - data->pedalAnalog) << 9;
            case ProKeyboardTouchPad:
                return data->touchPad << 9;
            default:
                return 0;
            }
        }
        break;
    case RockBandDrums:
        if (type.which_mapping == proto_Output_rbDrumAxis_tag)
            return xinput_rb_drum_axis(ep_in_buf, type.mapping.rbDrumAxis, rb2);
        break;
    case GuitarHeroDrums:
        if (type.which_mapping == proto_Output_ghDrumAxis_tag)
            return xinput_gh_drum_axis(ep_in_buf, type.mapping.ghDrumAxis);
        break;
    default:
        break;
    }

    return 0;
}

uint16_t xinput_tick_button_pressure_impl(const uint8_t *ep_in_buf, SubType subtype,
                                          proto_Output &type, bool is_wt, bool rb2, WtSliderFilter *wt_filter)
{
    if (!xinput_tick_digital_impl(ep_in_buf, subtype, type, is_wt, rb2, wt_filter))
        return 0;

    if (subtype == ProKeys &&
        (type.which_mapping == proto_Output_proKeySingle_tag ||
         type.which_mapping == proto_Output_proKeyMultiple_tag))
    {
        const auto *data = reinterpret_cast<const XInputRockBandKeyboard_Data_t *>(ep_in_buf);
        if (type.which_mapping == proto_Output_proKeySingle_tag)
            return pro_keyboard_key_pressure(data->key1, data->key2, data->key3,
                                             data->velocities, type.mapping.proKeySingle);
        return pro_keyboard_key_range_pressure(data->key1, data->key2, data->key3,
                                               data->velocities, type.mapping.proKeyMultiple);
    }
    if (type.which_mapping == proto_Output_rbDrumAxis_tag ||
        type.which_mapping == proto_Output_ghDrumAxis_tag)
        return xinput_tick_analog_impl(ep_in_buf, subtype, type, rb2);

    return UINT16_MAX;
}
