#include "bootsel_pairing.h"
#include <pb_decode.h>
#include <pb_encode.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <memory>
#include "main.hpp"
#include "config/config.hpp"
#include "managers/config_manager.hpp"
#include "managers/profile_manager.hpp"
#include "managers/device_manager.hpp"
#include "managers/inactivity_manager.hpp"
#include "config/device_gate.hpp"

#include "config.pb.h"
#include "pico/stdlib.h"
#include "config/FlashPROM.h"
#include "config/flash_chip.h"
#include "CRC32.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/adc.h"
#include "hardware/pwm.h"
#include "config/config.hpp"
#include "devices/debug.hpp"
#include "common/tusb_types.h"
#include "device/usbd_pvt.h"
#include "hardware/structs/usb.h"
#include "emulation/usb/gh_arcade_device.h"
#include "emulation/usb/xinput_device.h"
#include "emulation/usb/xone_device.h"
#include "emulation/usb/ogxbox_device.h"
#include "emulation/usb/hid_device.h"
#include "emulation/usb/ps3_device.h"
#include "emulation/usb/ps4_device.h"
#include "uart.hpp"
#include "protocols/hid.hpp"
#include "main.hpp"
#include "utils.h"
#include "hardware/uart.h"
#include "pico/bootrom.h"
#include "tusb.h"
#include "device/dcd.h"
#include "device/usbd_pvt.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "common/tusb_types.h"
#include "pio_usb.h"
#include "pico/stdio/driver.h"
#include <pico/cyw43_arch.h>

#include "emulation/usb/usb_descriptors.h"
#include "emulation/usb/usb_host_presence.hpp"
#include "emulation/bt/bt_config_service.h"
#include <pico_fota_bootloader/core.h>
#include "ring_buffer.h"
#include "hci.h"
#include "devices/bt/bluetooth_stack.hpp"
#include "devices/usb_hub_output.hpp"
#include "usb/pio_hub/pio_usb_hub.hpp"
#include "usb/auth_broker.h"
#include "secondary_pico.hpp"

// std::terminate's default handler prints the demangled type of whatever was thrown, which links in
// libstdc++'s demangler (~35KB of flash). Exceptions are off, so just stop
namespace __gnu_cxx
{
void __verbose_terminate_handler()
{
    panic("terminate");
}
}

// The std containers report errors through these, and libstdc++'s versions throw, which links in the
// whole exception runtime (the unwinder, personality routine and unwind tables, ~11KB of flash).
// With exceptions off a throw ends in terminate anyway, so stop here instead
namespace std
{
void __throw_length_error(const char *)
{
    panic("terminate");
}
void __throw_bad_alloc()
{
    panic("terminate");
}
void __throw_bad_array_new_length()
{
    panic("terminate");
}
void __throw_bad_function_call()
{
    panic("terminate");
}
}

// libstdc++'s catches std::bad_alloc, which also needs the exception runtime. std::stable_partition
// uses it for a temporary buffer, and does without one when this returns nullptr
void *operator new(size_t size, const std::nothrow_t &) noexcept
{
    return malloc(size);
}

// libstdc++'s RTTI support (which std::make_shared uses) has unwind tables naming these personality
// routines, which would link in the unwinder. Nothing unwinds with exceptions off, so they never run
extern "C" void __aeabi_unwind_cpp_pr0()
{
    panic("terminate");
}
extern "C" void __aeabi_unwind_cpp_pr1()
{
    panic("terminate");
}
extern "C" void __aeabi_unwind_cpp_pr2()
{
    panic("terminate");
}

// std::make_shared only falls back to this when the tag's address doesn't match, which it always does without
// RTTI. libstdc++'s version links in the type_info classes
bool std::_Sp_make_shared_tag::_S_eq(const std::type_info &) noexcept
{
    return false;
}

// newlib's goes through raise, which links in its signal handling
extern "C" __attribute__((used, noreturn)) void abort(void)
{
    panic("abort");
}

