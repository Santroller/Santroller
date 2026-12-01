#include <gtest/gtest.h>
#include "mappings/mapping_test_support.hpp"
#include "protocols/xinput.hpp"
#include "protocols/ps3.hpp"

// The Pro Keys touch strip. Read from a MIDI pitch bend it's decoded the way the MIDI Pro Adapter (and
// RPCS3's emulation of it) does: how far the wheel is from the middle, in steps of 64, is where the strip
// is touched, with the middle being untouched.
namespace
{
class ProKeysTouchPad : public MappingTest
{
protected:
    std::shared_ptr<Profile> profile = make_profile(ProKeys);

    proto_Mapping config()
    {
        proto_Mapping config = stick_config();
        config.mapping.which_mapping = proto_Output_proKeyboardAxis_tag;
        config.mapping.mapping.proKeyboardAxis = ProKeyboardTouchPad;
        return config;
    }

    // what the PS3 and 360 reports carry, for a 14 bit pitch bend (scaled up like MidiPitchBendInput does)
    std::pair<uint8_t, uint8_t> touch_pad(uint16_t bend, bool midi = true)
    {
        auto driven = drive<ProKeysAxisMapping>(config(), profile);
        driven.input->midi_pitch_bend = midi;
        driven.set_analog(bend << 2);
        Report<PS3RockBandProKeyboard_Data_t> ps3;
        driven->update_ps3(ps3.buf());
        Report<XInputRockBandKeyboard_Data_t> xinput;
        driven->update_xinput(xinput.buf());
        return {static_cast<uint8_t>(ps3.data.touchPad), static_cast<uint8_t>(xinput.data.touchPad)};
    }
};
} // namespace

TEST_F(ProKeysTouchPad, MidiPitchBendInTheMiddleIsUntouched)
{
    EXPECT_EQ(touch_pad(0x2000), (std::pair<uint8_t, uint8_t>{0, 0}));
    // within 4 steps of the middle still is
    EXPECT_EQ(touch_pad(0x2000 + 4 * 64), (std::pair<uint8_t, uint8_t>{0, 0}));
}

TEST_F(ProKeysTouchPad, MidiPitchBendDistanceIsThePosition)
{
    for (uint8_t position = 0x05; position <= 0x75; position++)
    {
        // either way from the middle
        EXPECT_EQ(touch_pad((0x80 + position) << 6).first, position) << int(position);
        EXPECT_EQ(touch_pad((0x80 - position) << 6).first, position) << int(position);
    }
    // and past the strip's ends is its end
    EXPECT_EQ(touch_pad(0x3FFF), (std::pair<uint8_t, uint8_t>{0x75, 0x75}));
    EXPECT_EQ(touch_pad(0), (std::pair<uint8_t, uint8_t>{0x75, 0x75}));
}

TEST_F(ProKeysTouchPad, OtherInputsScaleStraightThrough)
{
    EXPECT_EQ(touch_pad(0x2000, false).first, 0x2000 >> 7);
}
