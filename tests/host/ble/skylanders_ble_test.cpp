#include <gtest/gtest.h>
#include <vector>
#include "btstack.h"
#include "devices/bt/bluetooth_stack.hpp"
#include "devices/bt/host/skylanders_host.hpp"
#include "protocols/proto_output.hpp"

// The Bluetooth portal and gamepad from Skylanders Trap Team for tablets, with BTstack faked

namespace
{
using Bytes = std::vector<uint8_t>;

constexpr uint16_t CON = 0x40;
constexpr uint16_t OUT = 0x12;

bool s_ready = true;
uint8_t s_status = ERROR_CODE_SUCCESS;
// BTstack reads what it was given when it gets around to sending it, so only the pointer is kept
const uint8_t *s_value = nullptr;
int s_writes = 0;

Bytes written() { return Bytes(s_value, s_value + SKYLANDERS_BLE_SIZE); }

Bytes padded(Bytes bytes, size_t size)
{
    bytes.resize(size);
    return bytes;
}

ToyPortalMessage message(const Bytes &bytes) { return skylanders_message(bytes.data(), bytes.size()); }

class SkylandersBlePortal : public ::testing::Test
{
protected:
    void SetUp() override
    {
        s_ready = true;
        s_status = ERROR_CODE_SUCCESS;
        s_value = nullptr;
        s_writes = 0;
    }
    void notify(const Bytes &bytes) { host.handle_report(bytes.data(), bytes.size()); }
    Bytes received()
    {
        const auto *front = link.from_portal.front();
        if (!front)
            return {};
        Bytes bytes(front->data, front->data + SKYLANDERS_MESSAGE_SIZE);
        link.from_portal.pop();
        return bytes;
    }
    BleSkylandersPortalHost host{1, CON, OUT};
    ToyPortalLink &link = *host.toy_portal();
};
} // namespace

int gatt_client_is_ready(uint16_t con_handle)
{
    EXPECT_EQ(con_handle, CON);
    EXPECT_GT(BtStackLock::depth, 0);
    return s_ready;
}

uint8_t gatt_client_write_value_of_characteristic(btstack_packet_handler_t callback, uint16_t con_handle,
                                                  uint16_t value_handle, uint16_t value_length, uint8_t *value)
{
    EXPECT_NE(callback, nullptr);
    EXPECT_EQ(con_handle, CON);
    EXPECT_EQ(value_handle, OUT);
    EXPECT_EQ(value_length, SKYLANDERS_BLE_SIZE);
    if (s_status == ERROR_CODE_SUCCESS)
    {
        s_value = value;
        s_writes++;
    }
    return s_status;
}

TEST_F(SkylandersBlePortal, IsASkylandersPortal)
{
    EXPECT_EQ(host.m_subtype, Skylanders);
    EXPECT_EQ(host.controller_type(), BtControllerType_BtControllerTypeSkylanders);
}

TEST_F(SkylandersBlePortal, NotificationsWaitForTheMainLoop)
{
    const Bytes status = padded({'S', 1, 0, 0, 0, 7, 1, 0xAA, 0x86, 0x02, 0x19}, SKYLANDERS_BLE_SIZE);
    notify(status);
    EXPECT_EQ(link.from_portal.front(), nullptr);
    host.update(false, false);
    EXPECT_EQ(received(), padded(status, SKYLANDERS_MESSAGE_SIZE));
    EXPECT_EQ(received(), Bytes{});
}

TEST_F(SkylandersBlePortal, PassesOnAWholeBlock)
{
    Bytes block = {'Q', 0x10, 0x08};
    for (uint8_t i = 0; i < 16; i++)
        block.push_back(0xF0 + i);
    notify(padded(block, SKYLANDERS_BLE_SIZE));
    host.update(false, false);
    EXPECT_EQ(received(), padded(block, SKYLANDERS_MESSAGE_SIZE));

    block[0] = 'W';
    link.send(message(block));
    host.update(false, false);
    EXPECT_EQ(written(), padded(block, SKYLANDERS_BLE_SIZE));
}

TEST_F(SkylandersBlePortal, SendsOneMessageAtATime)
{
    link.send(message({'A', 1}));
    link.send(message({'R'}));
    host.update(false, false);
    EXPECT_EQ(written(), padded({'A', 1}, SKYLANDERS_BLE_SIZE));

    s_ready = false;
    host.update(false, false);
    EXPECT_EQ(s_writes, 1);
    // What BTstack may still be reading is left alone
    EXPECT_EQ(written(), padded({'A', 1}, SKYLANDERS_BLE_SIZE));

    s_ready = true;
    host.update(false, false);
    EXPECT_EQ(s_writes, 2);
    EXPECT_EQ(written(), padded({'R'}, SKYLANDERS_BLE_SIZE));
    host.update(false, false);
    EXPECT_EQ(s_writes, 2);
}

