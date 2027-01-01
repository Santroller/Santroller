#include "emulation/usb/ps3_device.h"
#include "managers/battery_manager.hpp"
#include "pico/time.h"
#include "pico/unique_id.h"
#include "usb/pio_hub/usb_port.hpp"
#include <memory>
#include "managers/profile_manager.hpp"
#include "protocols/ps2_guitar_on_ps3.hpp"
#include "protocols/ps4.hpp"
#include "hid_reports.h"
#include "config/config.hpp"
#include "enums.pb.h"
#include "emulation/usb/usb_devices.h"
#include "emulation/tablet.hpp"
#include "devices/usb/host/gh_slider_helpers.h"

static const char str_powergig_guitar[] = "Seven45 Guitar Controller";
static const char str_powergig_drums[] = "Seven45 Drum Controller";
bool PS3GamepadDevice::uses_ps3_gamepad_report() const
{
    return reported_subtype() == Gamepad || subtype == Taiko;
}

// Writes the motion a mapping set into the four 10 bit Sixaxis values at offset, in report order
// (three accelerometer values then the gyro). Unset values are left alone, as some instruments keep
// other things there, such as a guitar's tilt or a PowerGig instrument's mode.
static void write_ps3_motion(uint8_t *report, size_t offset, const MotionState &motion, bool dualshock3)
{
    PS3ImuSample sample = dualshock3 ? ds3_imu_encode(motion) : ps3_third_party_imu_encode(motion);
    // which axis each accelerometer value comes from, see protocols/motion.hpp
    static const MotionAxis ds3_order[3] = {MotionAccelX, MotionAccelZ, MotionAccelY};
    static const MotionAxis third_party_order[3] = {MotionAccelX, MotionAccelY, MotionAccelZ};
    const MotionAxis *order = dualshock3 ? ds3_order : third_party_order;
    uint16_t values[4] = {sample.accel[0], sample.accel[1], sample.accel[2], sample.gyro};
    bool set[4] = {motion.has(order[0]), motion.has(order[1]), motion.has(order[2]), motion.has(MotionGyroY)};
    for (int i = 0; i < 4; i++)
    {
        if (!set[i])
        {
            continue;
        }
        // a DualShock 3 is big endian
        uint16_t value = dualshock3 ? __builtin_bswap16(values[i]) : values[i];
        memcpy(report + offset + i * sizeof(uint16_t), &value, sizeof(value));
    }
}

