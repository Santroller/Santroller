#pragma once
#include <stdint.h>
#include <string.h>

#include "config.pb.h"

// The Bluetooth portal and gamepad that came with Skylanders Trap Team for tablets. Neither is HID: both send
// 20 byte notifications on a characteristic of their own (533e15xx-3abe-f33f-cd00-594e8b0a8ea3, the same family as
// the Guitar Hero Live iOS guitar). Layouts are from https://github.com/dasilvacontin/SkylandersGamePadEnabler,
// https://github.com/Elumi-Lune/skylanders-bluetooth-bridge and https://github.com/PAK-VIN/PortalSDK
constexpr uint8_t SKYLANDERS_BLE_SIZE = 20;

// The last byte of the xx above, the one before it is always 15
constexpr uint8_t SKYLANDERS_BLE_PORTAL_SERVICE = 0x30;
constexpr uint8_t SKYLANDERS_BLE_GAMEPAD_SERVICE = 0x31;
constexpr uint8_t SKYLANDERS_BLE_GAMEPAD_IN = 0x41;
constexpr uint8_t SKYLANDERS_BLE_PORTAL_IN = 0x42;
constexpr uint8_t SKYLANDERS_BLE_PORTAL_OUT = 0x43;

// Whether an advertised service is one of theirs. Both the full UUID and just its 16 bits have been seen
inline bool skylanders_ble_service(uint16_t uuid)
{
    return uuid == (0x1500 | SKYLANDERS_BLE_PORTAL_SERVICE) || uuid == (0x1500 | SKYLANDERS_BLE_GAMEPAD_SERVICE);
}

// uuid is little endian, as it is advertised, and family any UUID of the family, big endian
inline bool skylanders_ble_service(const uint8_t *uuid, const uint8_t (&family)[16])
{
    for (int i = 0; i < 16; i++)
    {
        if (i != 2 && i != 3 && uuid[15 - i] != family[i])
        {
            return false;
        }
    }
    return skylanders_ble_service((uint16_t)(uuid[13] << 8 | uuid[12]));
}

// Buttons are in the order an Xbox 360 controller has them, other than the middle one and the shoulders
inline bool skylanders_ble_tick_digital(const uint8_t (&report)[SKYLANDERS_BLE_SIZE], const proto_Output &type)
{
    if (type.which_mapping == proto_Output_gamepadAxis_tag)
    {
        // The triggers are only ever fully pressed or not at all
        return (type.mapping.gamepadAxis == Gamepad_LeftTrigger && report[10]) ||
               (type.mapping.gamepadAxis == Gamepad_RightTrigger && report[11]);
    }
    if (type.which_mapping != proto_Output_gamepadButton_tag)
    {
        return false;
    }
    switch (type.mapping.gamepadButton)
    {
    case Gamepad_DpadUp:
        return report[8] & 0x01;
    case Gamepad_DpadDown:
        return report[8] & 0x02;
    case Gamepad_DpadLeft:
        return report[8] & 0x04;
    case Gamepad_DpadRight:
        return report[8] & 0x08;
    case Gamepad_A:
        return report[8] & 0x10;
    case Gamepad_B:
        return report[8] & 0x20;
    case Gamepad_X:
        return report[8] & 0x40;
    case Gamepad_Y:
        return report[8] & 0x80;
    case Gamepad_Start:
        return report[9] & 0x04;
    case Gamepad_LeftShoulder:
        return report[9] & 0x10;
    case Gamepad_RightShoulder:
        return report[9] & 0x20;
    default:
        return false;
    }
}

inline uint16_t skylanders_ble_tick_analog(const uint8_t (&report)[SKYLANDERS_BLE_SIZE], const proto_Output &type)
{
    if (type.which_mapping != proto_Output_gamepadAxis_tag)
    {
        return 0;
    }
    // Sticks are signed bytes. None of the sources say which way up Y is, so it is taken to be positive like the
    // Xbox controller the rest of the report resembles
    switch (type.mapping.gamepadAxis)
    {
    case Gamepad_LeftTrigger:
        return report[10] * 0x101;
    case Gamepad_RightTrigger:
        return report[11] * 0x101;
    case Gamepad_RightStickX:
        return (report[12] ^ 0x80) * 0x101;
    case Gamepad_RightStickY:
        return (report[13] ^ 0x80) * 0x101;
    case Gamepad_LeftStickX:
        return (report[14] ^ 0x80) * 0x101;
    case Gamepad_LeftStickY:
        return (report[15] ^ 0x80) * 0x101;
    default:
        return 0;
    }
}
