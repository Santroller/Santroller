#pragma once
#include <stdint.h>
#include <string.h>

#include <cstdio>
#include <vector>

#include "ps3.hpp"
#include "xgip_protocol.h"

enum XboxResult
{
    /// <summary>The packet was processed successfully.</summary>
    Success,
    /// <summary>More packet data is incoming and needs to be received.</summary>
    Pending,
    /// <summary>The device was disconnected.</summary>
    Disconnected,
    /// <summary>The packet contains an invalid message.</summary>
    InvalidMessage,
    /// <summary>The device being connected is not supported.</summary>
    UnsupportedDevice,
};
typedef struct
{
    uint16_t length;
    uint16_t major_version;
    uint16_t minor_version;
    uint16_t reserved1;
    uint16_t reserved2;
    uint16_t reserved3;
    uint16_t reserved4;
    uint16_t total_size;
} __attribute__((packed)) BinaryMetadataHeader;
typedef struct
{
    uint16_t length;
    uint16_t firmware_versions_offset;
    uint16_t audio_formats_offset;
    uint16_t in_commands_offset;
    uint16_t out_commands_offset;
    uint16_t preferred_types_offset;
    uint16_t interfaces_offset;
    uint16_t hid_descriptor_offset;
    uint16_t reserved1;
    uint16_t reserved2;
    uint16_t reserved3;
} __attribute__((packed)) BinaryDeviceMetadata;
typedef struct
{
    uint8_t sync : 1;
    uint8_t guide : 1;
    uint8_t start : 1; // menu
    uint8_t back : 1;  // view

    uint8_t a : 1;
    uint8_t b : 1;
    uint8_t x : 1;
    uint8_t y : 1;

    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;

    uint8_t leftShoulder : 1;
    uint8_t rightShoulder : 1;
    uint8_t leftThumbClick : 1;
    uint8_t rightThumbClick : 1;

    uint16_t leftTrigger;
    uint16_t rightTrigger;

    int16_t leftStickX;
    int16_t leftStickY;
    int16_t rightStickX;
    int16_t rightStickY;
    uint8_t consoleFunctions[18];
} __attribute__((packed)) XboxOneGamepad_Data_t;

// A wheel's report, from the Linux xbox_gip driver, a Thrustmaster 458, a G920 (as sonik-br's
// xid_wheel_adapter reads it) and sonik-br's pico_gip_wheel_poc (MIT, from the lgff wheel adapter's
// DriveHub captures), which agree. The buttons are a gamepad's, with the paddles on the shoulder buttons.
// The ranges are whatever the wheel's capabilities (0x21) say, a G920's steering is 16 bit and its
// pedals 8 bit. Everything after the gear is the same in every capture.
typedef struct
{
    uint8_t sync : 1;
    uint8_t guide : 1;
    uint8_t start : 1; // menu
    uint8_t back : 1;  // view

    uint8_t a : 1;
    uint8_t b : 1;
    uint8_t x : 1;
    uint8_t y : 1;

    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;

    uint8_t leftShoulder : 1;
    uint8_t rightShoulder : 1;
    uint8_t leftThumbClick : 1;
    uint8_t rightThumbClick : 1;

    // 0x8000 in the middle
    uint16_t steering;
    uint16_t accelerator;
    uint16_t brake;
    uint16_t clutch;
    uint8_t handbrake;
    // 0xE0 and the number of gears with an H shifter, without one the gear is ignored. Some other high
    // nibbles stop all input on the console
    uint8_t shifter;
    // 1 - 6, 0 in neutral and -1 in reverse
    int8_t gear;
    uint8_t unknown[3];

    uint8_t : 3;
    uint8_t hasPower : 1;
    uint8_t handbrakeConnected : 1;
    uint8_t clutchConnected : 1;
    uint8_t brakeConnected : 1;
    uint8_t acceleratorConnected : 1;
} __attribute__((packed)) XboxOneWheel_Data_t;
static_assert(sizeof(XboxOneWheel_Data_t) == 17, "The wheel descriptor's input report is 17 bytes");

