// Pro Keys and Pro Guitars read over USB play the MIDI their own MIDI out would, which MidiInput has to
// read back the same as the real thing.
#include <algorithm>
#include <cstdlib>
#include <gtest/gtest.h>
#include "midi/midi_test_support.hpp"
#include "protocols/pro_instrument_midi.hpp"

using namespace midi_test;

namespace
{
using Messages = std::vector<Bytes>;

class Recorder
{
public:
    Messages messages;
    void operator()(const uint8_t *data, uint8_t size) { messages.emplace_back(data, data + size); }
    Messages take()
    {
        Messages out;
        out.swap(messages);
        return out;
    }
};

ProInstrumentMidi::ProKeys keys_at_rest()
{
    return {};
}

ProInstrumentMidi::ProGuitar guitar_at_rest()
{
    ProInstrumentMidi::ProGuitar state = {};
    state.buttons[2] = 8;
    return state;
}

Bytes sysex(uint8_t type, uint8_t a, uint8_t b)
{
    return {0xF0, 0x08, 0x40, 0x0A, type, a, b, 0xF7};
}
} // namespace

TEST(ProKeysMidi, KeysAreNotesFromC3)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = keys_at_rest();
    midi.update(state, out);
    EXPECT_TRUE(out.take().empty());

    state.keys = 1u << 0 | 1u << 24;
    state.velocities[0] = 0x50;
    state.velocities[24] = 0;
    midi.update(state, out);
    // a key with no velocity still sounds
    EXPECT_EQ(out.take(), (Messages{{0x90, 48, 0x50}, {0x90, 72, 0x01}}));

    // held keys don't play again
    midi.update(state, out);
    EXPECT_TRUE(out.take().empty());

    state.keys = 1u << 24;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0x80, 48, 0x00}}));
}

TEST(ProKeysMidi, KeysHeldWhenFirstReadArePlayed)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = keys_at_rest();
    state.keys = 1u << 12;
    state.velocities[12] = 0x40;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0x90, 60, 0x40}}));
}

TEST(ProKeysMidi, PedalIsTheSustainPedal)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = keys_at_rest();
    midi.update(state, out);
    state.pedal = UINT16_MAX;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0xB0, 64, 0x7F}}));
    midi.update(state, out);
    EXPECT_TRUE(out.take().empty());
    state.pedal = 0;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0xB0, 64, 0x00}}));
}

TEST(ProKeysMidi, TouchStripBendsUpByWhereItIsTouched)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = keys_at_rest();
    midi.update(state, out);
    // its ends are 05 and 75, as far from the middle in steps of 64
    state.touch = 0x05;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0xE0, 0x40, 0x42}}));
    state.touch = 0x75;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0xE0, 0x40, 0x7A}}));
    // and it goes back to the middle when let go
    state.touch = 0;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0xE0, 0x00, 0x40}}));
}

TEST(ProKeysMidi, ButtonsAreNotesBelowTheKeys)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = keys_at_rest();
    midi.update(state, out);
    state.buttons = ProInstrumentMidi::KeysCross | ProInstrumentMidi::KeysOverdrive;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0x90, 44, 0x7F}, {0x90, 45, 0x7F}}));
    state.buttons = ProInstrumentMidi::KeysOverdrive;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0x80, 44, 0x00}}));
}

TEST(ProKeysMidi, ReleaseAllLetsGoOfHeldKeys)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = keys_at_rest();
    state.keys = 1u << 3;
    state.velocities[3] = 0x20;
    midi.update(state, out);
    out.take();
    state.buttons = ProInstrumentMidi::KeysStart;
    midi.update(state, out);
    out.take();
    midi.release_all(out);
    EXPECT_EQ(out.take(), (Messages{{0x80, 51, 0x00}, {0x80, 46, 0x00}}));
    state.buttons = 0;
    // and starts again from rest
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0x90, 51, 0x20}}));
}

TEST(ProGuitarMidi, FirstReadSendsWhereEverythingIsWithoutPicking)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = guitar_at_rest();
    // the last pick before it was read isn't a pick
    state.velocities[0] = 0x30;
    state.frets[5] = 3;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{sysex(0x01, 1, 64), sysex(0x01, 2, 59), sysex(0x01, 3, 55),
                                    sysex(0x01, 4, 50), sysex(0x01, 5, 45), sysex(0x01, 6, 43),
                                    {0xF0, 0x08, 0x40, 0x0A, 0x08, 0x00, 0x00, 0x08, 0x00, 0xF7}}));
    midi.update(state, out);
    EXPECT_TRUE(out.take().empty());
}

