// src/devices/usb/host/xone_host.cpp: the USB host driver for Xbox One controllers, playing the
// controller through the fake TinyUSB host in support/gip (IN transfers are written into the
// buffer the driver armed, OUT transfers are recorded).
#include <gtest/gtest.h>
#include <algorithm>

#include "devices/usb.hpp"
#include "devices/usb/host/xone_host.h"
#include "gip_fakes.hpp"
#include "gip_test_support.hpp"
#include "pico/time.h"
#include "plasticband_metadata.hpp"
#include "protocols/toy_portal.hpp"
#include "usb/auth_broker.h"
#include "xgip_protocol.h"

using namespace gip_test;
namespace pb = gip_test::plasticband;

namespace
{
constexpr uint8_t ADDR = 1;
constexpr uint8_t EP_IN = 0x81;
constexpr uint8_t EP_OUT = 0x02;

// [MS-GIPUSB] Table 9: GIP data interface 0, class 0xFF, subclass 0x47, protocol 0xD0, with a
// 64 byte interrupt IN and OUT endpoint
const uint8_t GIP_INTERFACE[] = {
    0x09,
    0x04,
    0x00,
    0x00,
    0x02,
    0xFF,
    0x47,
    0xD0,
    0x00,
    0x07,
    0x05,
    EP_OUT,
    0x03,
    0x40,
    0x00,
    0x04,
    0x07,
    0x05,
    EP_IN,
    0x03,
    0x40,
    0x00,
    0x04,
};

class XoneHost : public ::testing::Test
{
protected:
    std::shared_ptr<UsbHostDevice> usb;
    std::shared_ptr<XboxOneHost> host;

    void SetUp() override
    {
        gip_fake::reset();
        usb = std::make_shared<UsbHostDevice>(ADDR, 0);
        host_devices[ADDR] = usb;
        uint16_t len = 0;
        auto itf = XboxOneHost::open(usb, (tusb_desc_interface_t const *)GIP_INTERFACE, sizeof(GIP_INTERFACE), &len);
        ASSERT_TRUE(itf);
        EXPECT_EQ(len, sizeof(GIP_INTERFACE));
        usb->host_devices_by_itf[0] = itf;
        host = std::static_pointer_cast<XboxOneHost>(itf);
        host->set_config();
    }
    void TearDown() override
    {
        if (host)
        {
            host->disconnect();
        }
        host.reset();
        usb.reset();
        gip_fake::reset();
    }

    // The controller sends one transfer
    void from_controller(const Bytes &wire)
    {
        ASSERT_NE(gip_fake::host_in_buffer, nullptr);
        ASSERT_LE(wire.size(), gip_fake::host_in_size);
        memcpy(gip_fake::host_in_buffer, wire.data(), wire.size());
        host->xfer_cb(EP_IN, XFER_RESULT_SUCCESS, wire.size());
    }
    // The metadata transfer, with the driver's main loop running between USB transfers;
    // returns what the driver sent meanwhile
    std::vector<Bytes> send_metadata(const Bytes &md, uint8_t seq = 0x01)
    {
        std::vector<Bytes> sent;
        auto frags = fragments(GIP_DEVICE_DESCRIPTOR, seq, md);
        frags.push_back(fragment_complete(GIP_DEVICE_DESCRIPTOR, seq, md.size()));
        for (auto &f : frags)
        {
            from_controller(f);
            for (auto &p : drain())
                sent.push_back(p);
        }
        return sent;
    }
    // Run the driver until it has nothing left to send; returns what it sent
    std::vector<Bytes> drain()
    {
        std::vector<Bytes> sent;
        for (int i = 0; i < 64; i++)
        {
            size_t before = gip_fake::host_out.size();
            gip_fake_time::advance_ms(1);
            host->update(false, false);
            if (gip_fake::host_out.size() == before && gip_report_queue_empty(host->m_report_queue))
                break;
        }
        for (auto &t : gip_fake::host_out)
        {
            EXPECT_EQ(t.ep, EP_OUT);
            sent.push_back(t.data);
        }
        gip_fake::host_out.clear();
        return sent;
    }
    static std::vector<Bytes> without_acks(const std::vector<Bytes> &packets)
    {
        std::vector<Bytes> out;
        for (auto &p : packets)
            if (!p.empty() && p[0] != GIP_ACK_RESPONSE)
                out.push_back(p);
        return out;
    }
};

proto_Output rb_button(proto_RockBandGuitarButtonType b)
{
    proto_Output o = {};
    o.which_mapping = proto_Output_rbButton_tag;
    o.mapping.rbButton = b;
    return o;
}
} // namespace

TEST_F(XoneHost, OpensTheGipDataInterface)
{
    EXPECT_EQ(gip_fake::enumerating.size(), 1u);
    EXPECT_EQ(gip_fake::host_in_arms, 1);
    EXPECT_EQ(gip_fake::host_in_size, 64);
    EXPECT_TRUE(host->has_rumble());
    EXPECT_TRUE(host->has_player_led());
}

