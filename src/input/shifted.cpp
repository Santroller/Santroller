#include "input/shifted.hpp"

ShiftedInput::ShiftedInput()
{
}

void ShiftedInput::load(proto_ShiftedInput config, std::unique_ptr<Input> input, std::unique_ptr<Input> shift)
{
    m_input = std::move(input);
    m_shift = std::move(shift);
    m_invert_shift = config.has_invertShift ? config.invertShift : false;
}

void ShiftedInput::setup()
{
    if (m_input)
    {
        m_input->setup();
    }
    if (m_shift)
    {
        m_shift->setup();
    }
}

bool ShiftedInput::tick_digital_raw()
{
    if (!m_input || !m_shift)
    {
        return false;
    }
    bool input_pressed = m_input->tick_digital();
    return shift_active() && input_pressed;
}

bool ShiftedInput::shift_active()
{
    bool shift_pressed = m_shift->tick_digital();
    m_shift_was_active = m_invert_shift ? !shift_pressed : shift_pressed;
    return m_shift_was_active;
}

uint16_t ShiftedInput::tick_analog()
{
    if (!m_input || !m_shift)
    {
        return 0;
    }
    // Read the input even while the shift is off, so an event-driven input doesn't keep a hit
    // from then and send it once the shift goes on
    uint16_t value = m_input->tick_analog();
    return shift_active() ? value : 0;
}

bool ShiftedInput::consume_event(uint16_t &value)
{
    if (!m_input || !m_shift || !m_input->consume_event(value))
    {
        return false;
    }
    if (!shift_active())
    {
        value = 0;
        return false;
    }
    return true;
}

bool ShiftedInput::peek_event(uint16_t &value)
{
    if (!m_input || !m_shift || !m_input->peek_event(value))
    {
        return false;
    }
    if (!shift_active())
    {
        value = 0;
        return false;
    }
    return true;
}
