#include <gtest/gtest.h>
#include <vector>
#include "emulation/usb/usb_devices.h"
#include "emulation/usb/xinput_device.h"
#include "hardware/structs/usb.h"
#include "managers/profile_manager.hpp"
#include "protocols/toy_portal.hpp"

using Bytes = std::vector<uint8_t>;

static std::vector<Bytes> sent;
static Bytes control_reply;
static bool in_busy, xfer_ok, claimed;
static int out_arms;

extern "C"
{
    bool tud_mounted(void) { return true; }
    bool tud_suspended(void) { return false; }
    bool usbd_edpt_busy(uint8_t, uint8_t) { return in_busy; }
    bool usbd_edpt_claim(uint8_t, uint8_t) { return claimed ? false : (claimed = true); }
    bool usbd_edpt_release(uint8_t, uint8_t)
    {
        claimed = false;
        return true;
    }
    bool usbd_edpt_xfer(uint8_t, uint8_t ep_addr, uint8_t *buffer, uint16_t len, bool)
    {
        if (!(ep_addr & 0x80))
        {
            out_arms++;
            return true;
        }
        if (!xfer_ok)
            return false;
        claimed = false;
        sent.emplace_back(buffer, buffer + len);
        return true;
    }
    bool usbd_open_edpt_pair(uint8_t, uint8_t const *, uint8_t, uint8_t, uint8_t *, uint8_t *) { return true; }
    bool tud_control_xfer(uint8_t, tusb_control_request_t const *, void *buffer, uint16_t len)
    {
        control_reply.assign((uint8_t *)buffer, (uint8_t *)buffer + len);
        return true;
    }
    // libxsm3, recording the ids it's given
    uint8_t xsm3_id_data_ms_controller[0x1D];
    uint8_t xsm3_challenge_response[0x30];
    void xsm3_initialise_state() {}
    void xsm3_set_identification_data(const uint8_t *) {}
    void xsm3_do_challenge_init(uint8_t *) {}
    void xsm3_do_challenge_verify(uint8_t *) {}
    static uint16_t auth_vid, auth_pid;
    void xsm3_set_vid_pid(const uint8_t *, uint16_t vid, uint16_t pid)
    {
        auth_vid = vid;
        auth_pid = pid;
    }
}

uint8_t UsbDevice::m_last_epin = 0x81;
uint8_t UsbDevice::m_last_epout = 0x01;
uint8_t UsbDevice::m_last_strid = 0;
void UsbDevice::process_suspended(bool, bool) {}
uint32_t UsbDevice::min_report_interval_us() const { return 0; }

static Bytes padded(Bytes bytes, size_t size)
{
    bytes.resize(size);
    return bytes;
}

class XInputPortalTest : public ::testing::Test
{
protected:
    std::shared_ptr<XInputGamepadDevice> dev = std::make_shared<XInputGamepadDevice>();
    ToyPortalLink link;
    std::shared_ptr<Profile> profile = std::make_shared<Profile>();
    std::shared_ptr<FakeXInputMapping> mapping = std::make_shared<FakeXInputMapping>();

    void SetUp() override
    {
        sent.clear();
        control_reply.clear();
        in_busy = claimed = false;
        xfer_ok = true;
        out_arms = 0;
        auto &manager = ProfileManager::instance();
        manager.receiver = false;
        manager.devices = {dev};
        UsbDevice::reset_ep();
        make(Skylanders);
        profile->portal = &link;
        profile->mappings.push_back(mapping);
        dev->profiles.push_back(profile);
        dev->initialize();
    }
    void TearDown() override { ProfileManager::instance().devices.clear(); }
    void make(SubType subtype) { dev->subtype = profile->subtype = subtype; }
    void portal_sends(const Bytes &payload) { link.from_portal.push(skylanders_message(payload.data(), payload.size())); }
    void console_sends(const Bytes &packet)
    {
        memcpy(dev->epout_buf, packet.data(), packet.size());
        dev->interrupt_xfer(dev->m_epout, XFER_RESULT_SUCCESS, packet.size());
    }
    void process()
    {
        fake_usb_hw.sof_rd++;
        dev->process(false, false);
    }
    tusb_desc_device_t ids() const
    {
        tusb_desc_device_t desc = {};
        desc.idVendor = USB_VID;
        desc.idProduct = USB_PID;
        dev->device_descriptor(&desc);
        return desc;
    }
};