TEST_F(XoneHost, IgnoresOtherVendorInterfaces)
{
    uint8_t xinput[sizeof(GIP_INTERFACE)];
    memcpy(xinput, GIP_INTERFACE, sizeof(xinput));
    xinput[6] = 0x5D; // XInput subclass
    xinput[7] = 0x01;
    uint16_t len = 0;
    EXPECT_FALSE(XboxOneHost::open(usb, (tusb_desc_interface_t const *)xinput, sizeof(xinput), &len));
}

// The metadata exchange from the host's side: every ACME fragment is acked on the OUT endpoint
// (xone gip_acknowledge_pkt layout), the device is identified from its metadata, and the
// interface becomes assignable with the console auth relay registered
TEST_F(XoneHost, MetadataExchange)
{
    const Bytes &md = pb::MADCATZ_STRATOCASTER_METADATA;
    auto sent = send_metadata(md, 0x05);
    ASSERT_GE(sent.size(), 2u);
    EXPECT_EQ(sent[0], ack(GIP_DEVICE_DESCRIPTOR, 0x05, 58, md.size() - 58));
    EXPECT_EQ(sent[1], ack(GIP_DEVICE_DESCRIPTOR, 0x05, md.size(), 0));
    EXPECT_EQ(host->subtype(), RockBandGuitar);
    EXPECT_TRUE(gip_fake::enumerating.empty());
    ASSERT_EQ(gip_fake::assignable.size(), 1u);
    EXPECT_EQ(gip_fake::assignable[0].get(), host.get());
    EXPECT_TRUE(auth_broker.has_handler(ModeXboxOne));
    EXPECT_EQ(gip_fake::delayed_init_calls, 1);
    // The IN endpoint is re-armed after every transfer
    EXPECT_GT(gip_fake::host_in_arms, 5);
}

// The packets the host sends to bring a controller up, in order: the Metadata Request answering
// its Hello ([MS-GIPUSB] Figure 3; xone gip_request_identification), then for a Rock Band
// instrument Set Device State START and the guide LED on (xpad xboxone_power_on /
// xboxone_led_on), then xpad's xboxone_auth_done. Metadata / Set State / LED share the global
// sequence pool, security has its own ([MS-GIPUSB] Table 15). Each is queued whole (see
// GipDevice.QueuedPacketsAreWhole).
TEST_F(XoneHost, InitPacketsReachTheController)
{
    from_controller(packet(GIP_ANNOUNCE, FLAG_SYSTEM, 0x01, pb::MADCATZ_STRATOCASTER_HELLO));
    auto sent = drain();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], (Bytes{0x04, 0x20, 0x01, 0x00}));

    auto init = without_acks(send_metadata(pb::MADCATZ_STRATOCASTER_METADATA));
    ASSERT_EQ(init.size(), 3u);
    EXPECT_EQ(init[0], (Bytes{0x05, 0x20, 0x02, 0x01, 0x00}));
    EXPECT_EQ(init[1], (Bytes{0x0A, 0x20, 0x03, 0x03, 0x00, 0x01, 0x14}));
    EXPECT_EQ(init[2], (Bytes{0x06, 0x20, 0x01, 0x02, 0x01, 0x00}));
}

TEST_F(XoneHost, DecodesInputReports)
{
    send_metadata(pb::PDP_JAGUAR_METADATA);
    Bytes payload(10, 0);
    payload[5] = 0x01 | 0x10; // green, orange (PlasticBand: byte 5 upper fret bitmask)
    from_controller(packet(GIP_INPUT_REPORT, 0x00, 0x01, payload));
    proto_Output green = rb_button(RockBandGuitar_Green), orange = rb_button(RockBandGuitar_Orange), red = rb_button(RockBandGuitar_Red);
    EXPECT_TRUE(host->tick_digital(green));
    EXPECT_TRUE(host->tick_digital(orange));
    EXPECT_FALSE(host->tick_digital(red));
}

// A failed OUT transfer keeps the packet queued for the next update
TEST_F(XoneHost, RetriesBusyOutEndpoint)
{
    from_controller(packet(GIP_VIRTUAL_KEYCODE, FLAG_SYSTEM | FLAG_ACME, 0x09, {0x01, 0x5B}));
    gip_fake::host_out_fail = true;
    host->update(false, false);
    EXPECT_TRUE(gip_fake::host_out.empty());
    gip_fake::host_out_fail = false;
    auto sent = drain();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], ack(GIP_VIRTUAL_KEYCODE, 0x09, 2, 0));
}

