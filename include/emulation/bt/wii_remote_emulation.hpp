#pragma once

#include <stdint.h>
#include "instance.hpp"
#include "protocols/drawing_tablet.hpp"
extern "C"
{
#include "wiimote.h"
#include "wiimote_btstack.h"
}

class WiiRemoteEmulationDeviceInstance : public Instance
{
public:
    WiiRemoteEmulationDeviceInstance();
    ~WiiRemoteEmulationDeviceInstance();

    void initialize() override;
    void deinitialize() override;
    bool is_bluetooth() const override { return true; }
    // Nothing here depends on USB, and restarting pages the stored console, which holds the radio long
    // enough for the controllers we host to time out
    bool restarts_with_usb() const override { return false; }
    void process(bool full_poll, bool send_events) override;

private:
    // Lays out the extension for the current subtype. Kept across a reload that changes the subtype
    // (ProfileManager::reuse_wiimote_instance), the extension type changing makes the emulator unplug the old
    // extension and plug in the new one, so the console stays connected.
    void set_up_extension(uint8_t detected_format);
    // Double-buffered so the foreground loop can build a whole new frame in the
    // inactive buffer and publish it with a single atomic pointer swap, instead of
    // mutating the buffer the BT IRQ may be reading from mid-update.
    WiimoteReport m_report_buffers[2] = {};
    uint8_t m_active_buffer = 0;
    uint8_t m_extension_initial_report[32] = {};
    uint8_t m_extension_report[32] = {};
    uint8_t m_extension_size = 0;
    uint8_t m_extension_format = 1;
    uint8_t m_buttons_low_idx = 0;
    uint8_t m_buttons_high_idx = 0;
    TabletPen m_last_pen;
    uint8_t m_extension_type = WIIMOTE_EXTENSION_CLASSIC;
    SubType m_extension_subtype = SubType_Unknown;
    bool m_initialized = false;
};
