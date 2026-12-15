#pragma once
#include "devices/usb/host/hid/hid_host.h"
#include "protocols/ps4.hpp"
#include <atomic>
#include <memory>
#include "usb/auth_source.hpp"

// Shared tick implementations — callable from both USB and BT hosts
bool ps4_tick_digital(const uint8_t *buf, SubType subtype, bool third_party, proto_Output &type, uint32_t *last_ghl_poke);
// imu is null for controllers without motion
uint16_t ps4_tick_analog(const uint8_t *buf, SubType subtype, bool third_party, proto_Output &type, const PSImuCalibration *imu);
bool ps4_parse_capabilities(const uint8_t *data, uint16_t len, uint16_t vid, uint16_t pid,
                            SubType &subtype, bool &sensors, bool &lightbar, bool &vibration, bool &touchpad, PSImuCalibration &imu);

class Ps4Host : public HidHost
{
public:
    ~Ps4Host();
    Ps4Host(uint8_t dev_addr, uint8_t interface, uint16_t id) : HidHost(dev_addr, interface, id)
    {
        m_output_report.report_id = 0x05;
        m_output_report.valid_flag0 = 0x07;
    }

    bool set_config();
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    void update(bool full_poll, bool send_events) override;
    void disconnect() override;
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t vid, uint16_t pid, uint16_t revision, HID_ReportInfo_t *info);
    bool tick_digital(proto_Output &type);
    uint16_t tick_analog(proto_Output &type);
    void set_rumble(uint8_t left, uint8_t right) override;
    void set_player_led(uint8_t player) override;
    void set_lightbar(uint8_t r, uint8_t g, uint8_t b) override;
    bool has_rumble() const override { return true; }
    bool has_motion() const override { return m_sensors_supported; }
    bool decodes_wheel() const override { return m_subtype == Wheel; }
    bool has_player_led() const override { return true; }
    bool has_lightbar() const override { return true; }
    std::optional<uint64_t> hardware_id() const override { return m_hardware_id ? m_hardware_id : UsbHostInterface::hardware_id(); }

private:
    void read_pairing_mac();
    void read_imu_calibration();
    PSImuCalibration m_imu_calibration;
    // the MAC from the pairing info report, the same one the controller uses over bluetooth
    std::optional<uint64_t> m_hardware_id;
    bool send_ps4_output();
    bool send_ghl_command(uint8_t command, uint8_t value);
    ps4_output_report m_output_report = {};
    bool m_output_dirty = true;
    bool m_out_pending = false;
    std::atomic<bool> m_out_done{false};
    xfer_result_t m_out_result = XFER_RESULT_SUCCESS;
    bool m_out_submit_failed = false;
    uint8_t m_ep_in = 0;
    uint8_t m_ep_out = 0;
    uint8_t m_ep_in_size;
    uint8_t m_ep_out_size;
    bool m_sensors_supported;
    bool m_lightbar_supported;
    bool m_vibration_supported;
    bool m_touchpad_supported;
    bool m_third_party;
    bool m_auth_registered = false;
    // Signs the console's challenges for the emulated PS4 devices, see Ps4AuthArbiter
    std::shared_ptr<LocalHidAuthSource> m_auth_source;
    uint32_t m_last_ghl_poke = 0;
    uint8_t m_player = 1;
    bool m_ghl_poke_due = false;
    bool m_ghl_led_due = false;
    bool m_ghl_submit_failed = false;
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_in_buf[64];
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_out_buf[64];
};