// Rumble: [MS-GIPUSB] Table 56 Direct Motor Command - type 0x09, flags 0x00, 9 bytes: 0x00, motor
// bitmap ([3] left impulse, [2] right impulse, [1] left vibration, [0] right vibration), left /
// right impulse levels, left / right vibration levels in percent, duration (0 cancels), delay,
// repeat. PlasticBand's Xbox One template and xpad (GIP_MOTOR_R BIT(0), GIP_MOTOR_L BIT(1),
// GIP_MOTOR_RT BIT(2), GIP_MOTOR_LT BIT(3)) agree on the bitmap. The levels go in the vibration
// motor bytes, so src/devices/usb/host/xone_host.cpp XboxOneHost::set_rumble has to enable the
// vibration motors (0x01 / 0x02) in the bitmap, not just the trigger impulse motors (0x0C).
TEST_F(XoneHost, RumbleDrivesTheVibrationMotors)
{
    host->set_rumble(255, 128);
    auto sent = drain();
    ASSERT_EQ(sent.size(), 1u);
    Header h = decode(sent[0]);
    EXPECT_EQ(h.type, GIP_CMD_RUMBLE);
    EXPECT_EQ(h.flags, 0x00);
    EXPECT_NE(h.sequence, 0);
    Bytes p = payload_of(sent[0]);
    ASSERT_EQ(p.size(), 9u);
    EXPECT_EQ(p[1] & 0x03, 0x03) << "vibration motors not enabled, bitmap " << (int)p[1];
    EXPECT_EQ(p[4], 100);
    EXPECT_EQ(p[5], 50);
    EXPECT_NE(p[6], 0);

    host->set_rumble(0, 0);
    sent = drain();
    ASSERT_EQ(sent.size(), 1u);
    p = payload_of(sent[0]);
    ASSERT_EQ(p.size(), 9u);
    EXPECT_EQ(p[4], 0);
    EXPECT_EQ(p[5], 0);
}

// Guide button LED: [MS-GIPUSB] Table 41 - type 0x0A, flags 0x20 (a system message; 2.2.10.2: a
// message without the System flag "MUST be defined in the Metadata", and 0x0A isn't in a
// controller's message list), payload 0x00, pattern, intensity. xpad's xboxone_led_on is
// GIP_CMD_LED, GIP_OPT_INTERNAL, seq, 3, 0x00, GIP_LED_ON, 0x14. (src/devices/usb/host/xone_host.cpp
// XboxOneHost::send_feedback_packet builds from a reset XGIPProtocol, so set_player_led asks for
// the System flag explicitly.)
TEST_F(XoneHost, PlayerLedIsASystemMessage)
{
    host->set_player_led(1);
    auto sent = drain();
    ASSERT_EQ(sent.size(), 1u);
    Header h = decode(sent[0]);
    EXPECT_EQ(h.type, GIP_CMD_LED_ON);
    EXPECT_EQ(h.flags, FLAG_SYSTEM);
    EXPECT_EQ(payload_of(sent[0]), (Bytes{0x00, 0x01, 0x14}));
}

// Turning it off is Set Device State OFF (0x04, [MS-GIPUSB] 3.1.5.5.6), a system message like
// xone's gip_set_power_mode(GIP_PWR_OFF). A wired one stays powered, so it says hello again when
// its guide button is pressed, and has to be powered on again then
TEST_F(XoneHost, TurningOffIsSetDeviceStateOffAndItPowersOnAgainAfter)
{
    send_metadata(pb::MADCATZ_STRATOCASTER_METADATA);
    drain();
    host->power_off();
    auto sent = drain();
    ASSERT_EQ(sent.size(), 1u);
    Header h = decode(sent[0]);
    EXPECT_EQ(h.type, GIP_SET_STATE);
    EXPECT_EQ(h.flags, FLAG_SYSTEM);
    EXPECT_EQ(payload_of(sent[0]), (Bytes{GIP_STATE_OFF}));

    from_controller(packet(GIP_ANNOUNCE, FLAG_SYSTEM, 0x01, pb::MADCATZ_STRATOCASTER_HELLO));
    drain();
    auto init = without_acks(send_metadata(pb::MADCATZ_STRATOCASTER_METADATA));
    ASSERT_GE(init.size(), 1u);
    EXPECT_EQ(decode(init[0]).type, GIP_SET_STATE);
    EXPECT_EQ(payload_of(init[0]), (Bytes{GIP_STATE_START}));
}

// Security messages from the console are passed to the controller unchanged, re-fragmented with
// the same framing a real host uses (see xgip_fragment_test.cpp), and the controller's reply goes
// back to the console. send_report_from_host queues its first fragment whole (see
// GipDevice.QueuedPacketsAreWhole).
TEST_F(XoneHost, ConsoleSecurityMessagesReachTheController)
{
    send_metadata(pb::MICROSOFT_GAMEPAD_METADATA);
    Bytes message = message_bytes(218, 11);
    XGIPProtocol from_console;
    for (auto &f : fragments(GIP_AUTH, 0x07, message))
        ASSERT_TRUE(from_console.parse(f.data(), f.size()));
    Bytes done = fragment_complete(GIP_AUTH, 0x07, message.size());
    ASSERT_TRUE(from_console.parse(done.data(), done.size()));
    ASSERT_TRUE(auth_broker.forward_auth(ModeXboxOne, &from_console));

    Bytes reassembled;
    for (int round = 0; round < 10; round++)
    {
        for (auto &p : drain())
        {
            Header h = decode(p);
            if (h.type != GIP_AUTH)
                continue;
            if (h.length)
            {
                Bytes payload = payload_of(p);
                reassembled.insert(reassembled.end(), payload.begin(), payload.end());
            }
            if (h.flags & FLAG_ACME)
                from_controller(ack(GIP_AUTH, h.sequence, reassembled.size(), message.size() - reassembled.size()));
        }
    }
    EXPECT_EQ(reassembled, message);
}

