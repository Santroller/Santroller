#include "emulation/bt/wii_remote_emulation.hpp"
#include "emulation/wii_extension_input.hpp"
#include "protocols/wii.hpp"
#include "devices/bt/bluetooth_stack.hpp"
#include "config/config.hpp"
#include "config/device_factory.hpp"
#include "utils.h"
#include <string.h>

// Single, exclusive Bluetooth Wiimote slot (the board only has one BT radio), so a
// fixed id is fine for persisting the last-bonded console across reboots.
namespace
{
constexpr uint32_t kWiiBluetoothPairingId = DeviceFactory::kWiimoteHostPairingId;

void on_wiimote_connected(const uint8_t *mac)
{
    update_aux_bluetooth_pairing(kWiiBluetoothPairingId, mac, "", false);
}
}

WiiRemoteEmulationDeviceInstance::WiiRemoteEmulationDeviceInstance()
{
}

WiiRemoteEmulationDeviceInstance::~WiiRemoteEmulationDeviceInstance()
{
    deinitialize();
}

void WiiRemoteEmulationDeviceInstance::deinitialize()
{
    if (m_initialized)
    {
        BluetoothStack::instance().release_wiimote();
        m_initialized = false;
    }
}

void WiiRemoteEmulationDeviceInstance::set_up_extension(uint8_t detected_format)
{
    m_extension_subtype = subtype;
    m_extension_type = subtype == Gamepad ? WIIMOTE_EXTENSION_CLASSIC : subtype == GuitarHeroGuitar ? WIIMOTE_EXTENSION_GUITAR
                                                                    : subtype == GuitarHeroDrums    ? WIIMOTE_EXTENSION_DRUMS
                                                                    : subtype == DjHeroTurntable    ? WIIMOTE_EXTENSION_TURNTABLE
                                                                    : subtype == Taiko              ? WIIMOTE_EXTENSION_TAIKO
                                                                    : subtype == DrawingTablet      ? WIIMOTE_EXTENSION_UDRAW
                                                                    : subtype == DrawsomeTablet     ? WIIMOTE_EXTENSION_DRAWSOME
                                                                                                    : WIIMOTE_EXTENSION_CLASSIC;
    m_extension_format = wii_extension_format_for_subtype(subtype, detected_format);
    initialize_wii_extension_report(subtype, m_extension_format, m_extension_initial_report, &m_extension_size,
                                    &m_buttons_low_idx, &m_buttons_high_idx);
    memcpy(m_extension_report, m_extension_initial_report, sizeof(m_extension_report));
}

void WiiRemoteEmulationDeviceInstance::initialize()
{
    if (m_initialized)
    {
        return;
    }
    set_up_extension(1);
    for (auto &report : m_report_buffers)
    {
        report.mode = CLASSIC_CONTROLLER;
        report.extension_format = 1;
        report.extension_type = m_extension_type;
    }
    m_active_buffer = 0;

    DeviceFactory::BluetoothPairingStateData pairing_state;
    if (DeviceFactory::get_bluetooth_pairing_state(kWiiBluetoothPairingId, pairing_state) && !pairing_state.ble)
    {
        // Actively reconnect to the last-known console, like a real Wiimote does on power-on,
        // instead of only waiting to be found via inquiry.
        wiimote_emulator_set_reconnect_address(pairing_state.mac);
    }
    wiimote_emulator_set_connection_callback(&on_wiimote_connected);
    BluetoothStack::instance().request_wiimote(&m_report_buffers[m_active_buffer]);
    m_initialized = true;
}

void WiiRemoteEmulationDeviceInstance::process(bool full_poll, bool send_events)
{
    // The active buffer is the one currently published to the BT stack; it may still
    // be read from the CAN_SEND_NOW IRQ, so it must not be mutated here. The new frame
    // is built entirely in the other (inactive) buffer and published with a single
    // atomic pointer swap, so the IRQ never observes a partially-updated report.
    WiimoteReport &current = m_report_buffers[m_active_buffer];
    uint8_t next_index = 1 - m_active_buffer;
    WiimoteReport &next = m_report_buffers[next_index];

    uint8_t extension_format = wii_extension_format_for_subtype(subtype, current.extension_format);
    if (m_extension_subtype != subtype)
    {
        set_up_extension(current.extension_format);
    }
    else if (m_extension_format != extension_format)
    {
        m_extension_format = extension_format;
        initialize_wii_extension_report(subtype, m_extension_format, m_extension_initial_report, &m_extension_size,
                                        &m_buttons_low_idx, &m_buttons_high_idx);
    }
    set_euphoria_led(current.euphoria_led ? 255 : 0);
    set_player_led(current.player_led);
    set_rumble(current.rumble ? 0xff : 0, current.rumble ? 0xff : 0);

    // Carry forward the fields the BT stack owns/writes, so they aren't lost on swap.
    next.mode = current.mode;
    next.extension_type = m_extension_type;
    next.extension_format = current.extension_format;
    next.euphoria_led = current.euphoria_led;
    next.player_led = current.player_led;
    next.rumble = current.rumble;
    next.reset_ir = current.reset_ir;
    next.fake_motion = current.fake_motion;
    next.center_accel = current.center_accel;

    memset(&next.wiimote, 0, sizeof(next.wiimote));
    memcpy(m_extension_report, m_extension_initial_report, sizeof(m_extension_report));
    MotionState motion;
    // Wii guitar games read tilt from the remote's accelerometer, as the remote sits in the guitar
    motion.tilt_as_motion = true;
    for (const auto &profile : profiles)
    {
        profile->tablet_state().clear_all();
        for (const auto &mapping : profile->mappings)
        {
            mapping->update(full_poll, send_events);
            // mapping->update_wiimote_core(&next.wiimote);
            mapping->update_wii(m_extension_format, m_extension_report);
            mapping->update_motion(motion);
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }
    }
    if (is_drawing_tablet(subtype))
    {
        write_wii_tablet_report(profiles, subtype, m_last_pen, m_extension_report);
    }
    finalize_wii_extension_report(subtype, m_extension_report, m_buttons_low_idx, m_buttons_high_idx);
    next.has_accel = motion.has(MotionAccelX) || motion.has(MotionAccelY) || motion.has(MotionAccelZ);
    if (next.has_accel)
    {
        uint16_t accel[3];
        wiimote_accel_encode(motion, accel);
        next.wiimote.accel_x = accel[0];
        next.wiimote.accel_y = accel[1];
        next.wiimote.accel_z = accel[2];
    }
    next.extension_size = m_extension_size;
    memcpy(next.extension_data, m_extension_report, m_extension_size);

    m_active_buffer = next_index;
    BluetoothStack::instance().update_wiimote_report(&next);
}
