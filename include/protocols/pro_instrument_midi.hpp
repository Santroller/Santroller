#pragma once
#include <stdint.h>
#include <string.h>
#include "protocols/midi_output.hpp"

// The MIDI a Rock Band 3 Pro instrument sends from its own MIDI out, made from the state of one read over
// USB (or anything else that isn't MIDI), so a MIDI passthrough can pass it on the same way. It's what the
// MIDI Pro Adapter (and RPCS3's emulation of it, see rpcs3/Emu/Io/RB3Midi*.cpp) and MidiInput read back:
//
// Pro Keys, all on channel 1: keys 1 - 25 are notes 48 - 72 (C3 - C5), and the buttons are notes below
// them (see the KEYS_* notes). The pedal is the sustain pedal (CC 64), which the game takes as overdrive.
// The touch strip bends the pitch up, by as far along it as it is touched, so it rests in the middle.
//
// Pro Guitar: string 1 (high E) to 6 (low E) each play on their own channel (1 - 6). A pick sounds the
// note the string's fret makes until the string is picked again. Moving to another fret while it rings
// (a hammer-on, pull-off or slide) moves the note there, and letting go of the frets mutes it. Alongside that go
// the guitar's sysex, F0 08 40 <id> <type> ... F7, with id 08 for the Squier and 0A for the Mustang:
// type 01 is a fret change (string, note), 05 a pick (string, velocity) and 08 the buttons (four bytes, the
// first three laid out as ProGuitar_Sysex_Buttons_t, the adapter only takes it at that length). The pedal is
// the sustain pedal on channel 1.
class ProInstrumentMidi
{
public:
    static constexpr uint8_t KEYS = 25;
    static constexpr uint8_t PRO_KEYS_LOWEST_NOTE = 48;
    static constexpr uint8_t STRINGS = 6;
    static constexpr uint8_t SUSTAIN_PEDAL = 64;
    // Pro Keys buttons, as the MIDI Pro Adapter reads them
    static constexpr uint8_t KEYS_SELECT = 36;
    static constexpr uint8_t KEYS_TRIANGLE = 37;
    static constexpr uint8_t KEYS_DPAD_LEFT = 38;
    static constexpr uint8_t KEYS_SQUARE = 39;
    static constexpr uint8_t KEYS_DPAD_RIGHT = 40;
    static constexpr uint8_t KEYS_DPAD_UP = 41;
    static constexpr uint8_t KEYS_CIRCLE = 42;
    static constexpr uint8_t KEYS_DPAD_DOWN = 43;
    static constexpr uint8_t KEYS_CROSS = 44;
    static constexpr uint8_t KEYS_OVERDRIVE = 45;
    static constexpr uint8_t KEYS_START = 46;
    // KeysButton bit n is the note KEYS_BUTTON_NOTES[n]
    enum KeysButton : uint16_t
    {
        KeysSelect = 1 << 0,
        KeysTriangle = 1 << 1,
        KeysDpadLeft = 1 << 2,
        KeysSquare = 1 << 3,
        KeysDpadRight = 1 << 4,
        KeysDpadUp = 1 << 5,
        KeysCircle = 1 << 6,
        KeysDpadDown = 1 << 7,
        KeysCross = 1 << 8,
        KeysOverdrive = 1 << 9,
        KeysStart = 1 << 10,
    };
    static constexpr uint8_t KEYS_BUTTONS = 11;
    // where along the touch strip reads while it's touched, 0 when it isn't
    static constexpr uint8_t TOUCH_MIN = 0x05;
    static constexpr uint8_t TOUCH_MAX = 0x75;
    // String 1 (high E, E4) to string 6 (low E, E2), in standard tuning
    static constexpr uint8_t OPEN_STRINGS[STRINGS] = {64, 59, 55, 50, 45, 40};

    struct ProKeys
    {
        // bit n is key n + 1
        uint32_t keys;
        // per key, 1 - 127
        uint8_t velocities[KEYS];
        // 0 - 65535
        uint16_t pedal;
        // 0 while it isn't touched, otherwise TOUCH_MIN - TOUCH_MAX along it
        uint8_t touch;
        // KeysButton bits
        uint16_t buttons;
    };

    struct ProGuitar
    {
        // string 1 (high E) first, like the sysex
        uint8_t frets[STRINGS];
        // a change is a pick, even to the same strength (the guitar flips the lowest bit)
        uint8_t velocities[STRINGS];
        // laid out as the button sysex's three bytes
        uint8_t buttons[3];
        bool pedal;
        // ProGuitarSquier rather than ProGuitarMustang
        bool squier;
    };

    // Start again, as if from an instrument at rest that hasn't been read yet
    void reset() { m_started = false; }

