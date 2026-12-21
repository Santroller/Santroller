#include "emulation/usb/ps5_device.h"
#include "usb/auth_broker.h"
#include "utils.h"

class UsbHostInterface;
#include <memory>
#include "managers/profile_manager.hpp"
#include "protocols/ps4.hpp"
#include "protocols/ps5.hpp"
#include "enums.pb.h"
#include "main.hpp"
#include "config/config.hpp"
#include "hid_reports.h"
#include "emulation/usb/usb_devices.h"
#include "devices/usb/host/hid/hid_host.h"

// PS5 auth as the P5General answers it, for the auth trace. Pages are [id, auth type, frame, page, ...]
// and status replies [id, 0, frame, status, ...]
#define PS5_AUTH_LAST_PAGE 3
#define PS5_AUTH_STATUS_NOT_READY 0x11
#define PS5_AUTH_STATUS_READY 0x12
#define PS5_AUTH_STATUS_DONE 0x40
#define PS5_AUTH_STATUS_REFRESH_NOT_READY 0x02
#define PS5_AUTH_STATUS_REFRESH_READY 0x52

static void ps5_trace_challenge(const HidHost *host, const uint8_t *page, uint16_t len, bool ok)
{
    AuthTrace &trace = auth_broker.trace;
    uint32_t const now = millis();
    trace.touch(now);
    if (!host)
    {
        trace.no_source++;
        return;
    }
    trace.challenge_pages++;
    if (len > 3 && page[3] == 0)
    {
        trace.challenges++;
        trace.challenge_ms = now;
        trace.ready_seen = false;
        trace.source = AuthTrace::SourceUsb;
        trace.source_vid = host->vid();
        trace.source_pid = host->pid();
    }
    if (!ok && !trace.failures++)
    {
        trace.first_fail_report = 0x100 | page[0];
        trace.first_fail_ms = now - trace.challenge_ms;
    }
}

static void ps5_trace_reply(uint8_t report_id, const uint8_t *reply, uint32_t len)
{
    AuthTrace &trace = auth_broker.trace;
    uint32_t const now = millis();
    trace.touch(now);
    if (len <= 3)
    {
        if (!trace.failures++)
        {
            trace.first_fail_report = report_id;
            trace.first_fail_ms = now - trace.challenge_ms;
        }
        return;
    }
    if (report_id == ReportId::ReportIdPs5GetResponse)
    {
        trace.response_pages++;
        trace.last_response_page = reply[3];
        if (reply[3] >= PS5_AUTH_LAST_PAGE)
        {
            trace.signed_count++;
            trace.sign_ms = now - trace.challenge_ms;
        }
        return;
    }
    switch (reply[3])
    {
    case PS5_AUTH_STATUS_NOT_READY:
    case PS5_AUTH_STATUS_REFRESH_NOT_READY:
        trace.status_signing++;
        break;
    case PS5_AUTH_STATUS_READY:
    case PS5_AUTH_STATUS_REFRESH_READY:
        trace.status_ready++;
        if (!trace.ready_seen)
        {
            trace.ready_seen = true;
            trace.ready_ms = now - trace.challenge_ms;
        }
        break;
    case PS5_AUTH_STATUS_DONE:
        // The console's final check passed
        trace.console_authenticated = true;
        break;
    default:
        trace.status_other++;
        trace.last_other_status = reply[3];
        break;
    }
}

// Motion calibration, as a DualSense reports it
#define PS5_CALIBRATION_REPORT_ID 0x05
#define PS5_CALIBRATION_REPORT_SIZE 41

static const int ps5_colors[4][3] = {
    {0x00, 0x00, 0x40}, /* Blue */
    {0x40, 0x00, 0x00}, /* Red */
    {0x00, 0x40, 0x00}, /* Green */
    {0x20, 0x00, 0x20}  /* Pink */
};

