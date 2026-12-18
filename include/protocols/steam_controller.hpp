#pragma once
#include <stdint.h>
#include <string.h>
#include "input.pb.h"
#include "protocols/motion.hpp"

// ---------------------------------------------------------------------------
// Steam Controller Commands & Registers
// ---------------------------------------------------------------------------
#define STEAM_CMD_SET_MAPPINGS 0x80
#define STEAM_CMD_CLEAR_MAPPINGS 0x81
#define STEAM_CMD_GET_MAPPINGS 0x82
#define STEAM_CMD_WRITE_REGISTER 0x87
#define STEAM_CMD_CLEAR_REGISTER 0x88
#define STEAM_CMD_READ_REGISTER 0x89
#define STEAM_CMD_SET_MODE 0x8D
#define STEAM_CMD_HAPTIC_PULSE 0x8F
#define STEAM_CMD_HAPTIC_RUMBLE 0xEB

// Haptic pulse sides, swapped from what you would expect (see hid-steam)
#define STEAM_HAPTIC_RIGHT 0
#define STEAM_HAPTIC_LEFT 1

// Rumble has to be resent while it is on: the Deck and Triton stop after ~50ms without a command, and
// the original controller's pulse trains are sized to outlast this interval
#define STEAM_RUMBLE_REFRESH_MS 40
#define STEAM_RUMBLE_MIN_INTERVAL_MS 8

// The original Steam Controller has no motors, so rumble is a pulse train on a trackpad actuator.
// The strong (left) motor drives the left pad at 200Hz and the weak (right) motor the right pad at
// 400Hz, with the on time (duty cycle, up to 50%) following the strength
#define STEAM_PULSE_PERIOD_LEFT_US 5000
#define STEAM_PULSE_PERIOD_RIGHT_US 2500
#define STEAM_PULSE_TRAIN_US 60000

// Feature report (no report ID) for a haptic pulse train: on/off time in us, repeat count, gain in dB
static inline uint8_t steam_build_haptic_pulse(uint8_t *buf, uint8_t side, uint8_t strength, uint16_t period_us)
{
    uint16_t on_us = strength * (uint32_t)period_us / 510;
    uint16_t off_us = period_us - on_us;
    uint16_t count = on_us ? STEAM_PULSE_TRAIN_US / period_us : 0;
    buf[0] = STEAM_CMD_HAPTIC_PULSE;
    buf[1] = 8;
    buf[2] = side;
    buf[3] = on_us & 0xFF;
    buf[4] = on_us >> 8;
    buf[5] = off_us & 0xFF;
    buf[6] = off_us >> 8;
    buf[7] = count & 0xFF;
    buf[8] = count >> 8;
    buf[9] = 0;
    return 10;
}

// Steam Deck motor rumble feature report (no report ID), speeds are 16 bit, gains as hid-steam uses them
static inline uint8_t steam_build_deck_rumble(uint8_t *buf, uint8_t left, uint8_t right)
{
    uint16_t l = left * 257;
    uint16_t r = right * 257;
    buf[0] = STEAM_CMD_HAPTIC_RUMBLE;
    buf[1] = 9;
    buf[2] = 0; // type
    buf[3] = 0; // intensity
    buf[4] = 0;
    buf[5] = l & 0xFF;
    buf[6] = l >> 8;
    buf[7] = r & 0xFF;
    buf[8] = r >> 8;
    buf[9] = 2; // left gain
    buf[10] = 0; // right gain
    return 11;
}

#define STEAM_REG_LPAD_MODE 0x07
#define STEAM_REG_RPAD_MODE 0x08
#define STEAM_REG_RPAD_MARGIN 0x18
#define STEAM_REG_LED 0x2D
#define STEAM_REG_GYRO_MODE 0x30
// SDL's SETTING_GYRO_MODE_SEND_RAW_ACCEL | SETTING_GYRO_MODE_SEND_RAW_GYRO
#define STEAM_GYRO_MODE_RAW 0x18

// Command buffers to clear digital mappings and disable lizard mode
static const uint8_t STEAM_CMD_CLEAR_MAPPINGS_BUF[] = {
    0xC0, STEAM_CMD_CLEAR_MAPPINGS, 0x01};

static const uint8_t STEAM_CMD_DISABLE_LIZARD_BUF[] = {
    0xC0, STEAM_CMD_WRITE_REGISTER, 0x0F,
    STEAM_REG_GYRO_MODE, STEAM_GYRO_MODE_RAW, 0x00, // Raw accel and gyro
    STEAM_REG_LPAD_MODE, 0x07, 0x00,                // Disable trackpad cursor emulation
    STEAM_REG_RPAD_MODE, 0x07, 0x00,                // Disable mouse emulation
    STEAM_REG_RPAD_MARGIN, 0x00, 0x00,              // Margin 0
    STEAM_REG_LED, 0x64, 0x00                       // Center LED brightness
};

