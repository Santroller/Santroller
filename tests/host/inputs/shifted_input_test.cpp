// Shifted inputs: a "Primary Input" that only counts while the "Shift / Modifier Input" is held,
// or, with "Invert Shift (active when modifier is released)", only while it isn't. The
// configurator's Rock Band dual contact neck driver uses a pair per fret on one solo line:
// the main fret is shifted with invertShift, the solo fret without it, so exactly one of them is
// pressed whenever the fret is.
#include "inputs_test_support.hpp"
#include "input/shifted.hpp"

namespace
{
std::unique_ptr<ShiftedInput> shifted(std::unique_ptr<Input> input, std::unique_ptr<Input> shift, bool invert,
                                      bool has_invert = true)
{
    proto_ShiftedInput config = proto_ShiftedInput_init_default;
    config.has_invertShift = has_invert;
    config.invertShift = invert;
    auto result = std::make_unique<ShiftedInput>();
    result->load(config, std::move(input), std::move(shift));
    return result;
}

constexpr uint8_t FRET = 2;
constexpr uint8_t SOLO = 12;

class ShiftedTest : public InputsTest
{
};
} // namespace

TEST_F(ShiftedTest, OnlyPressedWhileShiftIsHeld)
{
    auto input = shifted(pin(FRET), pin(SOLO), false);
    EXPECT_FALSE(input->tick_digital());
    fake_pins::state[FRET] = true;
    EXPECT_FALSE(input->tick_digital());
    fake_pins::state[SOLO] = true;
    EXPECT_TRUE(input->tick_digital());
    fake_pins::state[FRET] = false;
    EXPECT_FALSE(input->tick_digital());
}

TEST_F(ShiftedTest, InvertedOnlyPressedWhileShiftIsReleased)
{
    auto input = shifted(pin(FRET), pin(SOLO), true);
    fake_pins::state[FRET] = true;
    EXPECT_TRUE(input->tick_digital());
    fake_pins::state[SOLO] = true;
    EXPECT_FALSE(input->tick_digital());
    fake_pins::state[FRET] = false;
    fake_pins::state[SOLO] = false;
    EXPECT_FALSE(input->tick_digital());
}

TEST_F(ShiftedTest, MissingInvertMeansNotInverted)
{
    auto input = shifted(pin(FRET), pin(SOLO), true, false);
    fake_pins::state[FRET] = true;
    EXPECT_FALSE(input->tick_digital());
    fake_pins::state[SOLO] = true;
    EXPECT_TRUE(input->tick_digital());
}

TEST_F(ShiftedTest, RockBandSoloFretsSplitOneFretIntoTwoLayers)
{
    // Main and solo green on the same pins, as configureRbShiftedFrets sets them up
    auto green = shifted(pin(FRET), pin(SOLO), true);
    auto solo_green = shifted(pin(FRET), pin(SOLO), false);
    struct Step
    {
        bool fret, solo, green, solo_green;
    };
    const Step steps[] = {
        {false, false, false, false},
        {true, false, true, false},
        // Sliding up to the solo frets: the solo line closes with the fret
        {true, true, false, true},
        {true, false, true, false},
        // A solo line on its own (another solo fret's contact) presses nothing here
        {false, true, false, false},
        {false, false, false, false},
    };
    for (const auto &step : steps)
    {
        fake_pins::state[FRET] = step.fret;
        fake_pins::state[SOLO] = step.solo;
        EXPECT_EQ(green->tick_digital(), step.green) << step.fret << step.solo;
        EXPECT_EQ(solo_green->tick_digital(), step.solo_green) << step.fret << step.solo;
    }
}

TEST_F(ShiftedTest, AnalogPassesThroughOnlyInTheActiveLayer)
{
    TestInput *whammy = nullptr;
    auto input = shifted(test_input(whammy), pin(SOLO), false);
    whammy->analog = 40000;
    EXPECT_EQ(input->tick_analog(), 0);
    fake_pins::state[SOLO] = true;
    EXPECT_EQ(input->tick_analog(), 40000);

    TestInput *other = nullptr;
    auto inverted = shifted(test_input(other), pin(SOLO), true);
    other->analog = 1234;
    EXPECT_EQ(inverted->tick_analog(), 0);
    fake_pins::state[SOLO] = false;
    EXPECT_EQ(inverted->tick_analog(), 1234);
}

TEST_F(ShiftedTest, MissingEitherInputIsNeverPressed)
{
    fake_pins::state[FRET] = true;
    fake_pins::state[SOLO] = true;
    auto no_shift = shifted(pin(FRET), nullptr, true);
    EXPECT_FALSE(no_shift->tick_digital());
    EXPECT_EQ(no_shift->tick_analog(), 0);
    EXPECT_FALSE(no_shift->valid());
    auto no_input = shifted(nullptr, pin(SOLO), false);
    EXPECT_FALSE(no_input->tick_digital());
    EXPECT_EQ(no_input->tick_analog(), 0);
    EXPECT_FALSE(no_input->valid());
    no_input->setup();
    no_shift->setup();
}