// [MS-GIPUSB] 3.1.5.2: the first fragment asks for an ACK, and the rest of the message waits for it
TEST_F(XoneHost, RelayedSecurityMessageWaitsForTheFirstAck)
{
    send_metadata(pb::MICROSOFT_GAMEPAD_METADATA);
    Bytes message = message_bytes(218, 11);
    XGIPProtocol from_console;
    for (auto &f : fragments(GIP_AUTH, 0x07, message))
        ASSERT_TRUE(from_console.parse(f.data(), f.size()));
    Bytes done = fragment_complete(GIP_AUTH, 0x07, message.size());
    ASSERT_TRUE(from_console.parse(done.data(), done.size()));
    ASSERT_TRUE(auth_broker.forward_auth(ModeXboxOne, &from_console));

    auto sent = without_acks(drain());
    ASSERT_EQ(sent.size(), 1u);
    Header first = decode(sent[0]);
    ASSERT_TRUE(first.flags & FLAG_ACME);
    from_controller(ack(GIP_AUTH, first.sequence, first.length, message.size() - first.length));
    EXPECT_GT(without_acks(drain()).size(), 0u);
}

// A stalled transfer from the controller makes the driver ask for its metadata again; that
// request must not cut off a security message it is still relaying to the controller
TEST_F(XoneHost, MetadataRetryDoesNotCutOffARelayedSecurityMessage)
{
    send_metadata(pb::MICROSOFT_GAMEPAD_METADATA);
    Bytes message = message_bytes(218, 11);
    XGIPProtocol from_console;
    for (auto &f : fragments(GIP_AUTH, 0x07, message))
        ASSERT_TRUE(from_console.parse(f.data(), f.size()));
    Bytes done = fragment_complete(GIP_AUTH, 0x07, message.size());
    ASSERT_TRUE(from_console.parse(done.data(), done.size()));
    ASSERT_TRUE(auth_broker.forward_auth(ModeXboxOne, &from_console));

    // The first fragment goes out, and the rest waits for its ACK
    auto sent = without_acks(drain());
    ASSERT_EQ(sent.size(), 1u);
    Header first = decode(sent[0]);
    Bytes reassembled = payload_of(sent[0]);

    // Meanwhile the controller starts a fragmented message and goes quiet until the retry fires
    from_controller(fragments(GIP_DEVICE_DESCRIPTOR, 0x02, pb::MICROSOFT_GAMEPAD_METADATA)[0]);
    bool retried = false;
    for (int i = 0; i < 1100; i++)
    {
        gip_fake_time::advance_ms(1);
        host->update(false, false);
        for (auto &t : gip_fake::host_out)
            if (decode(t.data).type == GIP_DEVICE_DESCRIPTOR && decode(t.data).length == 0)
                retried = true;
        gip_fake::host_out.clear();
    }
    ASSERT_TRUE(retried);

    from_controller(ack(GIP_AUTH, first.sequence, reassembled.size(), message.size() - reassembled.size()));
    for (int round = 0; round < 10; round++)
    {
        for (auto &p : drain())
        {
            Header h = decode(p);
            if (h.type != GIP_AUTH)
                continue;
            if (h.length)
            {
                Bytes payload = payload_of(p);
                reassembled.insert(reassembled.end(), payload.begin(), payload.end());
            }
            if (h.flags & FLAG_ACME)
                from_controller(ack(GIP_AUTH, h.sequence, reassembled.size(), message.size() - reassembled.size()));
        }
    }
    EXPECT_EQ(reassembled, message);
}

// The controller's reply to a relayed security message goes back to the console
TEST_F(XoneHost, ControllerSecurityRepliesGoToTheConsole)
{
    std::vector<Bytes> to_console;
    auth_broker.register_response_handler(ModeXboxOne, [&](XGIPProtocol *p) {
        to_console.emplace_back(p->getData(), p->getData() + p->getDataLength());
    });
    send_metadata(pb::MICROSOFT_GAMEPAD_METADATA);
    Bytes reply = message_bytes(40, 2);
    from_controller(packet(GIP_AUTH, FLAG_SYSTEM, 0x03, reply));
    ASSERT_EQ(to_console.size(), 1u);
    EXPECT_EQ(to_console[0], reply);
}

