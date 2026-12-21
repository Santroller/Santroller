
#pragma once
#include "emulation/usb/usb_descriptors.h"
#include "hid_device.h"
#include "protocols/touchpad.hpp"

#include "tusb.h"

#define PS4_LED_RUMBLE_ID 0x05

class PS4GamepadDevice : public HIDDevice
{
public:
    PS4GamepadDevice();
    ~PS4GamepadDevice();
    void initialize();
    void process(bool full_poll, bool send_events);
    size_t compatible_section_descriptor(uint8_t *desc, size_t remaining);
    size_t config_descriptor(uint8_t *desc, size_t remaining);
    size_t device_name(uint8_t idx, char *desc);
    void device_descriptor(tusb_desc_device_t *desc);
    const uint8_t *report_descriptor();
    uint16_t report_desc_len();
    uint16_t get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen);
    void set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize);
    std::shared_ptr<AuthRequest> get_report_deferred(uint8_t report_id, hid_report_type_t report_type, uint16_t reqlen) override;
    uint16_t deferred_report_done(uint8_t report_id, const AuthRequest &request, uint8_t *buffer, uint16_t reqlen) override;

private:
    PSTouchEncoder m_touch;
    uint8_t m_touch_timestamp = 0;
};