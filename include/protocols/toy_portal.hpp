#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "protocols/g721.hpp"

// Skylanders portals all speak the same protocol: a letter saying what the message is, then its parameters. Only
// what goes around it changes between consoles, so a portal made for one can be passed on to another as it is.
// An Xbox 360 portal puts 0B 14 in front, and an Xbox One portal sends it as GIP message 0x21. The one for
// everything else is HID, with messages in its input reports and in output reports over the control endpoint.
constexpr size_t SKYLANDERS_MESSAGE_SIZE = 30;
constexpr uint8_t SKYLANDERS_GIP_COMMAND = 0x21;
constexpr size_t SKYLANDERS_X360_SIZE = 2 + SKYLANDERS_MESSAGE_SIZE;
constexpr size_t SKYLANDERS_HID_SIZE = 32;
constexpr uint8_t SKYLANDERS_HID_EP_SIZE = 64;

// The HID portal's own: 32 vendor defined bytes each way, without report ids
static const uint8_t desc_hid_report_skylanders[] = {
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

struct SkylandersMessage
{
    uint8_t data[SKYLANDERS_MESSAGE_SIZE];
};

// Pads out a message shorter than the rest, and leaves off anything past the end
inline SkylandersMessage skylanders_message(const uint8_t *data, size_t len)
{
    SkylandersMessage message = {};
    memcpy(message.data, data, len < SKYLANDERS_MESSAGE_SIZE ? len : SKYLANDERS_MESSAGE_SIZE);
    return message;
}

// Returns false for anything else the portal sends (0B 17 is audio, and 00 14 a controller's inputs)
inline bool skylanders_from_x360(const uint8_t *report, size_t len, SkylandersMessage &message)
{
    if (len <= 2 || report[0] != 0x0B || report[1] != 0x14)
    {
        return false;
    }
    message = skylanders_message(report + 2, len - 2);
    return true;
}

inline void skylanders_to_x360(const SkylandersMessage &message, uint8_t (&report)[SKYLANDERS_X360_SIZE])
{
    report[0] = 0x0B;
    report[1] = 0x14;
    memcpy(report + 2, message.data, SKYLANDERS_MESSAGE_SIZE);
}

inline void skylanders_to_hid(const SkylandersMessage &message, uint8_t (&report)[SKYLANDERS_HID_SIZE])
{
    memset(report, 0, sizeof(report));
    memcpy(report, message.data, SKYLANDERS_MESSAGE_SIZE);
}

// How the speaker's audio is sent. Everything but the Xbox One is 8 kHz: a HID portal takes 16 bit samples on its
// OUT endpoint, and a 360 portal 4 bit G.721 (two samples to a byte, the low half first) after 0B 17 on the endpoint
// its messages use. An Xbox One portal takes 24 kHz 16 bit samples as GIP audio on an isochronous endpoint.
constexpr size_t SKYLANDERS_HID_AUDIO_SAMPLES = SKYLANDERS_HID_EP_SIZE / 2;
constexpr size_t SKYLANDERS_X360_AUDIO_SIZE = SKYLANDERS_X360_SIZE - 2;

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
    // From the game, and from the portal. These keep the audio in step with the speaker being turned on and off
    void send(const SkylandersMessage &message)
    {
        if (message.data[0] == 'M')
        {
            audio.requested(message.data[1]);
        }
        to_portal.push(message);
    }
    void receive(const SkylandersMessage &message)
    {
        if (message.data[0] == 'M')
        {
            audio.answered(message.data[1]);
        }
        from_portal.push(message);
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
        void push(const SkylandersMessage &message)
        {
            if (m_count == CAPACITY)
            {
                pop();
            }
            m_messages[(m_head + m_count) % CAPACITY] = message;
            m_count++;
        }
        const SkylandersMessage *front() const { return m_count ? &m_messages[m_head] : nullptr; }
        void pop()
        {
            if (m_count)
            {
                m_head = (m_head + 1) % CAPACITY;
                m_count--;
            }
        }
        void clear() { m_count = 0; }

    private:
        SkylandersMessage m_messages[CAPACITY];
        uint8_t m_head = 0;
        uint8_t m_count = 0;
    };
    Queue to_portal;
    Queue from_portal;
    PortalAudio audio;
};
