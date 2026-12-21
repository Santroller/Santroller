#pragma once
#include <stdint.h>
#include "input.pb.h"

// Touchpads travel through mappings like any other axis: Gamepad_Touch1X / Y place finger 1 using the
// full axis range, and Gamepad_Touch1 says whether it is on the pad. Like the sticks, X grows to the right
// and Y grows upwards. Outputs with a touchpad collect them into a TouchState and send it in their own
// format afterwards.
enum TouchFinger : uint8_t
{
    TouchFinger1,
    TouchFinger2,
    TouchFingerCount
};

// The touchpad for one report. Fingers nothing was mapped to are lifted.
struct TouchState
{
    uint16_t x[TouchFingerCount] = {UINT16_MAX / 2, UINT16_MAX / 2};
    uint16_t y[TouchFingerCount] = {UINT16_MAX / 2, UINT16_MAX / 2};
    bool down[TouchFingerCount] = {};
};

inline bool is_touch_axis(GamepadAxisType axis)
{
    return axis >= Gamepad_Touch1X && axis <= Gamepad_Touch2Y;
}
inline TouchFinger touch_axis_finger(GamepadAxisType axis)
{
    return axis >= Gamepad_Touch2X ? TouchFinger2 : TouchFinger1;
}
inline bool touch_axis_is_y(GamepadAxisType axis)
{
    return axis == Gamepad_Touch1Y || axis == Gamepad_Touch2Y;
}
inline bool is_touch_button(GamepadButtonType button)
{
    return button == Gamepad_Touch1 || button == Gamepad_Touch2;
}
inline TouchFinger touch_button_finger(GamepadButtonType button)
{
    return button == Gamepad_Touch2 ? TouchFinger2 : TouchFinger1;
}

// For hosts with a signed position centred on the pad and Y pointing up, as Steam controllers send it
inline uint16_t touch_from_centered(int16_t value)
{
    return (uint16_t)value ^ 0x8000;
}

// DualShock 4 and DualSense touch points: a 7 bit touch id with bit 7 set while the finger is lifted,
// then 12 bit X and 12 bit Y, with Y counting down from the top. Every touch gets a new id.
#define PS_TOUCH_POINT_LEN 4
#define PS_TOUCH_LIFTED 0x80
#define PS4_TOUCHPAD_WIDTH 1920
#define PS4_TOUCHPAD_HEIGHT 942
#define PS5_TOUCHPAD_WIDTH 1920
#define PS5_TOUCHPAD_HEIGHT 1080

inline uint16_t ps_touch_to_axis(uint16_t value, uint16_t size)
{
    return value >= size - 1 ? UINT16_MAX : (uint16_t)((uint32_t)value * UINT16_MAX / (size - 1));
}

// For hosts: a Gamepad_Touch output from a report's two touch points, a button reading 1 while the finger is
// down. Returns false if the output isn't one. Bluetooth hosts leave the points zeroed until the controller
// sends full reports, so a point that is all zeros counts as lifted.
__attribute__((noipa)) inline bool ps_touch_host(const uint8_t *points, uint16_t width, uint16_t height, const proto_Output &type, uint16_t &value)
{
    if (type.which_mapping == proto_Output_gamepadButton_tag && is_touch_button(type.mapping.gamepadButton))
    {
        const uint8_t *p = points + touch_button_finger(type.mapping.gamepadButton) * PS_TOUCH_POINT_LEN;
        value = !(p[0] & PS_TOUCH_LIFTED) && (p[0] | p[1] | p[2] | p[3]);
        return true;
    }
    if (type.which_mapping == proto_Output_gamepadAxis_tag && is_touch_axis(type.mapping.gamepadAxis))
    {
        const uint8_t *p = points + touch_axis_finger(type.mapping.gamepadAxis) * PS_TOUCH_POINT_LEN;
        if (touch_axis_is_y(type.mapping.gamepadAxis))
            value = UINT16_MAX - ps_touch_to_axis((p[2] >> 4) | (p[3] << 4), height);
        else
            value = ps_touch_to_axis(p[1] | ((p[2] & 0x0F) << 8), width);
        return true;
    }
    return false;
}

// For outputs: the two touch points of a DualShock 4 / DualSense report. Keeps the touch ids between
// reports.
struct PSTouchEncoder
{
    uint8_t next_id = 0;
    uint8_t id[TouchFingerCount] = {};
    bool was_down[TouchFingerCount] = {};

    __attribute__((noipa)) void encode(const TouchState &touch, uint8_t *points, uint16_t width, uint16_t height)
    {
        for (uint8_t i = 0; i < TouchFingerCount; i++)
        {
            if (touch.down[i] && !was_down[i])
                id[i] = next_id++ & 0x7F;
            was_down[i] = touch.down[i];
            uint16_t x = (uint32_t)touch.x[i] * (width - 1) / UINT16_MAX;
            uint16_t y = (uint32_t)(UINT16_MAX - touch.y[i]) * (height - 1) / UINT16_MAX;
            uint8_t *p = points + i * PS_TOUCH_POINT_LEN;
            p[0] = id[i] | (touch.down[i] ? 0 : PS_TOUCH_LIFTED);
            p[1] = x & 0xFF;
            p[2] = (x >> 8) | ((y & 0x0F) << 4);
            p[3] = y >> 4;
        }
    }
};
