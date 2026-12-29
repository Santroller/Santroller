#include "emulation/usb/toy_portal_device.h"
#include "emulation/usb/usb_devices.h"
#include "managers/profile_manager.hpp"
#include <algorithm>
#include <cassert>
#include <cstring>
#include "utils.h"

void ToyPortalDevice::initialize()
{
    m_epin = next_epin();
    if (subtype == Skylanders)
    {
        // The real portal's OUT endpoint is 0x02, so leave 0x01 unused
        next_epout();
    }
    else
    {
        m_epout_xfer_len = TOY_PORTAL_HID_EP_SIZE;
    }
    m_epout = next_epout();
    m_strid = next_strid();
    m_manufacturer_strid = next_strid();
    ProfileManager::instance().map_usb_instance_epin(m_epin, interface_id);
    ProfileManager::instance().map_usb_instance_epout(m_epout, interface_id);
}

bool ToyPortalDevice::out_has_room(const ToyPortalLink &portal) const
{
    return subtype == Skylanders ? portal.audio.has_room(PortalAudio::Format::Pcm, sizeof(epout_buf)) : !portal.to_portal.full();
}

void ToyPortalDevice::process(bool full_poll, bool send_events)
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
    if (m_out_waiting)
    {
        const bool stuck = millis() - m_out_waiting_since > OUT_STUCK_MS;
        if (portal && stuck)
        {
            // The portal isn't taking it, and the game may be waiting to send more
            portal->audio.clear();
        }
        if (!portal || stuck || out_has_room(*portal))
        {
            m_out_waiting = !usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, m_epout_xfer_len, false);
        }
    }
    const ToyPortalMessage *message = portal ? portal->from_portal.front() : nullptr;
    if (!message || !ready())
    {
        return;
    }
    uint8_t report[TOY_PORTAL_HID_SIZE];
    toy_portal_to_hid(*message, report);
    if (send_report(sizeof(report), 0, report))
    {
        memcpy(m_report, report, sizeof(m_report));
        portal->from_portal.pop();
    }
}

uint16_t ToyPortalDevice::open(tusb_desc_interface_t const *itf_desc, uint16_t max_len)
{
    if (auto *portal = toy_portal())
    {
        portal->restart();
    }
    m_out_waiting = false;
    return HIDDevice::open(itf_desc, max_len);
}

bool ToyPortalDevice::interrupt_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    // For Skylanders this is only the speaker's audio. As a report it would be taken for a message, and one that
    // starts with 'W' writes to a figure
    if (tu_edpt_dir(ep_addr) == TUSB_DIR_OUT)
    {
        auto *portal = toy_portal();
        if (portal && result == XFER_RESULT_SUCCESS)
        {
            const size_t len = std::min<size_t>(xferred_bytes, sizeof(epout_buf));
            if (subtype == Skylanders)
            {
                portal->audio.push(PortalAudio::Format::Pcm, epout_buf, len);
            }
            else if (len)
            {
                portal->send(epout_buf, len);
            }
            // The game goes no faster than the portal does
            if (!out_has_room(*portal))
            {
                m_out_waiting = true;
                m_out_waiting_since = millis();
                return true;
            }
        }
        TU_VERIFY(usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, m_epout_xfer_len, false));
        return true;
    }
    return HIDDevice::interrupt_xfer(ep_addr, result, xferred_bytes);
}

void ToyPortalDevice::set_report(uint8_t, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    auto *portal = toy_portal();
    if (report_type == HID_REPORT_TYPE_OUTPUT && bufsize && portal)
    {
        portal->send(buffer, bufsize);
    }
}

uint16_t ToyPortalDevice::get_report(uint8_t, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    if (report_type != HID_REPORT_TYPE_INPUT)
    {
        return 0;
    }
    const uint16_t size = std::min<uint16_t>(reqlen, sizeof(m_report));
    memcpy(buffer, m_report, size);
    return size;
}

size_t ToyPortalDevice::compatible_section_descriptor(uint8_t *, size_t)
{
    return 0;
}

size_t ToyPortalDevice::config_descriptor(uint8_t *dest, size_t remaining)
{
    const uint8_t descriptor[] = {TUD_HID_INOUT_DESCRIPTOR_IN_FIRST(interface_id, 0, HID_ITF_PROTOCOL_NONE, sizeof(desc_hid_report_toy_portal), m_epout, m_epin, subtype == Skylanders ? SKYLANDERS_HID_EP_SIZE : TOY_PORTAL_HID_EP_SIZE, 1)};
    assert(sizeof(descriptor) <= remaining);
    if (sizeof(descriptor) > remaining)
    {
        return 0;
    }
    memcpy(dest, descriptor, sizeof(descriptor));
    return sizeof(descriptor);
}

size_t ToyPortalDevice::device_name(uint8_t idx, char *desc)
{
    // "Spyro Porta" is cut short on the real portal too
    const char *name = nullptr;
    if (idx == m_manufacturer_strid)
    {
        name = subtype == Skylanders ? "Activision" : subtype == DisneyInfinity ? "PDP" : "Warner Bros.";
    }
    else if (idx == m_strid)
    {
        name = subtype == Skylanders ? "Spyro Porta" : subtype == DisneyInfinity ? "Disney Infinity Base" : "LEGO(R) DIMENSIONS(TM)";
    }
    if (!name)
    {
        return 0;
    }
    const size_t size = strlen(name) + 1;
    memcpy(desc, name, size);
    return size;
}

void ToyPortalDevice::device_descriptor(tusb_desc_device_t *desc)
{
    if (subtype == Skylanders)
    {
        desc->idVendor = XBOX_REDOCTANE_VID;
        desc->idProduct = SKYLANDERS_HID_PID;
        desc->bcdDevice = 0x0100;
    }
    else
    {
        desc->idVendor = PDP_VID;
        desc->idProduct = subtype == DisneyInfinity ? DISNEY_INFINITY_HID_PID : LEGO_DIMENSIONS_HID_PID;
        desc->bcdDevice = 0x0200;
    }
    desc->iManufacturer = m_manufacturer_strid;
    desc->iProduct = m_strid;
    desc->iSerialNumber = 0;
}

const uint8_t *ToyPortalDevice::report_descriptor()
{
    return desc_hid_report_toy_portal;
}

uint16_t ToyPortalDevice::report_desc_len()
{
    return sizeof(desc_hid_report_toy_portal);
}
