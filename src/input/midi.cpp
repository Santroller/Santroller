#include "input/midi.hpp"
#include "hardware/gpio.h"
#include "hardware/adc.h"
#include "stdio.h"

MidiNoteInput::MidiNoteInput(proto_MidiInput input, std::shared_ptr<MidiDevice> device, Profile *profile) : m_input(input.input.midiNote), m_device(device), m_profile(profile), m_device_id(input.deviceid), m_slot_kind(midi_input_slot_kind(input))
{
    printf("MidiNoteInput: %d\r\n", m_input.note);
}
bool MidiNoteInput::tick_digital_raw()
{
    return tick_analog() > 0;
}
uint16_t MidiNoteInput::tick_analog()
{
    if (!m_device)
        return 0;
    uint16_t value = 0;
    consume_event(value);
    return value;
}
bool MidiNoteInput::consume_event(uint16_t &value)
{
    if (!m_device || !m_device->consume_midi_note_event(m_input.channel - 1, m_input.note, m_last_event_sequence, value))
    {
        return false;
    }
    return true;
}
bool MidiNoteInput::peek_event(uint16_t &value)
{
    if (!m_device)
    {
        return false;
    }
    return m_device->peek_midi_note_event(m_input.channel - 1, m_input.note, m_last_ui_event_sequence, value);
}
void MidiNoteInput::setup()
{
}
MidiControlChangeInput::MidiControlChangeInput(proto_MidiInput input, std::shared_ptr<MidiDevice> device, Profile *profile) : m_input(input.input.midiControlChange), m_device(device), m_profile(profile), m_device_id(input.deviceid), m_slot_kind(midi_input_slot_kind(input))
{
}
bool MidiControlChangeInput::tick_digital_raw()
{
    if (!m_device)
        return false;
    return m_device->read_midi_control_change(m_input.channel - 1, m_input.cc) > 0;
}
uint16_t MidiControlChangeInput::tick_analog()
{
    if (!m_device)
        return 0;
    return m_device->read_midi_control_change(m_input.channel - 1, m_input.cc);
}
void MidiControlChangeInput::setup()
{
}
MidiPitchBendInput::MidiPitchBendInput(proto_MidiInput input, std::shared_ptr<MidiDevice> device, Profile *profile) : m_input(input.input.midiPitchBend), m_device(device), m_profile(profile), m_device_id(input.deviceid), m_slot_kind(midi_input_slot_kind(input))
{
}
bool MidiPitchBendInput::tick_digital_raw()
{
    if (!m_device)
        return false;
    return m_device->read_midi_pitch_bend(m_input.channel - 1) != MIDI_PITCH_BEND_CENTER;
}
uint16_t MidiPitchBendInput::tick_analog()
{
    if (!m_device)
        return UINT16_MAX / 2 + 1;
    // scale the 14 bit pitch wheel up to the full range like every other analog input
    return m_device->read_midi_pitch_bend(m_input.channel - 1) << 2;
}
void MidiPitchBendInput::setup()
{
}

MidiProGuitarButtonInput::MidiProGuitarButtonInput(proto_MidiInput input, std::shared_ptr<MidiDevice> device, Profile *profile) : m_input(input.input.midiProGuitarButton), m_device(device), m_profile(profile), m_device_id(input.deviceid), m_slot_kind(midi_input_slot_kind(input))
{
}
bool MidiProGuitarButtonInput::tick_digital_raw()
{
    if (!m_device)
        return false;
    return m_device->read_pro_guitar_button(m_input.button);
}
uint16_t MidiProGuitarButtonInput::tick_analog()
{
    if (!m_device)
        return 0;
    return m_device->read_pro_guitar_button(m_input.button) ? 65535 : 0;
}
void MidiProGuitarButtonInput::setup()
{
}

MidiProGuitarAxisInput::MidiProGuitarAxisInput(proto_MidiInput input, std::shared_ptr<MidiDevice> device, Profile *profile) : m_input(input.input.midiProGuitarAxis), m_device(device), m_profile(profile), m_device_id(input.deviceid), m_slot_kind(midi_input_slot_kind(input))
{
}
bool MidiProGuitarAxisInput::tick_digital_raw()
{
    if (!m_device)
        return false;
    return m_device->read_pro_guitar_axis(m_input.axis) > 0;
}
uint16_t MidiProGuitarAxisInput::tick_analog()
{
    if (!m_device)
        return 0;
    return m_device->read_pro_guitar_axis(m_input.axis);
}
void MidiProGuitarAxisInput::setup()
{
}

MidiPassthroughInput::MidiPassthroughInput(proto_MidiInput input, std::shared_ptr<MidiDevice> device, Profile *profile) : m_device(device), m_profile(profile), m_device_id(input.deviceid), m_slot_kind(midi_input_slot_kind(input))
{
}
bool MidiPassthroughInput::tick_digital_raw()
{
    return m_device && m_device->midi_state().any_note_held();
}
uint16_t MidiPassthroughInput::tick_analog()
{
    return tick_digital_raw() ? 65535 : 0;
}
uint8_t MidiPassthroughInput::next_midi_message(uint8_t *data)
{
    if (!m_device)
    {
        return 0;
    }
    const MidiMessageRing &ring = m_device->raw_messages();
    if (m_reading_serial != m_device->m_serial)
    {
        // only what it sends from now on
        m_reading_serial = m_device->m_serial;
        m_cursor = ring.head();
    }
    return ring.read(m_cursor, data);
}
void MidiPassthroughInput::setup()
{
}