TEST(ProGuitarMidi, PicksPlayTheFrettedNoteOnTheStringsChannel)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = guitar_at_rest();
    midi.update(state, out);
    out.take();

    // fret the A string (string 5) at 2 and pick it
    state.frets[4] = 2;
    state.velocities[4] = 0x40;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{sysex(0x01, 5, 47), sysex(0x05, 5, 0x40), {0x94, 47, 0x40}}));

    // the same strength again flips the lowest bit, and is another pick
    state.velocities[4] = 0x41;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{sysex(0x05, 5, 0x41), {0x84, 47, 0x00}, {0x94, 47, 0x41}}));

    // a hammer-on moves the ringing note, keeping how hard it was picked
    state.frets[4] = 4;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{sysex(0x01, 5, 49), {0x84, 47, 0x00}, {0x94, 49, 0x41}}));

    // letting go of the frets mutes it
    state.frets[4] = 0;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{sysex(0x01, 5, 45), {0x84, 49, 0x00}}));

    // and fretting a string that isn't ringing plays nothing
    state.frets[4] = 5;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{sysex(0x01, 5, 50)}));
}

TEST(ProGuitarMidi, ButtonsAndPedal)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = guitar_at_rest();
    midi.update(state, out);
    out.take();
    ProInstrumentMidi::guitar_buttons(state.buttons, true, false, false, false, false, true, false, true, false,
                                      false, true, true);
    state.pedal = true;
    midi.update(state, out);
    EXPECT_EQ(out.take(), (Messages{{0xF0, 0x08, 0x40, 0x0A, 0x08, 0x02, 0x02, 0x41, 0x00, 0xF7}, {0xB0, 64, 0x7F}}));
}

TEST(ProGuitarMidi, SquierUsesItsOwnId)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = guitar_at_rest();
    state.squier = true;
    midi.update(state, out);
    EXPECT_EQ(out.take().front(), (Bytes{0xF0, 0x08, 0x40, 0x08, 0x01, 1, 64, 0xF7}));
}

TEST(ProGuitarMidi, HatDirections)
{
    EXPECT_EQ(ProInstrumentMidi::hat(false, false, false, false), 8);
    EXPECT_EQ(ProInstrumentMidi::hat(true, false, false, false), 0);
    EXPECT_EQ(ProInstrumentMidi::hat(true, false, false, true), 1);
    EXPECT_EQ(ProInstrumentMidi::hat(false, false, false, true), 2);
    EXPECT_EQ(ProInstrumentMidi::hat(false, true, false, true), 3);
    EXPECT_EQ(ProInstrumentMidi::hat(false, true, false, false), 4);
    EXPECT_EQ(ProInstrumentMidi::hat(false, true, true, false), 5);
    EXPECT_EQ(ProInstrumentMidi::hat(false, false, true, false), 6);
    EXPECT_EQ(ProInstrumentMidi::hat(true, false, true, false), 7);
    // opposite directions cancel out
    EXPECT_EQ(ProInstrumentMidi::hat(true, true, true, true), 8);
}

// What's played reads back through MidiInput as the same guitar, like a real one's MIDI out would
TEST(ProGuitarMidi, ReadsBackAsTheSameGuitar)
{
    ProInstrumentMidi midi;
    MidiHarness h(false);
    auto play = [&](const uint8_t *data, uint8_t size) { h.feed(Bytes(data, data + size)); };
    auto state = guitar_at_rest();
    midi.update(state, play);
    EXPECT_TRUE(h.midi.has_midi_channel(MIDI_CHANNEL_PROGUITAR_MUSTANG));

    const uint8_t frets[6] = {0, 3, 5, 7, 12, 22};
    const uint8_t velocities[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x7F};
    for (uint8_t string = 0; string < 6; string++)
    {
        state.frets[string] = frets[string];
        state.velocities[string] = velocities[string];
    }
    ProInstrumentMidi::guitar_buttons(state.buttons, false, true, true, false, true, false, true, false, true,
                                      false, false, true);
    midi.update(state, play);
    for (uint8_t string = 0; string < 6; string++)
    {
        EXPECT_EQ(h.midi.pro_guitar_frets()[string], frets[string]) << int(string);
        EXPECT_EQ(h.midi.pro_guitar_string_velocities()[string], velocities[string]) << int(string);
        // and each string's note is held on its channel
        EXPECT_EQ(h.midi.read_midi_note(string, ProInstrumentMidi::OPEN_STRINGS[string] + frets[string]),
                  velocities[string])
            << int(string);
    }
    const ProGuitar_Sysex_Buttons_t &b = h.midi.pro_guitar_buttons();
    EXPECT_TRUE(b.b && b.x && b.back && b.guide && b.tilt);
    EXPECT_FALSE(b.a || b.y || b.start);
    EXPECT_EQ(b.dpad, 4);
}

