// src/emulation/usb/xone_device.cpp: the emulated Xbox One controller, played from the console's
// side through the fake TinyUSB device stack in support/gip. The static Hello / metadata tables it
// sends are also checked directly against [MS-GIPUSB] and the real devices they imitate.
#include <gtest/gtest.h>

#include "emulation/usb/usb_devices.h"
#include "emulation/usb/xone_device.h"
#include "gip_device_mappings.h"
#include "gip_fakes.hpp"
#include "gip_packet_handler.h"
#include "gip_test_support.hpp"
#include "managers/config_manager.hpp"
#include "pico/time.h"
#include "plasticband_metadata.hpp"
#include "protocols/toy_portal.hpp"
#include "usb/auth_broker.h"
#include "xgip_protocol.h"

using namespace gip_test;
namespace pb = gip_test::plasticband;

namespace
{
constexpr uint8_t EP_OUT = 0x01;
constexpr uint8_t EP_IN = 0x81;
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
    0x01,
    0x07,
    0x05,
    EP_IN,
    0x03,
    0x40,
    0x00,
    0x01,
};
const char *SOURCE = "src/emulation/usb/xone_device.cpp";

struct Emulated
{
    SubType subtype;
    const char *announce;
    const char *descriptor;
    uint16_t vid, pid;          // the real device it presents as (PlasticBand / [MS-GIPUSB])
    const char *preferred_type; // its class string
    SubType detected;           // what lib/gip_common makes of the metadata
    size_t report_size;         // size of the 0x20 report the emulation sends
};

// VID / PID and class strings: PlasticBand Instruments/*/Xbox One.md (Riffmaster 0E6F:0248,
// MadCatz drums 0738:4262, GHL 1430:079B) and Microsoft's Xbox One S pad 045E:02EA
const Emulated EMULATED[] = {
    {Gamepad, "announce_gamepad", "xb1_descriptor_gamepad", 0x045E, 0x02EA, "Windows.Xbox.Input.Gamepad", Gamepad, sizeof(XboxOneGamepad_Data_t)},
    {RockBandGuitar, "announce_guitar", "xb1_descriptor_guitar", 0x0E6F, 0x0248, "MadCatz.Xbox.Guitar.Stratocaster", RockBandGuitar, sizeof(XboxOneRockBandGuitar_Data_t)},
    {RockBandDrums, "announce_drum", "xb1_descriptor_drum", 0x0738, 0x4262, "MadCatz.Xbox.Drums.Glam", RockBandDrums, sizeof(XboxOneRockBandDrums_Data_t)},
    {LiveGuitar, "announce_ghl", "xb1_descriptor_ghl", 0x1430, 0x079B, "Activision.Xbox.Input.GH7", LiveGuitar, sizeof(XboxOneGHLGuitar_Data_t)},
};

uint16_t le16(const Bytes &b, size_t at)
{
    return b[at] | b[at + 1] << 8;
}

// The length a metadata blob declares for a message (0x20, the input report, by default), 0 if none
uint16_t declared_input_length(const Bytes &md, uint8_t message = 0x20)
{
    const uint8_t *dm = md.data() + 16;
    uint16_t msgs = dm[0] | dm[1] << 8;
    uint8_t count = dm[msgs];
    for (uint8_t i = 0; i < count; i++)
    {
        const uint8_t *e = dm + msgs + 1 + i * 23;
        if (e[2] == message)
            return e[3] | e[4] << 8;
    }
    return 0;
}

class XoneDevice : public ::testing::Test
{
protected:
    std::unique_ptr<XboxOneGamepadDevice> dev;
    uint8_t console_seq = 0;

    void SetUp() override
    {
        gip_fake::reset();
        ConfigManager::instance().set_xbox_one_legacy_adapter(false);
        ConfigManager::instance().set_xbox_one_legacy_adapter_gamepad(false);
        // ConfigManager is a singleton, so a forced mode would carry over into the next test
        ConfigManager::instance().set_mode_from_profile(false);
    }
    void TearDown() override
    {
        dev.reset();
        gip_fake::reset();
        ConfigManager::instance().set_xbox_one_legacy_adapter(false);
        ConfigManager::instance().set_xbox_one_legacy_adapter_gamepad(false);
        // ConfigManager is a singleton, so a forced mode would carry over into the next test
        ConfigManager::instance().set_mode_from_profile(false);
    }
    void plug(SubType subtype, bool with_profile = true)
    {
        dev = std::make_unique<XboxOneGamepadDevice>();
        dev->subtype = subtype;
        if (with_profile)
        {
            auto profile = std::make_shared<Profile>();
            profile->subtype = subtype;
            mapping = std::make_shared<FakeXboxOneMapping>();
            profile->mappings.push_back(mapping);
            dev->profiles.push_back(profile);
        }
        dev->update_identity();
        ASSERT_EQ(dev->open((tusb_desc_interface_t const *)GIP_INTERFACE, sizeof(GIP_INTERFACE)), sizeof(GIP_INTERFACE));
    }
    // The console sends one transfer
    void from_console(const Bytes &wire)
    {
        ASSERT_LE(wire.size(), sizeof(dev->epout_buf));
        memcpy(dev->epout_buf, wire.data(), wire.size());
        dev->interrupt_xfer(EP_OUT, XFER_RESULT_SUCCESS, wire.size());
    }
    uint8_t next_seq()
    {
        if (++console_seq == 0)
            console_seq = 1;
        return console_seq;
    }
    // Run the device's main loop for `ms`, returning what it sent to the console
    std::vector<Bytes> run(uint32_t ms)
    {
        for (uint32_t i = 0; i < ms; i++)
        {
            gip_fake_time::advance_ms(1);
            dev->process(false, false);
        }
        std::vector<Bytes> sent;
        for (auto &t : gip_fake::device_in)
        {
            EXPECT_EQ(t.ep, EP_IN);
            sent.push_back(t.data);
        }
        gip_fake::device_in.clear();
        return sent;
    }
    static std::vector<Bytes> of_type(const std::vector<Bytes> &packets, uint8_t type)
    {
        std::vector<Bytes> out;
        for (auto &p : packets)
            if (!p.empty() && p[0] == type)
                out.push_back(p);
        return out;
    }
    // Bring the device up the short way: START with no controller to relay auth to means the
    // device considers itself authenticated and starts sending input
    void start()
    {
        from_console(packet(GIP_SET_STATE, FLAG_SYSTEM, next_seq(), {GIP_STATE_START}));
        run(50);
    }

    std::shared_ptr<FakeXboxOneMapping> mapping;
};
} // namespace

// --- The static tables ---

// [MS-GIPUSB] Table 27 (Hello Device): 28 byte payload; Device ID is 8 bytes with the top two 0;
// VID / PID little-endian; RF, security and GIP protocol versions all MUST be 1.0
TEST(XoneDeviceTables, HelloPayloads)
{
    for (auto &e : EMULATED)
    {
        SCOPED_TRACE(e.announce);
        Bytes hello = firmware_table(SOURCE, e.announce);
        ASSERT_EQ(hello.size(), 28u);
        EXPECT_EQ(hello[6], 0x00);
        EXPECT_EQ(hello[7], 0x00);
        EXPECT_EQ(le16(hello, 8), e.vid);
        EXPECT_EQ(le16(hello, 10), e.pid);
        EXPECT_EQ(Bytes(hello.begin() + 22, hello.end()), (Bytes{0x01, 0x00, 0x01, 0x00, 0x01, 0x00}));
    }
}

// [MS-GIPUSB] 2.2.2: "At least one of the supported Major and Minor Firmware Version pairs listed in
// metadata MUST match what is provided by the Hello message or the host will stop responding"
TEST(XoneDeviceTables, HelloFirmwareVersionIsInTheMetadata)
{
    for (auto &e : EMULATED)
    {
        SCOPED_TRACE(e.announce);
        Bytes hello = firmware_table(SOURCE, e.announce);
        Bytes md = firmware_table(SOURCE, e.descriptor);
        ASSERT_GT(md.size(), 40u);
        uint16_t major = le16(hello, 12), minor = le16(hello, 14);
        size_t fw = 16 + le16(md, 16 + 2);
        uint8_t count = md[fw];
        bool found = false;
        for (uint8_t i = 0; i < count; i++)
            found |= le16(md, fw + 1 + i * 4) == major && le16(md, fw + 3 + i * 4) == minor;
        EXPECT_TRUE(found) << "Hello firmware " << major << "." << minor;
    }
}

// Metadata header: 16 bytes, version 1.0, total size = blob size ([MS-GIPUSB] 2.2.2 example); the
// host side's own detection maps the emulated metadata back to the emulated type
TEST(XoneDeviceTables, MetadataIsWellFormed)
{
    for (auto &e : EMULATED)
    {
        SCOPED_TRACE(e.descriptor);
        Bytes md = firmware_table(SOURCE, e.descriptor);
        ASSERT_GT(md.size(), 40u);
        EXPECT_EQ(le16(md, 0), 16);
        EXPECT_EQ(le16(md, 2), 1);
        EXPECT_EQ(le16(md, 14), md.size());
        // First preferred type string
        size_t preferred = 16 + le16(md, 16 + 10);
        ASSERT_GE(md[preferred], 1);
        uint16_t len = le16(md, preferred + 1);
        EXPECT_EQ(std::string(md.begin() + preferred + 3, md.begin() + preferred + 3 + len), e.preferred_type);
        EXPECT_EQ(gip_detect_device_subtype(md.data(), md.size(), GIP_DEVICE_TYPE_MAPPINGS, GIP_DEVICE_TYPE_MAPPING_COUNT), e.detected);
    }
}

// [MS-GIPUSB] 3.1.5.6.1.2 / 3.1.5.6.1.3: the 0x20 message length in metadata MUST include the
// whole report ("Otherwise, the message is filtered out") and the report size MUST stay consistent
TEST(XoneDeviceTables, InputReportMatchesTheDeclaredLength)
{
    for (auto &e : EMULATED)
    {
        if (e.subtype == LiveGuitar)
            continue; // GhlInputReportMatchesItsMetadata
        SCOPED_TRACE(e.descriptor);
        EXPECT_EQ(declared_input_length(firmware_table(SOURCE, e.descriptor)), e.report_size);
    }
}

