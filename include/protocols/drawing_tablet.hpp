#pragma once
#include "input.pb.h"
#include "input_enums.pb.h"
#include "enums.pb.h"
#include "protocols/motion.hpp"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

inline bool is_drawing_tablet(SubType subtype)
{
    return subtype == DrawingTablet || subtype == DrawsomeTablet;
}

// The pen of a drawing tablet plugged into us, whatever it is. The Wii's THQ uDraw GameTablet and Ubisoft Drawsome
// are extensions, the PS3 uDraw is a USB dongle and the Xbox 360 uDraw is a wireless controller.
struct TabletPen
{
    bool detected = false;
    // Full scale, from the top left. Only meaningful while detected
    uint16_t x = 0;
    uint16_t y = 0;
    // Full scale, 0 while hovering
    uint16_t pressure = 0;
    bool button1 = false;
    bool button2 = false;
};

// Scales the part of a raw value between from and to onto 0 - 65535. from > to flips it
inline uint16_t tablet_scale(int32_t raw, int32_t from, int32_t to)
{
    int32_t position = from < to ? raw - from : from - raw;
    const int32_t range = from < to ? to - from : from - to;
    position = position < 0 ? 0 : position > range ? range
                                                   : position;
    return static_cast<uint64_t>(position) * UINT16_MAX / range;
}

// The other way, from full scale to a raw value
inline uint16_t tablet_unscale(uint16_t value, int32_t from, int32_t to)
{
    const int64_t offset = static_cast<int64_t>(to - from) * value;
    return from + (offset + (offset < 0 ? -UINT16_MAX / 2 : UINT16_MAX / 2)) / UINT16_MAX;
}

// The PS3 and 360 uDraw's pressure sensor reads this without the pen touching (RPCS3's GameTablet.cpp, and Linux's
// hid-udraw-ps3.c starts one below it)
#define UDRAW_PRESSURE_MIN 0x72
#define UDRAW_PRESSURE_MAX 255

// The PS3 and 360 tablets scale the position to a 1080p screen themselves
#define UDRAW_WIDTH 1920
#define UDRAW_HEIGHT 1080
// What is touching the PS3 and 360 tablets: nothing (0), a finger (0x80), two fingers (anything else), or the pen
#define UDRAW_TOUCH_PEN 0x40

// The area of the Wii uDraw that can be drawn on, in its own units, measured for Dolphin (UDrawTablet.cpp). Y runs
// from the bottom
#define UDRAW_WII_LEFT 0x56
#define UDRAW_WII_RIGHT 0x7A5
#define UDRAW_WII_BOTTOM 0x5E
#define UDRAW_WII_TOP 0x5A5
// The Wii's pressure has nine bits and goes from about 8 to 505 (wiibrew). Where touching starts isn't known, so this
// only leaves out a little noise
#define UDRAW_WII_PRESSURE_REST 8
#define UDRAW_WII_PRESSURE_MIN 0x10
#define UDRAW_WII_PRESSURE_MAX 505

// The Drawsome tablet, also from Dolphin (DrawsomeTablet.cpp). Y runs from the top. Where its pressure starts isn't
// known, so this only leaves out a little noise
#define DRAWSOME_WIDTH 0x27FF
#define DRAWSOME_HEIGHT 0x15FF
#define DRAWSOME_PRESSURE_MIN 0x10
#define DRAWSOME_PRESSURE_MAX 0x7FF

#define UDRAW_PS3_VID 0x20D6
#define UDRAW_PS3_PID 0xCB17
#define UDRAW_PS3_VERSION 0x0108

