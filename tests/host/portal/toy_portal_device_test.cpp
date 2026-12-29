#include <gtest/gtest.h>
#include <vector>
#include "emulation/usb/toy_portal_device.h"
#include "emulation/usb/usb_devices.h"
#include "hid_descriptor.hpp"
#include "managers/profile_manager.hpp"
#include "pico/time.h"

using Bytes = std::vector<uint8_t>;

// What the device sent, and whether the endpoint is free
static std::vector<Bytes> sent;
static bool endpoint_ready = true;
static int out_arms = 0;
static uint8_t expected_out = 0x02;

extern "C" bool usbd_edpt_xfer(uint8_t, uint8_t ep_addr, uint8_t *, uint16_t, bool)
{
    EXPECT_EQ(ep_addr, expected_out);
    out_arms++;
    return true;
}

uint8_t UsbDevice::m_last_epin = 0x81;
uint8_t UsbDevice::m_last_epout = 0x01;
uint8_t UsbDevice::m_last_strid = 0;
void UsbDevice::process_suspended(bool, bool) {}

uint16_t HIDDevice::open(tusb_desc_interface_t const *, uint16_t max_len) { return max_len; }
bool HIDDevice::ready() { return endpoint_ready; }
bool HIDDevice::control_transfer(uint8_t, tusb_control_request_t const *) { return false; }
uint16_t HIDDevice::deferred_report_done(uint8_t, const AuthRequest &, uint8_t *, uint16_t) { return 0; }
bool HIDDevice::send_report(uint8_t len, uint8_t report_id, void const *report)
{
    EXPECT_EQ(report_id, 0);
    sent.emplace_back((const uint8_t *)report, (const uint8_t *)report + len);
    return true;
}
bool HIDDevice::interrupt_xfer(uint8_t ep_addr, xfer_result_t, uint32_t)
{
    EXPECT_EQ(tu_edpt_dir(ep_addr), TUSB_DIR_IN) << "HIDDevice would take the speaker's audio for a report";
    return true;
}

static Bytes padded(Bytes bytes, size_t size)
{
    bytes.resize(size);
    return bytes;
}

class SkylandersDeviceTest : public ::testing::Test
{
protected:
    ToyPortalDevice dev;
    ToyPortalLink link;
    std::shared_ptr<Profile> profile = std::make_shared<Profile>();

    void SetUp() override
    {
        sent.clear();
        endpoint_ready = true;
        out_arms = 0;
        UsbDevice::reset_ep();
        expected_out = 0x02;
        dev.subtype = profile->subtype = Skylanders;
        profile->portal = &link;
        dev.profiles.push_back(profile);
        dev.initialize();
    }
    void portal_sends(const Bytes &payload) { link.from_portal.push(skylanders_message(payload.data(), payload.size())); }
};

// Byte for byte what RPCS3 emulates (usb_device_skylander), apart from the power it asks for
TEST_F(SkylandersDeviceTest, DescriptorsMatchTheRealPortal)
{
    Bytes config(64);
    config.resize(dev.config_descriptor(config.data(), config.size()));
    const Bytes expected = {
        9, 0x04, 0, 0, 2, 0x03, 0, 0, 0,
        9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x1D, 0x00,
        7, 0x05, 0x81, 0x03, 0x40, 0x00, 1,
        7, 0x05, 0x02, 0x03, 0x40, 0x00, 1};
    EXPECT_EQ(config, expected);
    EXPECT_EQ(sizeof(tusb_desc_configuration_t) + config.size(), 0x29u);

    tusb_desc_device_t desc = {};
    dev.device_descriptor(&desc);
    EXPECT_EQ(desc.idVendor, 0x1430);
    EXPECT_EQ(desc.idProduct, 0x0150);
    EXPECT_EQ(desc.bcdDevice, 0x0100);
    EXPECT_EQ(desc.iSerialNumber, 0);
    char name[32] = {};
    EXPECT_TRUE(dev.device_name(desc.iManufacturer, name));
    EXPECT_STREQ(name, "Activision");
    EXPECT_TRUE(dev.device_name(desc.iProduct, name));
    EXPECT_STREQ(name, "Spyro Porta");
}