// newlib's is over 1KB, for searching long strings quickly. We only look for names in names
extern "C" __attribute__((used)) char *strstr(const char *haystack, const char *needle)
{
    const size_t len = strlen(needle);
    for (;; haystack++)
    {
        if (!strncmp(haystack, needle, len))
        {
            return const_cast<char *>(haystack);
        }
        if (!*haystack)
        {
            return nullptr;
        }
    }
}
class HidConsoleBridge
{
public:
    static constexpr size_t max_packets_per_flush = 4;

    static HidConsoleBridge &instance()
    {
        static HidConsoleBridge bridge;
        return bridge;
    }

    void init()
    {
        ring_buffer_init(&m_buffer, m_buffer_storage, sizeof(m_buffer_storage), 0);
        m_initialized = true;
    }

    void enable()
    {
        stdio_set_driver_enabled(&m_driver, true);
    }

    void disable()
    {
        stdio_set_driver_enabled(&m_driver, false);
    }

    void write(const char *buf, int len)
    {
        if (!m_initialized)
        {
            return;
        }
        ring_buffer_push_unsafe(&m_buffer, buf, len);
    }

    void flush()
    {
        auto &config_mgr = ConfigManager::instance();
        if (!m_initialized || !can_send() || config_mgr.is_reloading() || config_mgr.is_working())
        {
            return;
        }
        size_t packets_sent = 0;
        // Only queue into free slots; never wait on the PC, as that stalls tuh_task().
        while (packets_sent < max_packets_per_flush && !ring_buffer_is_empty_unsafe(&m_buffer) && HIDConfigDevice::has_event_space())
        {
            tu_memclr(m_event.event.console.data, sizeof(m_event.event.console.data));
            ring_buffer_pop_unsafe(&m_buffer, m_event.event.console.data, sizeof(m_event.event.console.data) - 1);
            HIDConfigDevice::send_event(m_event, false);
            packets_sent++;
        }
    }

private:
    HidConsoleBridge() = default;

    static void out_chars(const char *buf, int len)
    {
        instance().write(buf, len);
    }

    static void out_flush()
    {
        instance().flush();
    }

    static int in_chars(char *buf, int len)
    {
        return 0;
    }

    static void set_chars_available_callback(void (*fn)(void *), void *param)
    {
    }

    static bool can_send()
    {
        return !HIDConfigDevice::tool_closed();
    }

    proto_Event m_event = {which_event : proto_Event_console_tag, event : {console : {data : {}}}};
    ring_buffer_t m_buffer;
    char m_buffer_storage[1024];
    bool m_initialized = false;
    stdio_driver_t m_driver = {
        .out_chars = out_chars,
        .out_flush = out_flush,
        .in_chars = in_chars,
        .set_chars_available_callback = set_chars_available_callback,
        .next = nullptr,
        .last_ended_with_cr = true,
        .crlf_enabled = true};
};

bool mode_recently_changed()
{
    return ConfigManager::instance().mode_recently_changed(millis());
}

// Config chunks arrive back to back, so a gap this long means the tool isn't going to finish
static constexpr uint32_t CONFIG_WRITE_STALL_MS = 2000;
// tud_deinit drops the pull-up and resets USBCTRL, so dcd_init's warm restart detach doesn't apply to a
// reinit. Stay detached long enough for the host to see the port go empty (hubs poll their status endpoint
// every ~256ms), otherwise Windows can process the new device's arrival before the old one's removal and
// end up with the previous set of gamepads
static constexpr uint32_t USB_REINIT_DETACH_MS = 300;
static bool reattach_pending = false;
static uint32_t reattach_at = 0;

// Kept out of reload_config, so the event isn't on the stack while the config loads
static void __noinline send_reload_event()
{
    proto_Event event = {which_event : proto_Event_reload_tag, event : {reload : {}}};
    HIDConfigDevice::send_event(event, true);
    // The reload may reinit the device stack, which would discard anything still queued
    HIDConfigDevice::flush_events(100000);
}

static void __noinline send_loaded_event()
{
    proto_Event event = {which_event : proto_Event_loaded_tag, event : {loaded : {}}};
    HIDConfigDevice::send_event(event, true);
}

