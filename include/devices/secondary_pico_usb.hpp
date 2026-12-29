#pragma once

#include "devices/usb/host/host.hpp"
#include "devices/secondary_pico.hpp"

// A USB host interface on a secondary pico, standing in for it here so a profile can be assigned to it like
// one on this pico's own USB host. Its inputs are read through the secondary pico (see
// SecondaryPicoDevice::remote_value), and rumble and the player LED are passed on to it
class RemoteUsbInterface : public UsbHostInterface
{
public:
    // dev_addr is offset so its source id doesn't collide with this pico's own USB host
    RemoteUsbInterface(SecondaryPicoDevice *owner, const uint8_t *entry);
    bool same_as(const uint8_t *entry) const;
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) override { return false; }
    bool tick_digital(proto_Output &type) override { return m_owner->remote_value(*this, 0, type); }
    uint16_t tick_analog(proto_Output &type) override { return m_owner->remote_value(*this, 1, type); }
    bool tick_axis_digital(proto_Output &type) override { return m_owner->remote_value(*this, 2, type); }
    bool nintendo_face_layout() const override { return m_flags & SECONDARY_PICO_USB_NINTENDO_LAYOUT; }
    bool has_motion() const override { return m_flags & SECONDARY_PICO_USB_MOTION; }
    bool decodes_wheel() const override { return m_flags & SECONDARY_PICO_USB_WHEEL; }
    bool has_rumble() const override { return m_flags & SECONDARY_PICO_USB_RUMBLE; }
    bool has_player_led() const override { return m_flags & SECONDARY_PICO_USB_PLAYER_LED; }
    std::optional<uint64_t> hardware_id() const override;
    void set_rumble(uint8_t left, uint8_t right) override;
    void set_player_led(uint8_t player) override;
    // Whether it can is up to the secondary pico, which ignores it for a wired controller
    bool can_power_off() const override { return true; }
    void power_off() override { m_owner->remote_power_off(remote_dev_addr(), m_interface); }
    // The secondary pico sends its own hotplug events, which are passed on to the tool
    void update(bool full_poll, bool send_events) override { still_connected = true; }
    void disconnect() override { still_connected = false; }
    bool valid() override { return still_connected; }
    bool settling() const override;
    ToyPortalLink *toy_portal() override { return m_portal.get(); }

    uint8_t remote_dev_addr() const { return m_dev_addr & 0x7F; }
    uint8_t m_rumble_left = 0;
    uint8_t m_rumble_right = 0;
    uint8_t m_player = 0;
    // When it last asked for an output it hadn't read before
    uint32_t m_subscribed_at = 0;

private:
    SecondaryPicoDevice *m_owner;
    uint8_t m_flags;
    uint64_t m_hardware_id;
    // Only for a toy portal, passed on by SecondaryPicoDevice::portal_step
    std::unique_ptr<ToyPortalLink> m_portal;
};
