#pragma once
#include "mappings/base_mapping.hpp"

class KeyboardButtonMapping : public ButtonMapping
{
public:
    ~KeyboardButtonMapping() {}
    KeyboardButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
};

// Sends every key held on a USB keyboard, apart from the keys other mappings read from it (see
// Profile::resolve_keyboard_passthrough), so those can be remapped
class KeyboardPassthroughMapping : public ButtonMapping
{
public:
    ~KeyboardPassthroughMapping() {}
    KeyboardPassthroughMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    KeyboardPassthroughMapping *as_keyboard_passthrough() override { return this; }
    void clear_masked_keys() { memset(m_masked_keys, 0, sizeof(m_masked_keys)); }
    void mask_key(uint8_t keycode) { m_masked_keys[keycode >> 5] |= 1u << (keycode & 31); }

private:
    uint32_t m_masked_keys[8] = {};
};

class MouseAxisMapping : public AxisMapping
{
public:
    ~MouseAxisMapping() {}
    MouseAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
};

class MouseButtonMapping : public ButtonMapping
{
public:
    ~MouseButtonMapping() {}
    MouseButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
};

// A drawing tablet's pen position or pressure
class TabletAxisMapping : public AxisMapping
{
public:
    ~TabletAxisMapping() {}
    TabletAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    // Every tablet's report is built from the whole state once the mappings are done, see emulation/tablet.hpp
    void update_hid(uint8_t *) override { update_tablet(); }
    void update_ps3(uint8_t *) override { update_tablet(); }
    void update_xinput(uint8_t *) override { update_tablet(); }
    void update_wii(uint8_t, uint8_t *) override { update_tablet(); }

private:
    void update_tablet();
};

class TabletButtonMapping : public ButtonMapping
{
public:
    ~TabletButtonMapping() {}
    TabletButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    // Every tablet's report is built from the whole state once the mappings are done, see emulation/tablet.hpp
    void update_hid(uint8_t *) override { update_tablet(); }
    void update_ps3(uint8_t *) override { update_tablet(); }
    void update_xinput(uint8_t *) override { update_tablet(); }
    void update_wii(uint8_t, uint8_t *) override { update_tablet(); }

private:
    void update_tablet();
};

// A MIDI note, held while the input is
class MidiNoteMapping : public ButtonMapping
{
public:
    ~MidiNoteMapping() {}
    MidiNoteMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
};

// A MIDI control change, following an axis
class MidiControlMapping : public AxisMapping
{
public:
    ~MidiControlMapping() {}
    MidiControlMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);

private:
    uint16_t m_value = 0;
};

// A channel's MIDI pitch bend, following an axis
class MidiPitchBendMapping : public AxisMapping
{
public:
    ~MidiPitchBendMapping() {}
    MidiPitchBendMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);

private:
    uint16_t m_value = MIDI_OUTPUT_PITCH_BEND_CENTER;
};

// Passes on every message a MIDI device sends as it was sent, apart from the notes, control changes and
// pitch bends other mappings read from it (see Profile::resolve_midi_passthrough), so those can be
// remapped. The instance sending MIDI calls forward() each report, as these don't fit in a MidiState.
class MidiPassthroughMapping : public ButtonMapping
{
public:
    ~MidiPassthroughMapping() {}
    MidiPassthroughMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    MidiPassthroughMapping *as_midi_passthrough() override { return this; }
    void clear_masked() { m_masked.clear(); }
    void mask(uint8_t status, uint8_t channel, uint8_t number);
    // Everything the device sent since the last call
    void forward(MidiMessageRing &out);
    // Note offs for every note this sent a note on for, and drops whatever the device sent meanwhile, for
    // while nothing can be played (the host is asleep)
    void release(MidiMessageRing &out);

private:
    bool masked(const uint8_t *data) const;
    void release_notes(MidiMessageRing &out);
    // status << 16 | channel << 8 | number, for each note, control change or pitch bend left out
    std::vector<uint32_t> m_masked;
    // notes a note on went out for and their note off hasn't, by channel
    uint32_t m_sounding[MIDI_OUTPUT_CHANNELS][4] = {};
    uint32_t m_device_serial = 0;
};