// The PS3 uDraw's report
typedef struct __attribute__((packed))
{
    uint8_t x : 1; // Square
    uint8_t a : 1; // Cross
    uint8_t b : 1; // Circle
    uint8_t y : 1; // Triangle
    uint8_t : 4;

    uint8_t back : 1;
    uint8_t start : 1;
    uint8_t : 2;
    uint8_t guide : 1;
    uint8_t : 3;

    uint8_t hat; // 0 (up) to 7 (up left), clockwise
    uint8_t sticks[4]; // it has none, so always centred
    uint8_t unknown[4];
    uint8_t touch;
    uint8_t fingerDistance;
    uint8_t pressure;
    uint8_t unknown2;
    uint8_t penXHigh;
    uint8_t penYHigh;
    uint8_t penXLow;
    uint8_t penYLow;
    uint16_t accelerometer[3];
    uint16_t unknown3; // rests like the accelerometer
} PS3UDraw_Data_t;
static_assert(sizeof(PS3UDraw_Data_t) == 27, "the PS3 uDraw's report is 27 bytes");
static_assert(offsetof(PS3UDraw_Data_t, touch) == 11 && offsetof(PS3UDraw_Data_t, pressure) == 13 &&
                  offsetof(PS3UDraw_Data_t, penXHigh) == 15,
              "PS3 uDraw layout");

// The 360 uDraw's report: a gamepad's, with the pen in place of its triggers and sticks
typedef struct __attribute__((packed))
{
    uint8_t rid;
    uint8_t rsize;
    uint8_t buttons[2];
    uint8_t pressure;
    uint8_t accelerometerZ;
    uint16_t penX;
    uint16_t penY;
    uint8_t touch;
    uint8_t fingerDistance;
    uint8_t accelerometerX;
    uint8_t accelerometerY;
} XInputUDraw_Data_t;
static_assert(sizeof(XInputUDraw_Data_t) == 14, "360 uDraw layout");

inline TabletPen udraw_pen(uint8_t touch, uint16_t x, uint16_t y, uint8_t pressure)
{
    TabletPen pen;
    pen.detected = touch == UDRAW_TOUCH_PEN;
    if (pen.detected)
    {
        pen.x = tablet_scale(x, 0, UDRAW_WIDTH);
        pen.y = tablet_scale(y, 0, UDRAW_HEIGHT);
        pen.pressure = tablet_scale(pressure, UDRAW_PRESSURE_MIN, UDRAW_PRESSURE_MAX);
    }
    return pen;
}

inline TabletPen udraw_pen(const PS3UDraw_Data_t &report)
{
    return udraw_pen(report.touch, report.penXHigh << 8 | report.penXLow, report.penYHigh << 8 | report.penYLow, report.pressure);
}

inline TabletPen udraw_pen(const XInputUDraw_Data_t &report)
{
    return udraw_pen(report.touch, report.penX, report.penY, report.pressure);
}

// The PS3 and 360 uDraw's accelerometer. The ranges brandonlw's uDrawTablet measured for both (0x1EA - 0x216 and
// 0x0C - 0x34) are about 1 g each way on the same 6 bit sensor, so this is the scale of the usual one, an MMA7660FC.
// Which way each axis points isn't known, so they're assumed to be laid out like most, with Z out of the face.
#define UDRAW_ACCEL_PER_G (64.0f / 3.0f)
#define UDRAW_ACCEL_CENTER_PS3 0x0200
#define UDRAW_ACCEL_CENTER_360 0x20

// In SDL's axes, see protocols/motion.hpp
inline uint16_t udraw_motion_axis(int x, int y, int z, GamepadAxisType axis)
{
    const float accel[3] = {x / UDRAW_ACCEL_PER_G, z / UDRAW_ACCEL_PER_G, -y / UDRAW_ACCEL_PER_G};
    const float gyro[3] = {0, 0, 0};
    return motion_host_axis(axis, accel, gyro);
}

inline uint16_t udraw_motion_axis(const PS3UDraw_Data_t &report, GamepadAxisType axis)
{
    return udraw_motion_axis(report.accelerometer[0] - UDRAW_ACCEL_CENTER_PS3, report.accelerometer[1] - UDRAW_ACCEL_CENTER_PS3,
                             report.accelerometer[2] - UDRAW_ACCEL_CENTER_PS3, axis);
}