TEST_F(ShiftedTest, IdentityIsThePrimaryInput)
{
    TestInput *primary = nullptr;
    TestInput *shift = nullptr;
    auto input = shifted(test_input(primary, pin_id(FRET)), test_input(shift, pin_id(SOLO)), false);
    EXPECT_EQ(input->hardware_id(), pin_id(FRET));
    EXPECT_EQ(input->get_inner_input(), primary);
    EXPECT_EQ(input->get_shift_input(), shift);
    EXPECT_EQ(input->as_shortcut(), nullptr);
    EXPECT_TRUE(input->valid());
    shift->is_valid = false;
    EXPECT_FALSE(input->valid());
    primary->independent_analog = true;
    EXPECT_TRUE(input->has_independent_analog_value());
    input->setup();
    EXPECT_EQ(primary->setups, 1);
    EXPECT_EQ(shift->setups, 1);
}

TEST_F(ShiftedTest, LayerSwitchMidPressMovesTheOutput)
{
    // Pressing the modifier while the primary is held hands the press from one layer to the other
    // straight away (no latch)
    auto profile = make_profile();
    auto base = std::make_unique<ButtonMapping>(button_config(Gamepad_A), shifted(pin(FRET), pin(SOLO), true), 0, profile);
    auto layer = std::make_unique<ButtonMapping>(button_config(Gamepad_X), shifted(pin(FRET), pin(SOLO), false), 1, profile);
    fake_pins::state[FRET] = true;
    base->update(false, false);
    layer->update(false, false);
    EXPECT_TRUE(base->live_value());
    EXPECT_FALSE(layer->live_value());
    fake_pins::state[SOLO] = true;
    base->update(false, false);
    layer->update(false, false);
    EXPECT_FALSE(base->live_value());
    EXPECT_TRUE(layer->live_value());
}

namespace
{
// An event-driven input (a MIDI note or drum pad): each hit is read once, with its strength
class EventInput : public TestInput
{
public:
    uint16_t pending = 0;
    bool consumes_events() const override { return true; }
    bool consume_event(uint16_t &value) override
    {
        if (!pending)
        {
            return false;
        }
        value = pending;
        pending = 0;
        return true;
    }
    bool peek_event(uint16_t &value) override
    {
        value = pending;
        return pending != 0;
    }
    uint16_t tick_analog() override
    {
        uint16_t value = 0;
        consume_event(value);
        return value;
    }
};
} // namespace

TEST_F(ShiftedTest, AnalogPedalAsTheShiftUsesItsTrigger)
{
    // An analog hi-hat pedal swapping a cymbal between two layers: the pedal counts as held past
    // its trigger, and the cymbal's hit strength passes through to whichever layer is active
    TestInput *pedal = nullptr;
    TestInput *cymbal = nullptr;
    auto pedal_input = test_input(pedal);
    pedal_input->configure_digital_trigger(true, AnalogToDigitalTriggerType_JoyHigh, true, 30000, false, 0);
    auto closed = shifted(test_input(cymbal), std::move(pedal_input), false);
    cymbal->analog = 50000;
    pedal->analog = 10000;
    EXPECT_EQ(closed->tick_analog(), 0);
    pedal->analog = 40000;
    EXPECT_EQ(closed->tick_analog(), 50000);
}

TEST_F(ShiftedTest, GatedOffWhileTheShiftIsReleased)
{
    // So an axis mapping rests instead of calibrating the 0 it reads (issue #445)
    TestInput *stick = nullptr;
    auto input = shifted(test_input(stick), pin(SOLO), false);
    stick->analog = 40000;
    EXPECT_EQ(input->tick_analog(), 0);
    EXPECT_TRUE(input->gated_off());
    fake_pins::state[SOLO] = true;
    EXPECT_EQ(input->tick_analog(), 40000);
    EXPECT_FALSE(input->gated_off());
    // a digital read updates it too, even with the primary input released
    fake_pins::state[SOLO] = false;
    EXPECT_FALSE(input->tick_digital());
    EXPECT_TRUE(input->gated_off());
}

TEST_F(ShiftedTest, EventInputsPassThroughOnlyInTheActiveLayer)
{
    auto event = std::make_unique<EventInput>();
    auto *pad = event.get();
    auto input = shifted(std::move(event), pin(SOLO), false);
    EXPECT_TRUE(input->consumes_events());
    uint16_t value = 0;
    // A hit while the shift is off is used up, not kept for when it goes on
    pad->pending = 20000;
    EXPECT_FALSE(input->peek_event(value));
    EXPECT_FALSE(input->consume_event(value));
    EXPECT_EQ(value, 0);
    fake_pins::state[SOLO] = true;
    EXPECT_FALSE(input->consume_event(value));
    pad->pending = 30000;
    EXPECT_TRUE(input->peek_event(value));
    EXPECT_EQ(value, 30000);
    EXPECT_TRUE(input->consume_event(value));
    EXPECT_EQ(value, 30000);
    // Reading the value while the shift is off uses up the hit too
    fake_pins::state[SOLO] = false;
    pad->pending = 1000;
    EXPECT_EQ(input->tick_analog(), 0);
    fake_pins::state[SOLO] = true;
    EXPECT_EQ(input->tick_analog(), 0);
}

TEST_F(ShiftedTest, EventDrivenDrumMappingKeepsItsVelocity)
{
    auto profile = make_profile();
    auto event = std::make_unique<EventInput>();
    auto *pad = event.get();
    auto mapping = std::make_unique<ButtonMapping>(button_config(Gamepad_A), shifted(std::move(event), pin(SOLO), false), 0, profile);
    fake_pins::state[SOLO] = true;
    pad->pending = 25000;
    mapping->update(false, false);
    EXPECT_TRUE(mapping->live_value());
}
