#pragma once
#include <stdint.h>
#include <memory>
#include "i2c.hpp"
#include "devices/base.hpp"
#include "device.pb.h"

#include "tusb_config.h"
#include "tusb.h"
#include "device.pb.h"
#include "instance.hpp"
#include "emulation/keyboard_mouse.hpp"
#include <vector>
#include <memory>

class BTGamepadDevice : public Instance
{
public:
    virtual ~BTGamepadDevice();
    // config_only: no profile is using bluetooth, so only the config service is served, letting the
    // configurator still connect over bluetooth. Advertises slowly, as the radio may be shared with other links.
    // classic: a Bluetooth classic HID gamepad instead of BLE HID, while BLE only serves the config service (and
    // only while no classic host is connected)
    BTGamepadDevice(bool config_only = false, bool classic = false);
    void initialize() override;
    void deinitialize() override;
    bool is_bluetooth() const override { return true; }
    bool is_classic() const { return m_classic; }
    void process(bool full_poll, bool send_events) override;
    // Picks up a new name (eg the device name changed) without restarting, so a connected host stays connected
    void refresh_name();

private:
    bool update_name();
    void apply_name();
    void process_keyboard_mouse(bool full_poll, bool send_events);
    KeyboardMouseReports m_reports;
    bool m_config_only = false;
    bool m_classic = false;
    bool m_initialized = false;
    uint8_t m_initial_report[CFG_TUD_XINPUT_TX_BUFSIZE];
    uint8_t m_last_report[CFG_TUD_XINPUT_TX_BUFSIZE];
    uint8_t m_epin_buffer[CFG_TUD_XINPUT_TX_BUFSIZE];
};