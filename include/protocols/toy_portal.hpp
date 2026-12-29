#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "enums.pb.h"
#include "protocols/g721.hpp"

// The portals of Skylanders, Disney Infinity and LEGO Dimensions. Messages are passed on without being looked into,
// so the portal plugged in has to be the one the game wants.
inline bool is_toy_portal(SubType subtype)
{
    return subtype == Skylanders || subtype == DisneyInfinity || subtype == LegoDimensions;
}

// Skylanders portals all speak the same protocol: a letter saying what the message is, then its parameters. Only
// what goes around it changes between consoles, so a portal made for one can be passed on to another as it is.
// An Xbox 360 portal puts 0B 14 in front, and an Xbox One portal sends it as GIP message 0x21. The one for
// everything else is HID, with messages in its input reports and in output reports over the control endpoint.
//
// The other two have the same framing around their own protocols, which start with a byte for the direction and the
// length of what follows, and end in a checksum. On a 360 the second byte in front is different for each. Their messages are 32 bytes and HID ones go to the interrupt OUT
// endpoint. A 360 packet has no room for the last two, which are past the end of any real message.
constexpr size_t SKYLANDERS_MESSAGE_SIZE = 30;
constexpr size_t TOY_PORTAL_MESSAGE_SIZE = 32;
inline size_t toy_portal_message_size(SubType subtype)
{
    return subtype == Skylanders ? SKYLANDERS_MESSAGE_SIZE : TOY_PORTAL_MESSAGE_SIZE;
}
constexpr uint8_t TOY_PORTAL_GIP_COMMAND = 0x21;
constexpr size_t TOY_PORTAL_X360_SIZE = 32;
constexpr size_t TOY_PORTAL_HID_SIZE = 32;
constexpr uint8_t SKYLANDERS_HID_EP_SIZE = 64;
constexpr uint8_t TOY_PORTAL_HID_EP_SIZE = 32;

// The HID portals' own: 32 vendor defined bytes each way, without report ids
static const uint8_t desc_hid_report_toy_portal[] = {
    0x06, 0x00, 0xFF, // Usage Page (Vendor)
    0x09, 0x01,       // Usage (1)
    0xA1, 0x01,       // Collection (Application)
    0x19, 0x01,       //   Usage Minimum (1)
    0x29, 0x40,       //   Usage Maximum (64)
    0x15, 0x00,       //   Logical Minimum (0)
    0x26, 0xFF, 0x00, //   Logical Maximum (255)
    0x75, 0x08,       //   Report Size (8)
    0x95, 0x20,       //   Report Count (32)
    0x81, 0x00,       //   Input
    0x19, 0x01,       //   Usage Minimum (1)
    0x29, 0x40,       //   Usage Maximum (64)
    0x91, 0x00,       //   Output
    0xC0,             // End Collection
};

struct ToyPortalMessage
{
    uint8_t data[TOY_PORTAL_MESSAGE_SIZE];
};

// Pads out a message shorter than the rest, and leaves off anything past the end
inline ToyPortalMessage toy_portal_message(SubType type, const uint8_t *data, size_t len)
{
    ToyPortalMessage message = {};
    const size_t size = toy_portal_message_size(type);
    memcpy(message.data, data, len < size ? len : size);
    return message;
}
inline ToyPortalMessage skylanders_message(const uint8_t *data, size_t len)
{
    return toy_portal_message(Skylanders, data, len);
}

// What follows the 0B on a 360. Skylanders and LEGO Dimensions are from captures of real portals, and Disney Infinity
// is what https://github.com/FromDarkHell/EmuToLife uses
inline uint8_t toy_portal_x360_tag(SubType type)
{
    return type == Skylanders ? 0x14 : type == LegoDimensions ? 0x16 : 0x15;
}

// False for anything else a portal sends (0B 17 is audio, and 00 14 a controller's inputs)
inline bool is_toy_portal_x360(SubType type, const uint8_t *report, size_t len)
{
    return len > 2 && report[0] == 0x0B && report[1] == toy_portal_x360_tag(type);
}

inline void toy_portal_to_x360(SubType type, const ToyPortalMessage &message, uint8_t (&report)[TOY_PORTAL_X360_SIZE])
{
    report[0] = 0x0B;
    report[1] = toy_portal_x360_tag(type);
    memcpy(report + 2, message.data, sizeof(report) - 2);
}

inline void toy_portal_to_hid(const ToyPortalMessage &message, uint8_t (&report)[TOY_PORTAL_HID_SIZE])
{
    static_assert(sizeof(report) == sizeof(message.data));
    memcpy(report, message.data, sizeof(report));
}

// How the speaker's audio is sent. Everything but the Xbox One is 8 kHz: a HID portal takes 16 bit samples on its
// OUT endpoint, and a 360 portal 4 bit G.721 (two samples to a byte, the low half first) after 0B 17 on the endpoint
// its messages use. An Xbox One portal takes 24 kHz 16 bit samples as GIP audio on an isochronous endpoint.
constexpr size_t SKYLANDERS_HID_AUDIO_SAMPLES = SKYLANDERS_HID_EP_SIZE / 2;
constexpr size_t SKYLANDERS_X360_AUDIO_SIZE = TOY_PORTAL_X360_SIZE - 2;