// BLE UUIDs for Valve Steam Controller
// Service:        100F6C32-1735-4313-B402-38567131E5F3
// Characteristic: 100F6C34-1735-4313-B402-38567131E5F3
static const uint8_t STEAM_BLE_SERVICE_UUID[16] = {
    0x10, 0x0F, 0x6C, 0x32, 0x17, 0x35, 0x43, 0x13,
    0xB4, 0x02, 0x38, 0x56, 0x71, 0x31, 0xE5, 0xF3};

static const uint8_t STEAM_BLE_CHAR_REPORT_UUID[16] = {
    0x10, 0x0F, 0x6C, 0x34, 0x17, 0x35, 0x43, 0x13,
    0xB4, 0x02, 0x38, 0x56, 0x71, 0x31, 0xE5, 0xF3};

// State representation
struct SteamControllerState
{
    uint32_t buttons = 0;
    int16_t stick_x = 0;
    int16_t stick_y = 0;
    int16_t pad_x = 0;
    int16_t pad_y = 0;
    uint8_t trigger_l = 0;
    uint8_t trigger_r = 0;
    int16_t accel[3] = {};
    int16_t gyro[3] = {};
    bool has_imu = false;
};

// Button bits in 32-bit state:
#define STEAM_BTN_RT_CLICK 0x00000001
#define STEAM_BTN_LT_CLICK 0x00000002
#define STEAM_BTN_RB 0x00000004
#define STEAM_BTN_LB 0x00000008
#define STEAM_BTN_Y 0x00000010
#define STEAM_BTN_B 0x00000020
#define STEAM_BTN_X 0x00000040
#define STEAM_BTN_A 0x00000080
#define STEAM_BTN_DPAD_UP 0x00000100
#define STEAM_BTN_DPAD_RIGHT 0x00000200
#define STEAM_BTN_DPAD_LEFT 0x00000400
#define STEAM_BTN_DPAD_DOWN 0x00000800
#define STEAM_BTN_SELECT 0x00001000
#define STEAM_BTN_GUIDE 0x00002000
#define STEAM_BTN_START 0x00004000
#define STEAM_BTN_GRIP_L 0x00008000
#define STEAM_BTN_GRIP_R 0x00010000
#define STEAM_BTN_STICK_CLICK 0x00400000
#define STEAM_BTN_PAD_CLICK 0x00040000 // right pad clicked

static inline bool steam_tick_digital(const SteamControllerState &s, proto_Output &type)
{
    if (type.which_mapping == proto_Output_gamepadButton_tag)
    {
        switch (type.mapping.gamepadButton)
        {
        case Gamepad_A:
            return (s.buttons & STEAM_BTN_A) != 0;
        case Gamepad_B:
            return (s.buttons & STEAM_BTN_B) != 0;
        case Gamepad_X:
            return (s.buttons & STEAM_BTN_X) != 0;
        case Gamepad_Y:
            return (s.buttons & STEAM_BTN_Y) != 0;
        case Gamepad_LeftShoulder:
            return (s.buttons & STEAM_BTN_LB) != 0;
        case Gamepad_RightShoulder:
            return (s.buttons & STEAM_BTN_RB) != 0;
        // the grips are the back paddles
        case Gamepad_LeftPaddle1:
            return (s.buttons & STEAM_BTN_GRIP_L) != 0;
        case Gamepad_RightPaddle1:
            return (s.buttons & STEAM_BTN_GRIP_R) != 0;
        case Gamepad_Back:
            return (s.buttons & STEAM_BTN_SELECT) != 0;
        case Gamepad_Start:
            return (s.buttons & STEAM_BTN_START) != 0;
        case Gamepad_LeftThumbClick:
            return (s.buttons & STEAM_BTN_STICK_CLICK) != 0;
        case Gamepad_RightThumbClick:
            return (s.buttons & STEAM_BTN_PAD_CLICK) != 0;
        case Gamepad_Guide:
            return (s.buttons & STEAM_BTN_GUIDE) != 0;
        case Gamepad_DpadUp:
            return (s.buttons & STEAM_BTN_DPAD_UP) != 0;
        case Gamepad_DpadDown:
            return (s.buttons & STEAM_BTN_DPAD_DOWN) != 0;
        case Gamepad_DpadLeft:
            return (s.buttons & STEAM_BTN_DPAD_LEFT) != 0;
        case Gamepad_DpadRight:
            return (s.buttons & STEAM_BTN_DPAD_RIGHT) != 0;
        default:
            return false;
        }
    }
    return false;
}