// A G920 at rest, with its 6 speed shifter
inline void xbox_one_wheel_rest(XboxOneWheel_Data_t &wheel)
{
    wheel.steering = 0x8000;
    wheel.shifter = 0xE6;
    wheel.unknown[0] = 0xC8;
    wheel.unknown[2] = 0xFF;
    wheel.hasPower = true;
    wheel.handbrakeConnected = true;
    wheel.clutchConnected = true;
    wheel.brakeConnected = true;
    wheel.acceleratorConnected = true;
}

// The wheel's reply (0x21) to the console's capability query (a non internal 0x0A, 00): the bits of
// steering, accelerator, brake, clutch and handbrake (0 hides it), then 0x0E 0x01, the rotation range
// in degrees, force feedback (bit 0) and 0x48. A G920 without force feedback yet.
static const uint8_t xbox_one_wheel_capabilities[] = {16, 8, 8, 8, 0, 0x0E, 0x01, 900 & 0xFF, 900 >> 8, 0x00, 0x48};

typedef struct
{
    uint8_t sync : 1;
    uint8_t guide : 1;
    uint8_t start : 1; // menu
    uint8_t back : 1;  // view

    uint8_t a : 1; // green
    uint8_t b : 1; // red
    uint8_t x : 1; // blue
    uint8_t y : 1; // yellow

    uint8_t dpadUp : 1;   // dpadStrumUp
    uint8_t dpadDown : 1; // dpadStrumDown
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;

    uint8_t leftShoulder : 1; // orange
    uint8_t rightShoulder : 1;
    uint8_t solo : 1; // leftThumbClick
    uint8_t : 1;

    uint8_t tilt;
    uint8_t whammy;
    uint8_t pickup;

    uint8_t green : 1;
    uint8_t red : 1;
    uint8_t yellow : 1;
    uint8_t blue : 1;
    uint8_t orange : 1;
    uint8_t : 3;

    uint8_t soloGreen : 1;
    uint8_t soloRed : 1;
    uint8_t soloYellow : 1;
    uint8_t soloBlue : 1;
    uint8_t soloOrange : 1;
    uint8_t : 3;

    uint8_t autocalLight;
    uint16_t autocalAudio;
    int16_t joystickX;
    int16_t joystickY;

    uint8_t consoleFunctions[18];
} __attribute__((packed)) XboxOneRockBandGuitar_Data_t;

typedef struct
{
    uint8_t sync : 1;
    uint8_t guide : 1;
    uint8_t start : 1; // menu
    uint8_t back : 1;  // view

    uint8_t a : 1; // green
    uint8_t b : 1; // red
    uint8_t x : 1; // blue
    uint8_t y : 1; // yellow

    uint8_t dpadUp : 1;   // dpadStrumUp
    uint8_t dpadDown : 1; // dpadStrumDown
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;

    uint8_t leftShoulder : 1; // orange
    uint8_t : 1;
    uint8_t solo : 1; // leftThumbClick
    uint8_t : 1;

    uint8_t tilt;
    uint8_t lowEFret;
    uint8_t aFret;

    uint8_t dFret;
    uint8_t gFret;
    uint8_t bFret;
    uint8_t highEFret;

    uint8_t unknown[1];
} __attribute__((packed)) XboxOneRockBandProGuitar_Data_t;

