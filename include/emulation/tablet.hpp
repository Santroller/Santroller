#pragma once
#include "input/input.hpp"
#include "protocols/drawing_tablet.hpp"
#include <stdint.h>

// Enough to still be a press in every tablet's own units
#define TABLET_LIGHTEST_PRESSURE 0x0200

// Matches TUD_HID_REPORT_DESC_TABLET
typedef struct __attribute__((packed))
{
    uint8_t tip : 1;
    uint8_t button1 : 1;
    uint8_t button2 : 1;
    uint8_t inRange : 1;
    uint8_t : 4;
    uint16_t x;
    uint16_t y;
    uint16_t pressure;
} TabletReport;
static_assert(sizeof(TabletReport) == 7, "tablet report layout");

inline TabletPen tablet_pen_from_state(const TabletState &state)
{
    TabletPen pen;
    if (!state.has_position || (state.has_detected && !state.detected))
    {
        return pen;
    }
    pen.detected = true;
    pen.x = state.x;
    pen.y = state.y;
    // a tip button is a full press when there's no pressure, and the lightest one otherwise
    pen.pressure = state.has_pressure ? state.pressure : state.tip ? UINT16_MAX
                                                                   : 0;
    if (state.tip && pen.pressure < TABLET_LIGHTEST_PRESSURE)
    {
        pen.pressure = TABLET_LIGHTEST_PRESSURE;
    }
    pen.button1 = state.button1;
    pen.button2 = state.button2;
    return pen;
}

// The pen the mappings put together. There is only the one, so this is the last profile's with one near its tablet
template <typename Profiles>
inline TabletPen tablet_output_pen(const Profiles &profiles)
{
    TabletPen pen;
    for (const auto &profile : profiles)
    {
        const TabletState &state = profile->tablet_state();
        if (state.has_position && (!state.has_detected || state.detected))
        {
            pen = tablet_pen_from_state(state);
        }
    }
    return pen;
}

// The pen's position means nothing once it's out of range, and a host with nowhere to say so would send its cursor to a
// corner, so it stays where report last had it
inline void tablet_update_report(const TabletPen &pen, TabletReport &report)
{
    const uint16_t x = report.x, y = report.y;
    report = {};
    report.x = x;
    report.y = y;
    if (!pen.detected)
    {
        return;
    }
    report.inRange = true;
    // 15 bit, as a 16 bit maximum would read as negative
    report.x = pen.x >> 1;
    report.y = pen.y >> 1;
    report.tip = pen.pressure != 0;
    report.pressure = pen.pressure >> 1;
    report.button1 = pen.button1;
    report.button2 = pen.button2;
}