// A controller keeps sending input and status while it answers the console, so those must not
// break up a fragmented security reply that is still being reassembled
TEST_F(XoneHost, InputDuringAFragmentedSecurityReplyKeepsTheReply)
{
    std::vector<Bytes> to_console;
    auth_broker.register_response_handler(ModeXboxOne, [&](XGIPProtocol *p) {
        to_console.emplace_back(p->getData(), p->getData() + p->getDataLength());
    });
    send_metadata(pb::MICROSOFT_GAMEPAD_METADATA);
    Bytes reply = message_bytes(218, 5);
    auto frags = fragments(GIP_AUTH, 0x04, reply);
    ASSERT_GE(frags.size(), 3u);
    for (size_t i = 0; i < frags.size(); i++)
    {
        from_controller(frags[i]);
        if (i == 0)
            from_controller(packet(GIP_INPUT_REPORT, 0, 0x10, Bytes(14, 0x00)));
        if (i == 1)
            from_controller(packet(GIP_STATUS, FLAG_SYSTEM, 0x11, {0x80, 0x00, 0x00, 0x00}));
    }
    from_controller(fragment_complete(GIP_AUTH, 0x04, reply.size()));
    ASSERT_EQ(to_console.size(), 1u);
    EXPECT_EQ(to_console[0], reply);
}

namespace
{
// A device plugged into the controller has its own client id in the header ([MS-GIPUSB] Table 14, Expansion
// Index)
constexpr uint8_t CHATPAD = 0x01;

// Enough metadata to name a chatpad: what xone's chatpad driver binds to, among its preferred types
// ([MS-GIPUSB] 2.2.2.4.7), padded out so it arrives in fragments
Bytes chatpad_metadata(const char *type = "Windows.Xbox.Input.Chatpad")
{
    Bytes md = message_bytes(70);
    md.insert(md.end(), type, type + strlen(type));
    return md;
}

class XoneChatpad : public XoneHost
{
protected:
    // The chatpad plugs in and says what it is, as xone sees it: Hello, Metadata Request, then the metadata.
    // Returns what the host sent from the Hello on
    std::vector<Bytes> plug_in(const Bytes &metadata)
    {
        from_controller(packet(GIP_ANNOUNCE, FLAG_SYSTEM | CHATPAD, 0x01, pb::MADCATZ_STRATOCASTER_HELLO));
        auto sent = drain();
        auto frags = fragments(GIP_DEVICE_DESCRIPTOR, 0x02, metadata, FLAG_SYSTEM | CHATPAD);
        frags.push_back(fragment_complete(GIP_DEVICE_DESCRIPTOR, 0x02, metadata.size(), FLAG_SYSTEM | CHATPAD));
        for (auto &f : frags)
        {
            from_controller(f);
            for (auto &p : drain())
                sent.push_back(p);
        }
        return sent;
    }
    // A boot keyboard report, in the HID report message ([MS-GIPUSB] 2.2.2.4.7: "MessageType 0xB (System flag
    // set)")
    void keys(uint8_t modifiers, uint8_t key)
    {
        from_controller(packet(0x0B, FLAG_SYSTEM | CHATPAD, 0x03, {modifiers, 0x00, key, 0, 0, 0, 0, 0}));
    }
    bool assignable(UsbHostInterface *device)
    {
        for (auto &d : gip_fake::assignable)
            if (d.get() == device)
                return true;
        return false;
    }
};
} // namespace

// xone's gip_handle_pkt_announce answers with gip_request_identification, and once the metadata names a chatpad its
// driver turns it on with gip_set_power_mode(GIP_PWR_ON), all with the chatpad's client id
TEST_F(XoneChatpad, IsIdentifiedAndTurnedOn)
{
    auto sent = plug_in(chatpad_metadata());
    ASSERT_FALSE(sent.empty());
    EXPECT_EQ(sent[0], (Bytes{GIP_DEVICE_DESCRIPTOR, FLAG_SYSTEM | CHATPAD, 0x01, 0x00}));
    auto power = without_acks(sent);
    ASSERT_EQ(power.size(), 2u);
    EXPECT_EQ(power[1], (Bytes{GIP_SET_STATE, FLAG_SYSTEM | CHATPAD, 0x02, 0x01, 0x00}));
    // and its fragments are acked as the chatpad's
    bool acked = false;
    for (auto &p : sent)
        if (p[0] == GIP_ACK_RESPONSE)
        {
            EXPECT_EQ(p[1], FLAG_SYSTEM | CHATPAD);
            EXPECT_EQ(p[6], FLAG_SYSTEM | CHATPAD);
            acked = true;
        }
    EXPECT_TRUE(acked);
}

TEST_F(XoneChatpad, ShowsUpAsAKeyboardOnceIdentified)
{
    plug_in(chatpad_metadata());
    host->update(false, false);
    ASSERT_TRUE(host->m_chatpad);
    EXPECT_TRUE(assignable(host->m_chatpad.get()));
    EXPECT_EQ(host->m_chatpad->subtype(), KeyboardMouse);
    // the controller is still its own device
    EXPECT_EQ(host->subtype(), Gamepad);
}