inline uint16_t udraw_motion_axis(const XInputUDraw_Data_t &report, GamepadAxisType axis)
{
    // no report has arrived yet
    if (!report.accelerometerX && !report.accelerometerY && !report.accelerometerZ)
    {
        return udraw_motion_axis(0, 0, 0, axis);
    }
    return udraw_motion_axis(report.accelerometerX - UDRAW_ACCEL_CENTER_360, report.accelerometerY - UDRAW_ACCEL_CENTER_360,
                             report.accelerometerZ - UDRAW_ACCEL_CENTER_360, axis);
}

// A 6 bit reading of a motion axis, which rests at 0 without anything mapped to it
inline int udraw_accel(const MotionState &motion, MotionAxis axis, float sign)
{
    if (!motion.has(axis))
    {
        return 0;
    }
    const float value = roundf(sign * motion.axes[axis] / MOTION_ACCEL_PER_G * UDRAW_ACCEL_PER_G);
    return value < -32 ? -32 : value > 31 ? 31
                                          : static_cast<int>(value);
}

inline uint16_t tablet_pen_axis(const TabletPen &pen, TabletAxisType axis)
{
    switch (axis)
    {
    case Tablet_PenX:
        return pen.x;
    case Tablet_PenY:
        return pen.y;
    case Tablet_PenPressure:
        return pen.pressure;
    default:
        return 0;
    }
}

inline bool tablet_pen_button(const TabletPen &pen, TabletButtonType button)
{
    switch (button)
    {
    case Tablet_PenDetected:
        return pen.detected;
    case Tablet_PenTip:
        return pen.detected && pen.pressure;
    case Tablet_PenButton1:
        return pen.button1;
    case Tablet_PenButton2:
        return pen.button2;
    default:
        return false;
    }
}

// The pen as a gamepad: the left stick follows it and is centred without it, and the right trigger is its pressure
inline uint16_t tablet_pen_gamepad_axis(const TabletPen &pen, GamepadAxisType axis)
{
    switch (axis)
    {
    case Gamepad_LeftStickX:
        return pen.detected ? pen.x : UINT16_MAX / 2;
    case Gamepad_LeftStickY:
        // sticks have up at the max
        return pen.detected ? UINT16_MAX - pen.y : UINT16_MAX / 2;
    case Gamepad_RightStickX:
    case Gamepad_RightStickY:
        return UINT16_MAX / 2;
    case Gamepad_RightTrigger:
        return pen.pressure;
    default:
        return 0;
    }
}

// A real tablet's reading is never quite still, and uDraw Studio ignores a pen that is (RPCS3's GameTablet.cpp does
// the same). Flips the last bit of the position
inline uint16_t udraw_jitter(uint16_t position, bool jitter)
{
    return position ^ (jitter ? 1 : 0);
}

inline uint8_t udraw_pressure(const TabletPen &pen)
{
    return pen.detected ? tablet_unscale(pen.pressure, UDRAW_PRESSURE_MIN, UDRAW_PRESSURE_MAX) : UDRAW_PRESSURE_MIN;
}

// What the uDraw has for a position without anything touching it
#define UDRAW_NO_POSITION 0x0FFF

// Fills in everything but the buttons, hat and accelerometer
inline void tablet_pen_to_ps3(const TabletPen &pen, bool jitter, PS3UDraw_Data_t &report)
{
    const uint16_t x = pen.detected ? udraw_jitter(tablet_unscale(pen.x, 0, UDRAW_WIDTH), jitter) : UDRAW_NO_POSITION;
    const uint16_t y = pen.detected ? udraw_jitter(tablet_unscale(pen.y, 0, UDRAW_HEIGHT), jitter) : UDRAW_NO_POSITION;
    memset(report.sticks, 0x80, sizeof(report.sticks));
    memset(report.unknown, 0, sizeof(report.unknown));
    report.touch = pen.detected ? UDRAW_TOUCH_PEN : 0;
    report.fingerDistance = 0;
    report.pressure = udraw_pressure(pen);
    report.unknown2 = 0;
    report.penXHigh = x >> 8;
    report.penXLow = x;
    report.penYHigh = y >> 8;
    report.penYLow = y;
    report.unknown3 = 0x0200;
}