// The first interface of a real portal (1430:1F17), apart from its polling intervals
TEST_F(XInputPortalTest, DescribesItselfAsAPortal)
{
    Bytes config(64);
    config.resize(dev->config_descriptor(config.data(), config.size()));
    ASSERT_GT(config.size(), 26u);
    EXPECT_EQ(Bytes(config.begin() + 9, config.begin() + 26),
              (Bytes{0x11, 0x21, 0x10, 0x01, 0x24, 0x25, 0x81, 0x14, 0x03, 0x03, 0x03, 0x04, 0x13, dev->m_epout, 0x08, 0x03, 0x03}));
    EXPECT_EQ(ids().idVendor, 0x1430);
    EXPECT_EQ(ids().idProduct, 0x1F17);
    EXPECT_EQ(ids().bcdDevice, 0x0302);
}

TEST_F(XInputPortalTest, AuthenticatesWithThePortalsIds)
{
    XInputSecurityDevice security;
    tusb_control_request_t request = {};
    request.bmRequestType = 0xC1;
    request.bRequest = 0x81;
    security.control_transfer(CONTROL_STAGE_SETUP, &request);
    EXPECT_EQ(auth_vid, 0x1430);
    EXPECT_EQ(auth_pid, 0x1F17);
    make(Gamepad);
    security.control_transfer(CONTROL_STAGE_SETUP, &request);
    EXPECT_EQ(auth_vid, USB_VID);
    EXPECT_EQ(auth_pid, USB_PID);
}

TEST_F(XInputPortalTest, KeepsOurIdsAsAReceiverAndForOtherTypes)
{
    ProfileManager::instance().receiver = true;
    EXPECT_EQ(ids().idVendor, USB_VID);
    ProfileManager::instance().receiver = false;
    make(Gamepad);
    EXPECT_EQ(ids().idVendor, USB_VID);
}

TEST_F(XInputPortalTest, CapabilitiesListNoInputs)
{
    tusb_control_request_t request = {};
    request.bmRequestType = 0xC1;
    request.bRequest = HID_REQ_CONTROL_GET_REPORT;
    request.wValue = INPUT_CAPABILITIES_WVALUE;
    ASSERT_TRUE(dev->control_transfer(CONTROL_STAGE_SETUP, &request));
    EXPECT_EQ(control_reply, padded({0x00, 0x14, 0, 0, 0, 0, 0x30, 0x14, 0x17, 0x1F, 0x02, 0x03}, 20));
}

TEST_F(XInputPortalTest, PassesMessagesBothWays)
{
    console_sends(padded({0x0B, 0x14, 0x41, 0x01}, 32));
    ASSERT_NE(link.to_portal.front(), nullptr);
    EXPECT_EQ(link.to_portal.front()->data[0], 0x41);
    EXPECT_EQ(link.to_portal.front()->data[1], 0x01);
    EXPECT_EQ(out_arms, 1);

    portal_sends({0x41, 0x01, 0xff, 0x77});
    portal_sends({0x53, 0x05});
    process();
    process();
    process();
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0], padded({0x0B, 0x14, 0x41, 0x01, 0xff, 0x77}, 32));
    EXPECT_EQ(sent[1], padded({0x0B, 0x14, 0x53, 0x05}, 32));
}

TEST_F(XInputPortalTest, NeverSendsInputsButStillRunsMappings)
{
    process();
    EXPECT_TRUE(sent.empty());
    EXPECT_EQ(mapping->updates, 1);
}

TEST_F(XInputPortalTest, GamepadsStillSendInputs)
{
    make(Gamepad);
    portal_sends({0x53});
    process();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0][0], 0x00);
    EXPECT_EQ(sent[0][1], 0x14);
}

TEST_F(XInputPortalTest, KeepsTheMessageUntilItIsSent)
{
    portal_sends({0x53});
    in_busy = true;
    process();
    in_busy = false;
    xfer_ok = false;
    process();
    EXPECT_FALSE(claimed);
    EXPECT_TRUE(sent.empty());
    xfer_ok = true;
    process();
    EXPECT_EQ(sent.size(), 1u);
    EXPECT_EQ(link.from_portal.front(), nullptr);
}

// Audio can hold any byte, and 'W' would write to a figure
TEST_F(XInputPortalTest, OnlyPortalMessagesReachThePortal)
{
    Bytes audio(32, 'W');
    audio[0] = 0x0B;
    audio[1] = 0x17;
    console_sends(audio);
    console_sends({0x01, 0x03, 0x06});
    console_sends({0x00, 0x08, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00});
    EXPECT_EQ(link.to_portal.front(), nullptr);
    EXPECT_EQ(dev->player_led, 1);
    EXPECT_EQ(dev->rumble_calls, 1);
    EXPECT_EQ(out_arms, 3);
}