// The real Guitar Hero Live guitar declares message 0x20 as 14 bytes (a gamepad-style navigation
// report) and sends its 27 byte guitar state as message 0x21, declared as 32 bytes (PlasticBand
// 6-Fret Guitar/Xbox One.md and the GHL dongle metadata dump); the emulated GHL metadata copies
// that. The emulation sends its PS3-style XboxOneGHLGuitar_Data_t as 0x21, so per
// [MS-GIPUSB] 3.1.5.6.1.2 the declared 0x21 length has to cover it.
TEST(XoneDeviceTables, GhlInputReportMatchesItsMetadata)
{
    Bytes md = firmware_table(SOURCE, "xb1_descriptor_ghl");
    EXPECT_EQ(declared_input_length(md), 14u);
    EXPECT_GE(declared_input_length(md, GHL_HID_REPORT), sizeof(XboxOneGHLGuitar_Data_t));
    EXPECT_EQ(declared_input_length(md, GHL_HID_REPORT), declared_input_length(pb::GHL_DONGLE_METADATA, GHL_HID_REPORT));
}

// --- Talking to the console ---

// [MS-GIPUSB] 3.1.5.5.1 / Table 27: about half a second after enumeration the device sends Hello,
// type 0x02, flags 0x20, payload 0x1C, sequence never 0
// (queued whole by xone_device.cpp - see GipDevice.QueuedPacketsAreWhole)
TEST_F(XoneDevice, SendsHello)
{
    plug(RockBandGuitar);
    auto sent = run(400);
    EXPECT_TRUE(sent.empty());
    sent = run(400);
    ASSERT_EQ(sent.size(), 1u);
    Header h = decode(sent[0]);
    EXPECT_EQ(h.type, GIP_ANNOUNCE);
    EXPECT_EQ(h.flags, FLAG_SYSTEM);
    EXPECT_NE(h.sequence, 0);
    EXPECT_EQ(h.length, 0x1Cu);
    Bytes payload = payload_of(sent[0]);
    Bytes expected = firmware_table(SOURCE, "announce_guitar");
    ASSERT_EQ(payload.size(), expected.size());
    // The first bytes of the device ID are filled in from the clock
    EXPECT_EQ(Bytes(payload.begin() + 3, payload.end()), Bytes(expected.begin() + 3, expected.end()));
}

// The metadata exchange from the console's side: Metadata Request, then the metadata in fragments
// framed per [MS-GIPUSB] 3.1.5.2 (same sequence throughout, InitFrag + ACME on the first, ACME on
// the last data fragment, then the empty complete fragment), pausing for the console's ACKs
TEST_F(XoneDevice, SendsItsMetadata)
{
    plug(RockBandDrums);
    run(600);
    uint8_t request_seq = next_seq();
    from_console(packet(GIP_DEVICE_DESCRIPTOR, FLAG_SYSTEM, request_seq, {}));
    Bytes expected = firmware_table(SOURCE, "xb1_descriptor_drum");
    Bytes reassembled;
    bool complete = false;
    std::vector<Header> headers;
    for (int round = 0; round < 50 && !complete; round++)
    {
        for (auto &p : of_type(run(40), GIP_DEVICE_DESCRIPTOR))
        {
            Header h = decode(p);
            headers.push_back(h);
            ASSERT_TRUE(h.flags & FLAG_FRAGMENT);
            if (h.length == 0)
            {
                EXPECT_EQ(h.tlo, expected.size());
                complete = true;
                break;
            }
            EXPECT_EQ(h.tlo, (h.flags & FLAG_INIT_FRAG) ? expected.size() : reassembled.size());
            Bytes payload = payload_of(p);
            reassembled.insert(reassembled.end(), payload.begin(), payload.end());
            if (h.flags & FLAG_ACME)
                from_console(ack(GIP_DEVICE_DESCRIPTOR, h.sequence, reassembled.size(), expected.size() - reassembled.size()));
        }
    }
    ASSERT_TRUE(complete);
    EXPECT_EQ(reassembled, expected);
    ASSERT_GE(headers.size(), 3u);
    EXPECT_EQ(headers.front().flags, FLAG_FRAGMENT | FLAG_INIT_FRAG | FLAG_SYSTEM | FLAG_ACME);
    EXPECT_TRUE(headers[headers.size() - 2].flags & FLAG_ACME);
    for (auto &h : headers)
        EXPECT_EQ(h.sequence, headers.front().sequence);
}

TEST_F(XoneDevice, LegacyAdapterAdvertisesGamepadIdsWhenEnabled)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    ConfigManager::instance().set_xbox_one_legacy_adapter_gamepad(true);
    plug(Gamepad);
    run(600);
    from_console(packet(GIP_DEVICE_DESCRIPTOR, FLAG_SYSTEM, next_seq(), {}));
    Bytes expected = firmware_table(SOURCE, "xb1_descriptor_legacy_adapter_gamepad");
    Bytes reassembled;
    bool complete = false;
    for (int round = 0; round < 50 && !complete; ++round)
    {
        for (const auto &p : of_type(run(40), GIP_DEVICE_DESCRIPTOR))
        {
            Header h = decode(p);
            if (h.length == 0)
            {
                complete = true;
                break;
            }
            Bytes payload = payload_of(p);
            reassembled.insert(reassembled.end(), payload.begin(), payload.end());
            if (h.flags & FLAG_ACME)
                from_console(ack(GIP_DEVICE_DESCRIPTOR, h.sequence, reassembled.size(), expected.size() - reassembled.size()));
        }
    }
    ASSERT_TRUE(complete);
    EXPECT_EQ(reassembled, expected);
    const std::string metadata(reassembled.begin(), reassembled.end());
    EXPECT_NE(metadata.find("Windows.Xbox.Input.Gamepad"), std::string::npos);
    EXPECT_NE(metadata.find("Activision.Xbox.Input.GH7"), std::string::npos);
}

TEST_F(XoneDevice, LegacyAdapterOmitsGamepadIdsByDefault)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(RockBandGuitar);
    run(600);
    from_console(packet(GIP_DEVICE_DESCRIPTOR, FLAG_SYSTEM, next_seq(), {}));
    Bytes expected = firmware_table(SOURCE, "xb1_descriptor_legacy_adapter");
    Bytes reassembled;
    bool complete = false;
    for (int round = 0; round < 50 && !complete; ++round)
    {
        for (const auto &p : of_type(run(40), GIP_DEVICE_DESCRIPTOR))
        {
            Header h = decode(p);
            if (h.length == 0)
            {
                complete = true;
                break;
            }
            Bytes payload = payload_of(p);
            reassembled.insert(reassembled.end(), payload.begin(), payload.end());
            if (h.flags & FLAG_ACME)
                from_console(ack(GIP_DEVICE_DESCRIPTOR, h.sequence, reassembled.size(), expected.size() - reassembled.size()));
        }
    }
    ASSERT_TRUE(complete);
    EXPECT_EQ(reassembled, expected);
    const std::string metadata(reassembled.begin(), reassembled.end());
    EXPECT_EQ(metadata.find("Windows.Xbox.Input.Gamepad"), std::string::npos);
    EXPECT_NE(metadata.find("MadCatz.Xbox.Module.Brangus"), std::string::npos);
    EXPECT_NE(metadata.find("Activision.Xbox.Input.GH7"), std::string::npos);
    EXPECT_NE(metadata.find("Windows.Xbox.Input.NavigationController"), std::string::npos);
}

TEST_F(XoneDevice, LegacyAdapterWithoutGamepadReportsInstrumentsAndNavigationOutsideRb4)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(Gamepad);
    mapping->bytes = {0x42, 0x01, 0xff, 0x03, 0x00, 0x00, 0xff, 0x7f}; // X + Guide + D-pad Up + trigger/stick.
    auto guitar = std::make_shared<Profile>();
    guitar->subtype = RockBandGuitar;
    auto guitar_mapping = std::make_shared<FakeXboxOneMapping>();
    guitar_mapping->bytes = {0x10};
    guitar->mappings.push_back(guitar_mapping);
    dev->profiles.push_back(guitar);

    run(600);
    from_console(packet(GIP_SET_STATE, FLAG_SYSTEM, next_seq(), {GIP_STATE_START}));
    auto sent = run(100);
    auto infos = of_type(sent, GIP_LEGACY_DEVICE_INFO);
    ASSERT_EQ(infos.size(), 1u);
    EXPECT_EQ(payload_of(infos[0])[0], 0);    // Guitar takes WLA slot 0 even after Gamepad.
    EXPECT_EQ(payload_of(infos[0])[1], 0x01); // Guitar.
    EXPECT_FALSE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());

    auto reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 2u);
    bool saw_guitar = false;
    bool saw_nav = false;
    for (const auto &report : reports)
    {
        auto payload = payload_of(report);
        ASSERT_EQ(payload.size(), sizeof(GipLegacyWirelessReport_t));
        if (payload[3] == 0x01)
        {
            saw_guitar = true;
            EXPECT_EQ(payload[0], 0x10);
            EXPECT_EQ(payload[2], 0);
        }
        else
        {
            saw_nav = true;
            // NavigationController: buttons only (bytes 0..1), bytes 2..13 stay zero (device_type == 0).
            EXPECT_EQ(payload[0], 0x40);
            EXPECT_EQ(payload[1], 0x01);
            EXPECT_EQ(Bytes(payload.begin() + 2, payload.end()), Bytes(12, 0));
        }
    }
    EXPECT_TRUE(saw_guitar);
    EXPECT_TRUE(saw_nav);

    // RB4 device-info request drops gamepad navigation reports until QUIESCE.
    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    mapping->bytes = {0x80, 0x02}; // Y + D-pad Down.
    guitar_mapping->bytes = {0x20};
    sent = run(100);
    reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(payload_of(reports[0])[0], 0x20);
    EXPECT_EQ(payload_of(reports[0])[2], 0);
    EXPECT_EQ(payload_of(reports[0])[3], 0x01);

    // QUIESCE keeps WLA layout for the guitar and restores gamepad NavigationController buttons.
    from_console(packet(GIP_SET_STATE, FLAG_SYSTEM, next_seq(), {GIP_STATE_QUIESCE}));
    sent = run(100);
    reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 2u);
    saw_guitar = false;
    saw_nav = false;
    for (const auto &report : reports)
    {
        auto payload = payload_of(report);
        ASSERT_EQ(payload.size(), sizeof(GipLegacyWirelessReport_t));
        if (payload[3] == 0x01)
        {
            saw_guitar = true;
            EXPECT_EQ(payload[0], 0x20);
            EXPECT_EQ(payload[2], 0);
        }
        else
        {
            saw_nav = true;
            EXPECT_EQ(payload[0], 0x80);
            EXPECT_EQ(payload[1], 0x02);
            EXPECT_EQ(Bytes(payload.begin() + 2, payload.end()), Bytes(12, 0));
        }
    }
    EXPECT_TRUE(saw_guitar);
    EXPECT_TRUE(saw_nav);
}

