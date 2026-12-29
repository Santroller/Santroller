#include <gtest/gtest.h>
#include <cstring>
#include "protocols/drawing_tablet.hpp"

// Layouts from Linux's hid-udraw-ps3.c and brandonlw's uDrawTablet (Xbox360uDrawTabletDevice.cs)

TEST(DrawingTablet, Scale)
{
    EXPECT_EQ(tablet_scale(10, 10, 20), 0);
    EXPECT_EQ(tablet_scale(20, 10, 20), UINT16_MAX);
    EXPECT_EQ(tablet_scale(15, 10, 20), UINT16_MAX / 2);
    EXPECT_EQ(tablet_scale(0, 10, 20), 0);
    EXPECT_EQ(tablet_scale(99, 10, 20), UINT16_MAX);
    EXPECT_EQ(tablet_scale(20, 20, 10), 0);
    EXPECT_EQ(tablet_scale(10, 20, 10), UINT16_MAX);
    EXPECT_EQ(tablet_scale(99, 20, 10), 0);
}

TEST(DrawingTablet, PS3)
{
    uint8_t raw[27] = {};
    raw[11] = 0x40;
    raw[13] = 0xFF;
    raw[15] = 0x07; // 1920
    raw[17] = 0x80;
    raw[16] = 0x02; // 540
    raw[18] = 0x1C;
    PS3UDraw_Data_t report;
    memcpy(&report, raw, sizeof(report));
    TabletPen pen = udraw_pen(report);
    EXPECT_TRUE(pen.detected);
    EXPECT_EQ(pen.x, UINT16_MAX);
    EXPECT_EQ(pen.y, UINT16_MAX / 2);
    EXPECT_EQ(pen.pressure, UINT16_MAX);
    // a finger isn't the pen
    report.touch = 0x80;
    EXPECT_FALSE(udraw_pen(report).detected);
}

TEST(DrawingTablet, Xbox360)
{
    // little endian, unlike the PS3's
    const uint8_t raw[14] = {0x00, 0x14, 0x00, 0x00, 0x72, 0x00, 0xC0, 0x03, 0x38, 0x04, 0x40, 0x00, 0x00, 0x00};
    XInputUDraw_Data_t report;
    memcpy(&report, raw, sizeof(report));
    TabletPen pen = udraw_pen(report);
    EXPECT_TRUE(pen.detected);
    EXPECT_EQ(pen.x, UINT16_MAX / 2);
    EXPECT_EQ(pen.y, UINT16_MAX);
    // only resting
    EXPECT_EQ(pen.pressure, 0);
    EXPECT_FALSE(tablet_pen_button(pen, Tablet_PenTip));
    EXPECT_EQ(tablet_pen_gamepad_axis(pen, Gamepad_LeftStickY), 0);
    report.touch = 0;
    EXPECT_FALSE(tablet_pen_button(udraw_pen(report), Tablet_PenDetected));
}

namespace
{
TabletPen pen_at(uint16_t x, uint16_t y, uint16_t pressure)
{
    TabletPen pen;
    pen.detected = true;
    pen.x = x;
    pen.y = y;
    pen.pressure = pressure;
    return pen;
}
} // namespace

TEST(DrawingTablet, Unscale)
{
    EXPECT_EQ(tablet_unscale(0, 10, 20), 10);
    EXPECT_EQ(tablet_unscale(UINT16_MAX, 10, 20), 20);
    EXPECT_EQ(tablet_unscale(0, 20, 10), 20);
    EXPECT_EQ(tablet_unscale(UINT16_MAX, 20, 10), 10);
    // every raw position comes back out as it went in, so a real tablet passes straight through
    for (int raw = UDRAW_WII_BOTTOM; raw <= UDRAW_WII_TOP; raw++)
    {
        EXPECT_EQ(tablet_unscale(tablet_scale(raw, UDRAW_WII_TOP, UDRAW_WII_BOTTOM), UDRAW_WII_TOP, UDRAW_WII_BOTTOM), raw);
    }
}

// Idle values from RPCS3's GameTablet.cpp
TEST(DrawingTablet, ToPS3)
{
    PS3UDraw_Data_t report = {};
    report.a = 1;
    tablet_pen_to_ps3({}, true, report);
    tablet_motion_to_ps3({}, report);
    uint8_t raw[27];
    memcpy(raw, &report, sizeof(raw));
    const uint8_t idle[27] = {0x02, 0x00, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x72,
                              0x00, 0x0F, 0x0F, 0xFF, 0xFF, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02};
    EXPECT_EQ(memcmp(raw, idle, sizeof(raw)), 0);

    tablet_pen_to_ps3(pen_at(0x8000, 0, UINT16_MAX), false, report);
    memcpy(raw, &report, sizeof(raw));
    EXPECT_EQ(raw[11], 0x40);
    EXPECT_EQ(raw[13], 0xFF);
    EXPECT_EQ(raw[15] << 8 | raw[17], 960);
    EXPECT_EQ(raw[16] << 8 | raw[18], 0);
    // held still, it still moves
    tablet_pen_to_ps3(pen_at(0x8000, 0, 0), true, report);
    EXPECT_EQ(report.penXHigh << 8 | report.penXLow, 961);
    EXPECT_EQ(report.penYLow, 1);
    EXPECT_FALSE(tablet_pen_button(udraw_pen(report), Tablet_PenTip));
}