typedef struct
{
    uint8_t sync : 1;
    uint8_t guide : 1;
    uint8_t start : 1; // menu
    uint8_t back : 1;  // view

    uint8_t a : 1; // green
    uint8_t b : 1; // red
    uint8_t x : 1; // blue
    uint8_t y : 1; // yellow

    uint8_t dpadUp : 1;   // dpadStrumUp
    uint8_t dpadDown : 1; // dpadStrumDown
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;

    uint8_t leftShoulder : 1; // orange
    uint8_t : 1;

    uint8_t solo : 1; // leftThumbClick
    uint8_t : 1;

    uint8_t key8 : 1;
    uint8_t key7 : 1;
    uint8_t key6 : 1;
    uint8_t key5 : 1;
    uint8_t key4 : 1;
    uint8_t key3 : 1;
    uint8_t key2 : 1;
    uint8_t key1 : 1;

    uint8_t key16 : 1;
    uint8_t key15 : 1;
    uint8_t key14 : 1;
    uint8_t key13 : 1;
    uint8_t key12 : 1;
    uint8_t key11 : 1;
    uint8_t key10 : 1;
    uint8_t key9 : 1;

    uint8_t key24 : 1;
    uint8_t key23 : 1;
    uint8_t key22 : 1;
    uint8_t key21 : 1;
    uint8_t key20 : 1;
    uint8_t key19 : 1;
    uint8_t key18 : 1;
    uint8_t key17 : 1;

    union {
        struct
        {
            uint8_t velocity1 : 7;
            uint8_t key25 : 1;

            uint8_t velocity2 : 7;
            uint8_t : 1;

            uint8_t velocity3 : 7;
            uint8_t : 1;

            uint8_t velocity4 : 7;
            uint8_t : 1;

            uint8_t velocity5 : 7;
            uint8_t : 1;
        };
        uint8_t velocities[5];
    };

    uint8_t : 7;
    uint8_t overdrive : 1;
    uint8_t pedalAnalog : 7;
    uint8_t pedalDigital : 1;

    uint8_t touchPad : 7;
    uint8_t : 1;

    uint8_t pedalConnection : 1; // If this matches PS3 MPA behavior, always 0 with the MIDI Pro Adapter
    uint8_t : 7;
} __attribute__((packed)) XboxOneRockBandKeyboard_Data_t;

typedef struct
{
    uint8_t sync : 1;
    uint8_t guide : 1;
    uint8_t start : 1; // menu
    uint8_t back : 1;  // view

    uint8_t a : 1; // green
    uint8_t b : 1; // red
    uint8_t x : 1; // blue
    uint8_t y : 1; // yellow

    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;

    uint8_t leftShoulder : 1;  // kick1
    uint8_t rightShoulder : 1; // kick2
    uint8_t : 1;
    uint8_t : 1;

    uint8_t yellowVelocity : 4;
    uint8_t redVelocity : 4;
    uint8_t greenVelocity : 4;
    uint8_t blueVelocity : 4;

    uint8_t blueCymbalVelocity : 4;
    uint8_t yellowCymbalVelocity : 4;
    uint8_t : 4;
    uint8_t greenCymbalVelocity : 4;
    uint8_t unknown[4];
    // IConsoleFunctionMap extension, which MS-GIPUSB places directly after the standard payload
    uint8_t consoleFunctions[18];
} __attribute__((packed)) XboxOneRockBandDrums_Data_t;
// Must match the 0x20 message length declared in xb1_descriptor_drum
static_assert(sizeof(XboxOneRockBandDrums_Data_t) == 0x1C, "Xbox One drum input report size must match descriptor");

// This isnt actually real but by doing this we can get some sane gamepad mappings in turntable mode
typedef struct
{
    uint8_t sync : 1;
    uint8_t guide : 1;
    uint8_t start : 1; // menu
    uint8_t back : 1;  // view

    uint8_t a : 1;
    uint8_t b : 1;
    uint8_t x : 1;
    uint8_t y : 1;

    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;

    uint8_t : 4;

    uint16_t leftTrigger;
    uint16_t rightTrigger;

    uint16_t leftGreen : 1;
    uint16_t leftRed : 1;
    uint16_t leftBlue : 1;
    uint16_t : 13;

    uint16_t rightGreen : 1;
    uint16_t rightRed : 1;
    uint16_t rightBlue : 1;
    uint16_t : 13;

    int16_t leftTableVelocity;
    int16_t rightTableVelocity;
    int16_t effectsKnob;
    int16_t crossfader;
} __attribute__((packed)) XboxOneDJHTurntable_Data_t;