TEST_F(XoneDevice, ForcedModeUsesNativeGuitarIdentityEvenWithWlaEnabledAndMultiplePlayers)
{
    ConfigManager::instance().set_mode_from_profile(true);
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(RockBandGuitar);
    EXPECT_FALSE(dev->is_legacy_adapter());
    auto second = std::make_shared<Profile>();
    second->subtype = RockBandDrums;
    dev->profiles.push_back(second);
    EXPECT_FALSE(dev->update_identity());
    EXPECT_FALSE(dev->is_legacy_adapter());
    auto hello = of_type(run(600), GIP_ANNOUNCE);
    ASSERT_EQ(hello.size(), 1u);
    auto payload = payload_of(hello[0]);
    EXPECT_EQ(le16(payload, 8), 0x0e6f);
    EXPECT_EQ(le16(payload, 10), 0x0248);
    start();
    mapping->bytes = {0x10};
    auto reports = of_type(run(10), GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(payload_of(reports[0]).size(), sizeof(XboxOneRockBandGuitar_Data_t));
    EXPECT_EQ(payload_of(reports[0])[0], 0x10);
}

TEST_F(XoneDevice, Rb4IgnoresGamepadsButQuiesceRestoresTheirNavigation)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(Gamepad);
    run(600);
    start();
    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    mapping->bytes = {0x12}; // A and Guide.
    const size_t updates = mapping->updates;
    auto sent = run(400);
    EXPECT_GT(mapping->updates, updates);
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DEVICE_INFO).empty());
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
    EXPECT_TRUE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DISCONNECT).empty());

    from_console(packet(GIP_SET_STATE, FLAG_SYSTEM, next_seq(), {GIP_STATE_QUIESCE}));
    sent = run(100);
    auto reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(payload_of(reports[0])[0], 0x10);
    EXPECT_FALSE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());
}

TEST_F(XoneDevice, Rb4FiltersUnsupportedProfilesBeforeAllocatingAllFourSlots)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(Gamepad);
    for (SubType subtype : {LiveGuitar, Wheel, ProKeys})
    {
        auto profile = std::make_shared<Profile>();
        profile->subtype = subtype;
        dev->profiles.push_back(profile);
    }
    auto auth_holder = std::make_shared<Profile>();
    auth_holder->subtype = RockBandGuitar;
    auth_holder->xbox_one_auth_held = true;
    dev->profiles.push_back(auth_holder);
    for (SubType subtype : {RockBandGuitar, RockBandDrums, GuitarHeroGuitar, GuitarHeroDrums})
    {
        auto profile = std::make_shared<Profile>();
        profile->subtype = subtype;
        auto instrument_mapping = std::make_shared<FakeXboxOneMapping>();
        instrument_mapping->bytes = {0x10};
        profile->mappings.push_back(instrument_mapping);
        dev->profiles.push_back(profile);
    }
    run(600);
    start();
    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    auto sent = run(400);
    auto infos = of_type(sent, GIP_LEGACY_DEVICE_INFO);
    ASSERT_EQ(infos.size(), 4u);
    // Slots in profile order: RB guitar, RB drums, GH guitar, GH drums. An RB guitar
    // is XInput subtype 0x06 on the Harmonix VID, as a real one on the adapter is;
    // a GH guitar is 0x87 on RedOctane's
    struct ExpectedInfo
    {
        uint8_t subtype;
        uint16_t vid;
    };
    const ExpectedInfo expected[] = {
        {0x06, HARMONIX_VID},
        {0x88, HARMONIX_VID},
        {0x87, XBOX_REDOCTANE_VID},
        {0x88, HARMONIX_VID},
    };
    for (size_t i = 0; i < infos.size(); ++i)
    {
        auto info = payload_of(infos[i]);
        ASSERT_GE(info.size(), 6u);
        EXPECT_EQ(info[0], i);
        EXPECT_EQ(info[1], i % 2 == 0 ? 0x01 : 0x02);
        EXPECT_EQ((info[2] << 8) | info[3], expected[i].vid);
        EXPECT_EQ(info[5], expected[i].subtype);
    }
    auto reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 4u);
    bool seen[4] = {};
    for (const auto &report : reports)
    {
        auto payload = payload_of(report);
        ASSERT_EQ(payload.size(), 14u);
        EXPECT_EQ(payload[0], 0x10);
        ASSERT_LT(payload[2], 4u);
        seen[payload[2]] = true;
        EXPECT_EQ(payload[3], payload[2] % 2 == 0 ? 0x01 : 0x02);
    }
    for (bool player_seen : seen)
        EXPECT_TRUE(player_seen);
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DISCONNECT).empty());
}

class Rb4Instrument : public XoneDevice, public ::testing::WithParamInterface<SubType>
{
};

TEST_P(Rb4Instrument, AnnouncesAndReportsOnlyAnInstrumentDeviceType)
{
    const SubType subtype = GetParam();
    const bool drums = subtype == GuitarHeroDrums || subtype == RockBandDrums || subtype == PowerGigDrum;
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(subtype);
    run(600);
    start();
    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    mapping->bytes = {0x10};
    auto sent = run(100);
    auto infos = of_type(sent, GIP_LEGACY_DEVICE_INFO);
    ASSERT_EQ(infos.size(), 1u);
    EXPECT_EQ(payload_of(infos[0])[1], drums ? 0x02 : 0x01);
    auto reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(payload_of(reports[0])[3], drums ? 0x02 : 0x01);
}

INSTANTIATE_TEST_SUITE_P(Supported, Rb4Instrument, ::testing::Values(GuitarHeroGuitar, RockBandGuitar, PowerGigGuitar, ProGuitarMustang, ProGuitarSquier, RockRevolutionGuitar, GuitarHeroDrums, RockBandDrums, PowerGigDrum));

// Rock Band 4 asks again straight after an auto-calibrate; leaving that unanswered makes it start over every 2s
TEST_F(XoneDevice, Rb4AnswersADeviceInfoRequestRightAfterAnother)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(RockBandGuitar);
    run(600);
    start();
    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    run(10);
    from_console(packet(GIP_LEGACY_AUTO_CALIBRATE, 0, next_seq(), {0x00, 0x00}));
    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    auto infos = of_type(run(10), GIP_LEGACY_DEVICE_INFO);
    ASSERT_EQ(infos.size(), 1u);
    EXPECT_EQ(payload_of(infos[0])[0], 0);
    EXPECT_EQ(payload_of(infos[0])[1], 0x01);
}

TEST_F(XoneDevice, Rb4DisconnectsAnInstrumentReplacedByAGamepadAndAcceptsNewDrums)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(RockBandGuitar);
    run(600);
    start();
    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    run(100);

    dev->profiles[0]->subtype = Gamepad;
    mapping->bytes = {0x10};
    auto sent = run(100);
    auto disconnects = of_type(sent, GIP_LEGACY_DISCONNECT);
    ASSERT_EQ(disconnects.size(), 1u);
    EXPECT_EQ(payload_of(disconnects[0]), (Bytes{0}));
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DEVICE_INFO).empty());
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());

    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    sent = run(100);
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DEVICE_INFO).empty());
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DISCONNECT).empty());

    dev->profiles[0]->subtype = RockBandDrums;
    sent = run(100);
    auto infos = of_type(sent, GIP_LEGACY_DEVICE_INFO);
    ASSERT_EQ(infos.size(), 1u);
    EXPECT_EQ(payload_of(infos[0])[1], 0x02);
    auto reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(payload_of(reports[0])[3], 0x02);
}

TEST_F(XoneDevice, Rb4GamepadDescriptorAlsoReportsAnEmptySlotInBand)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    ConfigManager::instance().set_xbox_one_legacy_adapter_gamepad(true);
    plug(RockBandGuitar);
    run(600);
    start();
    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    run(100);

    dev->profiles[0]->subtype = Gamepad;
    mapping->bytes = {0x10};
    auto sent = run(100);
    auto disconnects = of_type(sent, GIP_LEGACY_DISCONNECT);
    ASSERT_EQ(disconnects.size(), 1u);
    EXPECT_EQ(payload_of(disconnects[0]), (Bytes{0}));
    auto reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    Bytes empty(14, 0);
    empty[3] = 0xFF;
    EXPECT_EQ(payload_of(reports[0]), empty);
}

TEST_F(XoneDevice, ForcedModeOverridesStickyWlaAndConsoleAuthState)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(RockBandGuitar);
    ASSERT_TRUE(dev->is_legacy_adapter());
    auth_broker.set_console_authenticated(ModeXboxOne, true);
    ConfigManager::instance().set_mode_from_profile(true);
    EXPECT_TRUE(dev->update_identity());
    EXPECT_FALSE(dev->is_legacy_adapter());
    EXPECT_FALSE(dev->update_identity());
}

