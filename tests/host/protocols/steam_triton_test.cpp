#include <gtest/gtest.h>
#include <vector>
#include "protocols/steam_triton.hpp"
#include "protocols/proto_output.hpp"

// 2026 Steam Controller (Triton). Report layouts follow SDL's TritonMTUNoQuat_t / TritonMTUNoQuat32TS_t
// and the button table in SDL_hidapi_steam_triton.c.

namespace
{
using Bytes = std::vector<uint8_t>;

bool pressed(const SteamTritonState &s, GamepadButtonType b)
{
    proto_Output o = gamepad_button(b);
    return steam_triton_tick_digital(s, o);
}

uint16_t axis(const SteamTritonState &s, GamepadAxisType a)
{
    proto_Output o = gamepad_axis(a);
    return steam_triton_tick_analog(s, o);
}

void put16(Bytes &r, size_t at, int16_t v)
{
    r[at] = (uint16_t)v & 0xFF;
    r[at + 1] = (uint16_t)v >> 8;
}

// report id, seq, u32 buttons, triggers, sticks, then trackpads / IMU (left zeroed)
Bytes state_report(uint8_t id, uint32_t buttons, int16_t lt, int16_t rt, int16_t lx, int16_t ly, int16_t rx, int16_t ry)
{
    Bytes r(46, 0);
    r[0] = id;
    r[1] = 0x55;
    r[2] = buttons & 0xFF;
    r[3] = (buttons >> 8) & 0xFF;
    r[4] = (buttons >> 16) & 0xFF;
    r[5] = (buttons >> 24) & 0xFF;
    put16(r, 6, lt);
    put16(r, 8, rt);
    put16(r, 10, lx);
    put16(r, 12, ly);
    put16(r, 14, rx);
    put16(r, 16, ry);
    return r;
}
} // namespace

TEST(SteamTriton, DefaultStateIsNeutral)
{
    SteamTritonState s;
    EXPECT_EQ(axis(s, Gamepad_LeftStickX), 0x8000);
    EXPECT_EQ(axis(s, Gamepad_LeftStickY), 0x8000);
    EXPECT_EQ(axis(s, Gamepad_RightStickX), 0x8000);
    EXPECT_EQ(axis(s, Gamepad_RightStickY), 0x8000);
    EXPECT_EQ(axis(s, Gamepad_LeftTrigger), 0);
    EXPECT_EQ(axis(s, Gamepad_RightTrigger), 0);
    for (int b = Gamepad_A; b <= Gamepad_DpadRight; b++)
        EXPECT_FALSE(pressed(s, (GamepadButtonType)b)) << b;
}

TEST(SteamTriton, ButtonBitsMatchSdl)
{
    struct
    {
        uint32_t bit;
        GamepadButtonType button;
    } cases[] = {
        {0x00000001, Gamepad_A},
        {0x00000002, Gamepad_B},
        {0x00000004, Gamepad_X},
        {0x00000008, Gamepad_Y},
        {0x00000010, Gamepad_Capture},
        {0x00000020, Gamepad_RightThumbClick},
        {0x00000040, Gamepad_Start},
        {0x00000200, Gamepad_RightShoulder},
        {0x00000400, Gamepad_DpadDown},
        {0x00000800, Gamepad_DpadRight},
        {0x00001000, Gamepad_DpadLeft},
        {0x00002000, Gamepad_DpadUp},
        {0x00004000, Gamepad_Back},
        {0x00008000, Gamepad_LeftThumbClick},
        {0x00010000, Gamepad_Guide},
        {0x00080000, Gamepad_LeftShoulder},
        {0x00020000, Gamepad_LeftPaddle1},
        {0x00000080, Gamepad_RightPaddle1},
        {0x00040000, Gamepad_LeftPaddle2},
        {0x00000100, Gamepad_RightPaddle2},
        {0x20000000, Gamepad_LeftGripTouch},
        {0x10000000, Gamepad_RightGripTouch},
    };
    for (auto c : cases)
    {
        SteamTritonState s;
        s.buttons = c.bit;
        for (int b = Gamepad_A; b <= Gamepad_RightGripTouch; b++)
            EXPECT_EQ(pressed(s, (GamepadButtonType)b), b == c.button) << "bit " << std::hex << c.bit << " button " << std::dec << b;
    }
}

TEST(SteamTriton, StickAndPadTouchBitsAreIgnored)
{
    // stick and trackpad touch, and pad / trigger clicks
    SteamTritonState s;
    s.buttons = 0x0FF00000;
    for (int b = Gamepad_A; b <= Gamepad_RightGripTouch; b++)
        EXPECT_FALSE(pressed(s, (GamepadButtonType)b)) << b;
}