TEST_F(SkylandersDeviceTest, ReportsAre32BytesEachWay)
{
    auto d = hid_desc::parse(desc_hid_report_toy_portal);
    ASSERT_TRUE(d.ok) << d.error;
    EXPECT_FALSE(d.uses_report_ids);
    EXPECT_EQ(d.wire_bytes(hid_desc::ReportType::Input, 0), TOY_PORTAL_HID_SIZE);
    EXPECT_EQ(d.wire_bytes(hid_desc::ReportType::Output, 0), TOY_PORTAL_HID_SIZE);
    EXPECT_EQ(dev.report_desc_len(), sizeof(desc_hid_report_toy_portal));
}

TEST_F(SkylandersDeviceTest, PassesMessagesBothWays)
{
    const Bytes activate = padded({0x41, 0x01}, 32);
    dev.set_report(0, HID_REPORT_TYPE_OUTPUT, activate.data(), activate.size());
    ASSERT_NE(link.to_portal.front(), nullptr);
    uint8_t report[TOY_PORTAL_X360_SIZE];
    toy_portal_to_x360(Skylanders, *link.to_portal.front(), report);
    EXPECT_EQ(Bytes(report, report + 32), padded({0x0B, 0x14, 0x41, 0x01}, 32));

    // From a real 360 portal
    const Bytes figure = padded({0x51, 0x10, 0x01, 0xd5, 0x07, 0x00, 0x00, 0x12, 0x27, 0xec, 0x6e, 0x4b, 0xc2}, 30);
    portal_sends({0x41, 0x01, 0xff, 0x77});
    portal_sends(figure);
    dev.process(false, false);
    dev.process(false, false);
    dev.process(false, false);
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0], padded({0x41, 0x01, 0xff, 0x77}, 32));
    EXPECT_EQ(sent[1], padded(figure, 32));

    Bytes last(64);
    last.resize(dev.get_report(0, HID_REPORT_TYPE_INPUT, last.data(), last.size()));
    EXPECT_EQ(last, sent[1]);
}

TEST_F(SkylandersDeviceTest, KeepsTheMessageWhileTheEndpointIsBusy)
{
    portal_sends({0x53});
    endpoint_ready = false;
    dev.process(false, false);
    EXPECT_TRUE(sent.empty());
    endpoint_ready = true;
    dev.process(false, false);
    EXPECT_EQ(sent.size(), 1u);
}

// Audio can hold any byte, and 'W' would write to a figure
TEST_F(SkylandersDeviceTest, SpeakerAudioIsNeverACommand)
{
    EXPECT_TRUE(dev.interrupt_xfer(0x02, XFER_RESULT_SUCCESS, 64));
    EXPECT_EQ(link.to_portal.front(), nullptr);
    EXPECT_EQ(out_arms, 1);
}

// The queue holds 64ms, 16 packets, and the game waits for the portal to play some of it
TEST_F(SkylandersDeviceTest, AudioGoesAsFastAsThePortalPlaysIt)
{
    gip_fake_time::now_us = 0;
    const Bytes on = padded({'M', 0x01}, 32);
    dev.set_report(0, HID_REPORT_TYPE_OUTPUT, on.data(), on.size());
    link.receive(skylanders_message((const uint8_t *)"M\x01\x00\x19", 4));
    for (int i = 0; i < 16; i++)
        dev.interrupt_xfer(0x02, XFER_RESULT_SUCCESS, 64);
    EXPECT_EQ(link.audio.samples(), 512u);
    EXPECT_EQ(out_arms, 15);
    dev.process(false, false);
    EXPECT_EQ(out_arms, 15);
    int16_t samples[32];
    ASSERT_TRUE(link.audio.read_pcm(samples, 32));
    dev.process(false, false);
    EXPECT_EQ(out_arms, 16);
    // One that stops playing doesn't hold the game up for good
    dev.interrupt_xfer(0x02, XFER_RESULT_SUCCESS, 64);
    EXPECT_EQ(out_arms, 16);
    gip_fake_time::now_us += 200 * 1000;
    dev.process(false, false);
    EXPECT_EQ(out_arms, 17);
    EXPECT_EQ(link.to_portal.front()->data[0], 'M');
}

TEST_F(SkylandersDeviceTest, OnlyOutputReportsAreCommands)
{
    const Bytes data(32, 'W');
    dev.set_report(0, HID_REPORT_TYPE_FEATURE, data.data(), data.size());
    dev.set_report(0, HID_REPORT_TYPE_OUTPUT, data.data(), 0);
    EXPECT_EQ(link.to_portal.front(), nullptr);
}