// The device ACKs a console message that asks for one ([MS-GIPUSB] 3.1.5.1)
TEST_F(XoneDevice, AcksConsoleMessages)
{
    plug(Gamepad);
    run(600);
    from_console(packet(GIP_SET_STATE, FLAG_SYSTEM | FLAG_ACME, 0x21, {GIP_STATE_START}));
    auto acks = of_type(run(100), GIP_ACK_RESPONSE);
    ASSERT_EQ(acks.size(), 1u);
    EXPECT_EQ(acks[0], ack(GIP_SET_STATE, 0x21, 1, 0));
}

// Input reports: [MS-GIPUSB] Table 57 - type 0x20, flags 0x00, the report as payload, only sent
// when something changed
TEST_F(XoneDevice, SendsInputReportsOnChange)
{
    plug(Gamepad);
    run(600);
    start();
    mapping->bytes = {0x10}; // A
    auto reports = of_type(run(10), GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    Header h = decode(reports[0]);
    EXPECT_EQ(h.flags, 0x00);
    Bytes payload = payload_of(reports[0]);
    ASSERT_EQ(payload.size(), sizeof(XboxOneGamepad_Data_t));
    EXPECT_EQ(payload[0], 0x10);
    EXPECT_TRUE(of_type(run(10), GIP_INPUT_REPORT).empty());
    mapping->bytes = {0x20}; // B
    reports = of_type(run(10), GIP_INPUT_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(payload_of(reports[0])[0], 0x20);
}

// Guitar Hero Live: the guitar state goes out as message 0x21 (PlasticBand 6-Fret Guitar/Xbox One.md
// "Guitar Input State", 27 bytes), not as the 14 byte 0x20 navigation report
TEST_F(XoneDevice, GhlSendsItsGuitarStateAs0x21)
{
    plug(LiveGuitar);
    run(600);
    start();
    mapping->bytes = {0x01}; // White 1
    auto sent = run(10);
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
    auto reports = of_type(sent, GHL_HID_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(decode(reports[0]).flags, 0x00);
    Bytes payload = payload_of(reports[0]);
    ASSERT_EQ(payload.size(), sizeof(XboxOneGHLGuitar_Data_t));
    EXPECT_EQ(payload[0], 0x01);
}

// The GHL report is PS3 style, so byte 0 bit 1 is Black 1 (PlasticBand 6-Fret Guitar/Xbox One.md),
// not the gamepad report's guide bit: it has to reach the console instead of turning into guide
TEST_F(XoneDevice, GhlBlack1IsNotGuide)
{
    plug(LiveGuitar);
    run(600);
    start();
    mapping->bytes = {0x02}; // Black 1
    auto sent = run(10);
    EXPECT_TRUE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());
    auto reports = of_type(sent, GHL_HID_REPORT);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(payload_of(reports[0])[0], 0x02);
}

TEST_F(XoneDevice, LegacyGhlSwitchesOnOutputAndQuiescesToGamepad)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(LiveGuitar);
    run(600);
    ASSERT_TRUE(dev->is_legacy_adapter());
    start();

    mapping->bytes = {0x02}; // Black 1, translated to gamepad A outside GHL.
    auto sent = run(10);
    EXPECT_TRUE(of_type(sent, GHL_HID_REPORT).empty());
    auto navigation = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(navigation.size(), 1u);
    EXPECT_EQ(payload_of(navigation[0]).size(), sizeof(GipLegacyWirelessReport_t));
    EXPECT_EQ(payload_of(navigation[0])[0], 0x10);
    EXPECT_TRUE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());
    EXPECT_GT(mapping->ps3_writes, 0u);

    const Bytes output = {0x01, 0x08, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00};
    const size_t navigation_writes = mapping->ps3_writes;
    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), output));
    sent = run(10);
    auto guitar = of_type(sent, GHL_HID_REPORT);
    ASSERT_GE(guitar.size(), 1u);
    EXPECT_EQ(payload_of(guitar[0]).size(), sizeof(XboxOneGHLGuitar_Data_t));
    EXPECT_EQ(payload_of(guitar[0])[0], 0x02);
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DEVICE_INFO).empty());
    EXPECT_GT(mapping->ps3_writes, navigation_writes);

    mapping->bytes = {0x04}; // Black 2 must reach both report formats while GHL has focus.
    sent = run(10);
    guitar = of_type(sent, GHL_HID_REPORT);
    navigation = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_GE(guitar.size(), 1u);
    ASSERT_EQ(navigation.size(), 1u);
    EXPECT_EQ(payload_of(guitar[0])[0], 0x04);
    EXPECT_EQ(payload_of(navigation[0])[0], 0x20); // Gamepad B, not the PS3 button bits.
    EXPECT_EQ(payload_of(navigation[0]).size(), sizeof(GipLegacyWirelessReport_t));
    EXPECT_TRUE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());

    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), output));
    EXPECT_FALSE(of_type(run(10), GHL_HID_REPORT).empty());
    from_console(packet(GIP_SET_STATE, FLAG_SYSTEM, next_seq(), {GIP_STATE_QUIESCE}));
    sent = run(10);
    EXPECT_TRUE(of_type(sent, GHL_HID_REPORT).empty());
    navigation = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(navigation.size(), 1u);
    EXPECT_EQ(payload_of(navigation[0])[0], 0x20);

    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), output));
    guitar = of_type(run(10), GHL_HID_REPORT);
    ASSERT_GE(guitar.size(), 1u);
    EXPECT_EQ(payload_of(guitar[0])[0], 0x04);

    from_console(packet(GIP_LEGACY_REQUEST_DEVICE_INFO, 0, next_seq()));
    sent = run(400);
    EXPECT_TRUE(of_type(sent, GHL_HID_REPORT).empty());
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DEVICE_INFO).empty());
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
}

TEST_F(XoneDevice, LegacyGhlResendsNeutralInputAfterReset)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(LiveGuitar);
    run(600);
    start();
    const Bytes output = {0x01, 0x08, 0x0f, 0, 0, 0, 0, 0};
    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), output));
    ASSERT_FALSE(of_type(run(10), GHL_HID_REPORT).empty());
    from_console(packet(GIP_SET_STATE, FLAG_SYSTEM, next_seq(), {GIP_STATE_RESET}));
    run(600);
    start();
    EXPECT_TRUE(of_type(run(10), GHL_HID_REPORT).empty());
    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), output));
    EXPECT_FALSE(of_type(run(10), GHL_HID_REPORT).empty());
}

TEST_F(XoneDevice, LegacyGhlSendsGuidePressAndReleaseWhileFocused)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(LiveGuitar);
    run(600);
    start();
    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), {0x01, 0x08, 0x0f, 0, 0, 0, 0, 0}));
    run(10);

    XboxOneGHLGuitar_Data_t buttons = {};
    buttons.report.guide = 1;
    const auto *bytes = reinterpret_cast<const uint8_t *>(&buttons);
    mapping->bytes.assign(bytes, bytes + sizeof(buttons));
    auto pressed = of_type(run(100), GIP_VIRTUAL_KEYCODE);
    ASSERT_EQ(pressed.size(), 1u);
    EXPECT_EQ(payload_of(pressed[0]), (Bytes{0x01, 0x5b}));

    mapping->bytes.clear();
    auto released = of_type(run(100), GIP_VIRTUAL_KEYCODE);
    ASSERT_EQ(released.size(), 1u);
    EXPECT_EQ(payload_of(released[0]), (Bytes{0x00, 0x5b}));
}

TEST_F(XoneDevice, LegacyGhlNavigationMatchesTheStockGuitarLayout)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    ConfigManager::instance().set_xbox_one_legacy_adapter_gamepad(true);
    plug(LiveGuitar);
    run(600);
    start();
    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), {0x01, 0x08, 0x0f, 0, 0, 0, 0, 0}));
    run(10);

    // White 2/3 and GHTV exist only in the guitar report.
    mapping->bytes = {0x30, 0x04};
    auto sent = run(10);
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
    ASSERT_FALSE(of_type(sent, GHL_HID_REPORT).empty());

    mapping->bytes = {0x3f, 0x07, 0x05}; // All frets, Pause, Hero Power, GHTV, up-left.
    mapping->strum = 0x00;
    sent = run(10);
    auto navigation = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(navigation.size(), 1u);
    Bytes expected(14, 0);
    expected[0] = 0xfc;
    expected[1] = 0x05;
    expected[8] = 0xff;
    expected[9] = 0x7f;
    EXPECT_EQ(payload_of(navigation[0]), expected);
    auto guitar = of_type(sent, GHL_HID_REPORT);
    ASSERT_FALSE(guitar.empty());
    EXPECT_EQ(payload_of(guitar[0])[2], 7); // Hat, not the internal d-pad bitmask.
    EXPECT_EQ(payload_of(guitar[0])[4], 0);

    mapping->strum = 0xff;
    navigation = of_type(run(10), GIP_INPUT_REPORT);
    ASSERT_EQ(navigation.size(), 1u);
    expected[8] = 0;
    expected[9] = 0x80;
    EXPECT_EQ(payload_of(navigation[0]), expected);

    mapping->bytes.clear();
    mapping->strum = 0x80;
    sent = run(10);
    navigation = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(navigation.size(), 1u);
    EXPECT_EQ(payload_of(navigation[0]), Bytes(14, 0));
    guitar = of_type(sent, GHL_HID_REPORT);
    ASSERT_FALSE(guitar.empty());
    Bytes idle(27, 0);
    idle[2] = 0x0f;
    idle[4] = idle[5] = idle[6] = idle[19] = idle[21] = 0x80;
    idle[22] = 1;
    idle[24] = idle[26] = 2;
    EXPECT_EQ(payload_of(guitar[0]), idle);
    EXPECT_TRUE(of_type(run(10), GIP_INPUT_REPORT).empty());
}

