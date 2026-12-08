#pragma once
#include "devices/usb/host/host.hpp"
#include "protocols/xbox_one.hpp"
#include "devices/usb/host/xone_chatpad_host.h"

extern "C"
{
#include "gip_device.h"
#include "gip_report_queue.h"
}

class XboxOneHost : public UsbHostInterface
{
public:
    XboxOneHost(uint8_t dev_addr, uint8_t interface, uint16_t id);
    ~XboxOneHost();
    bool set_config();
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    void disconnect() override;
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);
    bool tick_digital(proto_Output &type);
    uint16_t tick_analog(proto_Output &type);
    void update(bool full_poll, bool send_events);
    void send_report_from_host(XGIPProtocol *report);
    void send_power_on_sequence();
    void register_auth_handler(std::shared_ptr<XboxOneHost> self);
    void set_rumble(uint8_t left, uint8_t right) override;
    void set_player_led(uint8_t player) override;
    bool is_xbox_one_pad() const override { return m_subtype == SubType_Gamepad; }
    bool has_rumble() const override { return true; }
    bool has_player_led() const override { return true; }
    // USB keeps it powered, but it goes dark and stops reporting until its guide button is pressed
    bool can_power_off() const override { return true; }
    void power_off() override;
    std::optional<uint64_t> hardware_id() const override
    {
        auto id = hardware_id_from_mac(m_gip_device.address);
        return id ? id : UsbHostInterface::hardware_id();
    }

    gip_device_t m_gip_device;          // Shared GIP device state (public for callbacks)
    gip_report_queue_t *m_report_queue; // Shared report queue (public for callbacks)
    // Also in the device's interface list, under an interface number the controller doesn't use
    std::shared_ptr<XboxOneChatpadHost> m_chatpad;

private:
    void send_feedback_packet(uint8_t command, bool system, const uint8_t *data, uint16_t len);
    uint8_t m_ep_in;
    uint8_t m_ep_out;
    uint8_t m_ep_in_size;
    uint8_t m_ep_out_size;
    bool m_auth_registered = false;
    bool m_power_on_sent = false;
    // The console finished authenticating it, so more auth from the console is a new session
    bool m_console_auth_done = false;
    // When it was configured, and the resets left to send while it hasn't announced itself
    uint32_t m_configured_at = 0;
    uint8_t m_resets_left = 0;
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_in_buf[64];
    uint8_t m_last_inputs[64];
};