TEST_F(XoneChatpad, ReadsItsKeys)
{
    plug_in(chatpad_metadata());
    keys(0x02, 0x04); // left shift, A
    EXPECT_TRUE(host->m_chatpad->key_pressed(0x04));
    EXPECT_TRUE(host->m_chatpad->key_pressed(0xE1));
    EXPECT_FALSE(host->m_chatpad->key_pressed(0x05));
    keys(0x00, 0x00);
    EXPECT_FALSE(host->m_chatpad->key_pressed(0x04));
}

// Anything else plugged in (e.g. a headset adapter) is left alone, and nothing it sends reaches the controller
TEST_F(XoneChatpad, OtherDevicesAreIgnored)
{
    auto sent = without_acks(plug_in(chatpad_metadata("Windows.Xbox.Input.Headset")));
    ASSERT_EQ(sent.size(), 1u);
    host->update(false, false);
    EXPECT_FALSE(assignable(host->m_chatpad.get()));
    EXPECT_EQ(host->subtype(), Gamepad);
}

// GIP_STATUS without GIP_STATUS_CONNECTED (xone gip_handle_pkt_status)
TEST_F(XoneChatpad, GoesAwayWhenUnplugged)
{
    plug_in(chatpad_metadata());
    host->update(false, false);
    keys(0x00, 0x04);
    from_controller(packet(GIP_KEEPALIVE, FLAG_SYSTEM | CHATPAD, 0x04, {0x00}));
    host->update(false, false);
    EXPECT_FALSE(assignable(host->m_chatpad.get()));
    EXPECT_FALSE(host->m_chatpad->key_pressed(0x04));
}

// --- A real Skylanders portal (1430:09AA), from captures of it on a PC and an Xbox One. ---

