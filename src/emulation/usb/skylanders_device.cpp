#include "emulation/usb/skylanders_device.h"
#include "emulation/usb/usb_devices.h"
#include "managers/profile_manager.hpp"
#include <algorithm>
#include <cassert>
#include <cstring>
#include "utils.h"

void SkylandersDevice::initialize()
{
    m_epin = next_epin();
    // The real portal's OUT endpoint is 0x02, so leave 0x01 unused
    next_epout();
    m_epout = next_epout();
    m_strid = next_strid();
    m_manufacturer_strid = next_strid();
    ProfileManager::instance().map_usb_instance_epin(m_epin, interface_id);
    ProfileManager::instance().map_usb_instance_epout(m_epout, interface_id);
}

void SkylandersDevice::process(bool full_poll, bool send_events)
{
    for (const auto &profile : profiles)
    {
        for (const auto &mapping : profile->mappings)
        {
            mapping->update(full_poll, send_events);
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }
    }
    auto *portal = toy_portal();
    if (m_audio_waiting)
    {
        const bool stuck = millis() - m_audio_waiting_since > AUDIO_STUCK_MS;
        if (portal && stuck)
        {
            // The portal isn't playing it, and the game may be waiting to send more
            portal->audio.clear();
        }
        if (!portal || portal->audio.has_room(PortalAudio::Format::Pcm, sizeof(epout_buf)))
        {
            m_audio_waiting = !usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, m_epout_xfer_len, false);
        }
    }
    const SkylandersMessage *message = portal ? portal->from_portal.front() : nullptr;
    if (!message || !ready())
    {
        return;
    }
    uint8_t report[SKYLANDERS_HID_SIZE];
    skylanders_to_hid(*message, report);
    if (send_report(sizeof(report), 0, report))
    {
        memcpy(m_report, report, sizeof(m_report));
        portal->from_portal.pop();
    }
}

uint16_t SkylandersDevice::open(tusb_desc_interface_t const *itf_desc, uint16_t max_len)
{
    if (auto *portal = toy_portal())
    {
        portal->restart();
    }
    m_audio_waiting = false;
    return HIDDevice::open(itf_desc, max_len);
}

bool SkylandersDevice::interrupt_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    // The OUT endpoint is only for the speaker's audio. As a report it would be taken for a message, and one that
    // starts with 'W' writes to a figure
    if (tu_edpt_dir(ep_addr) == TUSB_DIR_OUT)
    {
        auto *portal = toy_portal();
        if (portal && result == XFER_RESULT_SUCCESS)
        {
            portal->audio.push(PortalAudio::Format::Pcm, epout_buf, std::min<size_t>(xferred_bytes, sizeof(epout_buf)));
            // The game goes no faster than the portal plays it
            if (!portal->audio.has_room(PortalAudio::Format::Pcm, sizeof(epout_buf)))
            {
                m_audio_waiting = true;
                m_audio_waiting_since = millis();
                return true;
            }
        }
        TU_VERIFY(usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, m_epout_xfer_len, false));
        return true;
    }
    return HIDDevice::interrupt_xfer(ep_addr, result, xferred_bytes);
}

void SkylandersDevice::set_report(uint8_t, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    auto *portal = toy_portal();
    if (report_type == HID_REPORT_TYPE_OUTPUT && bufsize && portal)
    {
        portal->send(skylanders_message(buffer, bufsize));
    }
}

uint16_t SkylandersDevice::get_report(uint8_t, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    if (report_type != HID_REPORT_TYPE_INPUT)
    {
        return 0;
    }
    const uint16_t size = std::min<uint16_t>(reqlen, sizeof(m_report));
    memcpy(buffer, m_report, size);
    return size;
}

size_t SkylandersDevice::compatible_section_descriptor(uint8_t *, size_t)
{
    return 0;
}

size_t SkylandersDevice::config_descriptor(uint8_t *dest, size_t remaining)
{
    const uint8_t descriptor[] = {TUD_HID_INOUT_DESCRIPTOR_IN_FIRST(interface_id, 0, HID_ITF_PROTOCOL_NONE, sizeof(desc_hid_report_skylanders), m_epout, m_epin, SKYLANDERS_HID_EP_SIZE, 1)};
    assert(sizeof(descriptor) <= remaining);
    if (sizeof(descriptor) > remaining)
    {
        return 0;
    }
    memcpy(dest, descriptor, sizeof(descriptor));
    return sizeof(descriptor);
}

size_t SkylandersDevice::device_name(uint8_t idx, char *desc)
{
    static constexpr char manufacturer[] = "Activision";
    // Cut short on the real portal too
    static constexpr char product[] = "Spyro Porta";
    if (idx == m_manufacturer_strid)
    {
        memcpy(desc, manufacturer, sizeof(manufacturer));
        return sizeof(manufacturer);
    }
    if (idx == m_strid)
    {
        memcpy(desc, product, sizeof(product));
        return sizeof(product);
    }
    return 0;
}

void SkylandersDevice::device_descriptor(tusb_desc_device_t *desc)
{
    desc->idVendor = XBOX_REDOCTANE_VID;
    desc->idProduct = SKYLANDERS_HID_PID;
    desc->bcdDevice = 0x0100;
    desc->iManufacturer = m_manufacturer_strid;
    desc->iProduct = m_strid;
    desc->iSerialNumber = 0;
}

const uint8_t *SkylandersDevice::report_descriptor()
{
    return desc_hid_report_skylanders;
}

uint16_t SkylandersDevice::report_desc_len()
{
    return sizeof(desc_hid_report_skylanders);
}