TEST_F(XoneDevice, LegacyGhlAndNavigationShareABusyEndpointWithoutStarvation)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(LiveGuitar);
    run(600);
    start();
    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), {0x01, 0x08, 0x0f, 0, 0, 0, 0, 0}));
    gip_fake::device_in_busy_after_transfer = true;
    size_t guitar_reports = 0;
    size_t navigation_reports = 0;
    for (int tick = 0; tick < 30; ++tick)
    {
        mapping->bytes = {uint8_t(1u << (tick % 4))};
        gip_fake::device_in_busy = false;
        auto sent = run(1);
        EXPECT_LE(sent.size(), 1u);
        guitar_reports += of_type(sent, GHL_HID_REPORT).size();
        navigation_reports += of_type(sent, GIP_INPUT_REPORT).size();
    }
    EXPECT_GE(guitar_reports, 10u);
    EXPECT_GE(navigation_reports, 10u);

    gip_fake::device_in_busy_after_transfer = false;
    gip_fake::device_in_busy = false;
    run(10);
    auto unchanged = run(10);
    EXPECT_FALSE(of_type(unchanged, GHL_HID_REPORT).empty());
    EXPECT_TRUE(of_type(unchanged, GIP_INPUT_REPORT).empty());
}

TEST_F(XoneDevice, LegacyGhlOutputDoesNotConvertGamepadProfiles)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(Gamepad);
    run(600);
    start();
    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), {0x01, 0x08, 0x0f, 0, 0, 0, 0, 0}));
    mapping->bytes = {0x10};
    auto sent = run(10);
    EXPECT_TRUE(of_type(sent, GHL_HID_REPORT).empty());
    EXPECT_FALSE(of_type(sent, GIP_INPUT_REPORT).empty());
}

TEST_F(XoneDevice, LegacyAuthenticationSurvivesAnEmptySlotBeforeAGhlGuitarArrives)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    auth_broker.register_handler(ModeXboxOne, [](XGIPProtocol *) {});
    plug(Gamepad);
    ASSERT_TRUE(dev->is_legacy_adapter());
    run(600);
    start();
    from_console(packet(GIP_AUTH, FLAG_SYSTEM, next_seq(), {0x01, 0x00}));
    ASSERT_TRUE(auth_broker.is_console_authenticated(ModeXboxOne));
    run(10);

    auth_broker.unregister_handler(ModeXboxOne);
    dev->profiles.clear();
    EXPECT_FALSE(dev->update_identity());
    EXPECT_TRUE(dev->is_legacy_adapter());
    auto idle = run(16000);
    EXPECT_FALSE(of_type(idle, GIP_KEEPALIVE).empty());
    EXPECT_TRUE(of_type(idle, GIP_ANNOUNCE).empty());
    EXPECT_TRUE(auth_broker.is_auth_completed(ModeXboxOne));
    EXPECT_TRUE(auth_broker.is_console_authenticated(ModeXboxOne));

    auto guitar = std::make_shared<Profile>();
    guitar->subtype = LiveGuitar;
    guitar->mappings.push_back(mapping);
    dev->profiles.push_back(guitar);
    EXPECT_FALSE(dev->update_identity());
    from_console(packet(GHL_HID_OUTPUT, 0, next_seq(), {0x01, 0x08, 0x0f, 0, 0, 0, 0, 0}));
    mapping->bytes = {0x02};
    auto sent = run(100);
    auto reports = of_type(sent, GHL_HID_REPORT);
    ASSERT_GE(reports.size(), 1u);
    EXPECT_EQ(payload_of(reports[0])[0], 0x02);
    EXPECT_TRUE(of_type(sent, GIP_ANNOUNCE).empty());
    EXPECT_TRUE(auth_broker.is_console_authenticated(ModeXboxOne));
    EXPECT_FALSE(ConfigManager::instance().should_reinitialize_device_stack());
}

TEST_F(XoneDevice, LegacyGhlAlwaysStartsWithGamepadNavigation)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(LiveGuitar);
    run(600);
    start();
    mapping->bytes = {0x02};
    auto sent = run(400);
    EXPECT_TRUE(of_type(sent, GHL_HID_REPORT).empty());
    auto navigation = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(navigation.size(), 1u);
    EXPECT_EQ(payload_of(navigation[0])[0], 0x10);
    EXPECT_TRUE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());
}

TEST_F(XoneDevice, LegacyGhlWithoutGamepadDescriptorSendsNavigationButtonsOnly)
{
    ConfigManager::instance().set_xbox_one_legacy_adapter(true);
    plug(LiveGuitar);
    run(600);
    start();
    mapping->bytes = {0x3f, 0x07, 0x05}; // All frets, Pause, Hero Power, GHTV, up-left.
    mapping->strum = 0x00;               // Strum would map to leftStickY when gamepad support is enabled.
    auto sent = run(100);
    EXPECT_TRUE(of_type(sent, GHL_HID_REPORT).empty());
    EXPECT_TRUE(of_type(sent, GIP_LEGACY_DEVICE_INFO).empty());
    auto navigation = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_EQ(navigation.size(), 1u);
    Bytes expected(14, 0);
    expected[0] = 0xfc;
    expected[1] = 0x05;
    EXPECT_EQ(payload_of(navigation[0]), expected);
    EXPECT_TRUE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());
}

TEST_F(XoneDevice, NoInputBeforeStart)
{
    plug(Gamepad);
    mapping->bytes = {0x10};
    EXPECT_TRUE(of_type(run(1000), GIP_INPUT_REPORT).empty());
}

// [MS-GIPUSB] Table 57: "Wrapping counter ... 0x00 is reserved"; each report gets the next one
// (src/emulation/usb/xone_device.cpp: last_report_counter starts at 1 in the constructor and skips 0
// when it wraps)
TEST_F(XoneDevice, InputReportSequenceIsNeverZero)
{
    plug(Gamepad);
    run(600);
    start();
    uint8_t last = 0;
    for (int i = 0; i < 300; i++)
    {
        mapping->bytes = {(uint8_t)(i & 1 ? 0x10 : 0x20)};
        auto reports = of_type(run(2), GIP_INPUT_REPORT);
        ASSERT_EQ(reports.size(), 1u);
        uint8_t seq = reports[0][2];
        EXPECT_NE(seq, 0) << "report " << i;
        if (i)
        {
            EXPECT_EQ(seq, last == 0xFF ? 1 : last + 1);
        }
        last = seq;
    }
}

// The guide button isn't part of the 0x20 report ([MS-GIPUSB] 3.1.5.6.1.1); it goes out as Guide
// Button Status instead (GuideButtonStatus)
TEST_F(XoneDevice, GuideIsNotInTheInputReport)
{
    plug(Gamepad);
    run(600);
    start();
    mapping->bytes = {0x12}; // A + the guide bit the mappings use internally
    auto sent = run(10);
    auto reports = of_type(sent, GIP_INPUT_REPORT);
    ASSERT_FALSE(reports.empty());
    EXPECT_EQ(payload_of(reports.back())[0], 0x10);
}

// Guide Button Status: type 0x07, system message, xone gip_pkt_virtual_key {down, key} with key
// GIP_VKEY_LEFT_WIN (0x5B); xpad reads the pressed state from the first payload byte
TEST_F(XoneDevice, GuideButtonStatus)
{
    plug(Gamepad);
    run(600);
    start();
    mapping->bytes = {0x02};
    auto guide = of_type(run(100), GIP_VIRTUAL_KEYCODE);
    ASSERT_EQ(guide.size(), 1u);
    EXPECT_EQ(decode(guide[0]).flags, FLAG_SYSTEM);
    EXPECT_EQ(payload_of(guide[0]), (Bytes{0x01, 0x5B}));
    mapping->bytes = {};
    guide = of_type(run(100), GIP_VIRTUAL_KEYCODE);
    ASSERT_EQ(guide.size(), 1u);
    EXPECT_EQ(payload_of(guide[0]), (Bytes{0x00, 0x5B}));
}

// [MS-GIPUSB] Table 56: levels are percentages of the motor's power, so 100% is full rumble
TEST_F(XoneDevice, RumbleFromTheConsole)
{
    plug(Gamepad);
    from_console(packet(GIP_CMD_RUMBLE, 0x00, next_seq(), {0x00, 0x0F, 0x00, 0x00, 0x64, 0x32, 0xFF, 0x00, 0x00}));
    EXPECT_EQ(dev->rumble_calls, 1);
    EXPECT_EQ(dev->rumble_left, 255);
    EXPECT_EQ(dev->rumble_right, 127);
}

// [MS-GIPUSB] Table 56 motor bitmap: [3] left impulse, [2] right impulse, [1] left vibration,
// [0] right vibration (xpad GIP_MOTOR_L = BIT(1), GIP_MOTOR_R = BIT(0)). A console driving only
// the main motors sends 0x03. src/emulation/usb/xone_device.cpp (interrupt_xfer GIP_CMD_RUMBLE)
// applies the left / right vibration levels when the vibration motor bits (0x02 / 0x01) are set,
// not the impulse trigger bits (0x08 / 0x04).
TEST_F(XoneDevice, RumbleUsesTheVibrationMotorBits)
{
    plug(Gamepad);
    from_console(packet(GIP_CMD_RUMBLE, 0x00, next_seq(), {0x00, 0x03, 0x00, 0x00, 0x64, 0x32, 0xFF, 0x00, 0x00}));
    EXPECT_EQ(dev->rumble_left, 255);
    EXPECT_EQ(dev->rumble_right, 127);
    // Only the impulse triggers: the vibration levels mustn't be applied
    from_console(packet(GIP_CMD_RUMBLE, 0x00, next_seq(), {0x00, 0x0C, 0x64, 0x64, 0x64, 0x64, 0xFF, 0x00, 0x00}));
    EXPECT_EQ(dev->rumble_left, 0);
    EXPECT_EQ(dev->rumble_right, 0);
}

