#pragma once
#include "devices/bt/bt_host.hpp"
#include "protocols/skylanders_ble.hpp"
#include "protocols/toy_portal.hpp"

// ---------------------------------------------------------------------------
// The gamepad from Skylanders Trap Team for tablets, see protocols/skylanders_ble.hpp
// ---------------------------------------------------------------------------
class BleSkylandersGamepadHost : public BluetoothHostInterface
{
public:
    BleSkylandersGamepadHost(uint16_t id) : BluetoothHostInterface(id) { m_subtype = SubType_Gamepad; }

    BtControllerType controller_type() const override { return BtControllerType_BtControllerTypeSkylanders; }

    void handle_report(const uint8_t *data, uint16_t len) override;
    bool tick_digital(proto_Output &type) override { return skylanders_ble_tick_digital(m_report, type); }
    uint16_t tick_analog(proto_Output &type) override { return skylanders_ble_tick_analog(m_report, type); }

private:
    uint8_t m_report[SKYLANDERS_BLE_SIZE] = {};
};

// ---------------------------------------------------------------------------
// The portal from Skylanders Trap Team for tablets. It takes the messages every other portal does, cut to 20 bytes,
// which is still enough for the longest: a block of a figure being read or written.
// ---------------------------------------------------------------------------
class BleSkylandersPortalHost : public BluetoothHostInterface
{
public:
    BleSkylandersPortalHost(uint16_t id, uint16_t con_handle, uint16_t out_handle)
        : BluetoothHostInterface(id), m_con_handle(con_handle), m_out_handle(out_handle)
    {
        m_subtype = Skylanders;
    }

    BtControllerType controller_type() const override { return BtControllerType_BtControllerTypeSkylanders; }

    void handle_report(const uint8_t *data, uint16_t len) override;
    void update(bool full_poll, bool send_events) override;
    ToyPortalLink *toy_portal() override { return &m_portal; }

    // It has no inputs
    bool tick_digital(proto_Output &type) override { return false; }
    uint16_t tick_analog(proto_Output &type) override { return 0; }

private:
    ToyPortalLink m_portal;
    // Notifications come in from an interrupt, and wait here for the main loop, which is where the portal is used
    ToyPortalLink::Queue m_received;
    uint16_t m_con_handle;
    uint16_t m_out_handle;
    // BTstack doesn't copy what it's asked to write
    uint8_t m_out[SKYLANDERS_BLE_SIZE] = {};
};