// 2000/32768 °/s and 4/32768 g per count (PS5_IMU_GYRO_PER_DPS and PS5_IMU_ACCEL_PER_G)
static void ps5_set_motion_scale(PS4FeatureReport &report)
{
    report.timestamp_tick_us = 1;
    report.gyro_multiplier = 2000;
    report.gyro_divisor = 32768;
    report.accel_multiplier = 4;
    report.accel_divisor = 32768;
}

static PS4FeatureReport ps5_feature_report(SubType subtype)
{
    PS4FeatureReport report = {};
    report.report_id = ReportId::ReportIdPs5Feature;
    report.magic = PS5_FEATURE_MAGIC;
    report.protocol_version = 0x03;
    report.left_stick_dead_zone = 0x0d;
    report.right_stick_dead_zone = 0x0d;
    if (subtype == LiveGuitar)
    {
        // Matches a real GHL guitar, which only says that it is a guitar
        report.device_type = PS4DeviceGuitar;
        return report;
    }
    if (subtype == Wheel)
    {
        // There's no PS5 wheel to copy, so this is what a G29 sends a PS4
        report.device_type = PS4DeviceSteeringWheel;
        report.analog_pressure = true;
        report.extended_data = true;
        report.extended[0] = 0x0d;
        report.extended[1] = 0x84;
        report.extended[2] = 0x03;
        return report;
    }
    report.touch_pad_density_integer = 44;
    report.touch_pad_density_fraction = 86;
    switch (subtype)
    {
    case Gamepad:
        report.device_type = PS4DeviceStandard;
        report.motion_sensors = true;
        report.light_bar = true;
        report.vibration = true;
        report.touch_pad = true;
        report.battery = true;
        report.player_indicator = true;
        ps5_set_motion_scale(report);
        break;
    case GuitarHeroGuitar:
    case RockBandGuitar:
        // Matches a real PS5 guitar, which lacks the pickup selector that RB guitars have
        report.device_type = PS4DeviceGuitar;
        report.analog_pressure = true;
        report.extended_data = true;
        // Not marked wireless: a PS5 never starts auth with a device that says it is (as on PS4)
        report.guitar.selector_switch = subtype == RockBandGuitar;
        report.guitar.tilt = true;
        report.guitar.whammy_bar = true;
        break;
    case GuitarHeroDrums:
    case RockBandDrums:
        // Matches a real PS5 drum kit
        report.device_type = PS4DeviceDrums;
        report.analog_pressure = true;
        report.extended_data = true;
        report.battery = true;
        report.drums.four_pads = true;
        report.drums.hi_hat = true;
        report.drums.ride = true;
        report.drums.crash = true;
        report.drums.extra_foot_pedal = true;
        break;
    case FightStick:
        report.device_type = PS4DeviceStick;
        report.light_bar = true;
        report.vibration = true;
        report.touch_pad = true;
        report.battery = true;
        report.player_indicator = true;
        ps5_set_motion_scale(report);
        break;
    default:
        report.device_type = PS4DeviceStandard;
        report.analog_pressure = true;
        report.extended_data = true;
        report.audio_jack = true;
        report.battery = true;
        report.player_indicator = true;
        ps5_set_motion_scale(report);
        break;
    }
    return report;
}

uint8_t const desc_hid_report_ps5[] =
    {
        TUD_HID_REPORT_DESC_PS5_THIRDPARTY_GAMEPAD(HID_REPORT_ID(ReportIdGamepad))};