// [MS-GIPUSB] Table 41: LED Guide Button - payload 0x00, pattern, intensity
TEST_F(XoneDevice, GuideLedFromTheConsole)
{
    plug(Gamepad);
    from_console(packet(GIP_CMD_LED_ON, FLAG_SYSTEM, next_seq(), {0x00, 0x01, 0x14}));
    EXPECT_EQ(dev->player_led_calls, 1);
    EXPECT_EQ(dev->player_led, 1);
    from_console(packet(GIP_CMD_LED_ON, FLAG_SYSTEM, next_seq(), {0x00, 0x00, 0x00}));
    EXPECT_EQ(dev->player_led, 0);
}

// Security messages from the console are relayed whole, once reassembled
TEST_F(XoneDevice, RelaysConsoleSecurityMessages)
{
    std::vector<Bytes> relayed;
    auth_broker.register_handler(ModeXboxOne, [&](XGIPProtocol *p) {
        relayed.emplace_back(p->getData(), p->getData() + p->getDataLength());
    });
    plug(Gamepad);
    Bytes message = message_bytes(218, 3);
    for (auto &f : fragments(GIP_AUTH, 0x05, message))
        from_console(f);
    EXPECT_TRUE(relayed.empty());
    from_console(fragment_complete(GIP_AUTH, 0x05, message.size()));
    ASSERT_EQ(relayed.size(), 1u);
    EXPECT_EQ(relayed[0], message);
    auth_broker.unregister_handler(ModeXboxOne);
}

// [MS-GIPUSB] 3.1.5.2: a fragmented reply relayed from the controller waits for the console to
// acknowledge its first fragment before sending the rest
TEST_F(XoneDevice, RelayedSecurityReplyWaitsForTheFirstAck)
{
    plug(Gamepad);
    run(600);
    Bytes reply = message_bytes(218, 9);
    XGIPProtocol from_controller;
    for (auto &f : fragments(GIP_AUTH, 0x06, reply))
        ASSERT_TRUE(from_controller.parse(f.data(), f.size()));
    Bytes done = fragment_complete(GIP_AUTH, 0x06, reply.size());
    ASSERT_TRUE(from_controller.parse(done.data(), done.size()));
    ASSERT_TRUE(auth_broker.forward_auth_response(ModeXboxOne, &from_controller));

    auto sent = of_type(run(500), GIP_AUTH);
    ASSERT_EQ(sent.size(), 1u);
    Header first = decode(sent[0]);
    ASSERT_TRUE(first.flags & FLAG_ACME);
    from_console(ack(GIP_AUTH, first.sequence, first.length, reply.size() - first.length));
    EXPECT_GT(of_type(run(500), GIP_AUTH).size(), 0u);
}

// Other console messages arriving between the fragments of a security message don't break it up
TEST_F(XoneDevice, MessagesBetweenSecurityFragmentsKeepTheMessage)
{
    std::vector<Bytes> relayed;
    auth_broker.register_handler(ModeXboxOne, [&](XGIPProtocol *p) {
        relayed.emplace_back(p->getData(), p->getData() + p->getDataLength());
    });
    plug(Gamepad);
    Bytes message = message_bytes(218, 3);
    auto frags = fragments(GIP_AUTH, 0x05, message);
    ASSERT_GE(frags.size(), 2u);
    for (size_t i = 0; i < frags.size(); i++)
    {
        from_console(frags[i]);
        if (i == 0)
            from_console(packet(GIP_CMD_LED_ON, FLAG_SYSTEM, next_seq(), {0x00, 0x01, 0x14}));
    }
    from_console(fragment_complete(GIP_AUTH, 0x05, message.size()));
    ASSERT_EQ(relayed.size(), 1u);
    EXPECT_EQ(relayed[0], message);
    auth_broker.unregister_handler(ModeXboxOne);
}

// [MS-GIPUSB] 3.1.5.5.5 Set Device State RESET: input stops and the device goes back to sending
// Hello (only that something is sent is checked here; see SendsHello)
TEST_F(XoneDevice, ResetGoesBackToHello)
{
    plug(Gamepad);
    run(600);
    start();
    mapping->bytes = {0x10};
    EXPECT_FALSE(of_type(run(10), GIP_INPUT_REPORT).empty());
    from_console(packet(GIP_SET_STATE, FLAG_SYSTEM, next_seq(), {GIP_STATE_RESET}));
    mapping->bytes = {0x20};
    auto sent = run(10);
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
    sent = run(600);
    EXPECT_EQ(sent.size(), 1u);
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
}

// With a real controller plugged into the USB host to answer the console's security challenge,
// START doesn't make the device ready: input waits for the console's security "auth done"
// message (type 0x06, payload 01 00 - the same as xpad's xboxone_auth_done), which is still
// relayed to the controller
TEST_F(XoneDevice, InputWaitsForTheConsoleToFinishAuth)
{
    std::vector<Bytes> relayed;
    auth_broker.register_handler(ModeXboxOne, [&](XGIPProtocol *p) {
        relayed.emplace_back(p->getData(), p->getData() + p->getDataLength());
    });
    plug(Gamepad);
    run(600);
    start();
    mapping->bytes = {0x10};
    EXPECT_TRUE(of_type(run(100), GIP_INPUT_REPORT).empty());
    EXPECT_FALSE(auth_broker.is_auth_completed(ModeXboxOne));

    from_console(packet(GIP_AUTH, FLAG_SYSTEM, next_seq(), {0x01, 0x00}));
    EXPECT_TRUE(auth_broker.is_auth_completed(ModeXboxOne));
    ASSERT_EQ(relayed.size(), 1u);
    EXPECT_EQ(relayed[0], (Bytes{0x01, 0x00}));
    EXPECT_FALSE(of_type(run(10), GIP_INPUT_REPORT).empty());
    auth_broker.unregister_handler(ModeXboxOne);
}

// A host that never starts auth (eg a PC) still gets input once it has had time to start
TEST_F(XoneDevice, InputStartsIfTheHostNeverStartsAuth)
{
    auth_broker.register_handler(ModeXboxOne, [](XGIPProtocol *) {});
    plug(Gamepad);
    run(600);
    start();
    mapping->bytes = {0x10};
    EXPECT_TRUE(of_type(run(4000), GIP_INPUT_REPORT).empty());
    EXPECT_FALSE(of_type(run(2000), GIP_INPUT_REPORT).empty());
    EXPECT_TRUE(auth_broker.is_auth_completed(ModeXboxOne));
    auth_broker.unregister_handler(ModeXboxOne);
}

// Once the console has started auth, the controller gets as long as it takes to answer
TEST_F(XoneDevice, AuthInProgressDoesNotTimeOut)
{
    auth_broker.register_handler(ModeXboxOne, [](XGIPProtocol *) {});
    plug(Gamepad);
    run(600);
    start();
    mapping->bytes = {0x10};
    from_console(packet(GIP_AUTH, FLAG_SYSTEM, next_seq(), {0x01, 0x02}));
    EXPECT_TRUE(of_type(run(10000), GIP_INPUT_REPORT).empty());
    EXPECT_FALSE(auth_broker.is_auth_completed(ModeXboxOne));
    auth_broker.unregister_handler(ModeXboxOne);
}

// START before the controller is ready skips auth, so the console's challenge goes nowhere. When
// the controller then shows up, the device has to re-enumerate so the console authenticates again
TEST_F(XoneDevice, LateAuthHandlerReenumeratesIfAuthWasSkipped)
{
    ConfigManager::instance().set_current_mode(ModeXboxOne);
    ConfigManager::instance().request_mode(ModeXboxOne);
    plug(Gamepad);
    run(600);
    start();
    EXPECT_FALSE(ConfigManager::instance().should_reinitialize_device_stack());
    auth_broker.register_handler(ModeXboxOne, [](XGIPProtocol *) {});
    run(10);
    EXPECT_TRUE(ConfigManager::instance().should_reinitialize_device_stack());
    auth_broker.unregister_handler(ModeXboxOne);
}

// A controller reconnecting after the console finished auth must not knock the device off the console
TEST_F(XoneDevice, LateAuthHandlerAfterConsoleAuthDoesNotReenumerate)
{
    ConfigManager::instance().set_current_mode(ModeXboxOne);
    ConfigManager::instance().request_mode(ModeXboxOne);
    auth_broker.register_handler(ModeXboxOne, [](XGIPProtocol *) {});
    plug(Gamepad);
    run(600);
    start();
    from_console(packet(GIP_AUTH, FLAG_SYSTEM, next_seq(), {0x01, 0x00}));
    auth_broker.unregister_handler(ModeXboxOne);
    run(10);
    auth_broker.register_handler(ModeXboxOne, [](XGIPProtocol *) {});
    run(10);
    EXPECT_FALSE(ConfigManager::instance().should_reinitialize_device_stack());
    auth_broker.unregister_handler(ModeXboxOne);
}

// The signer leaving partway through auth with another one there: the other takes over straight away,
// and what the console sent the first one went nowhere, so the console has to start over
TEST_F(XoneDevice, SignerHandoverDuringAuthReenumerates)
{
    ConfigManager::instance().set_current_mode(ModeXboxOne);
    ConfigManager::instance().request_mode(ModeXboxOne);
    int first_owner = 0, second_owner = 0;
    auth_broker.add_signer(ModeXboxOne, &first_owner, [](XGIPProtocol *) {}, nullptr);
    auth_broker.add_signer(ModeXboxOne, &second_owner, [](XGIPProtocol *) {}, nullptr);
    plug(Gamepad);
    run(600);
    start();
    run(10);
    EXPECT_FALSE(ConfigManager::instance().should_reinitialize_device_stack());
    auth_broker.remove_signer(ModeXboxOne, &first_owner);
    EXPECT_TRUE(auth_broker.has_handler(ModeXboxOne));
    run(10);
    EXPECT_TRUE(ConfigManager::instance().should_reinitialize_device_stack());
    auth_broker.unregister_handler(ModeXboxOne);
}

