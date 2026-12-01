// What a MIDI passthrough builds on: whole messages as USB MIDI packets, the ring passed on messages wait
// in, and MidiInput knowing whether any note is held.
#include <gtest/gtest.h>
#include "midi/midi_test_support.hpp"
#include "protocols/midi_output.hpp"

using namespace midi_test;

namespace
{
Bytes packets_for(uint8_t cable, const Bytes &message)
{
    uint8_t packets[(MIDI_RAW_MESSAGE_MAX / 3 + 1) * 4];
    uint8_t len = midi_usb_packets(message.data(), static_cast<uint8_t>(message.size()), cable, packets);
    return Bytes(packets, packets + len);
}

Bytes sysex(uint8_t data_bytes)
{
    Bytes message{0xF0};
    for (uint8_t i = 0; i < data_bytes; i++)
    {
        message.push_back(i);
    }
    message.push_back(0xF7);
    return message;
}

std::vector<Bytes> read_all(const MidiMessageRing &ring, uint32_t &cursor)
{
    std::vector<Bytes> out;
    uint8_t data[MIDI_RAW_MESSAGE_MAX];
    uint8_t len;
    while ((len = ring.read(cursor, data)))
    {
        out.emplace_back(data, data + len);
    }
    return out;
}
} // namespace

TEST(MidiPassthroughPackets, MatchTheSpec)
{
    const std::vector<Bytes> messages = {
        {0x90, 0x3C, 0x64}, {0x80, 0x3C, 0x00}, {0xA2, 0x3C, 0x10}, {0xB0, 0x07, 0x10}, {0xC0, 0x05},
        {0xD1, 0x40},       {0xE0, 0x00, 0x40}, {0xF8},             {0xFE},             {0xF6},
        {0xF1, 0x12},       {0xF3, 0x01},       {0xF2, 0x10, 0x20},
    };
    for (const Bytes &message : messages)
    {
        EXPECT_EQ(packets_for(1, message), usb_message(1, message)) << std::hex << int(message[0]);
    }
}

TEST(MidiPassthroughPackets, SysexOfEveryLength)
{
    // F0 + data + F7 up to the longest message MidiInput keeps
    for (uint8_t data_bytes = 0; data_bytes + 2 <= MIDI_RAW_MESSAGE_MAX; data_bytes++)
    {
        Bytes message = sysex(data_bytes);
        Bytes packets = packets_for(0, message);
        EXPECT_EQ(packets, usb_message(0, message)) << int(data_bytes);
        EXPECT_LE(packets.size(), (MIDI_RAW_MESSAGE_MAX / 3 + 1) * 4u);
    }
}

TEST(MidiPassthroughPackets, ParseBackToTheSameMessages)
{
    const std::vector<Bytes> messages = {{0x90, 0x3C, 0x64}, sysex(9), {0xC3, 0x01}, {0xF8}, sysex(30), {0x80, 0x3C, 0x00}};
    Bytes stream;
    for (const Bytes &message : messages)
    {
        Bytes packets = packets_for(0, message);
        stream.insert(stream.end(), packets.begin(), packets.end());
    }
    MidiHarness h(true);
    h.feed(stream);
    EXPECT_EQ(h.messages, messages);
}

TEST(MidiMessageRing, EachReaderSeesEverything)
{
    MidiMessageRing ring;
    uint32_t a = ring.head();
    uint32_t b = ring.head();
    const uint8_t on[] = {0x90, 0x3C, 0x64};
    const uint8_t clock[] = {0xF8};
    ring.push(on, sizeof(on));
    ring.push(clock, sizeof(clock));
    EXPECT_EQ(read_all(ring, a), (std::vector<Bytes>{{0x90, 0x3C, 0x64}, {0xF8}}));
    EXPECT_TRUE(read_all(ring, a).empty());
    EXPECT_EQ(read_all(ring, b), (std::vector<Bytes>{{0x90, 0x3C, 0x64}, {0xF8}}));
}

TEST(MidiMessageRing, PeekLeavesTheCursorAlone)
{
    MidiMessageRing ring;
    uint32_t cursor = ring.head();
    const uint8_t on[] = {0x90, 0x3C, 0x64};
    ring.push(on, sizeof(on));
    uint8_t data[MIDI_RAW_MESSAGE_MAX];
    uint32_t next;
    EXPECT_EQ(ring.peek(cursor, data, next), 3);
    EXPECT_EQ(ring.peek(cursor, data, next), 3);
    cursor = next;
    EXPECT_EQ(ring.peek(cursor, data, next), 0);
}

TEST(MidiMessageRing, WrapsAround)
{
    MidiMessageRing ring;
    uint32_t cursor = ring.head();
    Bytes message = sysex(20);
    // read as it goes, so it keeps up across many wraps
    for (int i = 0; i < 100; i++)
    {
        message[1] = static_cast<uint8_t>(i);
        ring.push(message.data(), static_cast<uint8_t>(message.size()));
        EXPECT_EQ(read_all(ring, cursor), (std::vector<Bytes>{message}));
    }
}

TEST(MidiMessageRing, ReaderThatFellBehindSkipsToNow)
{
    MidiMessageRing ring;
    uint32_t cursor = ring.head();
    Bytes message = sysex(20);
    for (int i = 0; i < 20; i++)
    {
        ring.push(message.data(), static_cast<uint8_t>(message.size()));
    }
    // it can't tell where a message starts in what was written over, so it drops the lot
    EXPECT_TRUE(read_all(ring, cursor).empty());
    const uint8_t on[] = {0x90, 0x3C, 0x64};
    ring.push(on, sizeof(on));
    EXPECT_EQ(read_all(ring, cursor), (std::vector<Bytes>{{0x90, 0x3C, 0x64}}));
}

TEST(MidiMessageRing, TooLongIsDropped)
{
    MidiMessageRing ring;
    uint32_t cursor = ring.head();
    Bytes message(MIDI_RAW_MESSAGE_MAX + 1, 0x01);
    message[0] = 0xF0;
    ring.push(message.data(), static_cast<uint8_t>(message.size()));
    EXPECT_EQ(ring.head(), cursor);
}

TEST(MidiHeldNotes, CountsHeldNotesOnEveryChannel)
{
    MidiHarness h(false);
    EXPECT_FALSE(h.midi.any_note_held());
    h.feed({0x90, 0x3C, 0x64, 0x91, 0x3C, 0x64});
    EXPECT_TRUE(h.midi.any_note_held());
    // a repeated note on doesn't count twice
    h.feed({0x90, 0x3C, 0x50});
    h.feed({0x80, 0x3C, 0x00});
    EXPECT_TRUE(h.midi.any_note_held());
    // a note on with no velocity is a note off
    h.feed({0x91, 0x3C, 0x00});
    EXPECT_FALSE(h.midi.any_note_held());
    // and a note off for a note that wasn't held changes nothing
    h.feed({0x80, 0x40, 0x00});
    EXPECT_FALSE(h.midi.any_note_held());
    h.feed({0x90, 0x40, 0x10});
    EXPECT_TRUE(h.midi.any_note_held());
}