TEST_F(SkylandersDeviceTest, DropsWhatThePortalSaidBeforeTheHostStartedIt)
{
    portal_sends({0x53});
    dev.open(nullptr, 32);
    dev.process(false, false);
    EXPECT_TRUE(sent.empty());
}

TEST_F(SkylandersDeviceTest, WithoutAPortalMessagesGoNowhere)
{
    portal_sends({0x53});
    profile->portal = nullptr;
    const Bytes activate = padded({0x41, 0x01}, 32);
    dev.set_report(0, HID_REPORT_TYPE_OUTPUT, activate.data(), activate.size());
    dev.open(nullptr, 32);
    dev.process(false, false);
    EXPECT_TRUE(sent.empty());
    EXPECT_EQ(link.to_portal.front(), nullptr);
}

struct OtherPortalDevice : ToyPortalDevice
{
    using HIDDevice::epout_buf;
};

// Both portals the way RPCS3 emulates them (usb_device_infinity, usb_device_dimensions)
class OtherPortalDeviceTest : public ::testing::TestWithParam<SubType>
{
protected:
    OtherPortalDevice dev;
    ToyPortalLink link{GetParam()};
    std::shared_ptr<Profile> profile = std::make_shared<Profile>();

    void SetUp() override
    {
        gip_fake_time::now_us = 0;
        sent.clear();
        endpoint_ready = true;
        out_arms = 0;
        expected_out = 0x01;
        UsbDevice::reset_ep();
        dev.subtype = profile->subtype = GetParam();
        profile->portal = &link;
        dev.profiles.push_back(profile);
        dev.initialize();
    }
    void game_sends(const Bytes &message)
    {
        memcpy(dev.epout_buf, message.data(), message.size());
        EXPECT_TRUE(dev.interrupt_xfer(0x01, XFER_RESULT_SUCCESS, message.size()));
    }
};
INSTANTIATE_TEST_SUITE_P(Portals, OtherPortalDeviceTest, ::testing::Values(DisneyInfinity, LegoDimensions));

TEST_P(OtherPortalDeviceTest, DescriptorsMatchTheRealPortal)
{
    Bytes config(64);
    config.resize(dev.config_descriptor(config.data(), config.size()));
    const Bytes expected = {
        9, 0x04, 0, 0, 2, 0x03, 0, 0, 0,
        9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x1D, 0x00,
        7, 0x05, 0x81, 0x03, 0x20, 0x00, 1,
        7, 0x05, 0x01, 0x03, 0x20, 0x00, 1};
    EXPECT_EQ(config, expected);
    tusb_desc_device_t desc = {};
    dev.device_descriptor(&desc);
    EXPECT_EQ(desc.idVendor, 0x0E6F);
    EXPECT_EQ(desc.idProduct, GetParam() == DisneyInfinity ? 0x0129 : 0x0241);
    char name[32] = {};
    EXPECT_TRUE(dev.device_name(desc.iProduct, name));
    EXPECT_STREQ(name, GetParam() == DisneyInfinity ? "Disney Infinity Base" : "LEGO(R) DIMENSIONS(TM)");
}

TEST_P(OtherPortalDeviceTest, MessagesUseTheOutEndpoint)
{
    Bytes message(32, 0x5a);
    game_sends(message);
    ASSERT_NE(link.to_portal.front(), nullptr);
    EXPECT_EQ(Bytes(link.to_portal.front()->data, link.to_portal.front()->data + 32), message);
    EXPECT_EQ(out_arms, 1);
    link.receive(message.data(), message.size());
    dev.process(false, false);
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], message);
}

// None get lost, unless the portal has stopped taking them
TEST_P(OtherPortalDeviceTest, TheGameWaitsForAFullPortal)
{
    for (uint8_t i = 0; i < ToyPortalLink::Queue::CAPACITY; i++)
        game_sends(Bytes(32, i));
    const int before = out_arms;
    EXPECT_EQ(before, (int)ToyPortalLink::Queue::CAPACITY - 1);
    dev.process(false, false);
    EXPECT_EQ(out_arms, before);
    link.to_portal.pop();
    dev.process(false, false);
    EXPECT_EQ(out_arms, before + 1);
    game_sends(Bytes(32, 0x77));
    EXPECT_EQ(out_arms, before + 1);
    EXPECT_EQ(link.to_portal.front()->data[0], 1);
    gip_fake_time::now_us += 200 * 1000;
    dev.process(false, false);
    EXPECT_EQ(out_arms, before + 2);
}