static inline uint16_t steam_tick_analog(const SteamControllerState &s, proto_Output &type)
{
    if (type.which_mapping == proto_Output_gamepadAxis_tag)
    {
        switch (type.mapping.gamepadAxis)
        {
        case Gamepad_LeftStickX:
            return (uint16_t)(s.stick_x + 32768);
        case Gamepad_LeftStickY:
            return (uint16_t)s.stick_y ^ 0x8000;
        case Gamepad_RightStickX:
            return (uint16_t)(s.pad_x + 32768);
        case Gamepad_RightStickY:
            return (uint16_t)s.pad_y ^ 0x8000;
        case Gamepad_LeftTrigger:
            return (uint16_t)s.trigger_l * 0x101;
        case Gamepad_RightTrigger:
            return (uint16_t)s.trigger_r * 0x101;
        default:
            if (is_motion_axis(type.mapping.gamepadAxis))
            {
                if (!s.has_imu)
                    return MOTION_ZERO;
                float accel[3], gyro[3];
                steam_imu_decode(s.accel, s.gyro, accel, gyro);
                return motion_host_axis(type.mapping.gamepadAxis, accel, gyro);
            }
            return 0;
        }
    }
    return 0;
}

// Parse BLE report (20 bytes)
static inline bool steam_parse_ble_report(const uint8_t *report, uint16_t len, SteamControllerState &out)
{
    if (len < 10)
        return false;
    if (report[0] != 0x03 || report[1] != 0xC0)
        return false;
    if ((report[2] & 0x0F) != 0x04)
        return false;

    uint16_t flags = (report[2] & 0xF0) | (report[3] << 8);
    int idx = 4;

    if (flags & 0x0010) // BUTTONS
    {
        if (idx + 3 <= len)
        {
            out.buttons = report[idx] | (report[idx + 1] << 8) | (report[idx + 2] << 16);
            idx += 3;
        }
    }
    if (flags & 0x0020) // TRIGGERS
    {
        if (idx + 2 <= len)
        {
            out.trigger_l = report[idx];
            out.trigger_r = report[idx + 1];
            idx += 2;
        }
    }
    if (flags & 0x0040) // more buttons, not used
    {
        idx += 3;
    }
    if (flags & 0x0080) // THUMBSTICK
    {
        if (idx + 4 <= len)
        {
            out.stick_x = (int16_t)(report[idx] | (report[idx + 1] << 8));
            out.stick_y = (int16_t)(report[idx + 2] | (report[idx + 3] << 8));
            idx += 4;
        }
    }
    if (flags & 0x0100) // LEFT PAD
    {
        idx += 4;
    }
    if (flags & 0x0200) // RIGHT PAD
    {
        if (idx + 4 <= len)
        {
            out.pad_x = (int16_t)(report[idx] | (report[idx + 1] << 8));
            out.pad_y = (int16_t)(report[idx + 2] | (report[idx + 3] << 8));
        }
        idx += 4;
    }
    if (flags & 0x0400) // ACCEL
    {
        if (idx + 6 <= len)
        {
            for (int i = 0; i < 3; i++)
                out.accel[i] = (int16_t)(report[idx + i * 2] | (report[idx + i * 2 + 1] << 8));
            out.has_imu = true;
        }
        idx += 6;
    }
    if (flags & 0x0800) // GYRO
    {
        if (idx + 6 <= len)
        {
            for (int i = 0; i < 3; i++)
                out.gyro[i] = (int16_t)(report[idx + i * 2] | (report[idx + i * 2 + 1] << 8));
        }
        idx += 6;
    }
    return true;
}

// Parse USB report (64 bytes)
static inline bool steam_parse_usb_report(const uint8_t *buf, uint16_t len, SteamControllerState &out)
{
    if (len < 14)
        return false;

    // Wired USB reports from Valve Steam Controller (0x01 0x00 0x01 header)
    if (buf[0] == 0x01 && buf[1] == 0x00 && buf[2] == 0x01)
    {
        // the right pad ends at offset 23
        if (len < 24)
            return false;
        // Buttons 3 bytes at offset 8..10
        out.buttons = buf[8] | (buf[9] << 8) | (buf[10] << 16);
        out.trigger_l = buf[11];
        out.trigger_r = buf[12];
        out.stick_x = (int16_t)(buf[16] | (buf[17] << 8));
        out.stick_y = (int16_t)(buf[18] | (buf[19] << 8));
        out.pad_x = (int16_t)(buf[20] | (buf[21] << 8));
        out.pad_y = (int16_t)(buf[22] | (buf[23] << 8));
        // then the 16 bit triggers, acceleration and gyro
        if (len >= 40)
        {
            for (int i = 0; i < 3; i++)
            {
                out.accel[i] = (int16_t)(buf[28 + i * 2] | (buf[29 + i * 2] << 8));
                out.gyro[i] = (int16_t)(buf[34 + i * 2] | (buf[35 + i * 2] << 8));
            }
            out.has_imu = out.accel[0] || out.accel[1] || out.accel[2];
        }
        return true;
    }

    // Wireless dongle / BLE encapsulation (starts with 0x03 0xC0)
    if (buf[0] == 0x03 && buf[1] == 0xC0)
    {
        return steam_parse_ble_report(buf, len, out);
    }

    return false;
}