TEST_F(XInputPortalTest, AudioIsPassedOnAsItIs)
{
    console_sends(padded({0x0B, 0x14, 'M', 0x01}, 32));
    link.receive(skylanders_message((const uint8_t *)"M\x01\x00\x19", 4));
    Bytes audio(32, 0x57);
    audio[0] = 0x0B;
    audio[1] = 0x17;
    audio[31] = 0xA5;
    console_sends(audio);
    uint8_t codes[30];
    EXPECT_EQ(link.audio.samples(), 60u);
    ASSERT_TRUE(link.audio.read_g721(codes, sizeof(codes)));
    EXPECT_EQ(Bytes(codes, codes + 30), Bytes(audio.begin() + 2, audio.end()));
}

TEST_F(XInputPortalTest, WithoutAPortalNothingIsSent)
{
    portal_sends({0x53});
    profile->portal = nullptr;
    console_sends(padded({0x0B, 0x14, 0x41, 0x01}, 32));
    process();
    EXPECT_TRUE(sent.empty());
    EXPECT_EQ(link.to_portal.front(), nullptr);
}

TEST_F(XInputPortalTest, InfinityAndDimensionsHaveTheirOwnIds)
{
    for (SubType type : {DisneyInfinity, LegoDimensions})
    {
        make(type);
        Bytes config(64);
        config.resize(dev->config_descriptor(config.data(), config.size()));
        ASSERT_GT(config.size(), 14u);
        EXPECT_EQ(config[13], 0x21);
        EXPECT_EQ(ids().idVendor, 0x24C6);
        EXPECT_EQ(ids().idProduct, type == DisneyInfinity ? 0xFA00 : 0xFA01);
        EXPECT_EQ(ids().bcdDevice, 0x0100);
    }
}

// From FromDarkHell's captures of a real toy pad (24C6:FA01) on a 360
TEST_F(XInputPortalTest, DimensionsMessagesMatchARealToyPad)
{
    ToyPortalLink pad(LegoDimensions);
    make(LegoDimensions);
    profile->portal = &pad;
    const Bytes start = padded({0x0b, 0x16, 0x55, 0x0f, 0xb0, 0x01, 0x28, 0x63, 0x29, 0x20, 0x4c, 0x45, 0x47, 0x4f, 0x20, 0x32, 0x30, 0x31, 0x34, 0xf7}, 32);
    const Bytes started = padded({0x0b, 0x16, 0x55, 0x19, 0x01, 0x00, 0x10, 0x02, 0x01, 0x02, 0x02, 0x04, 0x06, 0xf5, 0x00, 0x19,
                                  0x46, 0x54, 0xea, 0xc2, 0x7e, 0xae, 0xa7, 0xa4, 0x40, 0x04, 0x01, 0x70, 0x23, 0x33}, 32);
    console_sends(start);
    ASSERT_NE(pad.to_portal.front(), nullptr);
    EXPECT_EQ(Bytes(pad.to_portal.front()->data, pad.to_portal.front()->data + 30), Bytes(start.begin() + 2, start.end()));
    // As any other version of the pad would answer
    pad.receive(started.data() + 2, started.size() - 2);
    process();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], started);
    // Skylanders' isn't one of its messages
    pad.to_portal.clear();
    console_sends(padded({0x0B, 0x14, 0x41, 0x01}, 32));
    EXPECT_EQ(pad.to_portal.front(), nullptr);
}

TEST_F(XInputPortalTest, InfinityMessagesHaveTheirOwnHeader)
{
    ToyPortalLink base(DisneyInfinity);
    make(DisneyInfinity);
    profile->portal = &base;
    console_sends(padded({0x0B, 0x16, 0x55, 0x01, 0x02, 0x58}, 32));
    EXPECT_EQ(base.to_portal.front(), nullptr);
    console_sends(padded({0x0B, 0x15, 0xff, 0x03, 0xb5, 0x01, 0xff, 0xb7}, 32));
    ASSERT_NE(base.to_portal.front(), nullptr);
    EXPECT_EQ(base.to_portal.front()->data[0], 0xff);
    const uint8_t reply[] = {0xaa, 0x01, 0x01, 0xac};
    base.receive(reply, sizeof(reply));
    process();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], padded({0x0B, 0x15, 0xaa, 0x01, 0x01, 0xac}, 32));
}