TEST_F(SkylandersBlePortal, TriesAgainWhenAWriteCantStart)
{
    link.send(message({'R'}));
    s_status = 0x0C;
    host.update(false, false);
    EXPECT_EQ(s_writes, 0);
    s_status = ERROR_CODE_SUCCESS;
    host.update(false, false);
    EXPECT_EQ(s_writes, 1);
}

TEST_F(SkylandersBlePortal, NeverHoldsUpAudio)
{
    const Bytes samples(SKYLANDERS_HID_EP_SIZE);
    link.send(message({'M', 1}));
    host.update(false, false);
    EXPECT_EQ(written(), padded({'M', 1}, SKYLANDERS_BLE_SIZE));
    notify(padded({'M', 1}, SKYLANDERS_BLE_SIZE));
    host.update(false, false);
    for (int i = 0; i < 100; i++)
    {
        ASSERT_TRUE(link.audio.has_room(PortalAudio::Format::Pcm, samples.size()));
        link.audio.push(PortalAudio::Format::Pcm, samples.data(), samples.size());
    }
    EXPECT_EQ(link.audio.samples(), 0u);
}

TEST(SkylandersBle, KnowsItsServices)
{
    const uint8_t family[16] = {0x53, 0x3E, 0x15, 0x24, 0x3A, 0xBE, 0xF3, 0x3F, 0xCD, 0x00, 0x59, 0x4E, 0x8B, 0x0A, 0x8E, 0xA3};
    uint8_t advertised[16];
    for (int i = 0; i < 16; i++)
        advertised[i] = family[15 - i];
    // The GHL guitar's own
    EXPECT_FALSE(skylanders_ble_service(advertised, family));
    advertised[12] = SKYLANDERS_BLE_PORTAL_SERVICE;
    EXPECT_TRUE(skylanders_ble_service(advertised, family));
    advertised[12] = SKYLANDERS_BLE_GAMEPAD_SERVICE;
    EXPECT_TRUE(skylanders_ble_service(advertised, family));
    advertised[0] ^= 1;
    EXPECT_FALSE(skylanders_ble_service(advertised, family));
    EXPECT_TRUE(skylanders_ble_service(0x1530));
    EXPECT_TRUE(skylanders_ble_service(0x1531));
    EXPECT_FALSE(skylanders_ble_service(0x1812));
}

TEST(SkylandersBleGamepad, Buttons)
{
    const struct
    {
        int byte;
        uint8_t bit;
        GamepadButtonType button;
    } buttons[] = {
        {8, 0x01, Gamepad_DpadUp}, {8, 0x02, Gamepad_DpadDown}, {8, 0x04, Gamepad_DpadLeft},
        {8, 0x08, Gamepad_DpadRight}, {8, 0x10, Gamepad_A}, {8, 0x20, Gamepad_B},
        {8, 0x40, Gamepad_X}, {8, 0x80, Gamepad_Y}, {9, 0x04, Gamepad_Start},
        {9, 0x10, Gamepad_LeftShoulder}, {9, 0x20, Gamepad_RightShoulder}};
    BleSkylandersGamepadHost host(1);
    EXPECT_EQ(host.m_subtype, SubType_Gamepad);
    for (const auto &pressed : buttons)
    {
        Bytes report(SKYLANDERS_BLE_SIZE);
        report[pressed.byte] = pressed.bit;
        host.handle_report(report.data(), report.size());
        for (const auto &other : buttons)
        {
            auto out = gamepad_button(other.button);
            EXPECT_EQ(host.tick_digital(out), other.button == pressed.button);
        }
    }
}

TEST(SkylandersBleGamepad, Axes)
{
    BleSkylandersGamepadHost host(1);
    auto axis = [&](GamepadAxisType type) {
        auto out = gamepad_axis(type);
        return host.tick_analog(out);
    };
    // Centred before the first report
    EXPECT_NEAR(axis(Gamepad_LeftStickX), 0x8000, 0x80);
    Bytes report(SKYLANDERS_BLE_SIZE);
    report[10] = 0xFF;
    report[12] = 0x7F;
    report[13] = 0x80;
    report[14] = 0x80;
    report[15] = 0x7F;
    host.handle_report(report.data(), report.size());
    EXPECT_EQ(axis(Gamepad_LeftTrigger), 0xFFFF);
    EXPECT_EQ(axis(Gamepad_RightTrigger), 0);
    EXPECT_EQ(axis(Gamepad_RightStickX), 0xFFFF);
    EXPECT_EQ(axis(Gamepad_RightStickY), 0);
    EXPECT_EQ(axis(Gamepad_LeftStickX), 0);
    EXPECT_EQ(axis(Gamepad_LeftStickY), 0xFFFF);
    auto trigger = gamepad_axis(Gamepad_LeftTrigger);
    EXPECT_TRUE(host.tick_digital(trigger));
    // Too short to be a report
    host.handle_report(report.data(), 8);
    EXPECT_EQ(axis(Gamepad_LeftTrigger), 0xFFFF);
}
