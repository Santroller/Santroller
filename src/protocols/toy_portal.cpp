#include "protocols/toy_portal.hpp"

void PortalAudio::requested(bool on)
{
    // A 360 portal starts its decoder again whenever it gets one of these, so this does too
    clear();
    m_codec.reset();
    m_state = on ? State::Requested : State::Off;
}

void PortalAudio::answered(bool on)
{
    if (!on)
    {
        clear();
        m_state = State::Off;
    }
    else if (m_state == State::Requested)
    {
        m_state = State::On;
    }
}

void PortalAudio::clear()
{
    m_count = 0;
    m_last = 0;
}

bool PortalAudio::has_room(Format format, size_t len) const
{
    if (m_state == State::Off || !m_count || format != m_format)
    {
        return true;
    }
    return m_count + len <= capacity(format);
}

void PortalAudio::push(Format format, const uint8_t *data, size_t len)
{
    if (format != Format::G721)
    {
        len &= ~(size_t)1;
    }
    if (m_state == State::Off || !has_room(format, len) || len > capacity(format))
    {
        return;
    }
    if (format != m_format)
    {
        m_count = 0;
        m_format = format;
    }
    for (size_t i = 0; i < len; i++)
    {
        m_data[(m_head + m_count++) % sizeof(m_data)] = data[i];
    }
}

uint8_t PortalAudio::take()
{
    const uint8_t byte = m_data[m_head];
    m_head = (m_head + 1) % sizeof(m_data);
    m_count--;
    return byte;
}

int16_t PortalAudio::take_sample()
{
    const uint8_t low = take();
    return (int16_t)(low | take() << 8);
}

int16_t PortalAudio::take_8k()
{
    if (m_format == Format::Pcm)
    {
        return take_sample();
    }
    int32_t sum = 0;
    for (int i = 0; i < 3; i++)
    {
        sum += take_sample();
    }
    return sum / 3;
}

bool PortalAudio::read_pcm(int16_t *out, size_t count)
{
    if (samples() < count)
    {
        return false;
    }
    for (size_t i = 0; i < count; i += 2)
    {
        if (m_format != Format::G721)
        {
            out[i] = take_8k();
            if (i + 1 < count)
            {
                out[i + 1] = take_8k();
            }
            continue;
        }
        const uint8_t codes = take();
        out[i] = g721_decode(codes, m_codec);
        const int16_t second = g721_decode(codes >> 4, m_codec);
        if (i + 1 < count)
        {
            out[i + 1] = second;
        }
    }
    return true;
}

bool PortalAudio::read_g721(uint8_t *out, size_t len)
{
    if (samples() < len * 2)
    {
        return false;
    }
    for (size_t i = 0; i < len; i++)
    {
        if (m_format == Format::G721)
        {
            out[i] = take();
            continue;
        }
        const uint8_t low = g721_encode(take_8k(), m_codec);
        out[i] = low | g721_encode(take_8k(), m_codec) << 4;
    }
    return true;
}

bool PortalAudio::read_pcm_24k(int16_t *out, size_t count)
{
    if (samples() < count)
    {
        return false;
    }
    if (m_format == Format::Pcm24k)
    {
        for (size_t i = 0; i < count * 3; i++)
        {
            m_last = out[i] = take_sample();
        }
        return true;
    }
    // Read into the end, which is filled over from the start
    int16_t *in = out + count * 2;
    read_pcm(in, count);
    for (size_t i = 0; i < count; i++)
    {
        const int16_t next = in[i];
        for (int step = 1; step <= 3; step++)
        {
            *out++ = m_last + (next - m_last) * step / 3;
        }
        m_last = next;
    }
    return true;
}