typedef struct
{
    PS3GHLGuitar_Data_t report;
} __attribute__((packed)) XboxOneGHLGuitar_Data_t;
typedef struct
{
    XboxOneGHLGuitar_Data_t guitar;
    XboxOneGamepad_Data_t gamepad;
} __attribute__((packed)) XboxOneGHLGuitarWithGamepad_Data_t;

typedef struct
{
    uint8_t sub_command;
    uint8_t data[7];
} __attribute__((packed)) XboxOneGHLGuitar_Output_t;

typedef struct
{
    uint8_t data[1024];
} __attribute__((packed)) GipPacket_t;

typedef struct
{
    uint8_t unk1;
    uint8_t innerCommand;
    uint8_t innerClient : 4;
    uint8_t innerNeedsAck : 1;
    uint8_t innerInternal : 1;
    uint8_t innerChunkStart : 1;
    uint8_t innerChunked : 1;
    uint16_t bytesReceived;
    uint16_t unk2;
    uint16_t remainingBuffer;
} __attribute__((packed)) Gip_Ack_t;
typedef struct
{
} __attribute__((packed)) Gip_DeviceDescriptorRequest_t;
typedef struct
{
    uint8_t unk1;
    uint8_t unk2;
} __attribute__((packed)) Gip_Auth_Done_t;
typedef struct
{
    uint8_t unk;
    uint8_t mode;
    uint8_t brightness;
} __attribute__((packed)) Gip_Led_On_t;
typedef struct
{
    uint8_t sync : 1;
    uint8_t guide : 1;
    uint8_t start : 1; // menu
    uint8_t back : 1;  // view
} __attribute__((packed)) XboxOneInputHeader_Data_t;

typedef struct
{
    bool pressed : 1;
    uint8_t : 7;
    uint8_t keycode;
} __attribute__((packed)) GipKeystroke_t;

typedef struct
{
    uint8_t subcommand;
} __attribute__((packed)) GipPowerMode_t;

typedef struct
{
    uint8_t subCommand; // Assumed based on the descriptor reporting a larger max length than what this uses
    uint8_t flags;
    uint8_t leftTrigger;
    uint8_t rightTrigger;
    uint8_t leftMotor;
    uint8_t rightMotor;
    uint8_t duration; // in deciseconds?
    uint8_t delay;    // in deciseconds?
    uint8_t repeat;   // in deciseconds?
} __attribute__((packed)) GipRumble_t;

enum class GipLegacyWirelessDeviceType : uint8_t
{
    Guitar = 0x01,
    Drums = 0x02,
    // Not sent by the real adapter. Input reports carry this for a slot that has emptied, as with the gamepad
    // descriptor, GameInput on Xbox only passes 0x20 reports on to games, so 0x23 disconnects never arrive
    Empty = 0xFF,
};

typedef struct
{
    uint16_t buttons;
    uint8_t user_index;
    uint8_t device_type;
    union {
        uint8_t guitar_data[10];
        uint8_t drums_data[6];
        uint8_t raw[10];
    };
} __attribute__((packed)) GipLegacyWirelessReport_t;

typedef struct
{
    uint8_t user_index;
    uint8_t device_type;
    uint16_t vendor_id; // big-endian
    uint8_t unk;        // 0x00
    uint8_t xinput_subtype;
    uint16_t name[7]; // wide string: L"guitar" or L"drums"
} __attribute__((packed)) GipLegacyWirelessDeviceInfo_t;

typedef struct
{
    uint8_t user_index;
} __attribute__((packed)) GipLegacyWirelessDisconnect_t;