PS5GamepadDevice::PS5GamepadDevice()
{
}
void PS5GamepadDevice::initialize()
{
    m_epin = next_epin();
    m_epout = next_epout();
    ProfileManager::instance().map_usb_instance_epin(m_epin, interface_id);
    ProfileManager::instance().map_usb_instance_epout(m_epout, interface_id);
    PS5Dpad_Data_t *gamepad = (PS5Dpad_Data_t *)m_initial_report;
    memset(m_initial_report, 0, sizeof(m_initial_report));
    gamepad->report_id = 1;
    gamepad->leftStickX = PS3_STICK_CENTER;
    gamepad->leftStickY = PS3_STICK_CENTER;
    gamepad->rightStickX = PS3_STICK_CENTER;
    gamepad->rightStickY = PS3_STICK_CENTER;
    gamepad->data_30_31_0x001a = 0x001a;
    if (subtype == Wheel)
    {
        ps_wheel_rest(((PS5Wheel_Data_t *)m_initial_report)->wheel);
    }
}
void PS5GamepadDevice::process(bool full_poll, bool send_events)
{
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
    if (!ready() || !got_feature)
        return;
    memcpy(epin_buf, &m_initial_report, sizeof(m_initial_report));
    MotionState motion;
    TouchState touch;
    for (const auto &profile : profiles)
    {
        for (const auto &mapping : profile->mappings)
        {
            mapping->update(full_poll, send_events);
            mapping->update_ps5(epin_buf);
            mapping->update_motion(motion);
            mapping->update_touch(touch);
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }
    }
    PS5Dpad_Data_t *gamepad = (PS5Dpad_Data_t *)epin_buf;
    if (subtype == Gamepad)
    {
        // in the scale feature report 0x03 states
        gamepad->imu = ps_imu_encode(motion, PS5_IMU_GYRO_PER_DPS, PS5_IMU_ACCEL_PER_G);
        gamepad->sensorTimestamp = (uint16_t)time_us_32();
    }
    // the subtypes whose feature report says they have a touchpad
    if (subtype == Gamepad || subtype == FightStick)
    {
        m_touch.encode(touch, (uint8_t *)&gamepad->touchpad_data, PS5_TOUCHPAD_WIDTH, PS5_TOUCHPAD_HEIGHT);
    }
    if (!m_sent_first_report)
    {
        m_sent_first_report = true;
        gamepad->guide = true;
    }
    // convert bitmask dpad to actual hid dpad
    gamepad->dpad = GamepadButtonMapping::dpad_bindings[gamepad->dpad];
    std::shared_ptr<HidHost> host_device;
    // PS5 auth uses HID feature reports directly
    auto auth_device = auth_broker.get_auth_device(ModePs5);
    if (auth_device)
    {
        host_device = std::static_pointer_cast<HidHost>(auth_device);
        if (m_report_ready)
        {
            m_report_ready = false;
            host_device->send_intr_report(epin_buf, sizeof(PS5Dpad_Data_t));
        }
        if (host_device->get_intr_report(epin_buf, sizeof(epin_buf)))
        {
            send_report(sizeof(PS5Dpad_Data_t), 0, epin_buf);
            m_report_ready = true;
        }
    }
}

size_t PS5GamepadDevice::compatible_section_descriptor(uint8_t *dest, size_t remaining)
{
    return 0;
}

size_t PS5GamepadDevice::config_descriptor(uint8_t *dest, size_t remaining)
{
    uint8_t desc[] = {TUD_HID_INOUT_DESCRIPTOR(interface_id, 0, HID_ITF_PROTOCOL_NONE, sizeof(desc_hid_report_ps5), m_epout, m_epin, CFG_TUD_HID_EP_BUFSIZE, 1)};
    assert(sizeof(desc) <= remaining);
    memcpy(dest, desc, sizeof(desc));
    return sizeof(desc);
}

size_t PS5GamepadDevice::device_name(uint8_t idx, char *desc)
{
    return 0;
}

void PS5GamepadDevice::device_descriptor(tusb_desc_device_t *desc)
{
    desc->idVendor = P5GENERAL_VENDOR_ID;
    desc->idProduct = P5GENERAL_PRODUCT_ID;
}
const uint8_t *PS5GamepadDevice::report_descriptor()
{
    return desc_hid_report_ps5;
}

uint16_t PS5GamepadDevice::report_desc_len()
{
    return sizeof(desc_hid_report_ps5);
}