inline void tablet_motion_to_ps3(const MotionState &motion, PS3UDraw_Data_t &report)
{
    report.accelerometer[0] = UDRAW_ACCEL_CENTER_PS3 + udraw_accel(motion, MotionAccelX, 1);
    report.accelerometer[1] = UDRAW_ACCEL_CENTER_PS3 + udraw_accel(motion, MotionAccelZ, -1);
    report.accelerometer[2] = UDRAW_ACCEL_CENTER_PS3 + udraw_accel(motion, MotionAccelY, 1);
}

// Fills in everything but the buttons and accelerometer. How the 360's rests isn't known, so it's assumed to be like the PS3's
inline void tablet_pen_to_xinput(const TabletPen &pen, bool jitter, XInputUDraw_Data_t &report)
{
    report.pressure = udraw_pressure(pen);
    report.penX = pen.detected ? udraw_jitter(tablet_unscale(pen.x, 0, UDRAW_WIDTH), jitter) : UDRAW_NO_POSITION;
    report.penY = pen.detected ? udraw_jitter(tablet_unscale(pen.y, 0, UDRAW_HEIGHT), jitter) : UDRAW_NO_POSITION;
    report.touch = pen.detected ? UDRAW_TOUCH_PEN : 0;
    report.fingerDistance = 0;
}

inline void tablet_motion_to_xinput(const MotionState &motion, XInputUDraw_Data_t &report)
{
    report.accelerometerX = UDRAW_ACCEL_CENTER_360 + udraw_accel(motion, MotionAccelX, 1);
    report.accelerometerY = UDRAW_ACCEL_CENTER_360 + udraw_accel(motion, MotionAccelZ, -1);
    report.accelerometerZ = UDRAW_ACCEL_CENTER_360 + udraw_accel(motion, MotionAccelY, 1);
}

#define WII_TABLET_REPORT_SIZE 6

inline void tablet_pen_to_wii_udraw(const TabletPen &pen, uint8_t *report)
{
    const uint16_t x = pen.detected ? tablet_unscale(pen.x, UDRAW_WII_LEFT, UDRAW_WII_RIGHT) : UDRAW_NO_POSITION;
    const uint16_t y = pen.detected ? tablet_unscale(pen.y, UDRAW_WII_TOP, UDRAW_WII_BOTTOM) : UDRAW_NO_POSITION;
    const uint16_t pressure = pen.pressure ? tablet_unscale(pen.pressure, UDRAW_WII_PRESSURE_MIN, UDRAW_WII_PRESSURE_MAX)
                                           : UDRAW_WII_PRESSURE_REST;
    report[0] = x;
    report[1] = y;
    report[2] = (y >> 8) << 4 | x >> 8;
    report[3] = pressure;
    report[4] = 0xFF;
    // the buttons are active low, and the pressure's top bit isn't
    report[5] = 0xF8 | (pressure >> 8) << 2 | (pen.button2 ? 0 : 0x02) | (pen.button1 ? 0 : 0x01);
}

// The Drawsome's position stays where it was once the pen is lifted, so pen needs one then too
inline void tablet_pen_to_wii_drawsome(const TabletPen &pen, uint8_t *report)
{
    const uint16_t x = tablet_unscale(pen.x, 0, DRAWSOME_WIDTH);
    // Its menus are past the bottom of the drawing area, so reach there like Dolphin does
    const uint16_t y = tablet_unscale(pen.y, 0, DRAWSOME_HEIGHT + 0x100);
    const uint16_t pressure = pen.pressure ? tablet_unscale(pen.pressure, DRAWSOME_PRESSURE_MIN, DRAWSOME_PRESSURE_MAX) : 0;
    report[0] = x;
    report[1] = x >> 8;
    report[2] = y;
    report[3] = y >> 8;
    report[4] = pressure;
    report[5] = pressure >> 8 | 0x40 | (pen.detected ? 0 : 0x80);
}