    // emit(const uint8_t *message, uint8_t length) is called for each message that brings what's listening
    // up to date with state
    template <typename Emit>
    void update(const ProKeys &state, Emit &&emit)
    {
        if (!m_started)
        {
            // keys already held are played, everything else starts at rest
            m_keys = {};
            m_pedal = 0;
            m_bend = MIDI_OUTPUT_PITCH_BEND_CENTER;
            m_is_guitar = false;
            m_started = true;
        }
        uint32_t changed = state.keys ^ m_keys.keys;
        for (uint8_t key = 0; key < KEYS; key++)
        {
            if (!(changed & (1u << key)))
            {
                continue;
            }
            uint8_t note = PRO_KEYS_LOWEST_NOTE + key;
            if (state.keys & (1u << key))
            {
                uint8_t velocity = state.velocities[key] & 0x7F;
                send(emit, MIDI_STATUS_NOTE_ON, note, velocity ? velocity : 1);
            }
            else
            {
                send(emit, MIDI_STATUS_NOTE_OFF, note, 0);
            }
        }
        uint16_t buttons_changed = state.buttons ^ m_keys.buttons;
        for (uint8_t button = 0; button < KEYS_BUTTONS; button++)
        {
            if (buttons_changed & (1u << button))
            {
                bool held = state.buttons & (1u << button);
                send(emit, held ? MIDI_STATUS_NOTE_ON : MIDI_STATUS_NOTE_OFF, KEYS_SELECT + button, held ? 0x7F : 0);
            }
        }
        uint8_t pedal = (uint8_t)midi_scale(state.pedal, m_pedal, 7);
        if (pedal != m_pedal)
        {
            send(emit, MIDI_STATUS_CONTROL_CHANGE, SUSTAIN_PEDAL, pedal);
        }
        // the adapter reads how far the wheel is from the middle (in steps of 64) as where the strip is
        uint16_t bend = MIDI_OUTPUT_PITCH_BEND_CENTER;
        if (state.touch)
        {
            uint8_t touch = state.touch < TOUCH_MIN ? TOUCH_MIN : state.touch > TOUCH_MAX ? TOUCH_MAX : state.touch;
            bend = (uint16_t)((0x80 + touch) << 6);
        }
        if (bend != m_bend)
        {
            send(emit, MIDI_STATUS_PITCH_BEND, bend & 0x7F, bend >> 7);
            m_bend = bend;
        }
        m_keys = state;
        m_pedal = pedal;
    }

    template <typename Emit>
    void update(const ProGuitar &state, Emit &&emit)
    {
        if (!m_started)
        {
            // velocities hold the last pick, so they aren't picks yet. Frets and buttons are sent, so
            // whatever is listening knows where they are
            m_guitar = state;
            memset(m_guitar.frets, 0xFF, sizeof(m_guitar.frets));
            memset(m_guitar.buttons, 0xFF, sizeof(m_guitar.buttons));
            m_guitar.pedal = false;
            memset(m_sounding, NONE, sizeof(m_sounding));
            m_is_guitar = true;
            m_started = true;
        }
        const uint8_t id = state.squier ? 0x08 : 0x0A;
        for (uint8_t string = 0; string < STRINGS; string++)
        {
            uint8_t note = OPEN_STRINGS[string] + state.frets[string];
            if (state.frets[string] != m_guitar.frets[string])
            {
                const uint8_t fret[] = {0xF0, 0x08, 0x40, id, 0x01, (uint8_t)(string + 1), note, 0xF7};
                emit(fret, sizeof(fret));
                if (m_sounding[string] != NONE)
                {
                    release(string, emit);
                    if (state.frets[string])
                    {
                        send(emit, MIDI_STATUS_NOTE_ON | string, note, m_sounding_velocity[string]);
                        m_sounding[string] = note;
                    }
                }
            }
            uint8_t velocity = state.velocities[string] & 0x7F;
            if (velocity != m_guitar.velocities[string] && velocity)
            {
                const uint8_t pick[] = {0xF0, 0x08, 0x40, id, 0x05, (uint8_t)(string + 1), velocity, 0xF7};
                emit(pick, sizeof(pick));
                release(string, emit);
                send(emit, MIDI_STATUS_NOTE_ON | string, note, velocity);
                m_sounding[string] = note;
                m_sounding_velocity[string] = velocity;
            }
        }
        if (memcmp(state.buttons, m_guitar.buttons, sizeof(state.buttons)) != 0)
        {
            const uint8_t buttons[] = {0xF0, 0x08, 0x40, id, 0x08, (uint8_t)(state.buttons[0] & 0x7F),
                                       (uint8_t)(state.buttons[1] & 0x7F), (uint8_t)(state.buttons[2] & 0x7F), 0x00, 0xF7};
            emit(buttons, sizeof(buttons));
        }
        if (state.pedal != m_guitar.pedal)
        {
            send(emit, MIDI_STATUS_CONTROL_CHANGE, SUSTAIN_PEDAL, state.pedal ? 0x7F : 0);
        }
        m_guitar = state;
    }

