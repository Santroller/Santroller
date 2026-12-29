#pragma once
#include "devices/usb/host/host.hpp"
#include "protocols/gh_drums.hpp"
#include "protocols/xinput.hpp"
#include "protocols/toy_portal.hpp"
#include "devices/usb/host/gh_slider_helpers.h"
#include "protocols/xbox360_chatpad.hpp"
#include "devices/usb/host/chatpad_host.h"
#include <atomic>

class XInputGamepadHost : public UsbHostInterface
{
public:
    ~XInputGamepadHost() {}
    XInputGamepadHost(uint8_t dev_addr, uint8_t interface, uint16_t id) : UsbHostInterface(dev_addr, interface, id) {}
    bool set_config();
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    void update(bool full_poll, bool send_events) override;
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);
    bool tick_digital(proto_Output &type);
    uint16_t tick_analog(proto_Output &type);
    uint16_t tick_button_pressure(proto_Output &type) override;
    void set_rumble(uint8_t left, uint8_t right) override;
    void set_player_led(uint8_t player) override;
    void set_euphoria_led(bool state) override;
    bool has_rumble() const override { return true; }
    bool has_player_led() const override { return true; }
    bool has_motion() const override { return m_subtype == DrawingTablet; }
    bool has_euphoria_led() const override { return m_subtype == DjHeroTurntable; }
    bool has_stagekit_led() const override { return subtype_supports_stagekit(m_subtype); }
    void set_stagekit_led(uint8_t param, uint8_t command) override;
    std::optional<uint64_t> hardware_id() const override { return m_hardware_id ? m_hardware_id : UsbHostInterface::hardware_id(); }
    ToyPortalLink *toy_portal() override { return m_portal.get(); }

private:
    // Only for a Skylanders portal, which has messages rather than inputs
    std::unique_ptr<ToyPortalLink> m_portal;
    bool m_pending_portal = false;
    bool send_portal_message();
    bool send_portal_audio();
    bool send_rumble_report();
    bool send_player_led_report();
    uint8_t m_ep_in;
    uint8_t m_ep_out;
    uint8_t m_ep_in_size;
    uint8_t m_ep_out_size;
    // A whole packet, as portals send more than a controller's inputs
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_in_buf[64];
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_out_buf[32];
    uint8_t m_rumble_left = 0;
    uint8_t m_rumble_right = 0;
    uint8_t m_player_led = 0x02;
    bool m_rumble_dirty = false;
    bool m_player_led_dirty = true;
    bool m_last_output_was_led = false;
    bool m_pending_player_led = false;
    bool m_out_pending = false;
    bool m_out_submit_failed = false;
    std::atomic<bool> m_out_done{false};
    xfer_result_t m_out_result = XFER_RESULT_SUCCESS;
    bool m_euphoria = false;
    bool m_wt = false;
    WtSliderFilter m_wt_filter;
    // RB2+ drum kit, from the capabilities
    bool m_rb2 = false;
    // Runs of hi-hat notes from a GH kit, see GhHiHatFilter
    GhHiHatFilter m_hi_hat_filter;
    // from the serial read in set_config
    std::optional<uint64_t> m_hardware_id;
};
class XInputAudioHost : public UsbHostInterface
{
public:
    ~XInputAudioHost() {}
    XInputAudioHost(uint8_t dev_addr, uint8_t interface, uint16_t id) : UsbHostInterface(dev_addr, interface, id) {}
    bool set_config() { return true; }
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) { return true; }
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);
    bool tick_digital(proto_Output &type) { return false; }
    uint16_t tick_analog(proto_Output &type) { return 0; }
};
// An Xbox 360 chatpad, which shows up as a keyboard of its own. Wired controllers pass its reports on through
// their text input interface and the wireless receiver through the controller's slot, and it only keeps sending
// them while it is sent a keep-alive every second. The protocol is from xboxdrv's chatpad.cpp and
// wireless_chatpad.cpp
class XInputChatpadHost : public ChatpadHost
{
public:
    XInputChatpadHost(uint8_t dev_addr, uint8_t interface, uint16_t id, std::weak_ptr<UsbHostInterface> controller);
    bool key_pressed(uint8_t keycode) override { return m_decoder.key_pressed(keycode); }

protected:
    void reset_keys() override;
    // Commands go out as the wValue of a vendor request on the wired interface, or in an out report through the
    // receiver
    static constexpr uint8_t chatpad_enable = 0x1B;
    // Starts over from the enable command after delay_ms, with keepalives_first keep-alives before it
    void restart(uint32_t delay_ms, uint8_t keepalives_first);
    // The command that's due, if any
    std::optional<uint8_t> next_command();
    // 00 modifiers key1 key2
    void handle_keys(const uint8_t *buf, uint32_t len)
    {
        if (m_decoder.handle_report(buf, len))
        {
            // Every controller has somewhere a chatpad could report from, so it only shows up once a key is pressed
            found();
        }
    }

private:
    Xbox360ChatpadDecoder m_decoder;
    uint8_t m_leds_sent = 0;
    bool m_running = false;
    uint32_t m_next_command_ms = 0;
    uint8_t m_keepalives_first = 0;
    bool m_enabled = false;
    bool m_keepalive_toggle = false;
};
// The wired controller's text input interface
class XInputModuleHost : public XInputChatpadHost
{
public:
    ~XInputModuleHost() {}
    using XInputChatpadHost::XInputChatpadHost;
    bool set_config() override;
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) override;
    void update(bool full_poll, bool send_events) override;
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);