TEST_F(XoneDevice, SignerHandoverAfterConsoleAuthDoesNotReenumerate)
{
    ConfigManager::instance().set_current_mode(ModeXboxOne);
    ConfigManager::instance().request_mode(ModeXboxOne);
    int first_owner = 0, second_owner = 0;
    auth_broker.add_signer(ModeXboxOne, &first_owner, [](XGIPProtocol *) {}, nullptr);
    auth_broker.add_signer(ModeXboxOne, &second_owner, [](XGIPProtocol *) {}, nullptr);
    plug(Gamepad);
    run(600);
    start();
    from_console(packet(GIP_AUTH, FLAG_SYSTEM, next_seq(), {0x01, 0x00}));
    auth_broker.remove_signer(ModeXboxOne, &first_owner);
    run(10);
    EXPECT_FALSE(ConfigManager::instance().should_reinitialize_device_stack());
    auth_broker.unregister_handler(ModeXboxOne);
}

// [MS-GIPUSB] 3.1.5.5.2.2 / Table 30: a USB powered device reports status 0x80 (full power, no
// battery) in a 4 byte Extended Status message, type 0x03, flags 0x20, and keeps sending it
// periodically
TEST_F(XoneDevice, SendsStatusPeriodically)
{
    plug(Gamepad);
    run(600);
    start();
    auto status = of_type(run(XBONE_KEEPALIVE_TIMER + 100), GIP_STATUS);
    ASSERT_GE(status.size(), 1u);
    Header h = decode(status[0]);
    EXPECT_EQ(h.flags, FLAG_SYSTEM);
    EXPECT_NE(h.sequence, 0);
    EXPECT_EQ(payload_of(status[0]), (Bytes{0x80, 0x00, 0x00, 0x00}));
}

// --- Skylanders portals. The messages are from a capture of a real Xbox One portal (1430:09AA) ---

namespace
{
Bytes portal_payload(Bytes start)
{
    start.resize(SKYLANDERS_MESSAGE_SIZE);
    return start;
}
Bytes bytes_of(const ToyPortalMessage &message)
{
    return Bytes(message.data, message.data + SKYLANDERS_MESSAGE_SIZE);
}
const Bytes ACTIVATE = portal_payload({0x41, 0x01});
const Bytes ACTIVATED = portal_payload({0x41, 0x01, 0xff, 0x77});
const Bytes STATUS = portal_payload({0x53, 0x00, 0x00, 0x00, 0x00, 0x01});

class XoneSkylanders : public XoneDevice
{
protected:
    ToyPortalLink link;
    void plug_portal()
    {
        plug(Skylanders);
        dev->profiles[0]->portal = &link;
    }
    void portal_sends(const Bytes &payload) { link.from_portal.push(skylanders_message(payload.data(), payload.size())); }
};
} // namespace

TEST_F(XoneSkylanders, HelloMatchesItsMetadata)
{
    Bytes hello = firmware_table(SOURCE, "announce_skylanders");
    Bytes md = firmware_table(SOURCE, "xb1_descriptor_skylanders");
    ASSERT_EQ(hello.size(), 28u);
    EXPECT_EQ(le16(hello, 8), XBOX_REDOCTANE_VID);
    EXPECT_EQ(le16(hello, 10), XBOX_ONE_SKYLANDERS_PID);
    EXPECT_EQ(le16(md, 14), md.size());
    EXPECT_EQ(declared_input_length(md, TOY_PORTAL_GIP_COMMAND), SKYLANDERS_MESSAGE_SIZE);
}

TEST_F(XoneSkylanders, AudioPortalMatchesTheRealOne)
{
    Bytes hello = firmware_table(SOURCE, "announce_skylanders_audio");
    Bytes md = firmware_table(SOURCE, "xb1_descriptor_skylanders_audio");
    ASSERT_EQ(hello.size(), 28u);
    EXPECT_EQ(le16(hello, 10), 0x09AA);
    EXPECT_EQ(le16(hello, 16), 0x0227);
    EXPECT_EQ(md.size(), 172u);
    EXPECT_EQ(le16(md, 14), md.size());
    EXPECT_EQ(declared_input_length(md, TOY_PORTAL_GIP_COMMAND), SKYLANDERS_MESSAGE_SIZE);
}

// The speaker's interface as the real portal has it, apart from the endpoint numbers, and what the console does with it
TEST_F(XoneSkylanders, PlaysTheConsolesAudio)
{
    UsbDevice::reset_ep();
    dev = std::make_unique<XboxOneGamepadDevice>();
    dev->initialize();
    auto profile = std::make_shared<Profile>();
    profile->subtype = Skylanders;
    profile->portal = &link;
    dev->profiles.push_back(profile);
    EXPECT_EQ(dev->interface_count(), 1);
    dev->update_identity();
    EXPECT_EQ(dev->interface_count(), 2);
    Bytes config(128);
    config.resize(dev->config_descriptor(config.data(), config.size()));
    const Bytes speaker = {
        9, 4, 1, 0, 0, 0xff, 0x47, 0xd0, 0,
        9, 4, 1, 1, 2, 0xff, 0x47, 0xd0, 0,
        7, 5, 0x02, 1, 0x40, 0, 1,
        7, 5, 0x82, 1, 0x40, 0, 1};
    ASSERT_EQ(config.size(), 23 + speaker.size());
    EXPECT_EQ(Bytes(config.begin() + 23, config.end()), speaker);
    tusb_desc_device_t desc = {};
    dev->device_descriptor(&desc);
    EXPECT_EQ(desc.idProduct, 0x09AA);
    EXPECT_EQ(desc.bcdDevice, 0x0227);
    ASSERT_EQ(dev->open((tusb_desc_interface_t const *)config.data(), config.size()), config.size());

    tusb_control_request_t request = {};
    request.bmRequestType = 0x01;
    request.bRequest = TUSB_REQ_SET_INTERFACE;
    request.wValue = 1;
    EXPECT_FALSE(dev->control_transfer(CONTROL_STAGE_SETUP, &request)) << "tinyusb's own to answer";
    request.wIndex = 1;
    EXPECT_TRUE(dev->control_transfer(CONTROL_STAGE_SETUP, &request));
    EXPECT_EQ(gip_fake::device_iso, (Bytes{0x02, 0x82}));
    ASSERT_NE(gip_fake::device_iso_out, nullptr);
    ASSERT_EQ(gip_fake::device_in.size(), 1u);
    EXPECT_TRUE(gip_fake::device_in[0].data.empty());
    gip_fake::device_in.clear();

    // From a capture: agreeing to the format, and the volume it gives once its light is set
    run(600);
    start();
    from_console({0x08, 0x20, 0x03, 0x03, 0x02, 0x00, 0x09});
    from_console({0x0a, 0x20, 0x06, 0x03, 0x00, 0x01, 0x14});
    auto sent = run(100);
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0], (Bytes{0x08, 0x20, 0x01, 0x03, 0x02, 0x00, 0x09}));
    EXPECT_EQ(sent[1], (Bytes{0x08, 0x20, 0x02, 0x05, 0x00, 0x04, 0x32, 0x32, 0x00}));

    auto audio = [this](int16_t sample) {
        Bytes wire = {0x60, 0x20, 0x01, 0x30};
        for (int i = 0; i < 24; i++)
        {
            wire.push_back((uint8_t)sample);
            wire.push_back((uint8_t)(sample >> 8));
        }
        memcpy(gip_fake::device_iso_out, wire.data(), wire.size());
        dev->interrupt_xfer(0x02, XFER_RESULT_SUCCESS, wire.size());
    };
    // Played only once the portal says its speaker is on
    audio(1000);
    from_console(packet(TOY_PORTAL_GIP_COMMAND, 0, 1, portal_payload({'M', 0x01})));
    EXPECT_EQ(link.audio.samples(), 0u);
    link.receive(skylanders_message((const uint8_t *)"M\x01\x00\x19", 4));
    audio(-2000);
    int16_t samples[8];
    ASSERT_EQ(link.audio.samples(), 8u);
    ASSERT_TRUE(link.audio.read_pcm(samples, 8));
    EXPECT_EQ(samples[0], -2000);
    EXPECT_EQ(samples[7], -2000);
    // Not a whole message
    dev->interrupt_xfer(0x02, XFER_RESULT_SUCCESS, 20);
    EXPECT_EQ(link.audio.samples(), 0u);
}

TEST_F(XoneSkylanders, PassesMessagesBothWays)
{
    plug_portal();
    run(600);
    start();
    from_console(packet(TOY_PORTAL_GIP_COMMAND, 0, 1, ACTIVATE));
    ASSERT_NE(link.to_portal.front(), nullptr);
    EXPECT_EQ(bytes_of(*link.to_portal.front()), ACTIVATE);
    link.to_portal.pop();
    EXPECT_EQ(link.to_portal.front(), nullptr);

    portal_sends(ACTIVATED);
    portal_sends(STATUS);
    auto sent = run(20);
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0], packet(TOY_PORTAL_GIP_COMMAND, 0, 1, ACTIVATED));
    EXPECT_EQ(sent[1], packet(TOY_PORTAL_GIP_COMMAND, 0, 2, STATUS));
}

// The real portal answered the game between the fragments of its certificate
TEST_F(XoneSkylanders, PassesMessagesWhileAuthenticating)
{
    auth_broker.register_handler(ModeXboxOne, [](XGIPProtocol *) {});
    plug_portal();
    run(600);
    start();
    ASSERT_FALSE(auth_broker.is_console_authenticated(ModeXboxOne));

    XGIPProtocol reply;
    Bytes certificate = message_bytes(218, 3);
    reply.setAttributes(GIP_AUTH, 0x05, 1, 1, 0);
    reply.setData(certificate.data(), certificate.size());
    dev->send_report_from_controller(&reply);
    from_console(packet(TOY_PORTAL_GIP_COMMAND, 0, 1, ACTIVATE));
    EXPECT_NE(link.to_portal.front(), nullptr);
    portal_sends(ACTIVATED);
    // The rest of the certificate is still waiting to be acknowledged
    auto sent = run(50);
    EXPECT_EQ(of_type(sent, GIP_AUTH).size(), 1u);
    ASSERT_EQ(of_type(sent, TOY_PORTAL_GIP_COMMAND).size(), 1u);
    EXPECT_EQ(payload_of(of_type(sent, TOY_PORTAL_GIP_COMMAND)[0]), ACTIVATED);
    // and isn't disturbed by it
    from_console(ack(GIP_AUTH, 0x05, 0x3A, 218 - 0x3A));
    sent = run(500);
    EXPECT_GE(of_type(sent, GIP_AUTH).size(), 3u);
    auth_broker.unregister_handler(ModeXboxOne);
}

