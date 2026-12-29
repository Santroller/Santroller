// PortalAudio (src/protocols/toy_portal.cpp) and the G.721 codec it converts with
#include <gtest/gtest.h>
#include <cmath>
#include <vector>
#include "protocols/toy_portal.hpp"

using Format = PortalAudio::Format;

namespace
{
std::vector<int16_t> tone(size_t count)
{
    std::vector<int16_t> samples(count);
    for (size_t i = 0; i < count; i++)
        samples[i] = (int16_t)(8000 * std::sin(i * 2 * M_PI * 440 / 8000));
    return samples;
}
SkylandersMessage speaker(uint8_t on)
{
    const uint8_t message[] = {'M', on, 0x00, 0x19};
    return skylanders_message(message, sizeof(message));
}
} // namespace

// Any byte of it could be a 'W', which writes to a figure if it's taken for a message
TEST(PortalAudio, OnlyPlaysOnAPortalThatSaysItsSpeakerIsOn)
{
    const uint8_t data[64] = {'W'};
    int16_t out[32];
    ToyPortalLink link;
    link.audio.push(Format::Pcm, data, sizeof(data));
    link.receive(speaker(1));
    EXPECT_FALSE(link.audio.read_pcm(out, 32)) << "nothing asked for it";

    // Kept from when the game asks, as a decoder has to have all of it
    link.send(speaker(1));
    link.audio.push(Format::Pcm, data, sizeof(data));
    EXPECT_FALSE(link.audio.read_pcm(out, 32));
    link.receive(speaker(1));
    EXPECT_TRUE(link.audio.read_pcm(out, 32));

    // Without a speaker, or once it's turned off
    link.send(speaker(1));
    link.audio.push(Format::Pcm, data, sizeof(data));
    link.receive(speaker(0));
    link.audio.push(Format::Pcm, data, sizeof(data));
    EXPECT_FALSE(link.audio.read_pcm(out, 32));
    link.send(speaker(1));
    link.receive(speaker(1));
    link.audio.push(Format::Pcm, data, sizeof(data));
    link.restart();
    EXPECT_FALSE(link.audio.read_pcm(out, 32));
}

TEST(PortalAudio, ConvertsBetweenPortals)
{
    const auto samples = tone(4000);
    PortalAudio hid, x360;
    for (auto *audio : {&hid, &x360})
    {
        audio->requested(true);
        audio->answered(true);
    }
    double signal = 0, noise = 0;
    for (size_t at = 0; at + 60 <= samples.size(); at += 60)
    {
        hid.push(Format::Pcm, (const uint8_t *)&samples[at], 120);
        uint8_t codes[30];
        ASSERT_TRUE(hid.read_g721(codes, sizeof(codes)));
        x360.push(Format::G721, codes, sizeof(codes));
        int16_t out[60];
        ASSERT_TRUE(x360.read_pcm(out, 60));
        for (size_t i = 0; i < 60; i++)
        {
            signal += (double)samples[at + i] * samples[at + i];
            noise += std::pow((double)samples[at + i] - out[i], 2);
        }
    }
    EXPECT_GT(10 * std::log10(signal / noise), 25);
}

TEST(PortalAudio, Keeps24kHzForAnXboxOnePortal)
{
    PortalAudio audio;
    audio.requested(true);
    audio.answered(true);
    const auto samples = tone(1536);
    // Packets as long as the console's, two of which aren't a multiple of three samples
    size_t at = 0;
    for (size_t count : {24, 20, 28, 24})
    {
        audio.push(Format::Pcm24k, (const uint8_t *)&samples[at], count * 2);
        at += count;
    }
    ASSERT_EQ(audio.samples(), 32u);
    int16_t out[96];
    ASSERT_TRUE(audio.read_pcm_24k(out, 32));
    EXPECT_EQ(std::vector<int16_t>(out, out + 96), std::vector<int16_t>(samples.begin(), samples.begin() + 96));

    // Anything else gets the average of each three
    audio.push(Format::Pcm24k, (const uint8_t *)samples.data(), 1536 * 2);
    EXPECT_EQ(audio.samples(), PortalAudio::CAPACITY_SAMPLES);
    EXPECT_FALSE(audio.has_room(Format::Pcm24k, 2));
    int16_t low[512];
    ASSERT_TRUE(audio.read_pcm(low, 512));
    for (size_t i = 0; i < 512; i++)
        ASSERT_EQ(low[i], (samples[i * 3] + samples[i * 3 + 1] + samples[i * 3 + 2]) / 3);
    uint8_t codes[30];
    audio.push(Format::Pcm24k, (const uint8_t *)samples.data(), 180 * 2);
    EXPECT_TRUE(audio.read_g721(codes, sizeof(codes)));
    EXPECT_EQ(audio.samples(), 0u);
}

TEST(PortalAudio, Fills8kHzInFor24)
{
    PortalAudio audio;
    audio.requested(true);
    audio.answered(true);
    const int16_t samples[] = {300, -300, 0};
    audio.push(Format::Pcm, (const uint8_t *)samples, sizeof(samples));
    int16_t out[9];
    ASSERT_TRUE(audio.read_pcm_24k(out, 3));
    EXPECT_EQ(std::vector<int16_t>(out, out + 9), (std::vector<int16_t>{100, 200, 300, 100, -100, -300, -200, -100, 0}));
}

// What the reference implementation makes of the same samples, worked out with Sun's own code
TEST(PortalAudio, G721MatchesTheReference)
{
    const int16_t samples[] = {0, 2000, 6000, 12000, 20000, 9000, -4000, -16000, -30000, -12000, 500, 60};
    const uint8_t codes[] = {15, 7, 7, 7, 7, 7, 8, 8, 8, 8, 1, 15};
    const int16_t decoded[] = {0, 88, 120, 172, 244, 376, -488, -968, -2004, -4520, 688, -68};
    G721State encoder, decoder;
    for (size_t i = 0; i < std::size(samples); i++)
    {
        EXPECT_EQ(g721_encode(samples[i], encoder), codes[i]) << i;
        EXPECT_EQ(g721_decode(codes[i], decoder), decoded[i]) << i;
    }
}

TEST(PortalAudio, FullQueueKeepsWhatItHas)
{
    PortalAudio audio;
    audio.requested(true);
    audio.answered(true);
    const auto samples = tone(1024);
    for (size_t at = 0; at < 1024; at += 32)
        audio.push(Format::Pcm, (const uint8_t *)&samples[at], 64);
    EXPECT_EQ(audio.samples(), PortalAudio::CAPACITY_SAMPLES);
    EXPECT_FALSE(audio.has_room(Format::Pcm, 2));
    int16_t out[512];
    ASSERT_TRUE(audio.read_pcm(out, 512));
    EXPECT_EQ(std::vector<int16_t>(out, out + 512), std::vector<int16_t>(samples.begin(), samples.begin() + 512));
}
