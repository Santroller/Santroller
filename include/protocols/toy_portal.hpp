#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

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

// Carries messages between a portal plugged into the USB host and the one being emulated. Both ends run from
// the main loop.
class ToyPortalLink
{
public:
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
};