// RPCS3 emulates the MIDI Pro Adapter (rpcs3/Emu/Io/RB3MidiKeyboard.cpp and RB3MidiGuitar.cpp), which is
// what this has to work with. These follow what its parse_midi_message and write_state do with each message.
namespace
{
struct Rpcs3Keyboard
{
    bool keys[25] = {};
    uint8_t velocities[25] = {};
    bool cross = false, circle = false, square = false, triangle = false, start = false, select = false;
    bool overdrive = false, up = false, down = false, left = false, right = false;
    uint16_t pitch_wheel = 0;

    void operator()(const uint8_t *msg, uint8_t size)
    {
        if (size == 3 && (msg[0] == 0x80 || msg[0] == 0x90))
        {
            const bool on = (msg[0] & 0x10) && msg[2];
            switch (msg[1])
            {
            case 44: cross = on; break;
            case 42: circle = on; break;
            case 39: square = on; break;
            case 37: triangle = on; break;
            case 46: start = on; break;
            case 36: select = on; break;
            case 45: overdrive = on; break;
            case 41: up = on; break;
            case 43: down = on; break;
            case 38: left = on; break;
            case 40: right = on; break;
            }
            if (msg[1] >= 48 && msg[1] < 48 + 25)
            {
                keys[msg[1] - 48] = on;
                velocities[msg[1] - 48] = msg[2];
            }
        }
        else if (size == 3 && msg[0] == 0xB0 && (msg[1] == 0x01 || msg[1] == 0x40))
        {
            overdrive = msg[2] > 40;
        }
        else if (size == 3 && msg[0] == 0xE0)
        {
            pitch_wheel = (msg[2] << 7) | msg[1];
        }
    }
    // what it reports as the touch strip, 0 untouched
    uint8_t slider() const
    {
        int pos = abs((pitch_wheel >> 6) - 0x80);
        return pos >= 5 ? (uint8_t)std::min(std::max(pos, 5), 0x75) : 0;
    }
};

struct Rpcs3Guitar
{
    uint8_t frets[6] = {};
    uint8_t velocities[6] = {};
    uint8_t dpad = 0;
    bool square = false, cross = false, circle = false, triangle = false, select = false, start = false, tilt = false;
    bool pedal = false;

    void operator()(const uint8_t *msg, uint8_t size)
    {
        static const uint8_t open[] = {0x40, 0x3B, 0x37, 0x32, 0x2D, 0x28};
        if (size == 8 && msg[0] == 0xF0 && msg[4] == 0x01 && msg[5] >= 1 && msg[5] <= 6)
        {
            frets[msg[5] - 1] = msg[6] - open[msg[5] - 1];
        }
        if (size == 8 && msg[0] == 0xF0 && msg[4] == 0x05)
        {
            uint8_t &velocity = velocities[msg[5] - 1];
            velocity = (msg[6] != 0 && msg[6] == velocity) ? msg[6] ^ 1 : msg[6];
        }
        if (size == 10 && msg[0] == 0xF0 && msg[4] == 0x08)
        {
            dpad = msg[7] & 0x0F;
            square = msg[5] & 0x01;
            cross = msg[5] & 0x02;
            circle = msg[5] & 0x04;
            triangle = msg[5] & 0x08;
            select = msg[6] & 0x01;
            start = msg[6] & 0x02;
            tilt = msg[7] & 0x40;
        }
        if (size == 3 && msg[0] == 0xB0 && msg[1] == 0x40)
        {
            pedal = msg[2] >= 40;
        }
    }
};
} // namespace