TEST(SteamTriton, ParsesAllStateReportIds)
{
    for (int id : {TRITON_REPORT_STATE, TRITON_REPORT_STATE_BLE, TRITON_REPORT_STATE_TIMESTAMP})
    {
        SteamTritonState s;
        Bytes r = state_report(id, TRITON_BTN_A | TRITON_BTN_STEAM, 32767, 16384, -32768, 32767, 1000, -1000);
        ASSERT_TRUE(steam_triton_parse_report(r.data(), r.size(), s)) << int(id);
        EXPECT_TRUE(pressed(s, Gamepad_A));
        EXPECT_TRUE(pressed(s, Gamepad_Guide));
        EXPECT_EQ(axis(s, Gamepad_LeftTrigger), 0xFFFF);
        EXPECT_EQ(axis(s, Gamepad_RightTrigger), 32769);
        EXPECT_EQ(axis(s, Gamepad_LeftStickX), 0x0000);
        EXPECT_EQ(axis(s, Gamepad_LeftStickY), 0xFFFF); // up is positive
        EXPECT_EQ(axis(s, Gamepad_RightStickX), 0x8000 + 1000);
        EXPECT_EQ(axis(s, Gamepad_RightStickY), 0x8000 - 1000);
    }
}

TEST(SteamTriton, UpperButtonByteIsParsed)
{
    SteamTritonState s;
    Bytes r = state_report(TRITON_REPORT_STATE, 0x08000000, 0, 0, 0, 0, 0, 0);
    ASSERT_TRUE(steam_triton_parse_report(r.data(), r.size(), s));
    EXPECT_EQ(s.buttons, 0x08000000u);
}

TEST(SteamTriton, RejectsOtherReports)
{
    SteamTritonState s;
    s.buttons = TRITON_BTN_A;
    for (int id : {TRITON_REPORT_BATTERY, TRITON_REPORT_WIRELESS, TRITON_REPORT_WIRELESS_X, 0x01})
    {
        Bytes r = state_report(id, TRITON_BTN_B, 0, 0, 0, 0, 0, 0);
        EXPECT_FALSE(steam_triton_parse_report(r.data(), r.size(), s)) << int(id);
    }
    Bytes shortReport = state_report(TRITON_REPORT_STATE, TRITON_BTN_B, 0, 0, 0, 0, 0, 0);
    EXPECT_FALSE(steam_triton_parse_report(shortReport.data(), 17, s));
    EXPECT_EQ(s.buttons, TRITON_BTN_A);
}

TEST(SteamTriton, NegativeTriggerClampsToZero)
{
    SteamTritonState s;
    s.trigger_l = -5;
    EXPECT_EQ(axis(s, Gamepad_LeftTrigger), 0);
}

TEST(SteamTriton, BlePayloadHasNoReportId)
{
    // BLE notifications on the Valve service carry the 45 byte state without its report ID
    for (int id : {TRITON_REPORT_STATE_BLE, TRITON_REPORT_STATE_TIMESTAMP})
    {
        Bytes r = state_report(id, TRITON_BTN_B | TRITON_BTN_DPAD_UP, 0, 32767, 100, -100, 0, 0);
        Bytes payload(r.begin() + 1, r.end());
        ASSERT_EQ(payload.size(), (size_t)TRITON_STATE_PAYLOAD_LEN);
        SteamTritonState s;
        ASSERT_TRUE(steam_triton_parse_state(id, payload.data(), payload.size(), s));
        EXPECT_TRUE(pressed(s, Gamepad_B));
        EXPECT_TRUE(pressed(s, Gamepad_DpadUp));
        EXPECT_EQ(axis(s, Gamepad_RightTrigger), 0xFFFF);
        EXPECT_EQ(axis(s, Gamepad_LeftStickX), 0x8000 + 100);
        EXPECT_EQ(axis(s, Gamepad_LeftStickY), 0x8000 - 100);
    }
    SteamTritonState s;
    Bytes tooShort(16, 0);
    EXPECT_FALSE(steam_triton_parse_state(TRITON_REPORT_STATE_BLE, tooShort.data(), tooShort.size(), s));
}