// Reloads the config once it has changed, returning true if it did. This is called straight from
// the main loop with as little as possible on the stack, as decoding deeply nested inputs (eg a
// toggle of a shortcut) recurses through nanopb and needs most of core 0's stack.
static bool __noinline reload_config()
{
    auto &config_mgr = ConfigManager::instance();
    if (config_mgr.is_working() || !config_mgr.should_reinit(millis()))
    {
        return false;
    }
    if (!HIDConfigDevice::tool_closed())
    {
        send_reload_event();
    }
    // Sending the event services USB, which can accept the first firmware packet.
    if (config_mgr.is_updating_firmware())
    {
        return false;
    }
    config_mgr.begin_reinit();
    load();
    config_mgr.finish_reinit(millis());
    // Re-enumerating drops the tool, which then reconnects and reads everything again. Otherwise it
    // has to be told, or it keeps showing the profiles that were active before
    if (!HIDConfigDevice::tool_closed())
    {
        send_loaded_event();
    }
    else
    {
        HIDConfigDevice::reload_missed();
    }
    return true;
}

void hid_task(void)
{
    auto &config_mgr = ConfigManager::instance();
    if (config_mgr.is_updating_firmware())
    {
        return;
    }
    uint32_t now = millis();
    if (config_mgr.is_working())
    {
        // The tool went away partway through writing a config (closed, crashed, unplugged from the PC)
        if (config_mgr.working_stalled(now, CONFIG_WRITE_STALL_MS))
        {
            printf("cfg write stalled, abandoned\r\n");
            abort_config_write();
            return;
        }
        // Over bluetooth the upload's chunks are only queued by the stack, and the tool won't send
        // the next one until the last is handled
        bt_config_service_handle_requests();
        return;
    }
    flush_pending_aux();
    if (config_mgr.take_device_stack_restart())
    {
        printf("restart dev stack\r\n");
        reinitialize_device_stack();
        return;
    }
    update();
}

void send_debug(uint8_t *data, size_t len)
{
    proto_Event event = {which_event : proto_Event_debug_tag, event : {debug : {data : {size : (pb_size_t)len}}}};
    memcpy(event.event.debug.data.bytes, data, len);
    HIDConfigDevice::send_event(event, false);
}

static void initialize_device_stack()
{
    // This covers a reattach still waiting. A config load at boot asks for one before the stack is up,
    // and doing it later would wipe what detection saw of a host that enumerated in the meantime,
    // without it enumerating again (the stack is already running, so nothing restarts), so a console
    // only told apart by timing (a Switch, a Wii) was never detected
    reattach_pending = false;
    UsbDetectionState::instance().restart_enumeration();
    const tusb_rhport_init_t rh_init = {
        .role = TUSB_ROLE_DEVICE,
        .speed = TUD_OPT_HIGH_SPEED ? TUSB_SPEED_HIGH : TUSB_SPEED_FULL};
    tud_rhport_init(TUD_OPT_RHPORT, &rh_init);
    // A USB hub output on the native port's pins keeps it off the bus
    UsbHubOutputDevice::native_stack_started();
    ProfileManager::instance().initialize_device_bluetooth();
}

void reinitialize_device_stack()
{
    // The hub output has the native port's pins, so there's nothing to restart, and detaching would
    // drop the hub's pull-up with it
    if (UsbHubOutputDevice::sharing_native_port())
    {
        ProfileManager::instance().finish_config_reload();
        return;
    }
    ProfileManager::instance().deinitialize_device_bluetooth();
    // The tool can't reach us while detached. Done now rather than on reattach, so its return grace
    // starts while it still counts as open, and a reload landing mid-detach doesn't wipe it
    if (!reattach_pending)
    {
        HIDConfigDevice::restart_keepalive();
    }
    tud_deinit(TUD_OPT_RHPORT);
    ProfileManager::instance().finish_config_reload();
    reattach_pending = true;
    reattach_at = millis() + USB_REINIT_DETACH_MS;
}

// Reports are gated on tud_ready(), so everything else keeps running while detached as it would before
// a host enumerates us
static void reattach_device_stack()
{
    if (reattach_pending && static_cast<int32_t>(millis() - reattach_at) >= 0)
    {
        reattach_pending = false;
        initialize_device_stack();
    }
}