uint16_t PS5GamepadDevice::get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)reqlen;
    if (report_type != HID_REPORT_TYPE_FEATURE)
    {
        return 0;
    }

    std::shared_ptr<HidHost> host_device;
    // PS5 auth uses HID feature reports directly
    auto auth_device = auth_broker.get_auth_device(ModePs5);
    if (auth_device)
    {
        host_device = std::static_pointer_cast<HidHost>(auth_device);
    }

    switch (report_id)
    {
    case ReportId::ReportIdPs5Feature: {
        PS4FeatureReport report = ps5_feature_report(subtype);
        memcpy(buffer, &report, sizeof(report));
        got_feature = true;
        // Traced too, so a console that reads this and never sends a challenge still shows up
        auth_broker.trace.touch(millis());
        return sizeof(report);
    }
    case PS5_CALIBRATION_REPORT_ID:
        // SDL reads motion through this calibration even from third party controllers, ignoring the
        // scale in report 0x03, so state the same scale here
        if (subtype != Gamepad)
        {
            return 0;
        }
        memset(buffer, 0, PS5_CALIBRATION_REPORT_SIZE);
        buffer[0] = PS5_CALIBRATION_REPORT_ID;
        ps_imu_write_calibration(buffer, false, PS5_IMU_GYRO_PER_DPS, PS5_IMU_ACCEL_PER_G);
        return PS5_CALIBRATION_REPORT_SIZE;
    case ReportId::ReportIdPs5GetResponse:
    case ReportId::ReportIdPs5GetAuthStatus:
        if (host_device)
        {
            uint32_t const len = host_device->get_report(report_id, report_type, buffer, reqlen, nullptr);
            ps5_trace_reply(report_id, buffer, len);
            return len;
        }
        return 0;
    }
    return 0;
}

uint8_t handle_player_leds_ps5(uint8_t player_mask)
{
    // DualSense hardware player indicator patterns
    if (player_mask == 0x04)
        return 1; // Center LED
    if (player_mask == 0x0A)
        return 2; // Inner LEDs
    if (player_mask == 0x15)
        return 3; // Center + outer LEDs
    if (player_mask == 0x1B)
        return 4; // Inner + outer LEDs

    // Fallback simple bitmasks
    if (player_mask == 1)
        return 1;
    if (player_mask == 2)
        return 2;
    if (player_mask == 4)
        return 3;
    if (player_mask == 8)
        return 4;
    if (player_mask == 9)
        return 5;
    if (player_mask == 10)
        return 6;
    if (player_mask == 12)
        return 7;
    return 0;
}

void PS5GamepadDevice::set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    std::shared_ptr<HidHost> host_device;
    // PS5 auth uses HID feature reports directly
    auto auth_device = auth_broker.get_auth_device(ModePs5);
    if (auth_device)
    {
        host_device = std::static_pointer_cast<HidHost>(auth_device);
    }
    switch (report_type)
    {
    case HID_REPORT_TYPE_FEATURE: {
        switch (report_id)
        {
        case 0:
            return;
        case ReportId::ReportIdPs5SetChallenge:
            // Only set when it fails
            bool ok = true;
            if (host_device)
            {
                host_device->set_report(report_id, report_type, (uint8_t *)buffer, bufsize, &ok);
            }
            ps5_trace_challenge(host_device.get(), buffer, bufsize, ok);
            return;
        }
        break;
    }
    case HID_REPORT_TYPE_OUTPUT: {
        ps5_output_report *report = (ps5_output_report *)buffer;
        if (report->light_bar_flag)
        {
            set_lightbar(report->lightbar_red, report->lightbar_green, report->lightbar_blue);
        }
        if (report->vibration_flag)
        {
            set_rumble(report->motor_left, report->motor_right);
        }
        if (report->player_indicator_flag)
        {
            set_player_led(handle_player_leds_ps5(report->player_indicator));
        }

        break;
    }
    default:
        break;
    }
}