// SDL's TritonMTUNoQuat_t has the pads right after the sticks, TritonMTUNoQuat32TS_t (0x47) puts a 16 bit
// trackpad timestamp first. Each pad is X, Y then pressure.
TEST(SteamTriton, ParsesTrackpads)
{
    for (int id : {TRITON_REPORT_STATE, TRITON_REPORT_STATE_BLE, TRITON_REPORT_STATE_TIMESTAMP})
    {
        Bytes r = state_report(id, TRITON_BTN_LEFT_PAD_TOUCH | TRITON_BTN_RIGHT_PAD_TOUCH, 0, 0, 0, 0, 0, 0);
        size_t pads = id == TRITON_REPORT_STATE_TIMESTAMP ? 20 : 18;
        put16(r, pads, -32768);     // left pad at the left
        put16(r, pads + 2, 32767);  // and the top
        put16(r, pads + 4, 1234);   // pressure
        put16(r, pads + 6, 32767);  // right pad at the right
        put16(r, pads + 8, -32768); // and the bottom
        SteamTritonState s;
        ASSERT_TRUE(steam_triton_parse_report(r.data(), r.size(), s)) << id;
        EXPECT_TRUE(pressed(s, Gamepad_Touch1)) << id;
        EXPECT_TRUE(pressed(s, Gamepad_Touch2)) << id;
        // Y grows upwards, like the sticks
        EXPECT_EQ(axis(s, Gamepad_Touch1X), 0) << id;
        EXPECT_EQ(axis(s, Gamepad_Touch1Y), 0xFFFF) << id;
        EXPECT_EQ(axis(s, Gamepad_Touch2X), 0xFFFF) << id;
        EXPECT_EQ(axis(s, Gamepad_Touch2Y), 0) << id;
        // the sticks aren't the pads
        EXPECT_EQ(axis(s, Gamepad_RightStickX), 0x8000) << id;
    }
}

TEST(SteamTriton, LiftedPadsKeepTheirLastPosition)
{
    SteamTritonState s;
    Bytes r = state_report(TRITON_REPORT_STATE, TRITON_BTN_RIGHT_PAD_TOUCH, 0, 0, 0, 0, 0, 0);
    put16(r, 24, 1000);
    ASSERT_TRUE(steam_triton_parse_report(r.data(), r.size(), s));
    EXPECT_EQ(axis(s, Gamepad_Touch2X), 0x8000 + 1000);
    r = state_report(TRITON_REPORT_STATE, 0, 0, 0, 0, 0, 0, 0);
    ASSERT_TRUE(steam_triton_parse_report(r.data(), r.size(), s));
    EXPECT_FALSE(pressed(s, Gamepad_Touch2));
    EXPECT_EQ(axis(s, Gamepad_Touch2X), 0x8000 + 1000);
}

TEST(SteamTriton, SettingsMessage)
{
    // ID_SET_SETTINGS_VALUES, two 3 byte settings: SETTING_LIZARD_MODE = LIZARD_MODE_OFF and
    // SETTING_IMU_MODE = SEND_RAW_ACCEL | SEND_RAW_GYRO
    const uint8_t expected[] = {0x87, 0x06, 0x09, 0x00, 0x00, 0x30, 0x18, 0x00};
    ASSERT_EQ(sizeof(TRITON_SETTINGS_MSG), sizeof(expected));
    EXPECT_EQ(memcmp(TRITON_SETTINGS_MSG, expected, sizeof(expected)), 0);
}

namespace
{
// SDL_hidapi_steam_triton.c: motion closes every state report, ±2 g and ±2000 °/s, read as
// x = x, y = z, z = -y for both
TEST(SteamTriton, ParsesMotion)
{
    for (uint8_t id : {TRITON_REPORT_STATE, TRITON_REPORT_STATE_BLE, TRITON_REPORT_STATE_TIMESTAMP})
    {
        Bytes r = state_report(id, 0, 0, 0, 0, 0, 0, 0);
        // lying flat, turning at 100 °/s around the controller's own z
        put16(r, 1 + 33 + 4, 16384);
        put16(r, 1 + 39 + 4, 1638);
        SteamTritonState s;
        ASSERT_TRUE(steam_triton_parse_report(r.data(), r.size(), s)) << int(id);
        EXPECT_TRUE(s.has_imu);
        EXPECT_EQ(axis(s, Gamepad_AccelY), motion_accel_axis(1));
        EXPECT_EQ(axis(s, Gamepad_AccelX), MOTION_ZERO);
        EXPECT_NEAR(axis(s, Gamepad_GyroY), motion_gyro_axis(100), 1);
    }
}

TEST(SteamTriton, NoMotionUntilTheIMUSendsSome)
{
    SteamTritonState s;
    Bytes r = state_report(TRITON_REPORT_STATE, 0, 0, 0, 0, 0, 0, 0);
    ASSERT_TRUE(steam_triton_parse_report(r.data(), r.size(), s));
    EXPECT_FALSE(s.has_imu);
    EXPECT_EQ(axis(s, Gamepad_AccelY), MOTION_ZERO);
}
} // namespace
