#include "mappings/powergig_mappings.hpp"
#include "protocols/ps3.hpp"

PowerGigGuitarButtonMapping::PowerGigGuitarButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : RockBandGuitarButtonMapping(mapping, std::move(input), id, profile)
{
}

PowerGigGuitarAxisMapping::PowerGigGuitarAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : RockBandGuitarAxisMapping(mapping, std::move(input), id, profile)
{
}

void PowerGigGuitarAxisMapping::update_ps3(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }

    PS3PowerGigGuitar_Data_t *report = (PS3PowerGigGuitar_Data_t *)buf;
    switch (m_mapping.mapping.mapping.rbAxis)
    {
    case RockBandGuitar_Whammy:
        report->rightStickX = m_calibrated_value >> 8;
        break;
    case RockBandGuitar_Tilt:
        report->tilt = m_calibrated_value > 60000;
        break;
    case RockBandGuitar_Pickup:
        report->rightStickY = m_calibrated_value >> 8;
        break;
    }
}

PowerGigGuitarStringMapping::PowerGigGuitarStringMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ProGuitarAxisMapping(mapping, std::move(input), id, profile)
{
}

void PowerGigGuitarStringMapping::update_ps3(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    // Each string is a byte, running from high E to low E, with its fret number and a bit for it being picked
    PS3PowerGigGuitar_Data_t *report = (PS3PowerGigGuitar_Data_t *)buf;
    const auto output = m_mapping.mapping.mapping.proAxis;
    if (output >= ProGuitar_LowEFret && output <= ProGuitar_HighEFret)
    {
        // Frets are scaled the same way as on the pro guitars, but the neck stops at the 12th
        const uint8_t fret = m_calibrated_value >> 11;
        report->string_frets[ProGuitar_HighEFret - output] |= fret > POWERGIG_GUITAR_MAX_FRET ? POWERGIG_GUITAR_MAX_FRET : fret;
    }
    else if (output >= ProGuitar_LowEFretVelocity && output <= ProGuitar_HighEFretVelocity)
    {
        // There is no velocity on these, a string is either picked or not
        if (m_calibrated_value >> 9)
        {
            report->string_frets[ProGuitar_HighEFretVelocity - output] |= POWERGIG_GUITAR_STRING_PICKED;
        }
    }
}

PowerGigDrumsButtonMapping::PowerGigDrumsButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : RockBandDrumsButtonMapping(mapping, std::move(input), id, profile)
{
}

PowerGigDrumsAxisMapping::PowerGigDrumsAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : RockBandDrumsAxisMapping(mapping, std::move(input), id, profile)
{
}

void PowerGigDrumsAxisMapping::update_ps3(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }

    PS3PowerGigDrums_Data_t *report = (PS3PowerGigDrums_Data_t *)buf;
    uint8_t pressure = m_calibrated_value >> 8;
    // The game goes by the colour button for a hit, and the kit only sets the pad flag on hits that have pressure
    switch (m_mapping.mapping.mapping.rbDrumAxis)
    {
    case RockBandDrums_RedPad:
        report->b = true;
        report->pressure_red = pressure;
        report->left_red = true;
        break;
    case RockBandDrums_YellowPad:
        report->y = true;
        report->pressure_yellow = pressure;
        report->left_yellow = true;
        break;
    case RockBandDrums_BluePad:
        report->x = true;
        report->pressure_blue = pressure;
        report->left_blue = true;
        break;
    case RockBandDrums_GreenPad:
        report->a = true;
        report->pressure_green = pressure;
        report->left_green = true;
        break;
    default:
        return;
    }
    if (pressure)
    {
        report->padFlag = true;
    }
}