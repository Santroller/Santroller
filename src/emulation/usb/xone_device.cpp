#include "tusb_option.h"
#include <algorithm>
#include <memory>
#include <iterator>
#include "managers/config_manager.hpp"
#include "managers/profile_manager.hpp"

//--------------------------------------------------------------------+
// INCLUDE
//--------------------------------------------------------------------+
#include "class/hid/hid.h"
#include "common/tusb_common.h"
#include "device/usbd_pvt.h"
#include "emulation/usb/xone_device.h"
#include "usb/auth_broker.h"
#include "devices/usb.hpp"
#include "config/config.hpp"
#include "managers/config_manager.hpp"
#include "utils.h"
#include "emulation/usb/usb_devices.h"
#include "xgip_protocol.h"
#include "protocols/toy_portal.hpp"
#include "usb/pio_hub/usb_port.hpp"
#include "device/usbd_pvt.h"

static uint8_t xb1_guide_on[] = {0x01, 0x5b};
static uint8_t xb1_guide_off[] = {0x00, 0x5b};
static uint8_t xb1_keep_alive[] = {0x80, 0x00, 0x00, 0x00};

// Check if Auth is completed (start is 0x01, 0x01, and invalid is 0x01, 0x07)
const uint8_t authReady[] = {0x01, 0x00};

// Debug only: a history of what the console sent, to inspect over SWD without stopping USB. History survives
// USB resets; auth payloads are omitted. Build with -DXONE_DEBUG_TRACE=1, it costs 2.5KB of RAM
#ifndef XONE_DEBUG_TRACE
#define XONE_DEBUG_TRACE 0
#endif

#if XONE_DEBUG_TRACE
#define XONE_TRACE(statement) statement
static struct
{
    struct Packet
    {
        uint32_t time_ms;
        uint32_t wire_length;
        uint8_t captured_length;
        uint8_t data[CFG_TUD_XONE_RX_BUFSIZE];
    };
    Packet rx_history[32] = {};
    uint32_t rx_count = 0;
    uint32_t rx_errors = 0;
    uint32_t parse_errors = 0;
    uint32_t ghl_output_count = 0;
    Packet last_ghl_output = {};
    uint32_t ghl_input_sent = 0;
} xone_debug;
#else
#define XONE_TRACE(statement)
#endif

static bool is_drum_subtype(SubType subtype)
{
    return subtype == GuitarHeroDrums || subtype == RockBandDrums || subtype == PowerGigDrum;
}
static bool is_guitar_subtype(SubType subtype)
{
    // pro guitars don't exist on Xbox One, so they are reported as a standard Rock Band guitar
    return subtype == GuitarHeroGuitar || subtype == RockBandGuitar || subtype == PowerGigGuitar ||
           subtype == ProGuitarMustang || subtype == ProGuitarSquier || subtype == RockRevolutionGuitar;
}

// These profiles can use the adapter's gamepad navigation or GH7 interface, even if RB4 cannot use them.
static bool legacy_adapter_supported(SubType subtype)
{
    return !is_toy_portal(subtype);
}

static GipLegacyWirelessDeviceType get_legacy_wireless_device_type(SubType subtype)
{
    assert(is_guitar_subtype(subtype) || is_drum_subtype(subtype));
    if (is_drum_subtype(subtype))
    {
        return GipLegacyWirelessDeviceType::Drums;
    }
    return GipLegacyWirelessDeviceType::Guitar;
}