private:
    void send_command(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index, uint8_t *data, uint16_t len);
    uint8_t m_ep_in = 0;
    uint16_t m_ep_in_size = 0;
    uint16_t m_bcd_device = 0;
    bool m_configured = false;
    bool m_initialised = false;
    bool m_reading = false;
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_in_buf[32];
    CFG_TUSB_MEM_ALIGN uint8_t m_ctrl_buf[2];
};
// A chatpad on a controller linked to one of the wireless receiver's slots, which sends it the slot's reports
class XInputWirelessChatpadHost : public XInputChatpadHost
{
public:
    using XInputChatpadHost::XInputChatpadHost;
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) override { return true; }
    // the receiver's plug-in module packets
    void handle_packet(const uint8_t *buf, uint32_t len);
    void controller_linked();
    // The out report for the command that's due, if any
    bool next_report(uint8_t report[12]);
};
class XInputSecurityHost : public UsbHostInterface
{
public:
    ~XInputSecurityHost() {}
    XInputSecurityHost(uint8_t dev_addr, uint8_t interface, uint16_t id) : UsbHostInterface(dev_addr, interface, id) {}
    // nothing to set up, but it still has to hand on to the next interface or enumeration never finishes
    bool set_config();
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) { return true; }
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);
    bool tick_digital(proto_Output &type) { return false; }
    uint16_t tick_analog(proto_Output &type) { return 0; }
    bool is_controller() const override { return false; }
};

class XInputBigButtonHost : public UsbHostInterface
{
public:
    ~XInputBigButtonHost() {}
    XInputBigButtonHost(uint8_t dev_addr, uint8_t interface, uint16_t id) : UsbHostInterface(dev_addr, interface, id) {}
    bool set_config();
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);
    bool tick_digital(proto_Output &type);
    uint16_t tick_analog(proto_Output &type);

private:
    uint8_t m_ep_in;
    uint8_t m_ep_out;
    uint8_t m_ep_in_size;
    uint8_t m_ep_out_size;
    // Button bytes for each of the receiver's 4 controllers, in XInput gamepad report order
    uint16_t m_buttons[4] = {};
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_in_buf[64];
};
class XInputWirelessGamepadHost : public UsbHostInterface
{
public:
    ~XInputWirelessGamepadHost();
    XInputWirelessGamepadHost(uint8_t dev_addr, uint8_t interface, uint16_t id);
    bool set_config();
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    void update(bool full_poll, bool send_events) override;
    void disconnect() override;
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);
    bool tick_digital(proto_Output &type);
    uint16_t tick_analog(proto_Output &type);
    uint16_t tick_button_pressure(proto_Output &type) override;
    void set_rumble(uint8_t left, uint8_t right) override;
    void set_player_led(uint8_t player) override;
    bool has_rumble() const override { return true; }
    bool has_player_led() const override { return true; }
    bool has_motion() const override { return m_subtype == DrawingTablet; }
    // an empty slot has nothing to turn off
    bool can_power_off() const override { return m_found; }
    void power_off() override;
    // not the receiver's iSerialNumber, which every slot shares
    std::optional<uint64_t> hardware_id() const override { return m_found ? m_hardware_id : std::nullopt; }

