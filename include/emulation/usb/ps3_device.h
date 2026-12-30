
#pragma once
#include "emulation/usb/usb_descriptors.h"
#include "hid_device.h"

#include "tusb.h"

class PS3GamepadDevice : public HIDDevice
{
public:
    // ps2_guitar: a PS2 Guitar Hero guitar on a DualShock 3, see ModePs2OnPs3
    PS3GamepadDevice(bool wiirb, bool ps2_guitar = false);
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

private:
    // The controller the PS3 is told this is
    SubType reported_subtype() const { return m_ps2_guitar ? SubType_Gamepad : subtype; }
    // Whether it's a DualShock 3, rather than a third party controller or wheel
    bool uses_ps3_gamepad_report() const;
    bool m_wiirb;
    bool m_ps2_guitar;
    bool m_enabled = false;
    uint8_t m_pro_id = 4;
    uint8_t m_pg_id = 2;
    bool m_tablet_jitter = false;
};