const uint8_t announce_legacy_adapter[] = {
    0x7e, 0xed, 0x81, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x38, 0x07, 0x64, 0x41,
    0x01, 0x00, 0x00, 0x00, 0x6f, 0x00, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
// Without Windows.Xbox.Input.Gamepad, as the adapter has. 7A34CE77-7DE2-45C6-8CA4-0042C08BD94A opts out of
// Windows authenticating it, which nothing could answer without an Xbox One controller to pass it through
const uint8_t xb1_descriptor_legacy_adapter[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x70, 0x01,
    0xEC, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00, 0x23, 0x00, 0x29, 0x00, 0x8B, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x02, 0x03,
    0x04, 0x06, 0x07, 0x05, 0x01, 0x04, 0x05, 0x06, 0x0A, 0x03, 0x1B, 0x00, 0x4D, 0x61, 0x64, 0x43,
    0x61, 0x74, 0x7A, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x4D, 0x6F, 0x64, 0x75, 0x6C, 0x65, 0x2E,
    0x42, 0x72, 0x61, 0x6E, 0x67, 0x75, 0x73, 0x19, 0x00, 0x41, 0x63, 0x74, 0x69, 0x76, 0x69, 0x73,
    0x69, 0x6F, 0x6E, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x47,
    0x48, 0x37, 0x27, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78,
    0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x4E, 0x61, 0x76, 0x69, 0x67, 0x61, 0x74, 0x69, 0x6F,
    0x6E, 0x43, 0x6F, 0x6E, 0x74, 0x72, 0x6F, 0x6C, 0x6C, 0x65, 0x72, 0x06, 0x0F, 0x9D, 0x25, 0xAF,
    0xB0, 0x76, 0xDB, 0x4C, 0xBF, 0xD1, 0xCE, 0xA8, 0xC0, 0xA8, 0xF5, 0xEE, 0xD9, 0xFD, 0x12, 0xFD,
    0x73, 0x8E, 0xC7, 0x47, 0xA2, 0x31, 0x96, 0x26, 0x8C, 0x38, 0x00, 0x9A, 0xE7, 0x1F, 0xF3, 0xB8,
    0x86, 0x73, 0xE9, 0x40, 0xA9, 0xF8, 0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0x56, 0xFF, 0x76, 0x97,
    0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x77, 0xCE, 0x34, 0x7A,
    0xE2, 0x7D, 0xC6, 0x45, 0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0xFE, 0xD2, 0xDD, 0xEC,
    0x87, 0xD3, 0x94, 0x42, 0xBD, 0x96, 0x1A, 0x71, 0x2E, 0x3D, 0xC7, 0x7D, 0x05, 0x17, 0x00, 0x20,
    0x36, 0x00, 0x01, 0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x21, 0x20, 0x00, 0x01, 0x00, 0x1C, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x22, 0x02, 0x01,
    0x01, 0x00, 0x1C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x17, 0x00, 0x23, 0x05, 0x00, 0x01, 0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x24, 0x04, 0x00, 0x01, 0x00,
    0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
// With Windows.Xbox.Input.Gamepad as well, so the sticks and triggers work outside of Rock Band 4. The report
// swaps between the gamepad and legacy adapter layouts, see legacy_game_active
const uint8_t xb1_descriptor_legacy_adapter_gamepad[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9C, 0x01,
    0x18, 0x01, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00, 0x23, 0x00, 0x29, 0x00, 0xA7, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x02, 0x03,
    0x04, 0x06, 0x07, 0x05, 0x01, 0x04, 0x05, 0x06, 0x0A, 0x04, 0x1B, 0x00, 0x4D, 0x61, 0x64, 0x43,
    0x61, 0x74, 0x7A, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x4D, 0x6F, 0x64, 0x75, 0x6C, 0x65, 0x2E,
    0x42, 0x72, 0x61, 0x6E, 0x67, 0x75, 0x73, 0x19, 0x00, 0x41, 0x63, 0x74, 0x69, 0x76, 0x69, 0x73,
    0x69, 0x6F, 0x6E, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x47,
    0x48, 0x37, 0x1A, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78,
    0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x47, 0x61, 0x6D, 0x65, 0x70, 0x61, 0x64, 0x27, 0x00,
    0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70,
    0x75, 0x74, 0x2E, 0x4E, 0x61, 0x76, 0x69, 0x67, 0x61, 0x74, 0x69, 0x6F, 0x6E, 0x43, 0x6F, 0x6E,
    0x74, 0x72, 0x6F, 0x6C, 0x6C, 0x65, 0x72, 0x07, 0x0F, 0x9D, 0x25, 0xAF, 0xB0, 0x76, 0xDB, 0x4C,
    0xBF, 0xD1, 0xCE, 0xA8, 0xC0, 0xA8, 0xF5, 0xEE, 0xD9, 0xFD, 0x12, 0xFD, 0x73, 0x8E, 0xC7, 0x47,
    0xA2, 0x31, 0x96, 0x26, 0x8C, 0x38, 0x00, 0x9A, 0x2C, 0x40, 0x2E, 0x08, 0xDF, 0x07, 0xE1, 0x45,
    0xA5, 0xAB, 0xA3, 0x12, 0x7A, 0xF1, 0x97, 0xB5, 0xE7, 0x1F, 0xF3, 0xB8, 0x86, 0x73, 0xE9, 0x40,
    0xA9, 0xF8, 0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0x56, 0xFF, 0x76, 0x97, 0xFD, 0x9B, 0x81, 0x45,
    0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x77, 0xCE, 0x34, 0x7A, 0xE2, 0x7D, 0xC6, 0x45,
    0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0xFE, 0xD2, 0xDD, 0xEC, 0x87, 0xD3, 0x94, 0x42,
    0xBD, 0x96, 0x1A, 0x71, 0x2E, 0x3D, 0xC7, 0x7D, 0x05, 0x17, 0x00, 0x20, 0x36, 0x00, 0x01, 0x00,
    0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x17, 0x00, 0x21, 0x20, 0x00, 0x01, 0x00, 0x1C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x22, 0x02, 0x01, 0x01, 0x00, 0x1C, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00,
    0x23, 0x05, 0x00, 0x01, 0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x24, 0x04, 0x00, 0x01, 0x00, 0x0C, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

const uint8_t announce_guitar[] = {
    0x7e, 0xed, 0x81, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x6f, 0x0e, 0x48, 0x02,
    0x01, 0x00, 0x00, 0x00, 0xe5, 0x00, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const uint8_t xb1_descriptor_guitar[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x01,
    0xC6, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00, 0x23, 0x00, 0x29, 0x00, 0x75, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x02, 0x03,
    0x04, 0x06, 0x07, 0x05, 0x01, 0x04, 0x05, 0x06, 0x0A, 0x02, 0x20, 0x00, 0x4D, 0x61, 0x64, 0x43,
    0x61, 0x74, 0x7A, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x47, 0x75, 0x69, 0x74, 0x61, 0x72, 0x2E,
    0x53, 0x74, 0x72, 0x61, 0x74, 0x6F, 0x63, 0x61, 0x73, 0x74, 0x65, 0x72, 0x27, 0x00, 0x57, 0x69,
    0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74,
    0x2E, 0x4E, 0x61, 0x76, 0x69, 0x67, 0x61, 0x74, 0x69, 0x6F, 0x6E, 0x43, 0x6F, 0x6E, 0x74, 0x72,
    0x6F, 0x6C, 0x6C, 0x65, 0x72, 0x05, 0x38, 0xE4, 0x2A, 0x0D, 0x7D, 0x7F, 0x33, 0x49, 0x86, 0x93,
    0x30, 0xFC, 0x55, 0x01, 0x8E, 0x77, 0xE7, 0x1F, 0xF3, 0xB8, 0x86, 0x73, 0xE9, 0x40, 0xA9, 0xF8,
    0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0x56, 0xFF, 0x76, 0x97, 0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45,
    0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x77, 0xCE, 0x34, 0x7A, 0xE2, 0x7D, 0xC6, 0x45, 0x8C, 0xA4,
    0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0xFE, 0xD2, 0xDD, 0xEC, 0x87, 0xD3, 0x94, 0x42, 0xBD, 0x96,
    0x1A, 0x71, 0x2E, 0x3D, 0xC7, 0x7D, 0x02, 0x17, 0x00, 0x20, 0x20, 0x00, 0x01, 0x00, 0x14, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00,
    0x21, 0x05, 0x00, 0x01, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00};

const uint8_t announce_drum[] = {
    0x7e, 0xed, 0x81, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x38, 0x07, 0x62, 0x42,
    0x01, 0x00, 0x00, 0x00, 0xe6, 0x00, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const uint8_t xb1_descriptor_drum[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xE5, 0x00,
    0xBD, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00, 0x23, 0x00, 0x29, 0x00, 0x6C, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x02, 0x03,
    0x04, 0x06, 0x07, 0x05, 0x01, 0x04, 0x05, 0x06, 0x0A, 0x02, 0x17, 0x00, 0x4D, 0x61, 0x64, 0x43,
    0x61, 0x74, 0x7A, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x44, 0x72, 0x75, 0x6D, 0x73, 0x2E, 0x47,
    0x6C, 0x61, 0x6D, 0x27, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E, 0x58, 0x62, 0x6F,
    0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x4E, 0x61, 0x76, 0x69, 0x67, 0x61, 0x74, 0x69,
    0x6F, 0x6E, 0x43, 0x6F, 0x6E, 0x74, 0x72, 0x6F, 0x6C, 0x6C, 0x65, 0x72, 0x05, 0x93, 0x28, 0x18,
    0x06, 0xE0, 0xCC, 0x85, 0x4B, 0x92, 0x71, 0x0A, 0x10, 0xDB, 0xAB, 0x7E, 0x07, 0xE7, 0x1F, 0xF3,
    0xB8, 0x86, 0x73, 0xE9, 0x40, 0xA9, 0xF8, 0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0x56, 0xFF, 0x76,
    0x97, 0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x77, 0xCE, 0x34,
    0x7A, 0xE2, 0x7D, 0xC6, 0x45, 0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0xFE, 0xD2, 0xDD,
    0xEC, 0x87, 0xD3, 0x94, 0x42, 0xBD, 0x96, 0x1A, 0x71, 0x2E, 0x3D, 0xC7, 0x7D, 0x01, 0x17, 0x00,
    0x20, 0x1C, 0x00, 0x01, 0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00};

const uint8_t announce_ghl[] = {
    0x7B, 0xED, 0x63, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x30, 0x14, 0x9B, 0x07,
    0x01, 0x00, 0x00, 0x00, 0x10, 0x01, 0x01, 0x00, 0x00, 0x01, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const uint8_t xb1_descriptor_ghl[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x35, 0x01,
    0xDF, 0x00, 0x16, 0x00, 0x1F, 0x00, 0x20, 0x00, 0x27, 0x00, 0x2D, 0x00, 0x8E, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x06, 0x01, 0x02, 0x03, 0x04, 0x06, 0x07, 0x05, 0x01, 0x04, 0x05, 0x06, 0x0A, 0x03, 0x19, 0x00,
    0x41, 0x63, 0x74, 0x69, 0x76, 0x69, 0x73, 0x69, 0x6F, 0x6E, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E,
    0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x47, 0x48, 0x37, 0x1A, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F,
    0x77, 0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x47, 0x61,
    0x6D, 0x65, 0x70, 0x61, 0x64, 0x27, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E, 0x58,
    0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x4E, 0x61, 0x76, 0x69, 0x67, 0x61,
    0x74, 0x69, 0x6F, 0x6E, 0x43, 0x6F, 0x6E, 0x74, 0x72, 0x6F, 0x6C, 0x6C, 0x65, 0x72, 0x05, 0xD9,
    0xFD, 0x12, 0xFD, 0x73, 0x8E, 0xC7, 0x47, 0xA2, 0x31, 0x96, 0x26, 0x8C, 0x38, 0x00, 0x9A, 0x2C,
    0x40, 0x2E, 0x08, 0xDF, 0x07, 0xE1, 0x45, 0xA5, 0xAB, 0xA3, 0x12, 0x7A, 0xF1, 0x97, 0xB5, 0xE7,
    0x1F, 0xF3, 0xB8, 0x86, 0x73, 0xE9, 0x40, 0xA9, 0xF8, 0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0x77,
    0xCE, 0x34, 0x7A, 0xE2, 0x7D, 0xC6, 0x45, 0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0xFE,
    0xD2, 0xDD, 0xEC, 0x87, 0xD3, 0x94, 0x42, 0xBD, 0x96, 0x1A, 0x71, 0x2E, 0x3D, 0xC7, 0x7D, 0x03,
    0x17, 0x00, 0x20, 0x0E, 0x00, 0x01, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x21, 0x20, 0x00, 0x01, 0x00, 0x10, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00,
    0x22, 0x08, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00};

const uint8_t announce_skylanders[] = {
    0x5B, 0x9F, 0x9F, 0x96, 0x1B, 0x00, 0x00, 0x00, 0x30, 0x14, 0xAB, 0x09,
    0x01, 0x00, 0x00, 0x00, 0x32, 0x02, 0x01, 0x00, 0x00, 0x01, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const uint8_t xb1_descriptor_skylanders[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA6, 0x00,
    0x7E, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00, 0x23, 0x00, 0x29, 0x00, 0x4D, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x02, 0x03,
    0x04, 0x06, 0x1F, 0x05, 0x01, 0x04, 0x05, 0x06, 0x1F, 0x01, 0x21, 0x00, 0x41, 0x63, 0x74, 0x69,
    0x76, 0x69, 0x73, 0x69, 0x6F, 0x6E, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x53, 0x6B, 0x79, 0x6C,
    0x61, 0x6E, 0x64, 0x65, 0x72, 0x73, 0x2E, 0x50, 0x6F, 0x72, 0x74, 0x61, 0x6C, 0x03, 0x00, 0xA2,
    0x88, 0x77, 0x1F, 0x60, 0xB8, 0x40, 0x9B, 0x36, 0x26, 0xEC, 0x56, 0xC7, 0xC4, 0x52, 0x56, 0xFF,
    0x76, 0x97, 0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x77, 0xCE,
    0x34, 0x7A, 0xE2, 0x7D, 0xC6, 0x45, 0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0x01, 0x17,
    0x00, 0x21, 0x1E, 0x00, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

// 1430:09AA, the portal with a speaker. Its metadata has audio formats, and the audio messages
const uint8_t announce_skylanders_audio[] = {
    0x5B, 0x9F, 0x9F, 0x96, 0x1B, 0x00, 0x00, 0x00, 0x30, 0x14, 0xAA, 0x09,
    0x01, 0x00, 0x01, 0x00, 0x27, 0x02, 0x04, 0x00, 0x00, 0x01, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const uint8_t xb1_descriptor_skylanders_audio[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xAC, 0x00,
    0x84, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1E, 0x00, 0x27, 0x00, 0x2F, 0x00, 0x53, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x09, 0x08, 0x01,
    0x02, 0x03, 0x04, 0x06, 0x08, 0x1F, 0x60, 0x07, 0x01, 0x04, 0x05, 0x06, 0x08, 0x1F, 0x60, 0x01,
    0x21, 0x00, 0x41, 0x63, 0x74, 0x69, 0x76, 0x69, 0x73, 0x69, 0x6F, 0x6E, 0x2E, 0x58, 0x62, 0x6F,
    0x78, 0x2E, 0x53, 0x6B, 0x79, 0x6C, 0x61, 0x6E, 0x64, 0x65, 0x72, 0x73, 0x2E, 0x50, 0x6F, 0x72,
    0x74, 0x61, 0x6C, 0x03, 0x00, 0xA2, 0x88, 0x77, 0x1F, 0x60, 0xB8, 0x40, 0x9B, 0x36, 0x26, 0xEC,
    0x56, 0xC7, 0xC4, 0x52, 0x56, 0xFF, 0x76, 0x97, 0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45,
    0xBB, 0xA5, 0x26, 0xD6, 0xC9, 0x9C, 0xFD, 0x63, 0xEE, 0x94, 0x5D, 0x4B, 0x9C, 0x4D, 0x8B, 0x86,
    0x4C, 0x14, 0x9C, 0xAC, 0x01, 0x17, 0x00, 0x21, 0x1E, 0x00, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
// What it says its volume is: not muted, 50% for its speaker
const uint8_t skylanders_audio_volume[] = {0x00, 0x04, 0x32, 0x32, 0x00};

const uint8_t announce_infinity[] = {
    0x59, 0x80, 0x97, 0x54, 0xF6, 0x9E, 0x00, 0x00, 0x6F, 0x0E, 0x29, 0x02,
    0x01, 0x00, 0x00, 0x00, 0x07, 0x00, 0x0C, 0x00, 0x00, 0x01, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const uint8_t xb1_descriptor_infinity[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9E, 0x00,
    0x76, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00, 0x23, 0x00, 0x29, 0x00, 0x45, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x02, 0x03,
    0x04, 0x06, 0x1F, 0x05, 0x01, 0x04, 0x05, 0x06, 0x1F, 0x01, 0x19, 0x00, 0x44, 0x69, 0x73, 0x6E,
    0x65, 0x79, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x66, 0x69, 0x6E, 0x69, 0x74, 0x79,
    0x2E, 0x42, 0x61, 0x73, 0x65, 0x03, 0x3C, 0x17, 0x0D, 0xE9, 0x9B, 0x30, 0xA6, 0x41, 0xA4, 0x77,
    0x82, 0x6E, 0x2C, 0x97, 0xD8, 0x82, 0x56, 0xFF, 0x76, 0x97, 0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45,
    0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x77, 0xCE, 0x34, 0x7A, 0xE2, 0x7D, 0xC6, 0x45, 0x8C, 0xA4,
    0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0x01, 0x17, 0x00, 0x21, 0x20, 0x00, 0x01, 0x00, 0x18, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

const uint8_t announce_ld[] = {
    0xFA, 0x1F, 0x18, 0x6F, 0x51, 0x54, 0x00, 0x00, 0x6F, 0x0E, 0x41, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x07, 0x00, 0x04, 0x00, 0x00, 0x01, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const uint8_t xb1_descriptor_ld[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA4, 0x00,
    0x7C, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00, 0x23, 0x00, 0x29, 0x00, 0x4B, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x02, 0x03,
    0x04, 0x06, 0x1F, 0x05, 0x01, 0x04, 0x05, 0x06, 0x1F, 0x01, 0x1F, 0x00, 0x54, 0x54, 0x47, 0x61,
    0x6D, 0x65, 0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x44, 0x69, 0x6D, 0x65, 0x6E, 0x73, 0x69,
    0x6F, 0x6E, 0x73, 0x2E, 0x47, 0x61, 0x74, 0x65, 0x77, 0x61, 0x79, 0x03, 0x17, 0x36, 0xC0, 0x53,
    0x67, 0x8C, 0x43, 0x46, 0x9A, 0xA6, 0x3F, 0x5C, 0x22, 0x84, 0xF5, 0x92, 0x56, 0xFF, 0x76, 0x97,
    0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x77, 0xCE, 0x34, 0x7A,
    0xE2, 0x7D, 0xC6, 0x45, 0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0x01, 0x17, 0x00, 0x21,
    0x20, 0x00, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00};

const uint8_t announce_gamepad[] = {
    0x7e, 0xed, 0x8d, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x5e, 0x04, 0xea, 0x02,
    0x05, 0x00, 0x17, 0x00, 0x06, 0x00, 0x00, 0x00, 0x04, 0x05, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};

const uint8_t xb1_descriptor_gamepad[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xDA, 0x00,
    0x9B, 0x00, 0x16, 0x00, 0x1F, 0x00, 0x20, 0x00, 0x27, 0x00, 0x2D, 0x00, 0x4A, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00, 0x05, 0x00, 0x17, 0x00, 0x00,
    0x06, 0x01, 0x02, 0x03, 0x04, 0x06, 0x07, 0x05, 0x01, 0x04, 0x05, 0x06, 0x0A, 0x01, 0x1A, 0x00,
    0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70,
    0x75, 0x74, 0x2E, 0x47, 0x61, 0x6D, 0x65, 0x70, 0x61, 0x64, 0x05, 0x56, 0xFF, 0x76, 0x97, 0xFD,
    0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x2C, 0x40, 0x2E, 0x08, 0xDF,
    0x07, 0xE1, 0x45, 0xA5, 0xAB, 0xA3, 0x12, 0x7A, 0xF1, 0x97, 0xB5, 0xE7, 0x1F, 0xF3, 0xB8, 0x86,
    0x73, 0xE9, 0x40, 0xA9, 0xF8, 0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0xFE, 0xD2, 0xDD, 0xEC, 0x87,
    0xD3, 0x94, 0x42, 0xBD, 0x96, 0x1A, 0x71, 0x2E, 0x3D, 0xC7, 0x7D, 0x77, 0xCE, 0x34, 0x7A, 0xE2,
    0x7D, 0xC6, 0x45, 0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A, 0x02, 0x17, 0x00, 0x20, 0x20,
    0x00, 0x01, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x17, 0x00, 0x09, 0x3C, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

// A G920, as sonik-br's lgff_wheel_adapter announces it (captured from a Brook DriveHub), which consoles
// accept with controller auth. The descriptor adds IWheel and the Wheel classes, and lists the wheel's
// own messages: 0x20 (the wheel report), the capabilities (0x21) and 0x25 in, and the force feedback
// messages 0x0A - 0x0E out. 0x25 is never sent.
const uint8_t announce_wheel[] = {
    0x7E, 0xED, 0x86, 0x63, 0x4C, 0x65, 0x00, 0x00, 0x6D, 0x04, 0x61, 0xC2, 0x01, 0x00, 0x00, 0x00,
    0x43, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00};
const uint8_t xb1_descriptor_wheel[] = {
    0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x85, 0x01,
    0xBC, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00, 0x24, 0x00, 0x2B, 0x00, 0x8B, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x07, 0x01, 0x02, 0x03,
    0x04, 0x06, 0x07, 0x1F, 0x06, 0x01, 0x04, 0x05, 0x06, 0x0A, 0x1F, 0x03, 0x1A, 0x00, 0x4D, 0x69,
    0x63, 0x72, 0x6F, 0x73, 0x6F, 0x66, 0x74, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70,
    0x75, 0x74, 0x2E, 0x57, 0x68, 0x65, 0x65, 0x6C, 0x18, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77,
    0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x57, 0x68, 0x65,
    0x65, 0x6C, 0x27, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78,
    0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x4E, 0x61, 0x76, 0x69, 0x67, 0x61, 0x74, 0x69, 0x6F,
    0x6E, 0x43, 0x6F, 0x6E, 0x74, 0x72, 0x6F, 0x6C, 0x6C, 0x65, 0x72, 0x03, 0xCF, 0x79, 0x69, 0x64,
    0x71, 0x6B, 0x96, 0x4E, 0x8D, 0xF9, 0x59, 0xE3, 0x98, 0xD7, 0x42, 0x0C, 0xE7, 0x1F, 0xF3, 0xB8,
    0x86, 0x73, 0xE9, 0x40, 0xA9, 0xF8, 0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0x56, 0xFF, 0x76, 0x97,
    0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x08, 0x17, 0x00, 0x20,
    0x11, 0x00, 0x01, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x21, 0x0B, 0x00, 0x01, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x25, 0x31, 0x00,
    0x01, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x17, 0x00, 0x0A, 0x03, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x0B, 0x3C, 0x00, 0x01, 0x00,
    0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x17, 0x00, 0x0C, 0x09, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x0D, 0x35, 0x00, 0x01, 0x00, 0x08, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x00,
    0x0E, 0x38, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00};
XboxOneGamepadDevice::~XboxOneGamepadDevice()
{
    auth_broker.unregister_response_handler(ModeXboxOne, this);
}
XboxOneGamepadDevice::XboxOneGamepadDevice()
{
    keep_alive_timer = to_ms_since_boot(get_absolute_time());
    global_sequence = 1; // sequence starts at 1
    xb1_guide_pressed = false;
    last_report_counter = 1; // 0x00 is reserved

    xbone_led_mode = 0;
    auth_handler_generation = auth_broker.handler_generation(ModeXboxOne);
    auth_broker.register_response_handler(ModeXboxOne, [this](XGIPProtocol *report) { send_report_from_controller(report); }, this);
}

uint16_t XboxOneGamepadDevice::open(tusb_desc_interface_t const *itf_desc, uint16_t max_len)
{
    TU_VERIFY(TUSB_CLASS_VENDOR_SPECIFIC == itf_desc->bInterfaceClass && itf_desc->bInterfaceSubClass == 0x47 &&
                  itf_desc->bInterfaceProtocol == 0xD0,
              0);
    uint16_t drv_len = sizeof(tusb_desc_interface_t) +
                       (itf_desc->bNumEndpoints * sizeof(tusb_desc_endpoint_t));

    TU_VERIFY(max_len >= drv_len, 0);

    uint8_t const *p_desc = (uint8_t const *)itf_desc;
    p_desc = tu_desc_next(p_desc);
    TU_VERIFY(usbd_open_edpt_pair(TUD_OPT_RHPORT, p_desc, itf_desc->bNumEndpoints, TUSB_XFER_INTERRUPT, &m_epout, &m_epin), 0);
    // Prepare for output endpoint
    if (m_epout)
    {
        if (!usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, sizeof(epout_buf), false))
        {
            TU_LOG_FAILED();
            TU_BREAKPOINT();
        }
    }
    xboneDriverState = XboxOneDriverState::EMU_READY_ANNOUNCE;
    auth_completed = false;
    auth_broker.set_auth_completed(ModeXboxOne, false);
    auth_broker.set_console_authenticated(ModeXboxOne, false);
    waiting_ack = false;
    xbox_one_powered_on = false;
    legacy_game_active = false;
    legacy_ghl_active = false;
    legacy_ghl_report_valid = false;
    legacy_ghl_navigation_pending = false;
    memset(legacy_report_valid, 0, sizeof(legacy_report_valid));
    auth_handler_generation = auth_broker.handler_generation(ModeXboxOne);
    report_queue_head = 0;
    report_queue_count = 0;
    incomingXGIP.reset();
    incomingChunkXGIP.reset();
    outgoingXGIP.reset();
    timer_wait_for_announce = to_ms_since_boot(get_absolute_time());
    m_audio_streaming = false;
    // Takes the speaker's interface as well, so its requests come here
    uint8_t const *desc_end = (uint8_t const *)itf_desc + max_len;
    p_desc = (uint8_t const *)itf_desc + drv_len;
    while (portal_audio() && p_desc + 1 < desc_end && tu_desc_len(p_desc) && p_desc + tu_desc_len(p_desc) <= desc_end)
    {
        if (tu_desc_type(p_desc) == TUSB_DESC_INTERFACE &&
            ((tusb_desc_interface_t const *)p_desc)->bInterfaceNumber != interface_id + 1)
        {
            break;
        }
        if (tu_desc_type(p_desc) == TUSB_DESC_ENDPOINT)
        {
            // Only alt setting 1 has these, so they are enabled when the console picks that
            tusb_desc_endpoint_t const *desc_ep = (tusb_desc_endpoint_t const *)p_desc;
            TU_VERIFY(usbd_edpt_iso_alloc(TUD_OPT_RHPORT, desc_ep->bEndpointAddress, tu_edpt_packet_size(desc_ep)), 0);
        }
        p_desc = tu_desc_next(p_desc);
    }
    return (uint16_t)(p_desc - (uint8_t const *)itf_desc);
}

void XboxOneGamepadDevice::set_portal_audio_streaming(bool streaming)
{
    m_audio_streaming = streaming;
    if (!streaming)
    {
        return;
    }
    for (uint8_t ep : {m_audio_epout, m_audio_epin})
    {
        tusb_desc_endpoint_t const desc_ep = {
            .bLength = sizeof(tusb_desc_endpoint_t),
            .bDescriptorType = TUSB_DESC_ENDPOINT,
            .bEndpointAddress = ep,
            .bmAttributes = {.xfer = TUSB_XFER_ISOCHRONOUS},
            .wMaxPacketSize = SKYLANDERS_GIP_AUDIO_EP_SIZE,
            .bInterval = 1,
        };
        usbd_edpt_iso_activate(TUD_OPT_RHPORT, &desc_ep);
        portal_audio_xfer(ep, XFER_RESULT_FAILED, 0);
    }
}

// Takes what came in, if it succeeded, and gets the endpoint ready for the next frame
bool XboxOneGamepadDevice::portal_audio_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (!m_audio_streaming)
    {
        return true;
    }
    if (ep_addr == m_audio_epin)
    {
        // The real portal sends empty packets here, apart from now and then asking for a little more or less audio
        // to keep up with its own clock. The console plays on without that
        return usbd_edpt_xfer(TUD_OPT_RHPORT, m_audio_epin, nullptr, 0, false);
    }
    auto *portal = toy_portal();
    if (portal && result == XFER_RESULT_SUCCESS && xferred_bytes > SKYLANDERS_GIP_AUDIO_HEADER && xferred_bytes <= sizeof(m_audio_buf) &&
        m_audio_buf[0] == SKYLANDERS_GIP_AUDIO_COMMAND && m_audio_buf[3] == xferred_bytes - SKYLANDERS_GIP_AUDIO_HEADER)
    {
        portal->audio.push(PortalAudio::Format::Pcm24k, m_audio_buf + SKYLANDERS_GIP_AUDIO_HEADER, xferred_bytes - SKYLANDERS_GIP_AUDIO_HEADER);
    }
    return usbd_edpt_xfer(TUD_OPT_RHPORT, m_audio_epout, m_audio_buf, sizeof(m_audio_buf), false);
}

// Not outgoingXGIP, which may be partway through a fragmented message
void XboxOneGamepadDevice::queue_audio_control(const uint8_t *data, uint8_t len)
{
    uint8_t packet[16] = {SKYLANDERS_GIP_AUDIO_CONTROL, 0x20, m_audio_control_sequence, len};
    assert(SKYLANDERS_GIP_AUDIO_HEADER + len <= sizeof(packet));
    memcpy(packet + SKYLANDERS_GIP_AUDIO_HEADER, data, len);
    queue_xbone_report(packet, SKYLANDERS_GIP_AUDIO_HEADER + len);
    if (++m_audio_control_sequence == 0)
    {
        m_audio_control_sequence = 1;
    }
}

bool XboxOneGamepadDevice::interrupt_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (m_audio_epin && (ep_addr == m_audio_epin || ep_addr == m_audio_epout))
    {
        return portal_audio_xfer(ep_addr, result, xferred_bytes);
    }
    if (tu_edpt_dir(ep_addr) == TUSB_DIR_IN)
    {
        return true;
    }
    // Output report
    if (XFER_RESULT_SUCCESS == result)
    {
#if XONE_DEBUG_TRACE
        auto &trace = xone_debug.rx_history[xone_debug.rx_count % std::size(xone_debug.rx_history)];
        trace = {};
        trace.time_ms = to_ms_since_boot(get_absolute_time());
        trace.wire_length = xferred_bytes;
        size_t captured_length = std::min<size_t>(xferred_bytes, sizeof(trace.data));
        if (captured_length && (epout_buf[0] == GIP_AUTH || epout_buf[0] == GIP_FINAL_AUTH))
        {
            captured_length = std::min<size_t>(captured_length, 4);
        }
        trace.captured_length = captured_length;
        memcpy(trace.data, epout_buf, captured_length);
        xone_debug.rx_count++;
#endif

        // The console can send other messages between the fragments of one it's still sending
        XGIPProtocol &in = (epout_buf[1] & 0x80) ? incomingChunkXGIP : incomingXGIP;
        // Parse incoming packet and verify its valid
        bool parsed = in.parse(epout_buf, xferred_bytes);
        if (!parsed)
        {
            XONE_TRACE(xone_debug.parse_errors++);
        }

        uint8_t command = in.getCommand();
        // Setup an ack before we change anything about the incoming packet
        if (parsed && in.ackRequired() == true)
        {
            uint8_t *ack = in.generateAckPacket();
            queue_xbone_report(ack, in.getPacketLength());
        }
        // A chunked packet is only fully reassembled once we've received its
        // end-of-chunk marker; intermediate fragments parse successfully but
        // must not be dispatched as a complete command yet.
        bool complete = parsed && (!in.getChunked() || in.endOfChunk());
        if (!complete)
        {
            TU_VERIFY(usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, CFG_TUD_HID_EP_BUFSIZE, false));
            return true;
        }
        if (command == GHL_HID_OUTPUT)
        {
            XONE_TRACE(xone_debug.last_ghl_output = trace);
            XONE_TRACE(xone_debug.ghl_output_count++);
            printf("xb1 ghl out seq=%u len=%u ", in.getSequence(), in.getDataLength());
            for (size_t i = 0; i < std::min<size_t>(in.getDataLength(), 32); i++)
            {
                printf("%02x ", in.getData()[i]);
            }
            printf("\r\n");
        }
        else if (command != GIP_ACK_RESPONSE && command != GIP_AUTH && command != GIP_FINAL_AUTH &&
                 !(is_portal() && command == TOY_PORTAL_GIP_COMMAND))
        {
            printf("xb1 rx: cmd=%02x seq=%u len=%u\r\n", command, in.getSequence(), in.getDataLength());
        }
        if (command == GIP_ACK_RESPONSE)
        {
            waiting_ack = false;
        }
        else if (is_portal() && command == TOY_PORTAL_GIP_COMMAND)
        {
            if (auto *portal = toy_portal())
            {
                portal->send(in.getData(), in.getDataLength());
            }
        }
        else if (portal_audio() && command == SKYLANDERS_GIP_AUDIO_CONTROL)
        {
            // Agrees to the format the console picked
            if (in.getDataLength() == sizeof(SKYLANDERS_GIP_AUDIO_FORMAT) && in.getData()[0] == SKYLANDERS_GIP_AUDIO_FORMAT[0])
            {
                queue_audio_control(in.getData(), in.getDataLength());
            }
        }
        else if (command == GIP_DEVICE_DESCRIPTOR)
        {

            const uint8_t *xboxOneDescriptor = nullptr;
            uint16_t len = 0;
            if (is_legacy_adapter() && legacy_gamepad())
            {
                xboxOneDescriptor = xb1_descriptor_legacy_adapter_gamepad;
                len = sizeof(xb1_descriptor_legacy_adapter_gamepad);
                printf("xb1 legacy desc + gamepad\n");
            }
            else if (is_legacy_adapter())
            {
                xboxOneDescriptor = xb1_descriptor_legacy_adapter;
                len = sizeof(xb1_descriptor_legacy_adapter);
                printf("xb1 legacy desc\n");
            }
            else
            {
                switch (subtype)
                {
                case KeyboardMouse:
                case Gamepad:
                case Dancepad:
                case DjHeroTurntable:
                case ProKeys:
                case Taiko:
                case StageKit:
                case FlightStick:
                case FightStick:
                case PopNMusic:
                case BeatMania:
                case DJMax:
                case ProjectDiva:
                case GuitarFreaks:
                case DrumMania:
                    xboxOneDescriptor = xb1_descriptor_gamepad;
                    len = sizeof(xb1_descriptor_gamepad);
                    break;
                case Wheel:
                    xboxOneDescriptor = xb1_descriptor_wheel;
                    len = sizeof(xb1_descriptor_wheel);
                    break;
                case GuitarHeroGuitar:
                case RockBandGuitar:
                case ProGuitarMustang:
                case ProGuitarSquier:
                case PowerGigGuitar:
                case RockRevolutionGuitar:
                    xboxOneDescriptor = xb1_descriptor_guitar;
                    len = sizeof(xb1_descriptor_guitar);
                    break;
                case GuitarHeroDrums:
                case RockBandDrums:
                case PowerGigDrum:
                    xboxOneDescriptor = xb1_descriptor_drum;
                    len = sizeof(xb1_descriptor_drum);
                    break;
                case LiveGuitar:
                    xboxOneDescriptor = xb1_descriptor_ghl;
                    len = sizeof(xb1_descriptor_ghl);
                    break;
                case Skylanders:
                    xboxOneDescriptor = portal_audio() ? xb1_descriptor_skylanders_audio : xb1_descriptor_skylanders;
                    len = portal_audio() ? sizeof(xb1_descriptor_skylanders_audio) : sizeof(xb1_descriptor_skylanders);
                    break;
                case DisneyInfinity:
                    xboxOneDescriptor = xb1_descriptor_infinity;
                    len = sizeof(xb1_descriptor_infinity);
                    break;
                case LegoDimensions:
                    xboxOneDescriptor = xb1_descriptor_ld;
                    len = sizeof(xb1_descriptor_ld);
                    break;
                default:
                    xboxOneDescriptor = xb1_descriptor_gamepad;
                    len = sizeof(xb1_descriptor_gamepad);
                    break;
                }
            }
            // setup descriptor packet
            outgoingXGIP.reset(); // reset if anything was in there
            outgoingXGIP.setAttributes(GIP_DEVICE_DESCRIPTOR, in.getSequence(), 1, 1, 0);
            outgoingXGIP.setData(xboxOneDescriptor, len);
            xboneDriverState = XboxOneDriverState::EMU_SEND_DESCRIPTOR;
            uint8_t *packet = outgoingXGIP.generatePacket();
            queue_xbone_report(packet, outgoingXGIP.getPacketLength());
        }
        else if (command == GIP_SET_STATE)
        {
            // TODO: handle other states
            switch (in.getData()[0])
            {
            case GIP_STATE_START: {
                if (auth_broker.has_handler(ModeXboxOne))
                {
                    xboneDriverState = XboxOneDriverState::EMU_SETUP_AUTH;
                    auth_setup_time = to_ms_since_boot(get_absolute_time());
                    auth_packet_seen = false;
                }
                else
                {
                    xboneDriverState = XboxOneDriverState::EMU_AUTH_DONE;
                    auth_completed = true;
                }
                // What the portal said before the console was listening is out of date
                if (auto *portal = toy_portal())
                {
                    portal->restart();
                }
                xbox_one_powered_on = true;
            }
            break;
            case GIP_STATE_QUIESCE:
                // An app started or exited
                wheel_capabilities_due = subtype == Wheel;
                wheel_app_event_time = to_ms_since_boot(get_absolute_time());
                // Only matters with the gamepad descriptor, see legacy_wla_layout
                legacy_game_active = false;
                legacy_ghl_active = false;
                legacy_ghl_report_valid = false;
                legacy_ghl_navigation_pending = false;
                memset(legacy_report_valid, 0, sizeof(legacy_report_valid));
                break;
            case GIP_STATE_RESET:
                legacy_game_active = false;
                legacy_ghl_active = false;
                legacy_ghl_report_valid = false;
                legacy_ghl_navigation_pending = false;
                memset(legacy_report_valid, 0, sizeof(legacy_report_valid));
                auth_completed = false;
                auth_broker.set_auth_completed(ModeXboxOne, false);
                auth_broker.set_console_authenticated(ModeXboxOne, false);
                xboneDriverState = XboxOneDriverState::EMU_READY_ANNOUNCE;
                incomingXGIP.reset();
                incomingChunkXGIP.reset();
                outgoingXGIP.reset();
                report_queue_head = 0;
                report_queue_count = 0;
                memset(legacy_connected, 0, sizeof(legacy_connected));
                memset(legacy_last_report, 0, sizeof(legacy_last_report));
                memset(legacy_ghl_last_report, 0, sizeof(legacy_ghl_last_report));
                timer_wait_for_announce = to_ms_since_boot(get_absolute_time());
                break;
            default:
                break;
            }
            // printf("state: %d\r\n", in.getData()[0]);
        }
        else if (command == GIP_CMD_LED_ON && subtype == Wheel && !(epout_buf[1] & 0x20))
        {
            // Not the LED command (that one is internal), but the wheel's own: 00 asks for its
            // capabilities, anything else is force feedback
            if (in.getDataLength() >= 1 && in.getData()[0] == 0x00)
            {
                queue_wheel_capabilities();
                wheel_capabilities_due = false;
            }
        }
        else if (command == GIP_CMD_LED_ON)
        {
            // Set all player LEDs to on
            report_led_mode = in.getData()[1];       // 1 - turn LEDs on
            report_led_brightness = in.getData()[2]; // 2 - brightness (ignored for now)
            set_player_led(report_led_mode ? 1 : 0);
            // The real portal says its volume after this
            if (portal_audio())
            {
                queue_audio_control(skylanders_audio_volume, sizeof(skylanders_audio_volume));
            }
        }
        else if (command == GIP_CMD_RUMBLE)
        {
            if (in.getDataLength() >= sizeof(GipRumble_t))
            {
                const GipRumble_t *rumble = (const GipRumble_t *)in.getData();
                uint8_t left = 0;
                uint8_t right = 0;
                // Motor bitmap: 0x02 left vibration, 0x01 right vibration ([MS-GIPUSB] Table 56)
                if (rumble->flags & 0x02)
                {
                    left = (rumble->leftMotor <= 100) ? (rumble->leftMotor * 255 / 100) : rumble->leftMotor;
                }
                if (rumble->flags & 0x01)
                {
                    right = (rumble->rightMotor <= 100) ? (rumble->rightMotor * 255 / 100) : rumble->rightMotor;
                }
                set_rumble(left, right);
            }
        }
        else if ((command == GIP_AUTH || command == GIP_FINAL_AUTH))
        {
            auth_packet_seen = true;
            if (in.getDataLength() == 2 && memcmp(in.getData(), authReady, sizeof(authReady)) == 0)
            {
                printf("auth done\r\n");
                xboneDriverState = XboxOneDriverState::EMU_AUTH_DONE;
                auth_completed = true;
                auth_broker.set_auth_completed(ModeXboxOne, true);
                auth_broker.set_console_authenticated(ModeXboxOne, true);
                ProfileManager::instance().commit_xbox_one_auth_holder();
            }

            // Forward auth packet to registered host device via broker
            auth_broker.forward_auth(ModeXboxOne, &in);
            in.reset();
        }
        else if (command == GHL_HID_OUTPUT && is_legacy_adapter())
        {
            if (!legacy_ghl_active)
            {
                legacy_ghl_report_valid = false;
                legacy_ghl_navigation_pending = false;
            }
            if (legacy_game_active)
            {
                memset(legacy_report_valid, 0, sizeof(legacy_report_valid));
            }
            legacy_ghl_active = true;
            legacy_game_active = false;
        }
        else if (command == GIP_LEGACY_REQUEST_DEVICE_INFO)
        {
            if (!legacy_game_active)
            {
                memset(legacy_report_valid, 0, sizeof(legacy_report_valid));
            }
            legacy_ghl_active = false;
            legacy_game_active = true;
            // Every request is answered: Rock Band 4 asks again straight after an auto-calibrate, and if that goes
            // unanswered it keeps starting over every 2s
            Profile *legacy_players[MAX_LEGACY_PLAYERS];
            size_t count = players(legacy_players, MAX_LEGACY_PLAYERS, true);
            for (size_t i = 0; i < MAX_LEGACY_PLAYERS; i++)
            {
                if (i < count)
                {
                    SubType subtype = legacy_players[i]->subtype;
                    legacy_connected[i] = true;
                    legacy_subtypes[i] = subtype;
                    legacy_report_valid[i] = false;
                    send_legacy_device_info(i, subtype);
                }
                // Players that left while Rock Band 4 didn't have focus
                else if (legacy_connected[i])
                {
                    legacy_connected[i] = false;
                    legacy_report_valid[i] = false;
                    send_legacy_disconnection(i);
                }
            }
        }
        else if (command == GIP_LEGACY_AUTO_CALIBRATE)
        {
            // Auto-calibration sensor command (Guitar Stratocaster)
        }
    }
    else
    {
        XONE_TRACE(xone_debug.rx_errors++);
    }

    // prepare for new transfer
    TU_VERIFY(usbd_edpt_xfer(TUD_OPT_RHPORT, m_epout, epout_buf, CFG_TUD_HID_EP_BUFSIZE, false));

    return true;
}

void XboxOneGamepadDevice::send_report_from_controller(XGIPProtocol *report)
{
    outgoingXGIP.copyAttributes(report);
    uint8_t *packet = outgoingXGIP.generatePacket();
    queue_xbone_report(packet, outgoingXGIP.getPacketLength());
    // The rest of a fragmented message waits for the console to acknowledge this one
    if (outgoingXGIP.getPacketAck())
    {
        set_ack_wait();
    }
}
bool XboxOneGamepadDevice::control_transfer(uint8_t stage, tusb_control_request_t const *request)
{
    // The speaker's interface, which the console turns on with alt setting 1. tinyusb answers for the other one
    if (!portal_audio() || request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_INTERFACE ||
        request->bmRequestType_bit.type != TUSB_REQ_TYPE_STANDARD || tu_u16_low(request->wIndex) != interface_id + 1)
    {
        return false;
    }
    if (request->bRequest == TUSB_REQ_SET_INTERFACE && request->wValue <= 1)
    {
        if (stage == CONTROL_STAGE_SETUP)
        {
            set_portal_audio_streaming(request->wValue == 1);
            return tud_control_status(TUD_OPT_RHPORT, request);
        }
        return true;
    }
    if (request->bRequest == TUSB_REQ_GET_INTERFACE)
    {
        if (stage == CONTROL_STAGE_SETUP)
        {
            static uint8_t alt;
            alt = m_audio_streaming;
            return tud_control_xfer(TUD_OPT_RHPORT, request, &alt, 1);
        }
        return true;
    }
    return false;
}

void XboxOneGamepadDevice::queue_xbone_report(void *report, uint16_t report_size)
{
    report_queue_t item;
    memcpy(item.report, report, report_size);
    item.len = report_size;
    if (report_queue_count >= REPORT_QUEUE_CAPACITY)
    {
        return;
    }
    report_queue[(report_queue_head + report_queue_count) % REPORT_QUEUE_CAPACITY] = item;
    if (report_queue_count < REPORT_QUEUE_CAPACITY)
    {
        report_queue_count++;
    }
    else
    {
        report_queue_head = (report_queue_head + 1) % REPORT_QUEUE_CAPACITY;
    }
}

bool XboxOneGamepadDevice::send_xbone_usb(uint8_t const *report, uint16_t report_size)
{
    if (tud_ready() &&                                              // Is the device ready?
        (m_epin != 0) && (!usbd_edpt_busy(TUD_OPT_RHPORT, m_epin))) // Is the IN endpoint available?
    {
        usbd_edpt_claim(0, m_epin);                                       // Take control of IN endpoint
        usbd_edpt_xfer(0, m_epin, (uint8_t *)report, report_size, false); // Send report buffer
        usbd_edpt_release(0, m_epin);                                     // Release control of IN endpoint

        // we successfully sent the report
        return true;
    }
    return false;
}

void XboxOneGamepadDevice::process_report_queue(uint32_t now)
{
    if (report_queue_count > 0 && (now - m_last_report_queue) > REPORT_QUEUE_INTERVAL)
    {
        if (send_xbone_usb(report_queue[report_queue_head].report, report_queue[report_queue_head].len))
        {
            memcpy(last_report, &report_queue[report_queue_head].report, report_queue[report_queue_head].len);
            report_queue_head = (report_queue_head + 1) % REPORT_QUEUE_CAPACITY;
            report_queue_count--;
        }
        // A portal keeps the endpoint busy while the console authenticates, and pausing would hold up both
        else if (!is_portal())
        {
            sleep_ms(REPORT_QUEUE_INTERVAL); // sleep while we wait, never happens during input only auth
        }
    }
}

void XboxOneGamepadDevice::process_auth_device_connection(uint32_t now)
{
    // A new signer, either one connecting or one taking over from another. Whatever the console was
    // saying to the old one went nowhere, so it has to start over with this one
    const uint32_t generation = auth_broker.handler_generation(ModeXboxOne);
    if (generation == auth_handler_generation)
    {
        return;
    }
    auth_handler_generation = generation;
    if (!auth_broker.has_handler(ModeXboxOne))
    {
        return;
    }
    // Only the console's auth-complete counts here: auth_completed is also set when START arrived
    // before any handler, and then the console's auth went nowhere and has to be restarted
    if (auth_broker.is_auth_completed(ModeXboxOne))
    {
        return;
    }
    auto &config_mgr = ConfigManager::instance();
    if (!xbox_one_powered_on ||
        config_mgr.get_reinit_time() ||
        (config_mgr.get_current_mode() != ModeXboxOne && config_mgr.get_requested_mode() != ModeXboxOne))
    {
        return;
    }

    printf("xb1 auth dev conn, re-enum\r\n");
    config_mgr.request_device_stack_reinit();
    config_mgr.schedule_reinit(now);
}

bool XboxOneGamepadDevice::legacy_gamepad() const
{
    return ConfigManager::instance().xbox_one_legacy_adapter_gamepad();
}

size_t XboxOneGamepadDevice::players(Profile **out, size_t max, bool instruments_only) const
{
    size_t count = 0;
    for (const auto &profile : profiles)
    {
        if (count < max && !profile->xbox_one_auth_held &&
            (!instruments_only || is_guitar_subtype(profile->subtype) || is_drum_subtype(profile->subtype)))
        {
            out[count++] = profile.get();
        }
    }
    return count;
}

bool XboxOneGamepadDevice::update_identity()
{
    // One more than a legacy adapter needs, to tell when there's more than one player
    Profile *reporting[2];
    size_t count = players(reporting, std::size(reporting));
    // A legacy adapter can't be a toy portal, so one takes over from anything else plugged in, eg a controller
    // that is there to authenticate
    const Profile *portal = nullptr;
    for (const auto &profile : profiles)
    {
        if (!portal && !profile->xbox_one_auth_held && !legacy_adapter_supported(profile->subtype))
        {
            portal = profile.get();
        }
    }
    bool instruments_only = true;
    bool legacy_supported = true;
    for (size_t i = 0; i < count; i++)
    {
        instruments_only &= is_guitar_subtype(reporting[i]->subtype) || is_drum_subtype(reporting[i]->subtype);
        legacy_supported &= legacy_adapter_supported(reporting[i]->subtype);
    }
    SubType native = portal             ? portal->subtype
                     : count            ? reporting[0]->subtype
                     : profiles.empty() ? subtype
                                        : profiles.front()->subtype;
    // The legacy adapter can swap between players without authenticating again, so it stays one while
    // guitars and drums come and go, or always when the config asks for it
    bool always_legacy = ConfigManager::instance().xbox_one_legacy_adapter() && legacy_supported &&
                         legacy_adapter_supported(native);
    const bool forced_mode = ConfigManager::instance().is_mode_from_profile();
    bool legacy = !forced_mode && !portal &&
                  (always_legacy || count > 1 || (instruments_only && m_identity_set && m_is_legacy_adapter));
    bool changed = m_identity_set && (legacy != m_is_legacy_adapter || (!legacy && native != m_native_subtype));
    m_player_matches_identity = true;
    // The console would ask to authenticate again, and nothing could answer it
    if (changed && !forced_mode && auth_broker.is_console_authenticated(ModeXboxOne) && !auth_broker.has_handler(ModeXboxOne))
    {
        printf("xb1 keep legacy=%d sub=%d, no auth (want legacy=%d sub=%d)\r\n", m_is_legacy_adapter, m_native_subtype, legacy, native);
        m_player_matches_identity = m_is_legacy_adapter ? legacy_supported : (count == 0 || native == m_native_subtype);
        legacy = m_is_legacy_adapter;
        native = m_native_subtype;
        changed = false;
    }
    m_identity_set = true;
    m_is_legacy_adapter = legacy;
    m_native_subtype = native;
    subtype = native;
    return changed;
}

void XboxOneGamepadDevice::initialize()
{
    m_epin = next_epin();
    m_epout = next_epout();
    ProfileManager::instance().map_usb_instance_epin(m_epin, interface_id);
    ProfileManager::instance().map_usb_instance_epout(m_epout, interface_id);
    // What it announces as isn't known yet, so these are set aside in case it's a portal
    m_native_port = usb_port::current() == usb_port::NATIVE;
    if (m_native_port)
    {
        m_audio_epin = next_epin();
        m_audio_epout = next_epout();
        ProfileManager::instance().map_usb_instance_epin(m_audio_epin, interface_id);
        ProfileManager::instance().map_usb_instance_epout(m_audio_epout, interface_id);
    }
}
void XboxOneGamepadDevice::set_ack_wait()
{
    waiting_ack = true;
    waiting_ack_timeout = to_ms_since_boot(get_absolute_time()); // 2 second time-out
}
void XboxOneGamepadDevice::send_portal_message()
{
    auto *portal = toy_portal();
    const ToyPortalMessage *message = portal && xbox_one_powered_on ? portal->from_portal.front() : nullptr;
    if (!message)
    {
        return;
    }
    // Not outgoingXGIP, which may be partway through a fragmented auth message
    GipHeader_t header = {};
    header.command = TOY_PORTAL_GIP_COMMAND;
    header.sequence = portal_sequence;
    header.length = portal->message_size();
    static_assert(sizeof(header) + sizeof(message->data) <= sizeof(epin_buf));
    if (!tud_ready() || !m_epin || usbd_edpt_busy(TUD_OPT_RHPORT, m_epin))
    {
        return;
    }
    memcpy(epin_buf, &header, sizeof(header));
    memcpy(epin_buf + sizeof(header), message->data, header.length);
    if (send_xbone_usb(epin_buf, sizeof(header) + header.length))
    {
        portal->from_portal.pop();
        if (++portal_sequence == 0)
        {
            portal_sequence = 1;
        }
    }
}
void XboxOneGamepadDevice::process(bool full_poll, bool send_events)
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
    uint16_t xboneReportSize = 0;

    // Perform update
    uint32_t now = to_ms_since_boot(get_absolute_time());

    process_auth_device_connection(now);

    // Process our report queue
    process_report_queue(now);

    // Games start talking to a portal while the console is still authenticating it
    if (is_portal())
    {
        send_portal_message();
    }

    // Do not add logic until our ACK returns
    if (waiting_ack)
    {
        if ((now - waiting_ack_timeout) < XGIP_ACK_WAIT_TIMEOUT)
        {
            return;
        }
        else
        { // ACK wait time out
            waiting_ack = false;
        }
    }
    if (outgoingXGIP.waitingToSend())
    {
        uint8_t *packet = outgoingXGIP.generatePacket();
        queue_xbone_report(packet, outgoingXGIP.getPacketLength());
        if (outgoingXGIP.getPacketAck() == 1)
        {
            set_ack_wait();
        }
        return;
    }
    switch (xboneDriverState)
    {
    case EMU_READY_ANNOUNCE:
        // Xbox One announce must wait around 0.5s before sending
        if (now - timer_wait_for_announce > 500)
        {
            const uint8_t *announcePacket = nullptr;
            if (is_legacy_adapter())
            {
                announcePacket = announce_legacy_adapter;
                input_report_length = sizeof(GipLegacyWirelessReport_t);
            }
            else
            {
                switch (subtype)
                {

                case KeyboardMouse:
                case Gamepad:
                case Dancepad:
                case DjHeroTurntable:
                case ProKeys:
                case Taiko:
                case StageKit:
                case FlightStick:
                case FightStick:
                case PopNMusic:
                case BeatMania:
                case DJMax:
                case ProjectDiva:
                case GuitarFreaks:
                case DrumMania:
                    announcePacket = announce_gamepad;
                    input_report_length = sizeof(XboxOneGamepad_Data_t);
                    break;
                case Wheel:
                    announcePacket = announce_wheel;
                    input_report_length = sizeof(XboxOneWheel_Data_t);
                    break;
                case GuitarHeroGuitar:
                case RockBandGuitar:
                case ProGuitarMustang:
                case ProGuitarSquier:
                case PowerGigGuitar:
                case RockRevolutionGuitar:
                    announcePacket = announce_guitar;
                    input_report_length = sizeof(XboxOneRockBandGuitar_Data_t);
                    break;
                case GuitarHeroDrums:
                case RockBandDrums:
                case PowerGigDrum:
                    announcePacket = announce_drum;
                    input_report_length = sizeof(XboxOneRockBandDrums_Data_t);
                    break;
                case LiveGuitar:
                    announcePacket = announce_ghl;
                    input_report_length = sizeof(XboxOneGHLGuitar_Data_t);
                    break;
                case Skylanders:
                    announcePacket = portal_audio() ? announce_skylanders_audio : announce_skylanders;
                    break;
                case DisneyInfinity:
                    announcePacket = announce_infinity;
                    break;
                case LegoDimensions:
                    announcePacket = announce_ld;
                    break;
                default:
                    announcePacket = announce_gamepad;
                    input_report_length = sizeof(XboxOneGamepad_Data_t);
                    break;
                }
            }
            outgoingXGIP.reset();
            outgoingXGIP.setAttributes(GIP_ANNOUNCE, 1, 1, 0, 0);
            outgoingXGIP.setData(announcePacket, sizeof(announce_gamepad));
            memcpy(outgoingXGIP.getData(), &now, 3);
            uint8_t *packet = outgoingXGIP.generatePacket();
            queue_xbone_report(packet, outgoingXGIP.getPacketLength());
            xboneDriverState = EMU_WAIT;
        }
        break;
    case EMU_SEND_DESCRIPTOR:
        break;
    case EMU_SETUP_AUTH:
        if (!auth_packet_seen && (now - auth_setup_time) > AUTH_START_TIMEOUT)
        {
            printf("xb1 host no auth, skip\r\n");
            xboneDriverState = XboxOneDriverState::EMU_AUTH_DONE;
            auth_completed = true;
            auth_broker.set_auth_completed(ModeXboxOne, true);
        }
        break;
    case EMU_AUTH_DONE:
    case EMU_NOT_READY:
    default:
        break;
    };

    XboxOneGamepad_Data_t *xboneReport = (XboxOneGamepad_Data_t *)epin_buf;

    // No input until auth is ready. A wheel sends idle reports while it runs, which the console needs
    if (auth_completed == false)
    {
        if (subtype == Wheel && xboneDriverState == EMU_SETUP_AUTH && report_queue_count == 0)
        {
            XboxOneWheel_Data_t idle = {};
            xbox_one_wheel_rest(idle);
            outgoingXGIP.reset();
            outgoingXGIP.setAttributes(GIP_INPUT_REPORT, last_report_counter, 0, 0, 0);
            outgoingXGIP.setData((uint8_t *)&idle, sizeof(idle));
            uint8_t *packet = outgoingXGIP.generatePacket();
            send_xbone_usb(packet, outgoingXGIP.getPacketLength());
        }
        return;
    }
    if (wheel_capabilities_due && now - wheel_app_event_time > WHEEL_CAPABILITIES_DELAY)
    {
        wheel_capabilities_due = false;
        queue_wheel_capabilities();
    }

    if (is_legacy_adapter())
    {
        Profile *legacy_players[MAX_LEGACY_PLAYERS];
        // With the gamepad descriptor, Rock Band 4 asks for device info and disconnects whenever it gains focus, so
        // they would otherwise only reach whatever else does have focus, eg Guitar Hero Live
        bool wla_layout = legacy_wla_layout();
        size_t count = wla_layout ? players(legacy_players, MAX_LEGACY_PLAYERS, true) : 0;
        for (size_t i = 0; wla_layout && i < MAX_LEGACY_PLAYERS; i++)
        {
            bool should_be_connected = (i < count);
            if (should_be_connected)
            {
                SubType subtype = legacy_players[i]->subtype;
                if (!legacy_connected[i])
                {
                    legacy_connected[i] = true;
                    legacy_subtypes[i] = subtype;
                    legacy_report_valid[i] = false;
                    send_legacy_device_info((uint8_t)i, subtype);
                }
                else if (legacy_subtypes[i] != subtype)
                {
                    send_legacy_disconnection((uint8_t)i);
                    legacy_subtypes[i] = subtype;
                    legacy_report_valid[i] = false;
                    memset(legacy_last_report[i], 0, sizeof(legacy_last_report[i]));
                    send_legacy_device_info((uint8_t)i, subtype);
                }
            }
            else if (legacy_connected[i])
            {
                legacy_connected[i] = false;
                send_legacy_disconnection((uint8_t)i);
                legacy_report_valid[i] = false;
                memset(legacy_last_report[i], 0, sizeof(legacy_last_report[i]));
            }
        }
        process_legacy_adapter(full_poll, send_events);
        return;
    }

    // Send Keep-Alive every 15 seconds
    if ((now - keep_alive_timer) > XBONE_KEEPALIVE_TIMER)
    {
        outgoingXGIP.reset();
        outgoingXGIP.setAttributes(GIP_KEEPALIVE, global_sequence, 1, 0, 0);
        outgoingXGIP.setData(xb1_keep_alive, sizeof(xb1_keep_alive));
        uint8_t *packet = outgoingXGIP.generatePacket();
        queue_xbone_report(packet, outgoingXGIP.getPacketLength());
        keep_alive_timer = now;
        global_sequence++;
        if (global_sequence == 0)
            global_sequence = 1;
        return;
    }
    if (is_portal())
    {
        // Nothing but the portal's messages, which are already sent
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
    memset(epin_buf, 0, input_report_length);
    xboneReportSize = input_report_length;
    if (subtype == Wheel && !is_legacy_adapter())
    {
        xbox_one_wheel_rest(*(XboxOneWheel_Data_t *)epin_buf);
    }

    Profile *player;
    bool has_player = players(&player, 1);
    for (const auto &profile : profiles)
    {
        // A profile held up by auth would otherwise write its idle inputs over the one that reports
        if (!has_player || profile.get() == player)
        {
            for (const auto &mapping : profile->mappings)
            {
                mapping->update(full_poll, send_events);
                if (m_player_matches_identity)
                {
                    mapping->update_xboxone(epin_buf);
                }
            }
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }
    }
    // Guitar Hero Live guitars use a PS3 style report, where this bit is Black 1 rather than guide
    bool has_guide = subtype != LiveGuitar;
    // Virtual Keycode Triggered (Pressed or Released)
    if (has_guide && xb1_guide_pressed != xboneReport->guide)
    {
        xb1_guide_pressed = xboneReport->guide;
        global_sequence++; // will rollover
        if (global_sequence == 0)
            global_sequence = 1;
        outgoingXGIP.reset();
        outgoingXGIP.setAttributes(GIP_VIRTUAL_KEYCODE, global_sequence, 1, 0, 0);
        if (xb1_guide_pressed)
        {
            outgoingXGIP.setData(xb1_guide_on, sizeof(xb1_guide_on));
        }
        else
        {
            outgoingXGIP.setData(xb1_guide_off, sizeof(xb1_guide_off));
        }
        uint8_t *packet = outgoingXGIP.generatePacket();
        queue_xbone_report(packet, outgoingXGIP.getPacketLength());
        return;
    }
    // this was set temporarily to make things easier for mapping, so don't actually send it
    if (has_guide)
    {
        xboneReport->guide = false;
    }
    // We changed inputs since generating our last report, increment last report counter (but don't update until success)
    if (memcmp(last_report, epin_buf, xboneReportSize) != 0)
    {
        outgoingXGIP.reset();
        // Guitar Hero Live guitars send their guitar state as 0x21; 0x20 is the navigation report
        outgoingXGIP.setAttributes(subtype == LiveGuitar ? GHL_HID_REPORT : GIP_INPUT_REPORT, last_report_counter, 0, 0, 0);
        outgoingXGIP.setData(epin_buf, xboneReportSize);
        uint8_t *test = outgoingXGIP.generatePacket();
        // don't put things in the queue here otherwise we will fill it pretty quick!
        if (send_xbone_usb(test, outgoingXGIP.getPacketLength()))
        {
            if (subtype == LiveGuitar)
            {
                XONE_TRACE(xone_debug.ghl_input_sent++);
            }
            memcpy(last_report, epin_buf, xboneReportSize);
            last_report_counter++; // will rollover
            if (last_report_counter == 0)
                last_report_counter = 1;
        }
    }
}

void XboxOneGamepadDevice::queue_wheel_capabilities()
{
    outgoingXGIP.reset();
    outgoingXGIP.setAttributes(0x21, wheel_capabilities_sequence, 0, 0, 0);
    outgoingXGIP.setData(xbox_one_wheel_capabilities, sizeof(xbox_one_wheel_capabilities));
    uint8_t *packet = outgoingXGIP.generatePacket();
    queue_xbone_report(packet, outgoingXGIP.getPacketLength());
    wheel_capabilities_sequence++;
    if (wheel_capabilities_sequence == 0)
        wheel_capabilities_sequence = 1;
}

size_t XboxOneGamepadDevice::compatible_section_descriptor(uint8_t *dest, size_t remaining)
{
    OS_COMPATIBLE_SECTION section = {
        FirstInterfaceNumber : interface_id,
        Reserved : 0x00,
        CompatibleID : "XGIP10",
        SubCompatibleID : {0},
        Reserved2 : {0}
    };
    assert(sizeof(section) <= remaining);
    memcpy(dest, &section, sizeof(section));
    return sizeof(section);
}

size_t XboxOneGamepadDevice::config_descriptor(uint8_t *dest, size_t remaining)
{
    uint8_t desc[] = {TUD_XONE_GAMEPAD_DESCRIPTOR(interface_id, m_epin, m_epout)};
    assert(sizeof(desc) <= remaining);
    memcpy(dest, desc, sizeof(desc));
    if (!portal_audio())
    {
        return sizeof(desc);
    }
    // clang-format off
    const uint8_t audio[] = {
        9, TUSB_DESC_INTERFACE, (uint8_t)(interface_id + 1), 0, 0, 0xff, 0x47, 0xd0, 0,
        9, TUSB_DESC_INTERFACE, (uint8_t)(interface_id + 1), 1, 2, 0xff, 0x47, 0xd0, 0,
        7, TUSB_DESC_ENDPOINT, m_audio_epout, TUSB_XFER_ISOCHRONOUS, U16_TO_U8S_LE(SKYLANDERS_GIP_AUDIO_EP_SIZE), 1,
        7, TUSB_DESC_ENDPOINT, m_audio_epin, TUSB_XFER_ISOCHRONOUS, U16_TO_U8S_LE(SKYLANDERS_GIP_AUDIO_EP_SIZE), 1,
    };
    // clang-format on
    assert(sizeof(desc) + sizeof(audio) <= remaining);
    memcpy(dest + sizeof(desc), audio, sizeof(audio));
    return sizeof(desc) + sizeof(audio);
}

size_t XboxOneGamepadDevice::device_name(uint8_t idx, char *desc)
{
    return 0;
}

void XboxOneGamepadDevice::device_descriptor(tusb_desc_device_t *desc)
{
    if (is_legacy_adapter())
    {
        desc->idVendor = MAD_CATZ_VID;
        desc->idProduct = XBOX_ONE_RB_LEGACY_ADAPTER_PID;
    }
    else if (subtype == Gamepad)
    {
        desc->idVendor = XBOX_ONE_CONTROLLER_VID;
        desc->idProduct = XBOX_ONE_CONTROLLER_PID;
    }
    else if (subtype == Wheel)
    {
        desc->idVendor = LOGITECH_VID;
        desc->idProduct = LOGITECH_G920_PID;
        desc->bcdDevice = 0x9601;
    }
    else if (subtype == Skylanders)
    {
        desc->idVendor = XBOX_REDOCTANE_VID;
        desc->idProduct = XBOX_ONE_SKYLANDERS_PID;
        if (portal_audio())
        {
            desc->idProduct = XBOX_ONE_SKYLANDERS_AUDIO_PID;
            desc->bcdDevice = XBOX_ONE_SKYLANDERS_AUDIO_VERSION;
        }
    }
    else if (is_toy_portal(subtype))
    {
        desc->idVendor = PDP_VID;
        desc->idProduct = subtype == DisneyInfinity ? XBOX_ONE_DISNEY_INFINITY_PID : XBOX_ONE_LEGO_DIMENSIONS_PID;
        desc->bcdDevice = 0x0100;
    }
    else
    {
        desc->idVendor = MAD_CATZ_VID;
        desc->idProduct = XBOX_ONE_CONTROLLER_PID;
    }
    desc->bDeviceClass = 0xff;
    desc->bDeviceSubClass = 0x47;
    desc->bDeviceProtocol = 0xd0;
}

void XboxOneGamepadDevice::send_legacy_device_info(uint8_t user_index, SubType subtype)
{
    GipLegacyWirelessDeviceType dev_type = get_legacy_wireless_device_type(subtype);
    GipLegacyWirelessDeviceInfo_t info = {};
    info.user_index = user_index;
    info.device_type = static_cast<uint8_t>(dev_type);
    info.unk = 0x00;

    uint16_t data_len = 0;
    if (dev_type == GipLegacyWirelessDeviceType::Guitar)
    {
        if (subtype == GuitarHeroGuitar)
        {
            info.xinput_subtype = 0x87;
            info.vendor_id = __builtin_bswap16(XBOX_REDOCTANE_VID);
        }
        else
        {
            info.xinput_subtype = 0x06;
            info.vendor_id = __builtin_bswap16(HARMONIX_VID);
        }
        const uint16_t name[] = {'g', 'u', 'i', 't', 'a', 'r'};
        memcpy(info.name, name, sizeof(name));
        data_len = 18; // 6 header bytes + 12 name bytes
    }
    else if (dev_type == GipLegacyWirelessDeviceType::Drums)
    {
        info.xinput_subtype = 0x88;
        const uint16_t name[] = {'d', 'r', 'u', 'm', 's'};
        memcpy(info.name, name, sizeof(name));
        data_len = 16; // 6 header bytes + 10 name bytes
        info.vendor_id = __builtin_bswap16(HARMONIX_VID);
    }

    global_sequence++;
    if (global_sequence == 0)
        global_sequence = 1;

    uint8_t packet[sizeof(GipHeader_t) + sizeof(GipLegacyWirelessDeviceInfo_t)];
    GipHeader_t *hdr = (GipHeader_t *)packet;
    hdr->command = GIP_LEGACY_DEVICE_INFO;
    hdr->client = 0;
    hdr->needsAck = 0;
    hdr->internal = 0;
    hdr->chunkStart = 0;
    hdr->chunked = 0;
    hdr->sequence = global_sequence;
    hdr->length = (uint8_t)data_len;
    memcpy(packet + sizeof(GipHeader_t), &info, data_len);

    queue_xbone_report(packet, sizeof(GipHeader_t) + data_len);
}

void XboxOneGamepadDevice::send_legacy_disconnection(uint8_t user_index)
{
    global_sequence++;
    if (global_sequence == 0)
        global_sequence = 1;

    uint8_t packet[sizeof(GipHeader_t) + sizeof(GipLegacyWirelessDisconnect_t)];
    GipHeader_t *hdr = (GipHeader_t *)packet;
    hdr->command = GIP_LEGACY_DISCONNECT;
    hdr->client = 0;
    hdr->needsAck = 0;
    hdr->internal = 0;
    hdr->chunkStart = 0;
    hdr->chunked = 0;
    hdr->sequence = global_sequence;
    hdr->length = sizeof(GipLegacyWirelessDisconnect_t);
    packet[sizeof(GipHeader_t)] = user_index;

    queue_xbone_report(packet, sizeof(packet));
    printf("xb1 legacy disconn user=%d\n", user_index);

    // With the gamepad descriptor, GameInput on Xbox drops everything but 0x20 reports, so the disconnect is
    // repeated in-band. Queued so it stays in order with device info and disconnects
    if (legacy_gamepad())
    {
        GipLegacyWirelessReport_t empty = {};
        empty.user_index = user_index;
        empty.device_type = static_cast<uint8_t>(GipLegacyWirelessDeviceType::Empty);

        outgoingXGIP.reset();
        outgoingXGIP.setAttributes(GIP_INPUT_REPORT, legacy_report_counter[user_index], 0, 0, 0);
        outgoingXGIP.setData((const uint8_t *)&empty, sizeof(empty));
        uint8_t *empty_packet = outgoingXGIP.generatePacket();
        queue_xbone_report(empty_packet, outgoingXGIP.getPacketLength());
        legacy_report_counter[user_index]++;
        if (legacy_report_counter[user_index] == 0)
            legacy_report_counter[user_index] = 1;
    }
}

bool XboxOneGamepadDevice::send_legacy_ghl_report(uint8_t (&profile_buf)[sizeof(XboxOneRockBandGuitar_Data_t)], uint8_t &counter, bool ghl_navigation)
{
    static_assert(sizeof(XboxOneGHLGuitar_Data_t) <= sizeof(profile_buf));
    auto &guitar = reinterpret_cast<XboxOneGHLGuitar_Data_t *>(profile_buf)->report;
    const bool up = guitar.dpadUp && !guitar.dpadDown;
    const bool down = guitar.dpadDown && !guitar.dpadUp;
    const bool left = guitar.dpadLeft && !guitar.dpadRight;
    const bool right = guitar.dpadRight && !guitar.dpadLeft;
    profile_buf[2] = up      ? (right ? 1 : left ? 7
                                                 : 0)
                     : down  ? (right ? 3 : left ? 5
                                                 : 4)
                     : right ? 2
                     : left  ? 6
                             : 0x0f;
    guitar.tilt2 = guitar.tilt == 0 ? 0x00 : guitar.tilt >= 0xff ? 0xff
                                                                 : 0x80;
    guitar.unused4[0] = guitar.tilt2 == 0x80 ? 0x180 : 0x200;
    guitar.unused4[1] = 0x200;
    guitar.unused4[2] = 0x200;
    if (!report_queue_count && (!ghl_navigation || !legacy_ghl_navigation_pending))
    {
        outgoingXGIP.reset();
        outgoingXGIP.setAttributes(GHL_HID_REPORT, counter, 0, 0, 0);
        outgoingXGIP.setData(profile_buf, sizeof(XboxOneGHLGuitar_Data_t));
        uint8_t *packet = outgoingXGIP.generatePacket();
        if (send_xbone_usb(packet, outgoingXGIP.getPacketLength()))
        {
            XONE_TRACE(xone_debug.ghl_input_sent++);
            memcpy(legacy_ghl_last_report, profile_buf, sizeof(legacy_ghl_last_report));
            legacy_ghl_report_valid = true;
            counter++;
            if (counter == 0)
                counter = 1;
            // Give navigation the next available transfer even if guitar inputs keep changing.
            legacy_ghl_navigation_pending = ghl_navigation;
            return true;
        }
    }
    return false;
}

void XboxOneGamepadDevice::process_legacy_adapter(bool full_poll, bool send_events)
{
    uint32_t now = to_ms_since_boot(get_absolute_time());

    // Send Keep-Alive every 15 seconds
    if ((now - keep_alive_timer) > XBONE_KEEPALIVE_TIMER)
    {
        outgoingXGIP.reset();
        outgoingXGIP.setAttributes(GIP_KEEPALIVE, global_sequence, 1, 0, 0);
        outgoingXGIP.setData(xb1_keep_alive, sizeof(xb1_keep_alive));
        uint8_t *packet = outgoingXGIP.generatePacket();
        queue_xbone_report(packet, outgoingXGIP.getPacketLength());
        keep_alive_timer = now;
        global_sequence++;
        if (global_sequence == 0)
            global_sequence = 1;
        return;
    }

    const bool wla_layout = legacy_wla_layout();
    const bool gamepad_enabled = legacy_gamepad();
    Profile *legacy_players[MAX_LEGACY_PLAYERS];
    size_t num_profiles = 0;
    if (legacy_game_active)
    {
        num_profiles = players(legacy_players, MAX_LEGACY_PLAYERS, true);
    }
    else if (!gamepad_enabled)
    {
        // Keep RB4 instruments at slots 0..count-1 matching GIP_LEGACY_DEVICE_INFO, while still polling
        // gamepads / LiveGuitar for NavigationController input outside of Rock Band 4.
        num_profiles = players(legacy_players, MAX_LEGACY_PLAYERS, true);
        for (const auto &profile : profiles)
        {
            if (num_profiles < MAX_LEGACY_PLAYERS && !profile->xbox_one_auth_held &&
                !is_guitar_subtype(profile->subtype) && !is_drum_subtype(profile->subtype))
            {
                legacy_players[num_profiles++] = profile.get();
            }
        }
    }
    else
    {
        num_profiles = players(legacy_players, MAX_LEGACY_PLAYERS, false);
    }
    for (const auto &profile : profiles)
    {
        bool active = false;
        for (size_t i = 0; i < num_profiles; i++)
        {
            if (legacy_players[i] == profile.get())
            {
                active = true;
                break;
            }
        }
        if (!active)
        {
            if (!profile->xbox_one_auth_held)
            {
                for (const auto &mapping : profile->mappings)
                {
                    mapping->update(full_poll, send_events);
                }
            }
            for (const auto &led : profile->leds)
            {
                led->update(full_poll, send_events);
            }
        }
    }
    if (num_profiles == 0)
    {
        return;
    }

    // Round-robin starting player for fair bandwidth across players
    legacy_poll_start_player = (legacy_poll_start_player + 1) % num_profiles;

    for (size_t p = 0; p < num_profiles; p++)
    {
        size_t i = (legacy_poll_start_player + p) % num_profiles;
        Profile *profile = legacy_players[i];
        bool is_drums = is_drum_subtype(profile->subtype);
        bool is_wla_instrument = is_drums || is_guitar_subtype(profile->subtype);
        bool is_gamepad = !is_wla_instrument;
        bool ghl_navigation = profile->subtype == LiveGuitar;

        // Buffer to accumulate mapping outputs for this profile
        uint8_t profile_buf[sizeof(XboxOneRockBandGuitar_Data_t)] = {};
        XboxOneGHLGuitar_Data_t navigation_buf = {};
        if (profile->subtype == LiveGuitar)
        {
            auto &guitar = reinterpret_cast<XboxOneGHLGuitar_Data_t *>(profile_buf)->report;
            guitar.strumBar = 0x80;
            guitar.whammy = 0x80;
            guitar.tilt = 0x80;
        }
        navigation_buf.report.strumBar = 0x80;

        for (const auto &mapping : profile->mappings)
        {
            mapping->update(full_poll, send_events);
            if (m_player_matches_identity)
            {
                if (ghl_navigation)
                {
                    // Common buttons must use the same PS3 layout as the six-fret mappings.
                    mapping->update_ps3(reinterpret_cast<uint8_t *>(&navigation_buf));
                }
                if (!ghl_navigation || legacy_ghl_active)
                {
                    mapping->update_xboxone(profile_buf);
                }
            }
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }

        if (ghl_navigation && legacy_ghl_active)
        {
            send_legacy_ghl_report(profile_buf, legacy_report_counter[i], true);
        }

        if (ghl_navigation)
        {
            const auto &guitar = navigation_buf.report;
            XboxOneGamepad_Data_t navigation = {};
            navigation.a = guitar.a;
            navigation.b = guitar.b;
            navigation.x = guitar.x;
            navigation.y = guitar.y;
            navigation.start = guitar.start;
            navigation.back = guitar.back;
            navigation.guide = guitar.guide;
            navigation.dpadUp = guitar.dpadUp;
            navigation.dpadDown = guitar.dpadDown;
            navigation.dpadLeft = guitar.dpadLeft;
            navigation.dpadRight = guitar.dpadRight;
            navigation.leftStickY = guitar.strumBar < 0x80 ? INT16_MAX : guitar.strumBar > 0x80 ? INT16_MIN
                                                                                                : 0;
            static_assert(sizeof(navigation) <= sizeof(profile_buf));
            memset(profile_buf, 0, sizeof(profile_buf));
            memcpy(profile_buf, &navigation, sizeof(navigation));
        }

        XboxOneGamepad_Data_t *gp = (XboxOneGamepad_Data_t *)profile_buf;

        // Virtual Keycode Triggered (Pressed or Released)
        if (legacy_guide_pressed[i] != gp->guide)
        {
            legacy_guide_pressed[i] = gp->guide;
            global_sequence++;
            if (global_sequence == 0)
                global_sequence = 1;
            outgoingXGIP.reset();
            outgoingXGIP.setAttributes(GIP_VIRTUAL_KEYCODE, global_sequence, 1, 0, 0);
            if (legacy_guide_pressed[i])
            {
                outgoingXGIP.setData(xb1_guide_on, sizeof(xb1_guide_on));
            }
            else
            {
                outgoingXGIP.setData(xb1_guide_off, sizeof(xb1_guide_off));
            }
            uint8_t *packet = outgoingXGIP.generatePacket();
            queue_xbone_report(packet, outgoingXGIP.getPacketLength());
        }
        gp->guide = 0; // Clear guide bit from buttons

        // Build 14-byte legacy wireless report
        GipLegacyWirelessReport_t legacy_report = {};
        uint16_t buttons = *(uint16_t *)profile_buf;
        legacy_report.buttons = buttons;

        if (wla_layout && is_wla_instrument)
        {
            legacy_report.user_index = (uint8_t)i;
            legacy_report.device_type = static_cast<uint8_t>(get_legacy_wireless_device_type(profile->subtype));
            if (is_drums)
            {
                memcpy(legacy_report.drums_data, profile_buf, sizeof(legacy_report.drums_data));
            }
            else
            {
                memcpy(legacy_report.guitar_data, profile_buf, sizeof(legacy_report.guitar_data));
            }
        }
        else if (!wla_layout && gamepad_enabled && (is_gamepad || ghl_navigation))
        {
            // Outside of RB4 with Windows.Xbox.Input.Gamepad, copy triggers and sticks too. Without the
            // gamepad descriptor, non-instruments send buttons only for Windows.Xbox.Input.NavigationController,
            // keeping bytes 2..13 zero so device_type stays 0.
            static_assert(sizeof(legacy_report) == offsetof(XboxOneGamepad_Data_t, consoleFunctions));
            memcpy(&legacy_report, profile_buf, sizeof(legacy_report));
        }

        // Send report if inputs changed. Device info and disconnects are queued, and input mustn't overtake them,
        // or a game sees input for a slot it doesn't know about yet
        if (report_queue_count == 0 &&
            (!legacy_report_valid[i] || memcmp(legacy_last_report[i], &legacy_report, sizeof(legacy_report)) != 0))
        {
            outgoingXGIP.reset();
            outgoingXGIP.setAttributes(GIP_INPUT_REPORT, legacy_report_counter[i], 0, 0, 0);
            outgoingXGIP.setData((const uint8_t *)&legacy_report, sizeof(legacy_report));
            uint8_t *packet = outgoingXGIP.generatePacket();
            if (send_xbone_usb(packet, outgoingXGIP.getPacketLength()))
            {
                memcpy(legacy_last_report[i], &legacy_report, sizeof(legacy_report));
                legacy_report_valid[i] = true;
                if (ghl_navigation)
                    legacy_ghl_navigation_pending = false;
                legacy_report_counter[i]++;
                if (legacy_report_counter[i] == 0)
                    legacy_report_counter[i] = 1;
                // Endpoint is busy for this USB frame, break to next poll
                break;
            }
        }
        else if (ghl_navigation && report_queue_count == 0)
        {
            legacy_ghl_navigation_pending = false;
        }
    }
}