private:
    bool send_out(const char *reason, const uint8_t *packet, uint8_t len);
    void flush_out_queue();
    void process_events();
    void link_restored(const char *why);
    // tracks how many slots have a controller linked, see xinput_wireless_status.hpp
    void set_linked(bool linked);
    bool m_linked = false;
    // the player (1 - 4) whose quadrant this slot counts towards in xinput_wireless_player_quadrants, 0 while
    // unlinked
    uint8_t m_quadrant = 0;
    void update_quadrant();
    void disconnect_controller();
    void process_in(const uint8_t *buf, uint32_t len);
    void process_out(xfer_result_t result);
    // IN transfers captured in xfer_cb (producer) and serviced from update (consumer)
    struct InEvent
    {
        xfer_result_t result;
        uint8_t length;
        uint8_t data[64];
    };
    static constexpr uint8_t event_queue_capacity = 8;
    InEvent m_events[event_queue_capacity] = {};
    std::atomic<uint8_t> m_event_head{0};
    std::atomic<uint8_t> m_event_tail{0};
    std::atomic<uint32_t> m_events_dropped{0};
    uint32_t m_events_dropped_reported = 0;
    // Only one OUT transfer is in flight at a time, so a single slot is enough
    std::atomic<bool> m_out_done{false};
    xfer_result_t m_out_result = XFER_RESULT_SUCCESS;
    struct OutCommand
    {
        const char *reason;
        uint8_t length;
        uint8_t data[12];
    };
    static constexpr size_t out_queue_capacity = 6;
    OutCommand m_out_queue[out_queue_capacity] = {};
    size_t m_out_queue_count = 0;
    uint8_t m_ep_in;
    uint8_t m_ep_out;
    uint8_t m_ep_in_size;
    uint8_t m_ep_out_size;
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_in_buf[64];
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_out_buf[64];
    uint8_t m_report_buf[64];
    // also in the device's interface list, under the slot's voice interface which nothing else uses
    std::shared_ptr<XInputWirelessChatpadHost> m_chatpad;
    void send_chatpad_command();
    bool m_found = false;
    // the serial in the linked controller's link report, which tells a relink from another controller
    uint32_t m_link_serial = 0;
    std::optional<uint64_t> m_hardware_id;
    bool m_request_caps_on_input = false;
    uint8_t m_last_player_led = 0;
    // Set while the data link is down but the slot is still held
    bool m_link_lost = false;
    uint32_t m_link_lost_ms = 0;
    // for the drop trace: when the link last dropped, and last came back up
    uint32_t m_last_drop_ms = 0;
    uint32_t m_link_up_ms = 0;
    static constexpr uint32_t link_loss_grace_ms = 3000;
    // Told to turn off, so its link dropping is it turning off and not something to wait out
    bool m_powering_off = false;
    bool m_led_set = false;
    bool m_wt = false;
    WtSliderFilter m_wt_filter;
    // RB2+ drum kit, from the capabilities. Only RB2+ kits are wireless, so assume one until
    // the capabilities arrive
    bool m_rb2 = true;
    // Runs of hi-hat notes from a GH kit, see GhHiHatFilter
    GhHiHatFilter m_hi_hat_filter;
    // Force feedback, from bit 7 of the link report's subtype. Wireless caps reports carry
    // voice in their flags byte instead, so this is the only place it shows up
    bool m_force_feedback = false;
    bool m_out_pending = false;
    uint32_t m_out_submit_failures = 0;
    uint32_t m_input_count = 0;
    uint32_t m_last_input_ms = 0;
    uint32_t m_next_input_stats_ms = 0;
    uint32_t m_reported_input_count = 0;
    uint32_t m_empty_count = 0;
    // Written only by xfer_cb; update() reads and resets (a lost max is harmless)
    volatile uint32_t m_last_in_us = 0;
    volatile uint32_t m_max_in_gap_us = 0;
    uint32_t m_last_update_us = 0;
    uint32_t m_max_update_gap_us = 0;
};
class XInputWirelessAudioHost : public UsbHostInterface
{
public:
    ~XInputWirelessAudioHost() {}
    XInputWirelessAudioHost(uint8_t dev_addr, uint8_t interface, uint16_t id) : UsbHostInterface(dev_addr, interface, id) {}
    bool set_config();
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);
    bool tick_digital(proto_Output &type);
    uint16_t tick_analog(proto_Output &type);

private:
    uint8_t m_ep_in;
    uint8_t m_ep_out;
    uint8_t m_ep_in_size;
    uint8_t m_ep_out_size;
    CFG_TUSB_MEM_ALIGN uint8_t m_ep_in_buf[64];
};