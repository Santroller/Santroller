#include "config/config.hpp"
#include "emulation/usb/hid_device.h"
#include "hid_reports.h"
#include "main.hpp"
#include "emulation/tablet.hpp"
#include "managers/config_manager.hpp"
#include "managers/profile_manager.hpp"
#include "tusb.h"
#include "utils.h"
#include <cassert>
#include <cstring>

uint8_t const desc_hid_tablet_report[] = {TUD_HID_REPORT_DESC_TABLET()};

void HIDTabletDevice::initialize()
{
    m_epin = next_epin();
    m_strid = next_strid();
    ProfileManager::instance().map_usb_instance_epin(m_epin, interface_id);
}

void HIDTabletDevice::process(bool full_poll, bool send_events)
{
    // Before the tud_ready() check, as a console might never configure us. A console that reads nothing we'd know it
    // by is taken as a PS3, the only one that identifies itself through HID and had a tablet
    if (!mode_recently_changed() && UsbDetectionState::instance().should_infer_console(millis()))
    {
        ConfigManager::instance().host_detected(ModePs3);
    }
    if (!tud_ready())
    {
        for (const auto &profile : profiles)
        {
            for (const auto &led : profile->leds)
            {
                led->update(full_poll, send_events);
            }
        }
        return;
    }
    if (!ready() || skip_report_this_frame())
    {
        return;
    }
    for (const auto &profile : profiles)
    {
        profile->tablet_state().clear_all();
        for (const auto &mapping : profile->mappings)
        {
            mapping->update(full_poll, send_events);
            mapping->update_hid(epin_buf);
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }
    }
    tablet_update_report(tablet_output_pen(profiles), m_report);
    send_report_if_changed(sizeof(m_report), &m_report);
}

size_t HIDTabletDevice::config_descriptor(uint8_t *dest, size_t remaining)
{
    uint8_t desc[] = {TUD_HID_DESCRIPTOR(interface_id, m_strid, HID_ITF_PROTOCOL_NONE, sizeof(desc_hid_tablet_report), m_epin, sizeof(TabletReport), 1)};
    assert(sizeof(desc) <= remaining);
    memcpy(dest, desc, sizeof(desc));
    return sizeof(desc);
}

size_t HIDTabletDevice::device_name(uint8_t idx, char *desc)
{
    if (idx == m_strid)
    {
        memcpy(desc, profiles[0]->name, sizeof(profiles[0]->name));
        return sizeof(profiles[0]->name);
    }
    return 0;
}

const uint8_t *HIDTabletDevice::report_descriptor()
{
    UsbDetectionState::instance().mark_hid_descriptor_read();
    return desc_hid_tablet_report;
}

uint16_t HIDTabletDevice::report_desc_len()
{
    return sizeof(desc_hid_tablet_report);
}

uint16_t HIDTabletDevice::get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    // The same probes HIDGamepadDevice goes by. A PS4 or PS5 has no use for a tablet, so it's never one of those
    if (report_type == HID_REPORT_TYPE_FEATURE && report_id == ReportId::ReportIdPs4Feature)
    {
        ConfigManager::instance().host_detected(ModePs3);
        return 0;
    }
    if (report_type != HID_REPORT_TYPE_INPUT || report_id || reqlen < sizeof(m_report))
    {
        return 0;
    }
    memcpy(buffer, &m_report, sizeof(m_report));
    return sizeof(m_report);
}

void HIDTabletDevice::set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    if (report_type == HID_REPORT_TYPE_FEATURE && report_id == ReportId::ReportIdPs3F4)
    {
        ConfigManager::instance().host_detected(ModePs3);
    }
}
