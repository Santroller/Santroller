#pragma once
#include <stdint.h>
#include "enums.pb.h"
#include "input_enums.pb.h"
#include "input.pb.h"
#include "protocols/drawing_tablet.hpp"
#include "protocols/gh_drums.hpp"

class MidiDevice;

// MIDI channel 10, where General MIDI (and the GHWT kit) puts drums. The only channel Wii drums hook up.
#define WII_DRUM_MIDI_CHANNEL 9

class WiiExtensionDecoder
{
public:
    WiiExtType mType = WiiExtType::WiiNoExtension;
    uint8_t mBuffer[8] = {};
    // Set once a report has been decoded since the ID was read. The buttons are active low, so the
    // zeroed buffer before that would read as every button held.
    bool hasData = false;
    bool hiRes = false;
    bool hasTapBar = false;
    uint8_t s_box = 0;
    // Velocity of each pad hit in the latest drum report, indexed by GuitarHeroDrumsAxisType - 1.
    // A report only ever carries one hit.
    uint16_t mDrumHits[GuitarHeroDrums_KickPedal] = {};
    // Runs of notes from a pedal in the hi-hat port, see GhHiHatFilter
    GhHiHatFilter mHiHatFilter;

    void reset();

    // Decodes 6-byte extension ID read from register 0xFA / 0xa400fa
    void decode_id(const uint8_t *id_bytes);

    // Updates buffer with extension bytes; handles s_box decryption,
    // tap bar detection, and GH drum MIDI parsing. now_ms is when it was read, which the drums need
    void update_data(const uint8_t *data, uint8_t len, uint32_t now_ms, MidiDevice *midi_device = nullptr);

    // Wii direct input reading
    uint16_t read_axis(proto_WiiAxisType type) const;
    bool read_button(proto_WiiButtonType type) const;
    uint16_t read_button_pressure(proto_WiiButtonType type) const;

    // The pen of a uDraw or Drawsome tablet
    TabletPen tablet_pen() const;

    // Output mapping for assignable host interfaces (BT / USB)
    bool tick_digital(proto_Output &type) const;
    uint16_t tick_analog(proto_Output &type) const;

    // SubType mapping helper
    SubType get_subtype() const;

private:
    // Whether a drum note is a real hit, rather than the hi-hat port repeating itself
    bool filter_hi_hat(uint8_t note, uint32_t now_ms);
};