// Picks the profiles again when a USB host comes or goes
static void update_usb_host_presence()
{
    uint32_t now = millis();
    // A host using the USB hub output counts too, the native port may be out of use (sharesNativePins)
    bool host_active = (tud_connected() && !tud_suspended()) || PioUsbHub::instance().host_active();
    bool vbus = false;
    bool vbus_known = BluetoothStack::instance().vbus_present(vbus, now);
    auto &presence = UsbHostPresence::instance();
    if (presence.update(host_active, vbus_known, vbus, now))
    {
        printf("usb host present=%d\r\n", presence.present());
        reload();
    }
}

// Loads the devices again when a connector gating them is plugged in or out
static void update_device_gates()
{
    if (DeviceGates::instance().poll(millis()))
    {
        printf("device gate changed\r\n");
        reload();
    }
}

bool send_timeout = false;

void update()
{
    if (ConfigManager::instance().is_updating_firmware())
    {
        return;
    }
    DeviceManager::instance().update(false, false);
    if (ConfigManager::instance().is_updating_firmware())
    {
        return;
    }
    ProfileManager::instance().update(false, false);
    if (ConfigManager::instance().is_updating_firmware())
    {
        return;
    }
    bootsel_pairing_update();
    InactivityManager::instance().tick();
}

void initDebug()
{
    HidConsoleBridge::instance().enable();
}

void deinitDebug()
{
    HidConsoleBridge::instance().disable();
}

// Core 1's stack is in main RAM rather than SCRATCH_X, so core 0's stack can use both scratch banks
static constexpr size_t CORE1_STACK_SIZE = 0x1000;
static uint32_t core1_stack[CORE1_STACK_SIZE / sizeof(uint32_t)];

void core1()
{
    // Our own flash writes keep core1 running (see flash_write_begin), but the SDK's flash_safe_execute
    // (used by btstack's flash bank via cyw43_arch_init) fails, and asserts, unless core1 can be locked out
    multicore_lockout_victim_init();
    flash_core1_loop();
}

int main()
{
    if (pfb_is_after_firmware_update())
    {
        // handle new firmare info if needed
    }
    if (pfb_is_after_rollback())
    {
        // handle performed rollback if needed
    }
    pfb_firmware_commit();
    // Before core1 starts, as it takes flash out of XIP
    detect_flash_chip_size();
    ConfigManager::instance().sync_requested_mode_to_current();
    // 1.15V is what the SDK uses for its 200MHz RP2040 preset, so this keeps us inside the rated range
    vreg_set_voltage(VREG_VOLTAGE_1_15);
    // Let the regulator settle before raising the clock, like the SDK does
    busy_wait_us(1000);
    // A multiple of 96MHz, so PIO-USB's 48MHz TX and 96MHz RX clocks divide evenly. A fractional divider
    // jitters every bit edge, which some devices (like the 360 wireless receiver) seem sensitive to
    set_sys_clock_khz(192000, true);
    multicore_launch_core1_with_stack(core1, core1_stack, sizeof(core1_stack));
    adc_init();
    HidConsoleBridge::instance().init();
    EEPROM.start();
    adopt_config_from_old_layout();
    if (!load())
    {
        // Run from an empty config, without writing it over what's stored
        load_empty();
        // load();
    }
    if (is_secondary_pico_mode())
    {
        printf("secondary pico mode\r\n");
        secondary_pico_coprocessor_loop();
    }
    printf("init1 %d\r\n", ConfigManager::instance().get_current_mode());
    HIDConfigDevice::restart_keepalive();
    initialize_device_stack();
    ConfigManager::instance().finish_reinit(millis());

    while (1)
    {
        reattach_device_stack();
        tud_task(); // tinyusb device task
        tuh_task();
        auth_broker.task();
        bt_config_service_handle_requests();
        HIDConfigDevice::check_firmware_update_timeout();
        HIDConfigDevice::tear_down_for_firmware_update();
        if (ConfigManager::instance().is_updating_firmware())
        {
            HidConsoleBridge::instance().flush();
            BluetoothStack::instance().tick();
            continue;
        }
        update_usb_host_presence();
        update_device_gates();
        if (!reload_config())
        {
            hid_task();
        }
        HidConsoleBridge::instance().flush();
        if (!ConfigManager::instance().is_updating_firmware())
        {
            EEPROM.tick();
        }
        BluetoothStack::instance().tick();
    }
    return 0;
}