TEST(DrawingTablet, ToXbox360)
{
    XInputUDraw_Data_t report = {};
    tablet_pen_to_xinput(pen_at(0x8000, UINT16_MAX, UINT16_MAX), false, report);
    EXPECT_EQ(report.penX, 960);
    EXPECT_EQ(report.penY, 1080);
    EXPECT_EQ(report.touch, 0x40);
    EXPECT_EQ(report.pressure, 0xFF);
    tablet_pen_to_xinput({}, false, report);
    EXPECT_EQ(report.touch, 0);
    EXPECT_EQ(report.penX, 0x0FFF);
    EXPECT_FALSE(udraw_pen(report).detected);
}

namespace
{
MotionState accel(float x, float y, float z)
{
    MotionState motion;
    motion.write(MotionAccelX, x * MOTION_ACCEL_PER_G);
    motion.write(MotionAccelY, y * MOTION_ACCEL_PER_G);
    motion.write(MotionAccelZ, z * MOTION_ACCEL_PER_G);
    return motion;
}
} // namespace

// Lying flat, gravity is all on the axis out of the face
TEST(DrawingTablet, MotionScale)
{
    PS3UDraw_Data_t ps3 = {};
    tablet_motion_to_ps3(accel(-1, 1, -1), ps3);
    EXPECT_EQ(ps3.accelerometer[0], 0x200 - 21);
    EXPECT_EQ(ps3.accelerometer[1], 0x200 + 21);
    EXPECT_EQ(ps3.accelerometer[2], 0x200 + 21);
    XInputUDraw_Data_t xbox = {};
    tablet_motion_to_xinput(accel(-1, 1, -1), xbox);
    EXPECT_EQ(xbox.accelerometerX, 0x20 - 21);
    EXPECT_EQ(xbox.accelerometerY, 0x20 + 21);
    EXPECT_EQ(xbox.accelerometerZ, 0x20 + 21);
    // the sensor only has 6 bits
    tablet_motion_to_xinput(accel(8, -8, 0), xbox);
    EXPECT_EQ(xbox.accelerometerX, 63);
    EXPECT_EQ(xbox.accelerometerZ, 0);
}

TEST(DrawingTablet, MotionRestsWithoutAMapping)
{
    XInputUDraw_Data_t xbox = {};
    // nothing has been received, which isn't a hard shake
    EXPECT_EQ(udraw_motion_axis(xbox, Gamepad_AccelX), MOTION_ZERO);
    tablet_motion_to_xinput({}, xbox);
    EXPECT_EQ(xbox.accelerometerX, 0x20);
    EXPECT_EQ(xbox.accelerometerY, 0x20);
    EXPECT_EQ(xbox.accelerometerZ, 0x20);
    EXPECT_EQ(udraw_motion_axis(xbox, Gamepad_AccelY), MOTION_ZERO);
    EXPECT_EQ(udraw_motion_axis(xbox, Gamepad_GyroX), MOTION_ZERO);
}

// A real tablet's readings come back out as they went in, on either console
TEST(DrawingTablet, MotionPassesThrough)
{
    for (int raw = -32; raw <= 31; raw++)
    {
        PS3UDraw_Data_t in = {};
        in.accelerometer[0] = 0x200 + raw;
        in.accelerometer[1] = 0x200 - raw - 1;
        in.accelerometer[2] = 0x200 + raw / 2;
        MotionState motion;
        motion.write(MotionAccelX, motion_from_axis(udraw_motion_axis(in, Gamepad_AccelX)));
        motion.write(MotionAccelY, motion_from_axis(udraw_motion_axis(in, Gamepad_AccelY)));
        motion.write(MotionAccelZ, motion_from_axis(udraw_motion_axis(in, Gamepad_AccelZ)));
        PS3UDraw_Data_t ps3 = {};
        tablet_motion_to_ps3(motion, ps3);
        EXPECT_EQ(memcmp(ps3.accelerometer, in.accelerometer, sizeof(in.accelerometer)), 0) << raw;
        XInputUDraw_Data_t xbox = {};
        tablet_motion_to_xinput(motion, xbox);
        EXPECT_EQ(xbox.accelerometerX, 0x20 + raw);
        if (xbox.accelerometerX || xbox.accelerometerY || xbox.accelerometerZ)
        {
            EXPECT_EQ(udraw_motion_axis(xbox, Gamepad_AccelX), udraw_motion_axis(in, Gamepad_AccelX));
        }
    }
}