uint8_t ef_byte = 0;
uint8_t master_bd_addr[6];
bool master_bd_addr_set = false;
const uint8_t ps3_feature_01[] = {
    0x00, 0x01, 0x04, 0x00, 0x07, 0x0c, 0x01, 0x02,
    0x18, 0x18, 0x18, 0x18, 0x09, 0x0a, 0x10, 0x11,
    0x12, 0x13, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00,
    0x02, 0x02, 0x02, 0x02, 0x00, 0x00, 0x00, 0x04,
    0x04, 0x04, 0x04, 0x00, 0x00, 0x04, 0x00, 0x01,
    0x02, 0x07, 0x00, 0x17, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
const uint8_t ps3_feature_f2[] = {
    0xf2, 0xff, 0xff, 0x00,
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, // device bdaddr
    0x00, 0x03, 0x50, 0x81, 0xd8, 0x01,
    0x8a, 0x13, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00,
    0x02, 0x02, 0x02, 0x02, 0x00, 0x00, 0x00, 0x04,
    0x04, 0x04, 0x04, 0x00, 0x00, 0x04, 0x00, 0x01,
    0x02, 0x07, 0x00, 0x17, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
const uint8_t ps3_feature_f5[] = {
    0x01, 0x00,
    0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // dummy PS3 bdaddr
    0xff, 0xf7, 0x00, 0x03, 0x50, 0x81, 0xd8, 0x01,
    0x8a, 0x13, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00,
    0x02, 0x02, 0x02, 0x02, 0x00, 0x00, 0x00, 0x04,
    0x04, 0x04, 0x04, 0x00, 0x00, 0x04, 0x00, 0x01,
    0x02, 0x07, 0x00, 0x17, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
const uint8_t ps3_feature_f7[] = {
    0x01, 0x04, 0xc4, 0x02, 0xd6, 0x01, 0xee, 0xff,
    0x14, 0x13, 0x01, 0x02, 0xc4, 0x01, 0xd6, 0x00,
    0x00, 0x02, 0x02, 0x02, 0x00, 0x03, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x02, 0x62, 0x01, 0x02, 0x01,
    0x5e, 0x00, 0x32, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

const uint8_t ps3_feature_f8[] = {
    0x00, 0x01, 0x00, 0x00, 0x07, 0x03, 0x01, 0xb0,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x02, 0x6b, 0x02, 0x68, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

// Gyro and accel calibration are in here somewhere!
const uint8_t ps3_feature_ef[] = {
    0x00, 0xef, 0x04, 0x00, 0x05, 0x03, 0x01, 0xb0,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x03,
    0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

// PowerGig guitars send a specific response when woken up, followed by the feature report
const uint8_t powergig_response[2][8] = {{0xe9, 0x6d, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00},
                                         {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};

// Pro instruments send specific reports when woken up, followed by the feature report
const uint8_t disabled_response[4][8] = {{0xe9, 0x00, 0x00, 0x00, 0x00, 0x02, 0x0d, 0x01},
                                         {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
                                         {0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x82},
                                         {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};

const uint8_t enabled_response[4][8] = {{0xe9, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00},
                                        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
                                        {0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x8a},
                                        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};

static PS3FeatureReport ps3_feature_report(SubType subtype)
{
    PS3FeatureReport report = {};
    report.magic = PS3_FEATURE_MAGIC;
    report.protocol_version = 1;
    report.led = true;
    switch (subtype)
    {
    case GuitarHeroGuitar:
    case RockBandGuitar:
    case LiveGuitar:
    case DjHeroTurntable:
        report.motion_sensors = true;
        break;
    case RockBandDrums:
    case PowerGigGuitar:
    case PowerGigDrum:
        report.analog_pressure = true;
        break;
    case ProGuitarMustang:
    case ProGuitarSquier:
    case ProKeys:
        report.protocol_version = 2;
        report.motion_sensors = true;
        break;
    default:
        report.motion_sensors = true;
        report.analog_pressure = true;
        break;
    }
    return report;
}

uint8_t handle_player_leds_ds3(uint8_t player_mask)
{
    if (player_mask == 2)
    {
        return 1;
    }
    if (player_mask == 4)
    {
        return 2;
    }
    if (player_mask == 8)
    {
        return 3;
    }
    if (player_mask == 16)
    {
        return 4;
    }
    if (player_mask == 18)
    {
        return 5;
    }
    if (player_mask == 20)
    {
        return 6;
    }
    if (player_mask == 24)
    {
        return 7;
    }
    return 0;
}
uint8_t handle_player_leds_ps3(uint8_t player_mask)
{
    if (player_mask == 1)
    {
        return 1;
    }
    if (player_mask == 2)
    {
        return 2;
    }
    if (player_mask == 4)
    {
        return 3;
    }
    if (player_mask == 8)
    {
        return 4;
    }
    if (player_mask == 9)
    {
        return 5;
    }
    if (player_mask == 10)
    {
        return 6;
    }
    if (player_mask == 12)
    {
        return 7;
    }
    return 0;
}

uint8_t const desc_hid_report_ps3_thirdparty[] =
    {
        TUD_HID_REPORT_DESC_PS3_THIRDPARTY_GAMEPAD()};
uint8_t const desc_hid_report_ps3_gamepad[] =
    {
        TUD_HID_REPORT_DESC_PS3_FIRSTPARTY_GAMEPAD(HID_REPORT_ID(ReportIdGamepad))};
// A G27's, from GIMX's EMUG27 firmware: a hat, 22 buttons, 14 bit steering, three pedals, the shifter's
// stick and status, and the force feedback output and feature reports
uint8_t const desc_hid_report_g27[] = {
    0x05, 0x01, 0x09, 0x04, 0xA1, 0x01, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3B, 0x01, 0x65,
    0x14, 0x09, 0x39, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x65, 0x00, 0x25, 0x01, 0x45, 0x01, 0x05,
    0x09, 0x19, 0x01, 0x29, 0x16, 0x75, 0x01, 0x95, 0x16, 0x81, 0x02, 0x26, 0xFF, 0x3F, 0x46, 0xFF,
    0x3F, 0x75, 0x0E, 0x95, 0x01, 0x05, 0x01, 0x09, 0x30, 0x81, 0x02, 0x26, 0xFF, 0x00, 0x46, 0xFF,
    0x00, 0x75, 0x08, 0x95, 0x03, 0x09, 0x32, 0x09, 0x35, 0x09, 0x31, 0x81, 0x02, 0x06, 0x00, 0xFF,
    0x09, 0x01, 0x95, 0x02, 0x81, 0x02, 0x95, 0x01, 0x75, 0x01, 0x25, 0x01, 0x45, 0x01, 0x05, 0x09,
    0x09, 0x17, 0x81, 0x02, 0x06, 0x00, 0xFF, 0x09, 0x01, 0x95, 0x07, 0x81, 0x02, 0x26, 0xFF, 0x00,
    0x46, 0xFF, 0x00, 0x06, 0x00, 0xFF, 0x09, 0x02, 0x95, 0x07, 0x75, 0x08, 0x91, 0x02, 0x95, 0x90,
    0x09, 0x03, 0xB1, 0x02, 0xC0};
PS3GamepadDevice::PS3GamepadDevice(bool wiirb, bool ps2_guitar) : m_wiirb(wiirb), m_ps2_guitar(ps2_guitar)
{
}
void PS3GamepadDevice::initialize()
{
    m_epin = next_epin();
    m_epout = next_epout();
    m_strid = next_strid();
    ProfileManager::instance().map_usb_instance_epin(m_epin, interface_id);
    ProfileManager::instance().map_usb_instance_epout(m_epout, interface_id);
    if (subtype == Wheel)
    {
        PS3G27_Data_t *report = (PS3G27_Data_t *)m_initial_report;
        memset(report, 0, sizeof(PS3G27_Data_t));
        report->steering = 0x2000;
        report->accelerator = UINT8_MAX;
        report->brake = UINT8_MAX;
        report->clutch = UINT8_MAX;
        report->shifterX = G27_SHIFTER_CENTER;
        report->shifterY = G27_SHIFTER_CENTER;
        report->shifterStatus = G27_SHIFTER_DEFAULT_STATUS;
        return;
    }
    if (uses_ps3_gamepad_report())
    {
        PS3Gamepad_Data_t *report = (PS3Gamepad_Data_t *)m_initial_report;
        memset(report, 0, sizeof(PS3Gamepad_Data_t));
        report->report_id = 1;
        report->leftStickX = PS3_STICK_CENTER;
        report->leftStickY = PS3_STICK_CENTER;
        report->rightStickX = PS3_STICK_CENTER;
        report->rightStickY = PS3_STICK_CENTER;
        if (subtype == Taiko)
        {
            report->charge = 0x02;
            report->battery_status = 0xEF;
            report->connection = 0x12;
            report->unk4[0] = 0x12;
            report->unk4[1] = 0xF8;
            report->unk4[2] = 0x77;
            report->unk4[4] = 0x40;
            report->accelX = 0x01FF;
            report->accelY = 0x01FF;
            report->accelZ = 0x01FF;
            report->gyro = 0x0200;
        }
        else
        {
            // a wired DS3: plugged in, charged, and 0x10 = wired with rumble (0x12, which the Taiko
            // drum sends, is wired without). The PS3 only vibrates a pad that says it has rumble
            report->charge = 0x02;
            report->battery_status = 0xEF;
            report->connection = 0x10;
            report->accelX = __builtin_bswap16(PS3_ACCEL_CENTER);
            report->accelY = __builtin_bswap16(PS3_ACCEL_CENTER);
            report->accelZ = __builtin_bswap16(PS3_ACCEL_CENTER);
            report->gyro = __builtin_bswap16(PS3_ACCEL_CENTER);
        }
        return;
    }
    PS3Dpad_Data_t *gamepad = (PS3Dpad_Data_t *)m_initial_report;
    memset(gamepad, 0, sizeof(PS3Dpad_Data_t));

    asm volatile("" ::
                     : "memory");
    gamepad->accelX = PS3_ACCEL_CENTER;
    gamepad->accelY = PS3_ACCEL_CENTER;
    gamepad->accelZ = PS3_ACCEL_CENTER;
    gamepad->gyro = PS3_ACCEL_CENTER;
    gamepad->leftStickX = PS3_STICK_CENTER;
    gamepad->leftStickY = PS3_STICK_CENTER;
    gamepad->rightStickX = PS3_STICK_CENTER;
    gamepad->rightStickY = PS3_STICK_CENTER;

    switch (subtype)
    {
    case ProKeys:
    case ProGuitarMustang:
    case ProGuitarSquier: {
        // the pro instruments use the right stick bytes for keys / frets
        gamepad->rightStickX = 0;
        gamepad->rightStickY = 0;
        break;
    }

    case RockBandDrums: {
        PS3RockBandDrums_Data_t *report = (PS3RockBandDrums_Data_t *)m_initial_report;
        report->redVelocity = 0;
        report->blueVelocity = 0;
        report->greenVelocity = 0;
        report->yellowVelocity = 0;
        break;
    }
    case RockBandGuitar: {
        PS3RockBandGuitar_Data_t *report = (PS3RockBandGuitar_Data_t *)m_initial_report;
        report->whammy = 0;
        // Real guitars report 0x7F (a null value) when the pickup switch is at rest, rather than the stick centre
        report->pickup = 0x7F;
        break;
    }
    case LiveGuitar: {
        // Tilt is in the accelerometer field, but GHL guitars only use 0-0xFF, so it rests at 0x80 rather than
        // the accelerometer centre
        PS3GHLGuitar_Data_t *report = (PS3GHLGuitar_Data_t *)m_initial_report;
        report->tilt = 0x80;
        break;
    }
    case PowerGigDrum:
    case PowerGigGuitar: {
        // powergig has the bytes swapped, much like the ds3
        gamepad->gyro = __builtin_bswap16(PS3_ACCEL_CENTER);
        gamepad->accelX = __builtin_bswap16(PS3_ACCEL_CENTER);
        gamepad->accelY = __builtin_bswap16(PS3_ACCEL_CENTER);
        gamepad->accelZ = __builtin_bswap16(PS3_ACCEL_CENTER);
        if (subtype == PowerGigGuitar)
        {
            gamepad->accelX = __builtin_bswap16(POWERGIG_GUITAR_RB_COMPAT_MODE);
        }
        else
        {
            gamepad->accelX = __builtin_bswap16(POWERGIG_DRUM_RB_COMPAT_MODE);
        }
    }
    default:
        break;
    }
}
#define PS3_TURNTABLE_REPORT_INTERVAL_US 10000
void PS3GamepadDevice::process(bool full_poll, bool send_events)
{
    if (!ready())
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
    // The PS3 DJ Hero game doesn't like turntable reports any faster than this, so Santroller 1
    // throttled them too. Inputs keep being read in between.
    if (subtype == DjHeroTurntable && time_us_32() - m_last_report_us < PS3_TURNTABLE_REPORT_INTERVAL_US)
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
        return;
    }
    if (skip_report_this_frame())
        return;
    memcpy(epin_buf, &m_initial_report, sizeof(m_initial_report));
    update_stagekit();
    MotionState motion;
    // Gamepad mappings can be on a guitar too, and write the longer gamepad report
    union
    {
        PS2Gamepad_Data_t gamepad;
        PS2GuitarHeroGuitar_Data_t guitar;
    } ps2 = {};
    PS3GuitarHeroGuitar_Data_t ps3_guitar = {};
    ps2.guitar.whammy = 0x7f;
    // Profiles are attached after construction, so this can't be cached in the constructor
    bool has_slider = false;
    for (const auto &profile : profiles)
    {
        has_slider |= profile->supports_slider;
        profile->reset_drum_state();
        profile->tablet_state().clear_all();
        for (const auto &mapping : profile->mappings)
        {
            mapping->update(full_poll, send_events);
            if (m_ps2_guitar)
            {
                mapping->update_ps2(reinterpret_cast<uint8_t *>(&ps2));
                // for what a PS2 guitar doesn't have
                mapping->update_ps3(reinterpret_cast<uint8_t *>(&ps3_guitar));
            }
            else
            {
                mapping->update_ps3(epin_buf);
            }
            mapping->update_motion(motion);
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }
    }
    if (m_ps2_guitar)
    {
        // The touch pedal is R1
        ps2.guitar.rightShoulder |= ps3_guitar.rightShoulder;
        auto *report = reinterpret_cast<PS3Gamepad_Data_t *>(epin_buf);
        ps2_guitar_to_ds3(ps2.guitar, *report);
        report->guide = ps3_guitar.guide;
    }
    if (subtype == Wheel)
    {
        // convert bitmask dpad to actual hid dpad
        epin_buf[0] = (epin_buf[0] & 0xF0) | GamepadButtonMapping::dpad_bindings[epin_buf[0] & 0x0F];
        send_report_if_changed(sizeof(PS3G27_Data_t), epin_buf);
        return;
    }
    if (is_drawing_tablet(subtype))
    {
        // any gamepad mappings only get to set the buttons, the rest of the report is the tablet's own
        auto *report = reinterpret_cast<PS3UDraw_Data_t *>(epin_buf);
        report->hat = GamepadButtonMapping::dpad_bindings[report->hat & 0x0F];
        m_tablet_jitter = !m_tablet_jitter;
        tablet_pen_to_ps3(tablet_output_pen(profiles), m_tablet_jitter, *report);
        tablet_motion_to_ps3(motion, *report);
        send_report_if_changed(sizeof(PS3UDraw_Data_t), epin_buf);
        return;
    }
    if (subtype != PowerGigGuitar && subtype != PowerGigDrum)
    {
        if (uses_ps3_gamepad_report())
        {
            write_ps3_motion(epin_buf, offsetof(PS3Gamepad_Data_t, accelX), motion, true);
        }
        else
        {
            write_ps3_motion(epin_buf, offsetof(PS3Dpad_Data_t, accelX), motion, false);
        }
    }

    if (uses_ps3_gamepad_report())
    {
        // a DualShock 3 only says charging or charged on USB
        ((PS3Gamepad_Data_t *)epin_buf)->battery_status = BatteryManager::instance().ps3_status();
        send_report_if_changed(sizeof(PS3Gamepad_Data_t), epin_buf);
    }
    else
    {
        // convert bitmask dpad to actual hid dpad
        PS3Dpad_Data_t *report = (PS3Dpad_Data_t *)epin_buf;
        if (subtype == PowerGigGuitar || subtype == PowerGigDrum)
        {
            PS3PowerGigGuitar_Data_t *reportPg = (PS3PowerGigGuitar_Data_t *)epin_buf;
            reportPg->pressure_dpadUp = reportPg->dpadUp ? 0xFF : 0x00;
            reportPg->pressure_dpadDown = reportPg->dpadDown ? 0xFF : 0x00;
            reportPg->pressure_dpadLeft = reportPg->dpadLeft ? 0xFF : 0x00;
            reportPg->pressure_dpadRight = reportPg->dpadRight ? 0xFF : 0x00;
        }
        if (subtype == GuitarHeroGuitar)
        {
            // Real guitars report fret pressure as 0 or 0xFF, with three frets sharing a dpad direction's byte.
            // Holding both buttons on a shared byte reads as 0.
            PS3GuitarHeroGuitar_Data_t *reportGh = (PS3GuitarHeroGuitar_Data_t *)epin_buf;
            reportGh->pressure_dpadRight_yellow = (reportGh->y ^ reportGh->dpadRight) ? 0xFF : 0x00;
            reportGh->pressure_dpadLeft = reportGh->dpadLeft ? 0xFF : 0x00;
            reportGh->pressure_dpadUp_green = (reportGh->a ^ reportGh->dpadUp) ? 0xFF : 0x00;
            reportGh->pressure_dpadDown_orange = (reportGh->leftShoulder ^ reportGh->dpadDown) ? 0xFF : 0x00;
            reportGh->pressure_blue = reportGh->x ? 0xFF : 0x00;
            reportGh->pressure_red = reportGh->b ? 0xFF : 0x00;
        }
        report->dpad = GamepadButtonMapping::dpad_bindings[report->dpad];
        if (subtype == GuitarHeroGuitar && has_slider)
        {
            // convert bitmask slider to actual hid slider
            PS3GuitarHeroGuitar_Data_t *reportGh = (PS3GuitarHeroGuitar_Data_t *)epin_buf;
            reportGh->slider = encode_gh5_slider(reportGh->slider);
        }
        send_report_if_changed(sizeof(PS3Dpad_Data_t), epin_buf);
    }
}

size_t PS3GamepadDevice::compatible_section_descriptor(uint8_t *dest, size_t remaining)
{
    if (subtype != GuitarHeroGuitar && subtype != Wheel && !uses_ps3_gamepad_report())
    {
        OS_COMPATIBLE_SECTION section = {
            FirstInterfaceNumber : interface_id,
            Reserved : 0x01,
            CompatibleID : "WINUSB",
            SubCompatibleID : {0},
            Reserved2 : {0}
        };
        assert(sizeof(section) <= remaining);
        memcpy(dest, &section, sizeof(section));
        return sizeof(section);
    }
    return 0;
}

size_t PS3GamepadDevice::config_descriptor(uint8_t *dest, size_t remaining)
{
    // IN endpoint first, as on the real controllers: games that claim a device with their own driver rather than the
    // PS3's (GHL does) may only configure it that way. The wheel and DS3 layouts have no interface string.
    const bool gamepad_report = subtype == Wheel || uses_ps3_gamepad_report();
    uint8_t desc[] = {TUD_HID_INOUT_DESCRIPTOR_IN_FIRST(interface_id, (uint8_t)(gamepad_report ? 0 : m_strid), HID_ITF_PROTOCOL_NONE,
                                                        report_desc_len(), m_epout, m_epin, CFG_TUD_HID_EP_BUFSIZE, 1)};
    assert(sizeof(desc) <= remaining);
    memcpy(dest, desc, sizeof(desc));
    return sizeof(desc);
}

size_t PS3GamepadDevice::device_name(uint8_t idx, char *desc)
{
    // TODO: test the game and see if this is enough.
    if (subtype == PowerGigGuitar)
    {
        memcpy(desc, str_powergig_guitar, sizeof(str_powergig_guitar));
        return sizeof(str_powergig_guitar);
    }
    if (subtype == PowerGigDrum)
    {
        memcpy(desc, str_powergig_drums, sizeof(str_powergig_drums));
        return sizeof(str_powergig_drums);
    }
    return 0;
}

void PS3GamepadDevice::device_descriptor(tusb_desc_device_t *desc)
{
    if (m_wiirb)
    {
        switch (subtype)
        {
        case RockBandGuitar:
            desc->idVendor = HARMONIX_VID;
            desc->idProduct = WII_RB_GUITAR_2_PID;
            return;
        case RockBandDrums:
            desc->idVendor = HARMONIX_VID;
            desc->idProduct = WII_RB_DRUM_2_PID;
            return;
        case ProKeys:
            desc->idVendor = HARMONIX_VID;
            desc->idProduct = WII_KEYBOARD_PID;
            return;
        case ProGuitarMustang:
            desc->idVendor = HARMONIX_VID;
            desc->idProduct = WII_MUSTANG_PID;
            return;
        case ProGuitarSquier:
            desc->idVendor = HARMONIX_VID;
            desc->idProduct = WII_SQUIER_PID;
            return;
        default:
            break;
        }
    }

    switch (reported_subtype())
    {
    case Dancepad:
    case StageKit:
    case KeyboardMouse:
    case DisneyInfinity:
    case Skylanders:
    case LegoDimensions:
    case FightStick:
    case FlightStick:
    case GuitarFreaks:
    case DrumMania:
    case PopNMusic:
    case BeatMania:
    case DJMax:
    case ProjectDiva:
    case RockRevolutionGuitar:
        return;
    case Wheel:
        // PS3 racing games only take the wheels they know
        desc->idVendor = LOGITECH_VID;
        desc->idProduct = LOGITECH_G27_PID;
        return;
    case DrawingTablet:
    case DrawsomeTablet:
        desc->idVendor = UDRAW_PS3_VID;
        desc->idProduct = UDRAW_PS3_PID;
        desc->bcdDevice = UDRAW_PS3_VERSION;
        return;
    case Gamepad:
    case Taiko:
        desc->idVendor = SONY_VID;
        desc->idProduct = SONY_DS3_PID;
        return;
    case GuitarHeroGuitar:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3_GH_GUITAR_PID;
        return;
    case PowerGigGuitar:
    case RockBandGuitar:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3_RB_GUITAR_PID;
        return;
    case GuitarHeroDrums:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3_GH_DRUM_PID;
        return;
    case PowerGigDrum:
    case RockBandDrums:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3_RB_DRUM_PID;
        desc->bcdDevice = 0x0200;
        return;
    case LiveGuitar:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3WIIU_GHLIVE_DONGLE_PID;
        return;
    case DjHeroTurntable:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3_DJ_TURNTABLE_PID;
        return;
    case ProGuitarMustang:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3_MUSTANG_PID;
        return;
    case ProGuitarSquier:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3_SQUIER_PID;
        return;
    case ProKeys:
        desc->idVendor = REDOCTANE_VID;
        desc->idProduct = PS3_KEYBOARD_PID;
        return;
    default:
        return;
    }
}
const uint8_t *PS3GamepadDevice::report_descriptor()
{
    if (subtype == Wheel)
    {
        return desc_hid_report_g27;
    }
    if (uses_ps3_gamepad_report())
    {
        return desc_hid_report_ps3_gamepad;
    }
    else
    {
        return desc_hid_report_ps3_thirdparty;
    }
}

uint16_t PS3GamepadDevice::report_desc_len()
{
    if (subtype == Wheel)
    {
        return sizeof(desc_hid_report_g27);
    }
    if (uses_ps3_gamepad_report())
    {
        return sizeof(desc_hid_report_ps3_gamepad);
    }
    else
    {
        return sizeof(desc_hid_report_ps3_thirdparty);
    }
}

uint16_t PS3GamepadDevice::get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    printf("get report: %02x %02x %04x\r\n", report_id, report_type, reqlen);
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)reqlen;
    if (report_type != HID_REPORT_TYPE_FEATURE)
    {
        return 0;
    }
    switch (report_id)
    {
    case ReportId::ReportIdPs3F2: {
        memcpy(buffer, ps3_feature_f2, sizeof(ps3_feature_f2));
        // The PS3 pairs a DS3 by this bdaddr, so pads sharing one count as the same controller.
        // Give each board, hub port and interface its own, stable across reboots
        pico_unique_board_id_t id;
        pico_get_unique_board_id(&id);
        uint32_t hash = 2166136261u; // FNV-1a
        for (const auto byte : id.id)
        {
            hash = (hash ^ byte) * 16777619u;
        }
        hash = (hash ^ usb_port::current()) * 16777619u;
        hash = (hash ^ interface_id) * 16777619u;
        uint32_t hash2 = (hash ^ 0x5a) * 16777619u;
        uint8_t *addr = buffer + 4;
        addr[0] = (uint8_t)(hash2 >> 8) & 0xFE; // unicast
        addr[1] = (uint8_t)hash2;
        memcpy(addr + 2, &hash, sizeof(hash));
        return sizeof(ps3_feature_f2);
    }

    case ReportId::ReportIdPs3F8:
        memcpy(buffer, ps3_feature_f8, sizeof(ps3_feature_f8));
        buffer[7] = ef_byte;
        return sizeof(ps3_feature_f8);

    case ReportId::ReportIdPs3F7:
        memcpy(buffer, ps3_feature_f7, sizeof(ps3_feature_f7));
        return sizeof(ps3_feature_f7);
    case ReportId::ReportIdPs3F5:
        // The pairing address: a dummy until the PS3 writes its own, then echo that back like a DS3 does
        memcpy(buffer, ps3_feature_f5, sizeof(ps3_feature_f5));
        if (master_bd_addr_set)
        {
            memcpy(buffer + 2, master_bd_addr, sizeof(master_bd_addr));
        }
        return sizeof(ps3_feature_f5);
    case ReportId::ReportIdPs3EF:
        memcpy(buffer, ps3_feature_ef, sizeof(ps3_feature_ef));
        buffer[7] = ef_byte;
        return sizeof(ps3_feature_ef);
    case ReportId::ReportIdPs301:
        // PS3 requests this for a gamepad
        memcpy(buffer, ps3_feature_01, sizeof(ps3_feature_01));
        return sizeof(ps3_feature_01);
    case ReportId::ReportIdPs3Feature: {
        PS3FeatureReport report = ps3_feature_report(reported_subtype());
        memcpy(buffer, &report, sizeof(report));
        switch (subtype)
        {
        case ProGuitarMustang:
        case ProGuitarSquier:
        case ProKeys:
            // RB Pro instruments follow a slightly different request flow
            if (m_pro_id < 4)
            {
                memcpy(buffer, m_enabled ? enabled_response[m_pro_id] : disabled_response[m_pro_id], sizeof(report));
                m_pro_id++;
            }
            break;
            // as does power gig
        case PowerGigGuitar:
        case PowerGigDrum:
            if (m_pg_id < 2)
            {
                memcpy(buffer, powergig_response[m_pg_id], sizeof(report));
                m_pg_id++;
            }
            break;
        default:
            break;
        }
        return sizeof(report);
    }
    }
    return 0;
}
void PS3GamepadDevice::set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    switch (report_type)
    {
    case HID_REPORT_TYPE_FEATURE:
        switch (report_id)
        {
        case ReportId::ReportIdPs3Feature:
            switch (subtype)
            {
            case ProGuitarMustang:
            case ProGuitarSquier:
            case ProKeys:
                if (buffer[0] == 0xe9 && buffer[2] == 0x89)
                {
                    m_enabled = true;
                    m_pro_id = 0;
                }
                if (buffer[0] == 0xe9 && buffer[2] == 0x81)
                {
                    m_enabled = false;
                    m_pro_id = 0;
                }
                break;
            case PowerGigGuitar:
            case PowerGigDrum:
                if (buffer[0] == 0xe9 && buffer[2] == 0x4d)
                {
                    m_enabled = true;
                    m_pg_id = 0;
                    PS3Dpad_Data_t *gamepad = (PS3Dpad_Data_t *)m_initial_report;
                    if (subtype == PowerGigGuitar)
                    {
                        gamepad->accelX = __builtin_bswap16(POWERGIG_GUITAR_PG_MODE);
                    }
                    else
                    {
                        gamepad->accelX = __builtin_bswap16(POWERGIG_DRUM_PG_MODE);
                    }
                }
            default:
                break;
            }
            return;
        case ReportId::ReportIdPs3EF:
            ef_byte = buffer[6];
            return;
        case ReportId::ReportIdPs3F5:
            // The PS3 pairs a DS3 to itself by writing its bdaddr here, then reads it back
            if (bufsize >= 2 + sizeof(master_bd_addr))
            {
                memcpy(master_bd_addr, buffer + 2, sizeof(master_bd_addr));
                master_bd_addr_set = true;
            }
            printf("f5 set %u\r\n", bufsize);
            return;
        }
        break;
    case HID_REPORT_TYPE_OUTPUT: {
        // rumble / led packets will be here

        if (uses_ps3_gamepad_report())
        {
            if (bufsize >= 4 && buffer[0] == PS3_RUMBLE_ID && buffer[1] == SANTROLLER_LED_ID)
            {
                process_stagekit_command(buffer[3], buffer[2]);
                break;
            }
            // A DS3 output report: <id 1> pad, right duration, right on, left duration, left force,
            // 4 x pad, led mask. The PS3 sends it as a set report without the id and over the
            // interrupt endpoint with it; Linux sends it with the id both ways. The pad byte is not
            // fixed (the PS3 sends 0, hid-sony 1), so it can't be used to tell reports apart.
            if (buffer[0] == PS3_RUMBLE_ID)
            {
                buffer++;
                bufsize--;
            }
            if (bufsize >= 5)
            {
                set_rumble(buffer[0x04], buffer[0x02] ? 0xff : 0);
            }
            if (bufsize >= 10)
            {
                set_player_led(handle_player_leds_ds3(buffer[9]));
            }
            break;
        }
        uint8_t id = buffer[0];
        if (id == PS3_LED_ID)
        {
            uint8_t led = handle_player_leds_ds3(buffer[9]);
            uint8_t r_left = buffer[0x04];
            uint8_t r_right = buffer[0x02] ? 0xff : 0;
            set_player_led(led);
            set_rumble(r_left, r_right);
        }
        else if (id == PS3_RUMBLE_ID)
        {
            if (buffer[1] == SANTROLLER_LED_ID)
            {
                process_stagekit_command(buffer[3], buffer[2]);
            }
            // instruments receive player leds over this report id with one format
            else if (bufsize >= 8)
            {
                uint8_t player = buffer[3];
                uint8_t led = handle_player_leds_ps3(player);
                set_player_led(led);
            }
            else
            {
                // and DS3s receive rumble, and the packet length is shorter
                uint8_t r_left = buffer[0x05];
                uint8_t r_right = buffer[0x03] ? 0xff : 0;
                set_rumble(r_left, r_right);
            }
        }
        else if (id == DJ_LED_ID)
        {
            uint8_t euphoria_on = buffer[2] ? 0xFF : 0;
            set_euphoria_led(euphoria_on);
        }
        break;
    }
    default:
        break;
    }
}