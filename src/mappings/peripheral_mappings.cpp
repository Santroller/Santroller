#include "class/hid/hid.h"
#include "config/config.hpp"
#include "events.pb.h"
#include "instance.hpp"
#include "main.hpp"
#include "mappings/mapping.hpp"
#include "tusb.h"
#include "emulation/usb/usb_descriptors.h"
#include <pb_encode.h>
#include <stdint.h>
#include <utils.h>

KeyboardButtonMapping::KeyboardButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void KeyboardButtonMapping::update_hid(uint8_t *buf)
{
    if (!m_last_value)
    {
        return;
    }
    if (m_mapping.mapping.which_mapping == proto_Output_consumerKey_tag)
    {
        m_profile->consumer_state().set_key(m_mapping.mapping.mapping.consumerKey);
    }
    else
    {
        m_profile->keyboard_state().set_key(m_mapping.mapping.mapping.keycode);
    }
}
void KeyboardButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
}
void KeyboardButtonMapping::update_switch(uint8_t *buf)
{
}

void KeyboardButtonMapping::update_ps2(uint8_t *buf)
{
}

void KeyboardButtonMapping::update_ps3(uint8_t *buf)
{
}

void KeyboardButtonMapping::update_ps4(uint8_t *buf)
{
}

void KeyboardButtonMapping::update_ps5(uint8_t *buf)
{
}

void KeyboardButtonMapping::update_xinput(uint8_t *buf)
{
}
void KeyboardButtonMapping::update_ogxbox(uint8_t *buf)
{
}
void KeyboardButtonMapping::update_xboxone(uint8_t *buf)
{
}

KeyboardPassthroughMapping::KeyboardPassthroughMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void KeyboardPassthroughMapping::update_hid(uint8_t *buf)
{
    if (is_suppressed())
    {
        return;
    }
    // From past the HID error codes to the last modifier
    for (uint16_t key = 0x04; key <= 0xE7; key++)
    {
        if (!(m_masked_keys[key >> 5] & (1u << (key & 31))) && m_input->key_pressed(key))
        {
            m_profile->keyboard_state().set_key(key);
        }
    }
}

MouseAxisMapping::MouseAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, false)
{
}

void MouseAxisMapping::update_hid(uint8_t *buf)
{
    if (m_centered)
    {
        return;
    }
    auto &axes = m_profile->mouse_state().axes;
    int32_t deflection = static_cast<int32_t>(m_calibrated_value) - 32768;
    switch (m_mapping.mapping.mapping.mouseAxis)
    {
    case Mouse_MoveX:
        axes[MouseState::X] = deflection;
        break;
    case Mouse_MoveY:
        axes[MouseState::Y] = deflection;
        break;
    // the wheel is vertical scrolling, pan is horizontal
    case Mouse_ScrollX:
        axes[MouseState::Pan] = deflection;
        break;
    case Mouse_ScrollY:
        axes[MouseState::Wheel] = deflection;
        break;
    }
}
void MouseAxisMapping::update_wii(uint8_t format, uint8_t *buf)
{
    // TODO: not a thing currently but we could map to the wii cursor maybe
}
void MouseAxisMapping::update_switch(uint8_t *buf)
{
    // not a thing
}

void MouseAxisMapping::update_ps2(uint8_t *buf)
{
    // TODO: this does exist
}

void MouseAxisMapping::update_ps3(uint8_t *buf)
{
    // not a thing
}

void MouseAxisMapping::update_ps4(uint8_t *buf)
{
    // not a thing
}

void MouseAxisMapping::update_ps5(uint8_t *buf)
{
    // not a thing
}

void MouseAxisMapping::update_xinput(uint8_t *buf)
{
    // not a thing
}
void MouseAxisMapping::update_ogxbox(uint8_t *buf)
{
    // not a thing
}
void MouseAxisMapping::update_xboxone(uint8_t *buf)
{
}

// Calibrated like a trigger, as a pen's position has no centre to rest at
TabletAxisMapping::TabletAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, true)
{
}