    // Send the touch strip, pedal, frets and buttons again (not notes, that would play them again), for
    // whatever started listening since they last changed. RPCS3 opens its MIDI port when the game starts,
    // and until it hears otherwise takes the touch strip as touched at its end.
    template <typename Emit>
    void refresh(Emit &&emit)
    {
        if (!m_started)
        {
            return;
        }
        if (m_is_guitar)
        {
            const uint8_t id = m_guitar.squier ? 0x08 : 0x0A;
            for (uint8_t string = 0; string < STRINGS; string++)
            {
                const uint8_t fret[] = {0xF0, 0x08, 0x40, id, 0x01, (uint8_t)(string + 1),
                                        (uint8_t)(OPEN_STRINGS[string] + m_guitar.frets[string]), 0xF7};
                emit(fret, sizeof(fret));
            }
            const uint8_t buttons[] = {0xF0, 0x08, 0x40, id, 0x08, (uint8_t)(m_guitar.buttons[0] & 0x7F),
                                       (uint8_t)(m_guitar.buttons[1] & 0x7F), (uint8_t)(m_guitar.buttons[2] & 0x7F), 0x00, 0xF7};
            emit(buttons, sizeof(buttons));
            send(emit, MIDI_STATUS_CONTROL_CHANGE, SUSTAIN_PEDAL, m_guitar.pedal ? 0x7F : 0);
            return;
        }
        send(emit, MIDI_STATUS_PITCH_BEND, m_bend & 0x7F, m_bend >> 7);
        send(emit, MIDI_STATUS_CONTROL_CHANGE, SUSTAIN_PEDAL, m_pedal);
    }

    // Note offs for everything still sounding, for when the instrument goes away
    template <typename Emit>
    void release_all(Emit &&emit)
    {
        if (!m_started)
        {
            return;
        }
        for (uint8_t key = 0; key < KEYS; key++)
        {
            if (m_keys.keys & (1u << key))
            {
                send(emit, MIDI_STATUS_NOTE_OFF, PRO_KEYS_LOWEST_NOTE + key, 0);
            }
        }
        for (uint8_t button = 0; button < KEYS_BUTTONS; button++)
        {
            if (m_keys.buttons & (1u << button))
            {
                send(emit, MIDI_STATUS_NOTE_OFF, KEYS_SELECT + button, 0);
            }
        }
        m_keys = {};
        for (uint8_t string = 0; string < STRINGS; string++)
        {
            release(string, emit);
        }
        m_started = false;
    }

    // The three button sysex bytes: x a b y in the first, back start . . guide in the second, and the d-pad
    // hat (0 up, clockwise, 8 centred) with tilt at bit 6 in the third
    static void guitar_buttons(uint8_t (&out)[3], bool a, bool b, bool x, bool y, bool back, bool start,
                               bool guide, bool up, bool down, bool left, bool right, bool tilt)
    {
        out[0] = (x ? 0x01 : 0) | (a ? 0x02 : 0) | (b ? 0x04 : 0) | (y ? 0x08 : 0);
        out[1] = (back ? 0x01 : 0) | (start ? 0x02 : 0) | (guide ? 0x10 : 0);
        out[2] = hat(up, down, left, right) | (tilt ? 0x40 : 0);
    }

    static uint8_t hat(bool up, bool down, bool left, bool right)
    {
        if (up && down)
        {
            up = down = false;
        }
        if (left && right)
        {
            left = right = false;
        }
        if (up)
        {
            return right ? 1 : left ? 7 : 0;
        }
        if (down)
        {
            return right ? 3 : left ? 5 : 4;
        }
        return right ? 2 : left ? 6 : 8;
    }

private:
    static constexpr uint8_t NONE = 0xFF;


    template <typename Emit>
    static void send(Emit &emit, uint8_t status, uint8_t data1, uint8_t data2)
    {
        const uint8_t message[] = {status, data1, data2};
        emit(message, sizeof(message));
    }

    template <typename Emit>
    void release(uint8_t string, Emit &emit)
    {
        if (m_sounding[string] != NONE)
        {
            send(emit, MIDI_STATUS_NOTE_OFF | string, m_sounding[string], 0);
            m_sounding[string] = NONE;
        }
    }

    bool m_started = false;
    bool m_is_guitar = false;
    ProKeys m_keys = {};
    uint8_t m_pedal = 0;
    uint16_t m_bend = MIDI_OUTPUT_PITCH_BEND_CENTER;
    ProGuitar m_guitar = {};
    uint8_t m_sounding[STRINGS] = {NONE, NONE, NONE, NONE, NONE, NONE};
    // what each sounding note was picked with, for moving it to another fret
    uint8_t m_sounding_velocity[STRINGS] = {};
};