TEST(ProInstrumentRpcs3, KeyboardPlaysThroughTheEmulatedAdapter)
{
    ProInstrumentMidi midi;
    Rpcs3Keyboard rpcs3;
    auto state = keys_at_rest();
    state.keys = 1u << 0 | 1u << 7 | 1u << 24;
    state.velocities[0] = 0x11;
    state.velocities[7] = 0x22;
    state.velocities[24] = 0x33;
    state.buttons = ProInstrumentMidi::KeysCross | ProInstrumentMidi::KeysStart | ProInstrumentMidi::KeysDpadUp;
    state.touch = 0x40;
    midi.update(state, rpcs3);
    for (int key = 0; key < 25; key++)
    {
        EXPECT_EQ(rpcs3.keys[key], key == 0 || key == 7 || key == 24) << key;
    }
    EXPECT_EQ(rpcs3.velocities[0], 0x11);
    EXPECT_EQ(rpcs3.velocities[7], 0x22);
    EXPECT_EQ(rpcs3.velocities[24], 0x33);
    EXPECT_TRUE(rpcs3.cross && rpcs3.start && rpcs3.up);
    EXPECT_FALSE(rpcs3.circle || rpcs3.square || rpcs3.triangle || rpcs3.select || rpcs3.overdrive);
    EXPECT_EQ(rpcs3.slider(), 0x40);

    // every touch strip position reads back as itself
    for (uint8_t touch = ProInstrumentMidi::TOUCH_MIN; touch <= ProInstrumentMidi::TOUCH_MAX; touch++)
    {
        state.touch = touch;
        midi.update(state, rpcs3);
        EXPECT_EQ(rpcs3.slider(), touch);
    }
    state.touch = 0;
    midi.update(state, rpcs3);
    EXPECT_EQ(rpcs3.slider(), 0);

    // overdrive, from the button or the pedal
    state.buttons = ProInstrumentMidi::KeysOverdrive;
    midi.update(state, rpcs3);
    EXPECT_TRUE(rpcs3.overdrive);
    EXPECT_FALSE(rpcs3.cross);
    state.buttons = 0;
    midi.update(state, rpcs3);
    EXPECT_FALSE(rpcs3.overdrive);
    state.pedal = UINT16_MAX;
    midi.update(state, rpcs3);
    EXPECT_TRUE(rpcs3.overdrive);

    state.keys = 0;
    midi.update(state, rpcs3);
    for (bool key : rpcs3.keys)
    {
        EXPECT_FALSE(key);
    }
}

TEST(ProInstrumentRpcs3, GuitarPlaysThroughTheEmulatedAdapter)
{
    ProInstrumentMidi midi;
    Rpcs3Guitar rpcs3;
    auto state = guitar_at_rest();
    midi.update(state, rpcs3);
    EXPECT_EQ(rpcs3.dpad, 8);

    const uint8_t frets[6] = {1, 0, 5, 13, 17, 22};
    for (uint8_t string = 0; string < 6; string++)
    {
        state.frets[string] = frets[string];
        state.velocities[string] = 0x20 + string;
    }
    ProInstrumentMidi::guitar_buttons(state.buttons, true, false, true, false, false, true, false, false, false,
                                      true, false, true);
    state.pedal = true;
    midi.update(state, rpcs3);
    for (uint8_t string = 0; string < 6; string++)
    {
        EXPECT_EQ(rpcs3.frets[string], frets[string]) << int(string);
        EXPECT_EQ(rpcs3.velocities[string], 0x20 + string) << int(string);
    }
    EXPECT_TRUE(rpcs3.cross && rpcs3.square && rpcs3.start && rpcs3.tilt && rpcs3.pedal);
    EXPECT_FALSE(rpcs3.circle || rpcs3.triangle || rpcs3.select);
    EXPECT_EQ(rpcs3.dpad, 6);

    // picking the same string again is seen as another pick
    uint8_t before = rpcs3.velocities[2];
    state.velocities[2] ^= 1;
    midi.update(state, rpcs3);
    EXPECT_NE(rpcs3.velocities[2], before);
}

// RPCS3 only opens its MIDI port once a game starts, long after the instrument was plugged in
TEST(ProInstrumentRpcs3, ListenerStartingLateCatchesUpOnRefresh)
{
    ProInstrumentMidi keys;
    auto ignore = [](const uint8_t *, uint8_t) {};
    auto keys_state = keys_at_rest();
    keys.update(keys_state, ignore);
    Rpcs3Keyboard keyboard;
    // until it hears a pitch bend, it takes the strip as touched at its end
    EXPECT_EQ(keyboard.slider(), 0x75);
    keys.refresh(keyboard);
    EXPECT_EQ(keyboard.slider(), 0);
    EXPECT_FALSE(keyboard.overdrive);

    ProInstrumentMidi guitar;
    auto guitar_state = guitar_at_rest();
    guitar.update(guitar_state, ignore);
    guitar_state.frets[3] = 7;
    ProInstrumentMidi::guitar_buttons(guitar_state.buttons, false, false, false, false, false, false, false,
                                      true, false, false, false, false);
    guitar.update(guitar_state, ignore);
    Rpcs3Guitar rpcs3;
    guitar.refresh(rpcs3);
    EXPECT_EQ(rpcs3.frets[3], 7);
    EXPECT_EQ(rpcs3.dpad, 0);
}

TEST(ProInstrumentMidi, RefreshDoesNotPlayNotes)
{
    ProInstrumentMidi midi;
    Recorder out;
    auto state = keys_at_rest();
    state.keys = 1;
    state.velocities[0] = 0x40;
    midi.update(state, out);
    out.take();
    midi.refresh(out);
    for (const Bytes &message : out.take())
    {
        EXPECT_NE(message[0] & 0xF0, 0x90);
    }
}
