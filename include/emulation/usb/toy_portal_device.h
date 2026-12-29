#pragma once
#include "hid_device.h"
#include "protocols/toy_portal.hpp"

// The Skylanders, Disney Infinity and LEGO Dimensions portals for the PS3, PS4, Wii, Wii U and PC, each the same
// device on all of them. Has no figures of
// its own: messages go straight between the game and a portal on the USB host.
class ToyPortalDevice : public HIDDevice
{
public:
    void initialize() override;
    void process(bool full_poll, bool send_events) override;
    size_t compatible_section_descriptor(uint8_t *desc, size_t remaining) override;
    size_t config_descriptor(uint8_t *desc, size_t remaining) override;
    size_t device_name(uint8_t idx, char *desc) override;
    void device_descriptor(tusb_desc_device_t *desc) override;
    uint16_t open(tusb_desc_interface_t const *itf_desc, uint16_t max_len) override;
    bool interrupt_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) override;
    const uint8_t *report_descriptor() override;
    uint16_t report_desc_len() override;
    uint16_t get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen) override;
    void set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize) override;

private:
    uint8_t m_manufacturer_strid = 0;
    // The last message sent, for a host that asks for it over the control endpoint
    uint8_t m_report[TOY_PORTAL_HID_SIZE] = {};
    // The OUT endpoint has audio for Skylanders and messages for the others, and is left unarmed while there is no
    // room for more
    bool out_has_room(const ToyPortalLink &portal) const;
    static constexpr uint32_t OUT_STUCK_MS = 100;
    bool m_out_waiting = false;
    uint32_t m_out_waiting_since = 0;
};