void TabletAxisMapping::update_tablet()
{
    auto &tablet = m_profile->tablet_state();
    const bool valid = m_input->valid();
    switch (m_mapping.mapping.mapping.tabletAxis)
    {
    case Tablet_PenX:
        tablet.x = m_calibrated_value;
        tablet.has_position |= valid;
        break;
    case Tablet_PenY:
        tablet.y = m_calibrated_value;
        tablet.has_position |= valid;
        break;
    case Tablet_PenPressure:
        tablet.pressure = m_calibrated_value;
        tablet.has_pressure = true;
        break;
    }
}

TabletButtonMapping::TabletButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void TabletButtonMapping::update_tablet()
{
    auto &tablet = m_profile->tablet_state();
    switch (m_mapping.mapping.mapping.tabletButton)
    {
    case Tablet_PenDetected:
        tablet.has_detected = true;
        tablet.detected |= m_last_value;
        break;
    case Tablet_PenTip:
        tablet.tip |= m_last_value;
        break;
    case Tablet_PenButton1:
        tablet.button1 |= m_last_value;
        break;
    case Tablet_PenButton2:
        tablet.button2 |= m_last_value;
        break;
    }
}

MouseButtonMapping::MouseButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void MouseButtonMapping::update_hid(uint8_t *buf)
{
    if (!m_last_value)
    {
        return;
    }
    auto &buttons = m_profile->mouse_state().buttons;
    switch (m_mapping.mapping.mapping.mouseButton)
    {
    case Mouse_Left:
        buttons |= MOUSE_BUTTON_LEFT;
        break;
    case Mouse_Middle:
        buttons |= MOUSE_BUTTON_MIDDLE;
        break;
    case Mouse_Right:
        buttons |= MOUSE_BUTTON_RIGHT;
        break;
    }
}
void MouseButtonMapping::update_wii(uint8_t format, uint8_t *buf)
{
    // not a thing
}
void MouseButtonMapping::update_switch(uint8_t *buf)
{
    // not a thing
}

void MouseButtonMapping::update_ps2(uint8_t *buf)
{
    // this one is a thing
}

void MouseButtonMapping::update_ps3(uint8_t *buf)
{
    // not a thing
}

void MouseButtonMapping::update_ps4(uint8_t *buf)
{
    // not a thing
}

void MouseButtonMapping::update_ps5(uint8_t *buf)
{
    // not a thing
}

void MouseButtonMapping::update_xinput(uint8_t *buf)
{
    // not a thing
}
void MouseButtonMapping::update_ogxbox(uint8_t *buf)
{
    // not a thing
}
void MouseButtonMapping::update_xboxone(uint8_t *buf)
{
}

MidiNoteMapping::MidiNoteMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void MidiNoteMapping::update_hid(uint8_t *buf)
{
    if (!m_last_value)
    {
        return;
    }
    const auto &note = m_mapping.mapping.mapping.midiNote;
    uint8_t velocity;
    if (note.has_velocity)
    {
        velocity = note.velocity > 0x7F ? 0x7F : note.velocity ? note.velocity
                                                               : 1;
    }
    else
    {
        // a hit's strength is its raw analog value, so scale it if the input has been calibrated
        uint16_t strength = m_last_pressure;
        if (m_mapping.max != m_mapping.min)
        {
            strength = calibrate(strength, m_mapping.max, m_mapping.min, m_mapping.deadzone, m_mapping.center, true);
        }
        velocity = midi_velocity(strength);
    }
    m_profile->midi_state().set_note(note.channel - 1, note.note, velocity);
}

MidiControlMapping::MidiControlMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, true)
{
}

void MidiControlMapping::update_hid(uint8_t *buf)
{
    // set even at rest, as the control has to go back to 0 when it's let go
    const auto &control = m_mapping.mapping.mapping.midiControl;
    m_value = midi_scale(m_calibrated_value, m_value, 7);
    m_profile->midi_state().set_control(control.channel - 1, control.control, m_value);
}