namespace
{
const Bytes PORTAL_HELLO = {
    0x83, 0x98, 0x14, 0x14, 0x2c, 0xa0, 0x00, 0x00, 0x30, 0x14, 0xaa, 0x09, 0x01, 0x00,
    0x01, 0x00, 0x27, 0x02, 0x04, 0x00, 0x00, 0x01, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const Bytes PORTAL_METADATA = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xac, 0x00,
    0x84, 0x00, 0x16, 0x00, 0x1b, 0x00, 0x1e, 0x00, 0x27, 0x00, 0x2f, 0x00, 0x53, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x09, 0x08, 0x01,
    0x02, 0x03, 0x04, 0x06, 0x08, 0x1f, 0x60, 0x07, 0x01, 0x04, 0x05, 0x06, 0x08, 0x1f, 0x60, 0x01,
    0x21, 0x00, 0x41, 0x63, 0x74, 0x69, 0x76, 0x69, 0x73, 0x69, 0x6f, 0x6e, 0x2e, 0x58, 0x62, 0x6f,
    0x78, 0x2e, 0x53, 0x6b, 0x79, 0x6c, 0x61, 0x6e, 0x64, 0x65, 0x72, 0x73, 0x2e, 0x50, 0x6f, 0x72,
    0x74, 0x61, 0x6c, 0x03, 0x00, 0xa2, 0x88, 0x77, 0x1f, 0x60, 0xb8, 0x40, 0x9b, 0x36, 0x26, 0xec,
    0x56, 0xc7, 0xc4, 0x52, 0x56, 0xff, 0x76, 0x97, 0xfd, 0x9b, 0x81, 0x45, 0xad, 0x45, 0xb6, 0x45,
    0xbb, 0xa5, 0x26, 0xd6, 0xc9, 0x9c, 0xfd, 0x63, 0xee, 0x94, 0x5d, 0x4b, 0x9c, 0x4d, 0x8b, 0x86,
    0x4c, 0x14, 0x9c, 0xac, 0x01, 0x17, 0x00, 0x21, 0x1e, 0x00, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

Bytes portal_message(Bytes start)
{
    start.resize(SKYLANDERS_MESSAGE_SIZE);
    return start;
}
} // namespace

// It gets the start and guide light a console sends it, and none of a controller's rumble
TEST_F(XoneHost, PortalIsStartedLikeAConsoleDoes)
{
    from_controller(packet(GIP_ANNOUNCE, FLAG_SYSTEM, 0x02, PORTAL_HELLO));
    drain();
    EXPECT_EQ(host->toy_portal(), nullptr);
    auto init = without_acks(send_metadata(PORTAL_METADATA));
    EXPECT_EQ(host->subtype(), Skylanders);
    EXPECT_NE(host->toy_portal(), nullptr);
    ASSERT_EQ(init.size(), 3u);
    EXPECT_EQ(init[0], (Bytes{0x05, 0x20, 0x02, 0x01, 0x00}));
    EXPECT_EQ(init[1], (Bytes{0x0A, 0x20, 0x03, 0x03, 0x00, 0x01, 0x14}));
    EXPECT_EQ(init[2], (Bytes{0x06, 0x20, 0x01, 0x02, 0x01, 0x00}));
    // The console's auth can go to it, like any controller's
    EXPECT_TRUE(auth_broker.has_handler(ModeXboxOne));

    EXPECT_FALSE(host->has_rumble());
    EXPECT_FALSE(host->has_player_led());
    EXPECT_FALSE(host->can_power_off());
    host->set_rumble(255, 255);
    host->set_player_led(1);
    host->power_off();
    EXPECT_TRUE(drain().empty());
}

TEST_F(XoneHost, PortalMessagesGoBothWays)
{
    send_metadata(PORTAL_METADATA);
    auto *portal = host->toy_portal();
    ASSERT_NE(portal, nullptr);

    const Bytes activate = portal_message({0x41, 0x01}), reset = portal_message({0x52});
    portal->to_portal.push(skylanders_message(activate.data(), activate.size()));
    portal->to_portal.push(skylanders_message(reset.data(), reset.size()));
    auto sent = drain();
    ASSERT_EQ(sent.size(), 2u);
    // Byte for byte what the console sent it
    EXPECT_EQ(sent[0], concat({{0x21, 0x00, 0x01, 0x1e}, activate}));
    EXPECT_EQ(sent[1], concat({{0x21, 0x00, 0x02, 0x1e}, reset}));

    const Bytes activated = portal_message({0x41, 0x01, 0xff, 0x77}), id = portal_message({0x52, 0x02, 0x27});
    from_controller(concat({{0x21, 0x00, 0x01, 0x1e}, activated}));
    from_controller(concat({{0x21, 0x00, 0x02, 0x1e}, id}));
    for (const auto &expected : {activated, id})
    {
        const auto *message = portal->from_portal.front();
        ASSERT_NE(message, nullptr);
        EXPECT_EQ(Bytes(message->data, message->data + SKYLANDERS_MESSAGE_SIZE), expected);
        portal->from_portal.pop();
    }
    EXPECT_EQ(portal->from_portal.front(), nullptr);
}

// Also from a capture: a Disney Infinity base (0E6F:0229), which has longer messages and no speaker
TEST_F(XoneHost, InfinityMessagesGoBothWays)
{
    const Bytes metadata = {0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8e, 0x00, 0x66, 0x00, 0x16, 0x00, 0x1b, 0x00, 0x1c, 0x00, 0x23, 0x00, 0x29, 0x00, 0x45, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x02, 0x03, 0x04, 0x06, 0x1f, 0x05, 0x01, 0x04, 0x05, 0x06, 0x1f, 0x01, 0x19, 0x00, 0x44, 0x69, 0x73, 0x6e, 0x65, 0x79, 0x2e, 0x58, 0x62, 0x6f, 0x78, 0x2e, 0x49, 0x6e, 0x66, 0x69, 0x6e, 0x69, 0x74, 0x79, 0x2e, 0x42, 0x61, 0x73, 0x65, 0x02, 0x3c, 0x17, 0x0d, 0xe9, 0x9b, 0x30, 0xa6, 0x41, 0xa4, 0x77, 0x82, 0x6e, 0x2c, 0x97, 0xd8, 0x82, 0x56, 0xff, 0x76, 0x97, 0xfd, 0x9b, 0x81, 0x45, 0xad, 0x45, 0xb6, 0x45, 0xbb, 0xa5, 0x26, 0xd6, 0x01, 0x17, 0x00, 0x21, 0x20, 0x00, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    auto init = without_acks(send_metadata(metadata));
    EXPECT_EQ(host->subtype(), DisneyInfinity);
    ASSERT_EQ(init.size(), 3u);
    EXPECT_EQ(init[0], (Bytes{0x05, 0x20, 0x01, 0x01, 0x00}));
    EXPECT_FALSE(host->has_rumble());
    auto *portal = host->toy_portal();
    ASSERT_NE(portal, nullptr);
    EXPECT_EQ(portal->type(), DisneyInfinity);

    const Bytes start = {0xff, 0x11, 0x80, 0x00, 0x28, 0x63, 0x29, 0x20, 0x44, 0x69, 0x73, 0x6e, 0x65, 0x79, 0x20, 0x32, 0x30, 0x31, 0x33, 0xb6, 0xff, 0xff, 0xff, 0xff, 0xd0, 0xf5, 0x8b, 0x85, 0x00, 0x02, 0x00, 0x00};
    const Bytes started = {0xaa, 0x15, 0x00, 0x02, 0x00, 0x02, 0x00, 0x03, 0x04, 0x0c, 0x07, 0x20, 0x34, 0x34, 0x37, 0x50, 0x32, 0x57, 0x11, 0x00, 0x1b, 0x00, 0x34, 0xd5, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    portal->send(start.data(), start.size());
    auto sent = drain();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], concat({{0x21, 0x00, 0x01, 0x20}, start}));
    from_controller(concat({{0x21, 0x00, 0x01, 0x20}, started}));
    ASSERT_NE(portal->from_portal.front(), nullptr);
    EXPECT_EQ(Bytes(portal->from_portal.front()->data, portal->from_portal.front()->data + 32), started);
}

// The real portal's interfaces, whose speaker is turned on and sent to like a console does
TEST_F(XoneHost, PortalPlaysAudio)
{
    const uint8_t interfaces[] = {
        0x09, 0x04, 0x00, 0x00, 0x02, 0xff, 0x47, 0xd0, 0x00, 0x07, 0x05, 0x81, 0x03, 0x40, 0x00, 0x04,
        0x07, 0x05, 0x02, 0x03, 0x40, 0x00, 0x04, 0x09, 0x04, 0x01, 0x00, 0x00, 0xff, 0x47, 0xd0, 0x00,
        0x09, 0x04, 0x01, 0x01, 0x02, 0xff, 0x47, 0xd0, 0x00, 0x07, 0x05, 0x03, 0x01, 0x40, 0x00, 0x01,
        0x07, 0x05, 0x84, 0x01, 0x40, 0x00, 0x01};
    uint16_t len = 0;
    // Anything else keeps its audio to itself
    ASSERT_TRUE(XboxOneHost::open(usb, (tusb_desc_interface_t const *)interfaces, sizeof(interfaces), &len));
    EXPECT_EQ(len, 23);
    gip_fake::host_vid = 0x1430;
    auto itf = XboxOneHost::open(usb, (tusb_desc_interface_t const *)interfaces, sizeof(interfaces), &len);
    ASSERT_TRUE(itf);
    EXPECT_EQ(len, sizeof(interfaces));
    host->disconnect();
    host = std::static_pointer_cast<XboxOneHost>(itf);
    host->set_config();
    drain();
    EXPECT_TRUE(gip_fake::host_interface_set.empty());

    auto sent = send_metadata(PORTAL_METADATA);
    for (const auto &p : drain())
        sent.push_back(p);
    EXPECT_EQ(gip_fake::host_interface_set, (Bytes{1, 1}));
    EXPECT_EQ(gip_fake::host_opened_size, 52);
    EXPECT_TRUE(std::any_of(sent.begin(), sent.end(), [](const Bytes &p) {
        return p.size() == 7 && p[0] == 0x08 && p[1] == 0x20 && Bytes(p.begin() + 3, p.end()) == Bytes{0x03, 0x02, 0x00, 0x09};
    }));

    auto *portal = host->toy_portal();
    ASSERT_NE(portal, nullptr);
    portal->audio.requested(true);
    const Bytes loud(256 * 2, 0x11);
    portal->audio.push(PortalAudio::Format::Pcm, loud.data(), loud.size());
    gip_fake::host_out.clear();
    host->update(false, false);
    EXPECT_TRUE(gip_fake::host_out.empty()) << "it hasn't said its speaker is on";
    portal->audio.answered(true);
    for (int i = 0; i < 9; i++)
        host->update(false, false);
    ASSERT_EQ(gip_fake::host_out.size(), 9u);
    for (const auto &transfer : gip_fake::host_out)
    {
        EXPECT_EQ(transfer.ep, 0x03);
        ASSERT_EQ(transfer.data.size(), 4u * 52);
        for (size_t at = 0; at < transfer.data.size(); at += 52)
        {
            EXPECT_EQ(transfer.data[at], 0x60);
            EXPECT_EQ(transfer.data[at + 1], 0x20);
            EXPECT_NE(transfer.data[at + 2], 0);
            EXPECT_EQ(transfer.data[at + 3], 0x30);
        }
    }
    // 256 samples are 8 of these, and then silence
    EXPECT_EQ(gip_fake::host_out[7].data[100], 0x11);
    EXPECT_EQ(gip_fake::host_out[8].data[100], 0x00);
}

// More than the report queue holds, with an ack to send in the middle of it
TEST_F(XoneHost, PortalMessagesLeaveRoomForAcks)
{
    send_metadata(PORTAL_METADATA);
    auto *portal = host->toy_portal();
    ASSERT_NE(portal, nullptr);
    gip_fake::host_out_fail = true;
    for (uint8_t i = 0; i < 8; i++)
    {
        const uint8_t colour[] = {0x43, i};
        portal->to_portal.push(skylanders_message(colour, sizeof(colour)));
        host->update(false, false);
    }
    from_controller(packet(GIP_VIRTUAL_KEYCODE, FLAG_SYSTEM | FLAG_ACME, 0x09, {0x01, 0x5B}));
    gip_fake::host_out_fail = false;
    auto sent = drain();
    ASSERT_EQ(sent.size(), 9u);
    EXPECT_EQ(sent[0], ack(GIP_VIRTUAL_KEYCODE, 0x09, 2, 0));
    for (uint8_t i = 0; i < 8; i++)
    {
        EXPECT_EQ(sent[i + 1][4], 0x43);
        EXPECT_EQ(sent[i + 1][5], i);
    }
}

// 0x21 is only a portal's message when a portal sends it
TEST_F(XoneHost, OnlyPortalsHaveAPortal)
{
    send_metadata(pb::PDP_JAGUAR_METADATA);
    from_controller(packet(GIP_HID_REPORT, 0x00, 0x01, portal_message({0x53})));
    EXPECT_EQ(host->toy_portal(), nullptr);
    EXPECT_TRUE(host->has_rumble());
    EXPECT_TRUE(host->can_power_off());
}