TEST_F(XoneSkylanders, KeepsTheMessageWhileTheEndpointIsBusy)
{
    plug_portal();
    run(600);
    start();
    gip_fake::device_in_busy = true;
    portal_sends(STATUS);
    EXPECT_TRUE(run(10).empty());
    gip_fake::device_in_busy = false;
    EXPECT_EQ(of_type(run(10), TOY_PORTAL_GIP_COMMAND).size(), 1u);
}

TEST_F(XoneSkylanders, DropsWhatThePortalSaidBeforeTheConsoleStartedIt)
{
    plug_portal();
    portal_sends(STATUS);
    EXPECT_TRUE(of_type(run(600), TOY_PORTAL_GIP_COMMAND).empty());
    start();
    EXPECT_TRUE(run(20).empty());
}

TEST_F(XoneSkylanders, SendsNoInputsOfItsOwn)
{
    plug_portal();
    mapping->bytes = {0xff, 0xff, 0xff};
    run(600);
    start();
    portal_sends(portal_payload({0xff, 0xff, 0xff, 0xff}));
    auto sent = run(16000);
    EXPECT_TRUE(of_type(sent, GIP_INPUT_REPORT).empty());
    EXPECT_TRUE(of_type(sent, GIP_VIRTUAL_KEYCODE).empty());
    EXPECT_FALSE(of_type(sent, GIP_KEEPALIVE).empty());
    EXPECT_GT(mapping->updates, 0u);
}

TEST_F(XoneSkylanders, WithoutAPortalMessagesGoNowhere)
{
    plug(Skylanders);
    run(600);
    start();
    from_console(packet(TOY_PORTAL_GIP_COMMAND, 0, 1, ACTIVATE));
    EXPECT_TRUE(run(50).empty());
}

// A controller plugged in to authenticate usually has a profile of its own
TEST_F(XoneSkylanders, StaysAPortalNextToAController)
{
    dev = std::make_unique<XboxOneGamepadDevice>();
    for (SubType subtype : {Gamepad, Gamepad, Skylanders})
    {
        auto profile = std::make_shared<Profile>();
        profile->subtype = subtype;
        dev->profiles.push_back(profile);
    }
    dev->update_identity();
    EXPECT_FALSE(dev->is_legacy_adapter());
    EXPECT_EQ(dev->subtype, Skylanders);
    dev->profiles.pop_back();
    EXPECT_TRUE(dev->update_identity());
    EXPECT_TRUE(dev->is_legacy_adapter());
}

// --- Disney Infinity and LEGO Dimensions portals ---

namespace
{
// From a capture of a real Xbox One Disney Infinity base (0E6F:0229): what the game starts with, and the answer
const Bytes INFINITY_START = {0xff, 0x11, 0x80, 0x00, 0x28, 0x63, 0x29, 0x20, 0x44, 0x69, 0x73, 0x6e, 0x65, 0x79, 0x20, 0x32, 0x30, 0x31, 0x33, 0xb6, 0xff, 0xff, 0xff, 0xff, 0xd0, 0xf5, 0x8b, 0x85, 0x00, 0x02, 0x00, 0x00};
const Bytes INFINITY_STARTED = {0xaa, 0x15, 0x00, 0x02, 0x00, 0x02, 0x00, 0x03, 0x04, 0x0c, 0x07, 0x20, 0x34, 0x34, 0x37, 0x50, 0x32, 0x57, 0x11, 0x00, 0x1b, 0x00, 0x34, 0xd5, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

class XoneOtherPortals : public XoneDevice, public ::testing::WithParamInterface<SubType>
{
};
} // namespace

TEST_P(XoneOtherPortals, DescribesItselfLikeTheRealOne)
{
    const bool infinity = GetParam() == DisneyInfinity;
    Bytes hello = firmware_table(SOURCE, infinity ? "announce_infinity" : "announce_ld");
    Bytes md = firmware_table(SOURCE, infinity ? "xb1_descriptor_infinity" : "xb1_descriptor_ld");
    ASSERT_EQ(hello.size(), 28u);
    EXPECT_EQ(le16(hello, 8), 0x0E6F);
    EXPECT_EQ(le16(hello, 10), infinity ? 0x0229 : 0x0141);
    EXPECT_EQ(le16(md, 14), md.size());
    EXPECT_EQ(declared_input_length(md, TOY_PORTAL_GIP_COMMAND), TOY_PORTAL_MESSAGE_SIZE);

    plug(GetParam());
    tusb_desc_device_t desc = {};
    dev->device_descriptor(&desc);
    EXPECT_EQ(desc.idVendor, 0x0E6F);
    EXPECT_EQ(desc.idProduct, le16(hello, 10));
    EXPECT_EQ(desc.bcdDevice, 0x0100);
    // Only a Skylanders portal has a speaker
    EXPECT_EQ(dev->interface_count(), 1);
}

TEST_P(XoneOtherPortals, PassesWholeMessagesAndNothingElse)
{
    ToyPortalLink link(GetParam());
    plug(GetParam());
    dev->profiles[0]->portal = &link;
    run(600);
    start();
    from_console(packet(TOY_PORTAL_GIP_COMMAND, 0, 1, INFINITY_START));
    ASSERT_NE(link.to_portal.front(), nullptr);
    EXPECT_EQ(Bytes(link.to_portal.front()->data, link.to_portal.front()->data + 32), INFINITY_START);

    link.receive(INFINITY_STARTED.data(), INFINITY_STARTED.size());
    auto sent = run(20);
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], packet(TOY_PORTAL_GIP_COMMAND, 0, 1, INFINITY_STARTED));
}
INSTANTIATE_TEST_SUITE_P(Portals, XoneOtherPortals, ::testing::Values(DisneyInfinity, LegoDimensions));

// 'M' turns a Skylanders portal's speaker on, and is nothing special to the others
TEST(ToyPortalMessages, OnlySkylandersHasASpeaker)
{
    const uint8_t on[] = {'M', 0x01};
    for (SubType type : {Skylanders, DisneyInfinity, LegoDimensions})
    {
        ToyPortalLink link(type);
        link.send(on, sizeof(on));
        link.receive(on, sizeof(on));
        EXPECT_EQ(link.audio.playing(), type == Skylanders);
    }
}

TEST(ToyPortalMessages, X360LeavesOffOnlyWhatIsPastTheChecksum)
{
    uint8_t report[TOY_PORTAL_X360_SIZE];
    toy_portal_to_x360(DisneyInfinity, toy_portal_message(DisneyInfinity, INFINITY_START.data(), INFINITY_START.size()), report);
    EXPECT_EQ(Bytes(report, report + 2), (Bytes{0x0B, 0x15}));
    const auto back = toy_portal_message(DisneyInfinity, report + 2, sizeof(report) - 2);
    EXPECT_EQ(Bytes(back.data, back.data + 32), INFINITY_START);
}

TEST(SkylandersMessages, X360Framing)
{
    uint8_t report[TOY_PORTAL_X360_SIZE];
    toy_portal_to_x360(Skylanders, skylanders_message(ACTIVATE.data(), ACTIVATE.size()), report);
    EXPECT_EQ(Bytes(report, report + 4), (Bytes{0x0B, 0x14, 0x41, 0x01}));

    EXPECT_TRUE(is_toy_portal_x360(Skylanders, report, sizeof(report)));
    EXPECT_EQ(bytes_of(skylanders_message(report + 2, sizeof(report) - 2)), ACTIVATE);
    // shorter ones are padded
    EXPECT_EQ(bytes_of(skylanders_message(report + 2, 18)), ACTIVATE);
    // audio, inputs, and nothing
    const uint8_t audio[] = {0x0B, 0x17, 0x01, 0x02};
    const uint8_t inputs[20] = {0x00, 0x14};
    EXPECT_FALSE(is_toy_portal_x360(Skylanders, audio, sizeof(audio)));
    EXPECT_FALSE(is_toy_portal_x360(Skylanders, inputs, sizeof(inputs)));
    EXPECT_FALSE(is_toy_portal_x360(Skylanders, report, 2));
}

TEST(SkylandersMessages, HidFraming)
{
    uint8_t report[TOY_PORTAL_HID_SIZE];
    memset(report, 0xff, sizeof(report));
    toy_portal_to_hid(skylanders_message(ACTIVATE.data(), ACTIVATE.size()), report);
    Bytes expected = ACTIVATE;
    expected.resize(32);
    EXPECT_EQ(Bytes(report, report + sizeof(report)), expected);
    // and back, from a report as long as the portal sends
    EXPECT_EQ(bytes_of(skylanders_message(report, sizeof(report))), ACTIVATE);
}

TEST(SkylandersMessages, FullQueueLosesTheOldest)
{
    ToyPortalLink::Queue queue;
    for (uint8_t i = 0; i < ToyPortalLink::Queue::CAPACITY + 3; i++)
    {
        queue.push(skylanders_message(&i, 1));
    }
    for (uint8_t i = 3; i < ToyPortalLink::Queue::CAPACITY + 3; i++)
    {
        ASSERT_NE(queue.front(), nullptr);
        EXPECT_EQ(queue.front()->data[0], i);
        queue.pop();
    }
    EXPECT_EQ(queue.front(), nullptr);
    queue.pop();
    EXPECT_EQ(queue.front(), nullptr);
}
