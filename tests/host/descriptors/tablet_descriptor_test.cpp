#include <gtest/gtest.h>
#include "firmware_descriptors.hpp"
#include "struct_fields.hpp"
#include "emulation/tablet.hpp"

// The drawing tablet device (HIDTabletDevice, src/emulation/usb/hid_tablet_device.cpp)

using namespace hid_desc;

static constexpr uint16_t kPageDigitizer = 0x0D;

TEST(TabletDescriptor, FieldsMatchTheStruct)
{
    auto d = parse(kHidTablet);
    ASSERT_TRUE(d.ok) << d.error;
    EXPECT_EQ(d.report_bytes(ReportType::Input, 0), sizeof(TabletReport));
    EXPECT_EQ(d.reports().size(), 1u);
    // tip switch, barrel switch, secondary barrel switch, in range
    uint32_t bit = 0;
    for (uint16_t id : {0x42, 0x44, 0x5A, 0x32})
    {
        const Element *e = d.find(ReportType::Input, 0, usage(kPageDigitizer, id));
        ASSERT_NE(e, nullptr) << std::hex << id;
        EXPECT_EQ(e->bit_offset, bit++);
        EXPECT_EQ(e->bit_size, 1u);
    }
    expect_field(d, ReportType::Input, 0, desktop(kDesktopX), FIELD(TabletReport, x), false);
    expect_field(d, ReportType::Input, 0, desktop(kDesktopY), FIELD(TabletReport, y), false);
    expect_field(d, ReportType::Input, 0, usage(kPageDigitizer, 0x30), FIELD(TabletReport, pressure), false);
}

TEST(TabletDescriptor, PositionHasASize)
{
    // libinput ignores a tablet it can't work out the resolution of
    auto d = parse(kHidTablet);
    const Element *x = d.find(ReportType::Input, 0, desktop(kDesktopX));
    const Element *y = d.find(ReportType::Input, 0, desktop(kDesktopY));
    const Element *pressure = d.find(ReportType::Input, 0, usage(kPageDigitizer, 0x30));
    for (const Element *e : {x, y})
    {
        EXPECT_EQ(e->unit, 0x11u); // cm
        EXPECT_EQ(e->logical_min, 0);
        EXPECT_EQ(e->logical_max, 0x7FFF);
        EXPECT_FALSE(e->relative());
    }
    EXPECT_EQ(x->physical_max, 1600);
    EXPECT_EQ(y->physical_max, 900);
    EXPECT_EQ(pressure->unit, 0u);
    EXPECT_EQ(pressure->physical_max, 0);
    EXPECT_EQ(pressure->logical_max, 0x7FFF);
}

TEST(TabletReport, HoldsThePositionOutOfRange)
{
    TabletReport report = {};
    TabletState state;
    state.has_position = state.has_detected = state.detected = state.has_pressure = true;
    state.x = 0xFFFF;
    state.y = 0x8000;
    tablet_update_report(tablet_pen_from_state(state), report);
    EXPECT_TRUE(report.inRange);
    EXPECT_FALSE(report.tip); // hovering
    EXPECT_EQ(report.x, 0x7FFF);
    EXPECT_EQ(report.y, 0x4000);

    state.pressure = 0xFFFF;
    state.button1 = true;
    tablet_update_report(tablet_pen_from_state(state), report);
    EXPECT_TRUE(report.tip);
    EXPECT_TRUE(report.button1);
    EXPECT_EQ(report.pressure, 0x7FFF);

    // what a lifted uDraw reads
    state.detected = false;
    state.x = 0;
    state.y = 0;
    tablet_update_report(tablet_pen_from_state(state), report);
    EXPECT_FALSE(report.inRange);
    EXPECT_FALSE(report.tip);
    EXPECT_FALSE(report.button1);
    EXPECT_EQ(report.pressure, 0);
    EXPECT_EQ(report.x, 0x7FFF);
    EXPECT_EQ(report.y, 0x4000);
}

TEST(TabletReport, OptionalMappings)
{
    // no detection or pressure mapping: always in range, and the tip is all or nothing
    TabletReport report = {};
    TabletState state;
    state.has_position = true;
    tablet_update_report(tablet_pen_from_state(state), report);
    EXPECT_TRUE(report.inRange);
    EXPECT_EQ(report.pressure, 0);
    state.tip = true;
    tablet_update_report(tablet_pen_from_state(state), report);
    EXPECT_TRUE(report.tip);
    EXPECT_EQ(report.pressure, 0x7FFF);
    // the device was unplugged
    state.has_position = false;
    tablet_update_report(tablet_pen_from_state(state), report);
    EXPECT_FALSE(report.inRange);
}
