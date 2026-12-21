#include <gtest/gtest.h>
#include "protocols/touchpad.hpp"
#include "protocols/ps4.hpp"
#include "protocols/ps5.hpp"
#include "protocols/proto_output.hpp"

// DualShock 4 / DualSense touch points as Linux hid-playstation reads them: contact byte (bit 7 set while
// lifted, the rest a touch id), then 12 bit X and 12 bit Y counting down from the top. Touch axes grow
// upwards like the sticks, so Y flips on the way in and out.

namespace
{
uint16_t host_axis(const uint8_t *points, uint16_t w, uint16_t h, GamepadAxisType a)
{
    proto_Output o = gamepad_axis(a);
    uint16_t v = 0;
    EXPECT_TRUE(ps_touch_host(points, w, h, o, v));
    return v;
}
bool host_down(const uint8_t *points, GamepadButtonType b)
{
    proto_Output o = gamepad_button(b);
    uint16_t v = 0;
    EXPECT_TRUE(ps_touch_host(points, 1920, 942, o, v));
    return v;
}
} // namespace

TEST(Touchpad, ReportOffsetsMatchHidPlaystation)
{
    // dualshock4_input_report_usb: touch_reports[0].points at byte 35, num_touch_reports at 33
    EXPECT_EQ(PS4_TOUCH_POINTS_OFFSET, 35u);
    EXPECT_EQ(offsetof(PS4Dpad_Data_t, touchReportCount), 33u);
    EXPECT_EQ(offsetof(PS4Dpad_Data_t, touchpadData), 35u);
    // dualsense_input_report: points at byte 33 with the report ID
    EXPECT_EQ(PS5_TOUCH_POINTS_OFFSET, 33u);
}

TEST(Touchpad, NothingMappedIsLifted)
{
    TouchState touch;
    uint8_t points[8];
    PSTouchEncoder enc;
    enc.encode(touch, points, PS4_TOUCHPAD_WIDTH, PS4_TOUCHPAD_HEIGHT);
    EXPECT_TRUE(points[0] & PS_TOUCH_LIFTED);
    EXPECT_TRUE(points[4] & PS_TOUCH_LIFTED);
    EXPECT_FALSE(host_down(points, Gamepad_Touch1));
    EXPECT_FALSE(host_down(points, Gamepad_Touch2));
}

TEST(Touchpad, EncodesTheCornersOfTheTouchpad)
{
    TouchState touch;
    // top left
    touch.down[TouchFinger1] = true;
    touch.x[TouchFinger1] = 0;
    touch.y[TouchFinger1] = UINT16_MAX;
    // bottom right
    touch.down[TouchFinger2] = true;
    touch.x[TouchFinger2] = UINT16_MAX;
    touch.y[TouchFinger2] = 0;
    uint8_t points[8];
    PSTouchEncoder enc;
    enc.encode(touch, points, PS5_TOUCHPAD_WIDTH, PS5_TOUCHPAD_HEIGHT);
    EXPECT_FALSE(points[0] & PS_TOUCH_LIFTED);
    EXPECT_FALSE(points[4] & PS_TOUCH_LIFTED);
    // 0, 0
    EXPECT_EQ(points[1], 0);
    EXPECT_EQ(points[2], 0);
    EXPECT_EQ(points[3], 0);
    // 1919, 1079
    EXPECT_EQ(points[5], 0x7F);
    EXPECT_EQ(points[6], 0x77);
    EXPECT_EQ(points[7], 0x43);
}

TEST(Touchpad, RoundTripsThroughAHost)
{
    TouchState touch;
    touch.down[TouchFinger2] = true;
    touch.x[TouchFinger2] = 0x4000;
    touch.y[TouchFinger2] = 0xC000;
    uint8_t points[8];
    PSTouchEncoder enc;
    enc.encode(touch, points, PS4_TOUCHPAD_WIDTH, PS4_TOUCHPAD_HEIGHT);
    EXPECT_FALSE(host_down(points, Gamepad_Touch1));
    EXPECT_TRUE(host_down(points, Gamepad_Touch2));
    // within one touchpad pixel
    EXPECT_NEAR(host_axis(points, PS4_TOUCHPAD_WIDTH, PS4_TOUCHPAD_HEIGHT, Gamepad_Touch2X), 0x4000, 65535 / 1919 + 1);
    EXPECT_NEAR(host_axis(points, PS4_TOUCHPAD_WIDTH, PS4_TOUCHPAD_HEIGHT, Gamepad_Touch2Y), 0xC000, 65535 / 941 + 1);
}

TEST(Touchpad, HostTopIsTheTopOfTheAxis)
{
    // finger 1 at the top left: X 0, Y 0
    uint8_t points[8] = {0x01, 0x00, 0x00, 0x00, PS_TOUCH_LIFTED, 0, 0, 0};
    EXPECT_EQ(host_axis(points, PS5_TOUCHPAD_WIDTH, PS5_TOUCHPAD_HEIGHT, Gamepad_Touch1X), 0);
    EXPECT_EQ(host_axis(points, PS5_TOUCHPAD_WIDTH, PS5_TOUCHPAD_HEIGHT, Gamepad_Touch1Y), 0xFFFF);
}

TEST(Touchpad, EachTouchGetsANewId)
{
    TouchState touch;
    uint8_t points[8];
    PSTouchEncoder enc;
    touch.down[TouchFinger1] = true;
    enc.encode(touch, points, PS4_TOUCHPAD_WIDTH, PS4_TOUCHPAD_HEIGHT);
    uint8_t first = points[0];
    enc.encode(touch, points, PS4_TOUCHPAD_WIDTH, PS4_TOUCHPAD_HEIGHT);
    EXPECT_EQ(points[0], first);
    touch.down[TouchFinger1] = false;
    enc.encode(touch, points, PS4_TOUCHPAD_WIDTH, PS4_TOUCHPAD_HEIGHT);
    EXPECT_EQ(points[0], first | PS_TOUCH_LIFTED);
    touch.down[TouchFinger1] = true;
    enc.encode(touch, points, PS4_TOUCHPAD_WIDTH, PS4_TOUCHPAD_HEIGHT);
    EXPECT_NE(points[0], first);
    EXPECT_FALSE(points[0] & PS_TOUCH_LIFTED);
}

// Bluetooth hosts zero the report until the controller sends full reports
TEST(Touchpad, ZeroedPointIsLifted)
{
    uint8_t points[8] = {};
    EXPECT_FALSE(host_down(points, Gamepad_Touch1));
    points[1] = 1;
    EXPECT_TRUE(host_down(points, Gamepad_Touch1));
}

TEST(Touchpad, OtherOutputsAreLeftToTheHost)
{
    uint8_t points[8] = {};
    proto_Output stick = gamepad_axis(Gamepad_RightStickX);
    proto_Output a = gamepad_button(Gamepad_A);
    uint16_t v;
    EXPECT_FALSE(ps_touch_host(points, 1920, 942, stick, v));
    EXPECT_FALSE(ps_touch_host(points, 1920, 942, a, v));
}