MidiPitchBendMapping::MidiPitchBendMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : AxisMapping(mapping, std::move(input), id, profile, false)
{
}

void MidiPitchBendMapping::update_hid(uint8_t *buf)
{
    m_value = midi_scale(m_calibrated_value, m_value, 14);
    m_profile->midi_state().set_pitch_bend(m_mapping.mapping.mapping.midiPitchBend - 1, m_value);
}

MidiPassthroughMapping::MidiPassthroughMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile) : ButtonMapping(mapping, std::move(input), id, profile)
{
}

void MidiPassthroughMapping::mask(uint8_t status, uint8_t channel, uint8_t number)
{
    m_masked.push_back(((uint32_t)status << 16) | ((uint32_t)(channel & 0x0F) << 8) | (number & 0x7F));
}

bool MidiPassthroughMapping::masked(const uint8_t *data) const
{
    if (m_masked.empty() || data[0] >= 0xF0)
    {
        return false;
    }
    uint8_t type = data[0] & 0xF0;
    uint8_t channel = data[0] & 0x0F;
    uint8_t number = data[1];
    // a note mapping reads the note's on, off and aftertouch, and a pitch bend mapping the whole channel
    if (type == MIDI_STATUS_NOTE_OFF || type == 0xA0)
    {
        type = MIDI_STATUS_NOTE_ON;
    }
    else if (type == MIDI_STATUS_PITCH_BEND)
    {
        number = 0;
    }
    else if (type != MIDI_STATUS_NOTE_ON && type != MIDI_STATUS_CONTROL_CHANGE)
    {
        return false;
    }
    uint32_t key = ((uint32_t)type << 16) | ((uint32_t)channel << 8) | number;
    for (uint32_t masked : m_masked)
    {
        if (masked == key)
        {
            return true;
        }
    }
    return false;
}

void MidiPassthroughMapping::release_notes(MidiMessageRing &out)
{
    for (uint8_t channel = 0; channel < MIDI_OUTPUT_CHANNELS; channel++)
    {
        for (uint8_t word = 0; word < 4; word++)
        {
            uint32_t bits = m_sounding[channel][word];
            while (bits)
            {
                uint8_t bit = __builtin_ctz(bits);
                bits &= bits - 1;
                uint8_t message[3] = {(uint8_t)(MIDI_STATUS_NOTE_OFF | channel), (uint8_t)(word * 32 + bit), 0};
                out.push(message, sizeof(message));
            }
            m_sounding[channel][word] = 0;
        }
    }
}

void MidiPassthroughMapping::forward(MidiMessageRing &out)
{
    // a device that went away can't send the note offs for what it was playing
    uint32_t serial = m_input->linked_device_serial();
    if (serial != m_device_serial)
    {
        release_notes(out);
        m_device_serial = serial;
    }
    uint8_t data[MIDI_RAW_MESSAGE_MAX];
    uint8_t len;
    while ((len = m_input->next_midi_message(data)))
    {
        if (masked(data))
        {
            continue;
        }
        uint8_t type = data[0] & 0xF0;
        if (data[0] < 0xF0 && (type == MIDI_STATUS_NOTE_ON || type == MIDI_STATUS_NOTE_OFF) && len == 3)
        {
            uint8_t channel = data[0] & 0x0F;
            uint32_t bit = 1u << (data[1] & 31);
            uint32_t &word = m_sounding[channel][(data[1] >> 5) & 3];
            if (type == MIDI_STATUS_NOTE_ON && data[2])
            {
                // a shortcut holding this mapping back stops new notes, but lets the held ones go
                if (is_suppressed())
                {
                    continue;
                }
                word |= bit;
            }
            else
            {
                word &= ~bit;
            }
        }
        else if (is_suppressed())
        {
            continue;
        }
        out.push(data, len);
    }
}

void MidiPassthroughMapping::release(MidiMessageRing &out)
{
    release_notes(out);
    uint8_t data[MIDI_RAW_MESSAGE_MAX];
    while (m_input->next_midi_message(data))
    {
    }
}