// An Xbox One portal's audio: a packet every ms, of a GIP header then samples
constexpr size_t SKYLANDERS_GIP_AUDIO_HEADER = 4;
constexpr size_t SKYLANDERS_GIP_AUDIO_SIZE = 24 * 2;
constexpr size_t SKYLANDERS_GIP_AUDIO_EP_SIZE = 64;
constexpr uint8_t SKYLANDERS_GIP_AUDIO_COMMAND = 0x60;
constexpr uint8_t SKYLANDERS_GIP_AUDIO_CONTROL = 0x08;
// Audio control that sets the formats: nothing from the portal, and 24 kHz mono to it
constexpr uint8_t SKYLANDERS_GIP_AUDIO_FORMAT[] = {0x02, 0x00, 0x09};

// How many bytes of audio follow the header in what a 360 portal is sent, 0 for anything else
inline size_t skylanders_x360_audio(const uint8_t *report, size_t len)
{
    return len > 2 && report[0] == 0x0B && report[1] == 0x17 ? len - 2 : 0;
}

// The speaker's audio on its way to a portal, kept as it arrived and only converted if the portal it goes to
// takes something else. Only goes to a portal that has said its speaker is on, as older ones without a speaker
// may take whatever is sent to them for a message, and one that starts with 'W' writes to a figure.
class PortalAudio
{
public:
    enum class Format : uint8_t
    {
        Pcm,
        G721,
        Pcm24k
    };
    // 64ms. Samples are counted at 8 kHz whatever they're kept as, so one of these is three at 24 kHz
    static constexpr size_t CAPACITY_SAMPLES = 512;

    // From the messages each way: the game asking for the speaker, and what the portal said to that
    void requested(bool on);
    void answered(bool on);
    bool playing() const { return m_state == State::On; }
    void clear();

    // Whether this much more fits, always true when it would only be dropped
    bool has_room(Format format, size_t len) const;
    // Takes all of it or, when it doesn't fit, none
    void push(Format format, const uint8_t *data, size_t len);

    // Samples ready to go to the portal
    size_t samples() const { return playing() ? stored_samples() : 0; }
    // Return false, taking nothing, when there isn't that much
    bool read_pcm(int16_t *out, size_t count);
    bool read_g721(uint8_t *out, size_t len);
    // Three times count samples at 24 kHz, which are as they arrived if that's what they arrived as
    bool read_pcm_24k(int16_t *out, size_t count);

private:
    enum class State : uint8_t
    {
        Off,
        Requested,
        On
    };
    static constexpr size_t capacity(Format format)
    {
        return format == Format::Pcm ? CAPACITY_SAMPLES * 2 : format == Format::G721 ? CAPACITY_SAMPLES / 2
                                                                                     : CAPACITY_SAMPLES * 6;
    }
    size_t stored_samples() const { return m_count * CAPACITY_SAMPLES / capacity(m_format); }
    uint8_t take();
    int16_t take_sample();
    // One at 8 kHz, from either kind of 16 bit samples
    int16_t take_8k();

    uint8_t m_data[CAPACITY_SAMPLES * 6];
    uint16_t m_head = 0;
    uint16_t m_count = 0;
    Format m_format = Format::Pcm;
    State m_state = State::Off;
    G721State m_codec;
    // The last sample read at 24 kHz, which the next is on a line from
    int16_t m_last = 0;
};

// Carries messages between a portal plugged into the USB host and the one being emulated. Both ends run from
// the main loop.
class ToyPortalLink
{
public:
    explicit ToyPortalLink(SubType type = Skylanders) : m_type(type) {}
    SubType type() const { return m_type; }
    size_t message_size() const { return toy_portal_message_size(m_type); }

    void send(const uint8_t *data, size_t len) { send(toy_portal_message(m_type, data, len)); }
    void receive(const uint8_t *data, size_t len) { receive(toy_portal_message(m_type, data, len)); }
    // From the game, and from the portal. For Skylanders, these keep the audio in step with the speaker being turned on and off
    void send(const ToyPortalMessage &message)
    {
        if (m_type == Skylanders && message.data[0] == 'M')
        {
            audio.requested(message.data[1]);
        }
        to_portal.push(message);
    }
    void receive(const ToyPortalMessage &message)
    {
        if (m_type == Skylanders && message.data[0] == 'M')
        {
            audio.answered(message.data[1]);
        }
        from_portal.push(message);
    }
    // The same from a 360 game or portal, with what goes in front. Return false if it isn't a message
    bool send_x360(const uint8_t *report, size_t len)
    {
        if (!is_toy_portal_x360(m_type, report, len))
        {
            return false;
        }
        send(report + 2, len - 2);
        return true;
    }
    bool receive_x360(const uint8_t *report, size_t len)
    {
        if (!is_toy_portal_x360(m_type, report, len))
        {
            return false;
        }
        receive(report + 2, len - 2);
        return true;
    }
    // A console has just started using the portal, so what was going on before is out of date
    void restart()
    {
        from_portal.clear();
        audio.requested(false);
    }

    class Queue
    {
    public:
        static constexpr size_t CAPACITY = 8;
        // Portals repeat their status and games ask again, so the oldest is the one to lose when full
        void push(const ToyPortalMessage &message)
        {
            if (m_count == CAPACITY)
            {
                pop();
            }
            m_messages[(m_head + m_count) % CAPACITY] = message;
            m_count++;
        }
        const ToyPortalMessage *front() const { return m_count ? &m_messages[m_head] : nullptr; }
        void pop()
        {
            if (m_count)
            {
                m_head = (m_head + 1) % CAPACITY;
                m_count--;
            }
        }
        void clear() { m_count = 0; }
        bool full() const { return m_count == CAPACITY; }

    private:
        ToyPortalMessage m_messages[CAPACITY];
        uint8_t m_head = 0;
        uint8_t m_count = 0;
    };
    Queue to_portal;
    Queue from_portal;
    PortalAudio audio;

private:
    const SubType m_type;
};
