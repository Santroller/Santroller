#include "devices/bt/bluetooth_stack.hpp"
#include "devices/bt/bluetooth_status.hpp"
#include "devices/bluetooth.hpp"

#include <pico/cyw43_arch.h>
#include "hardware/gpio.h"
#include "hardware/watchdog.h"
#include "devices/pins.hpp"
#include "pico/cyw43_driver.h"
#include "hardware/structs/pads_bank0.h"
#include <pico/async_context_poll.h>
#include "pico/btstack_run_loop_async_context.h"

#include "btstack.h"
#ifdef BT_HCI_DUMP
#include "hci_dump_embedded_stdout.h"
#endif
#include <string.h>
#include <stdio.h>
#include "devices/bt/bt_classic_rx.hpp"
#include "devices/bt/ble_rx.hpp"
#include "devices/bt/bt_tlv_storage.hpp"
#include "devices/bt/usb_dongle_transport.hpp"
#include "devices/bt/usb_dongle.hpp"
#include "classic/btstack_link_key_db_tlv.h"
#include "ble/le_device_db_tlv.h"
#include "emulation/bt/bt_identity.h"
#include "radio_firmware.h"
extern "C"
{
#include "wiimote_btstack.h"
}

namespace
{
void wiimote_led_on()
{
}

// Classic Secure Connections stays off. Nothing classic we talk to needs it (Wii Remotes, DS3s and Switch
// controllers all predate it), and with it on, the CYW43 still encrypts links with E0 after a Secure
// Connections pairing, which Linux 7.3 and later drops as a downgrade ("Invalid security: Missing AES-CCM
// usage"), breaking the emulated Wii Remote. It only reaches the controller during HCI init, so it's set
// after hci_init() and before the first power on. LE pairing is separate (the Security Manager in ble_rx).
void disable_classic_secure_connections()
{
    gap_secure_connections_enable(false);
}

void wiimote_led_off()
{
}

// The CYW43's bluetooth firmware runs an AFH channel assessment every 4s (more often as master): an RSSI
// scan of all 79 channels that takes the radio off its links for ~25ms each time, so classic links stall
// periodically. It rejects the HCI commands to turn assessment off, so its interval (a u16 in 125ms ticks,
// at BT RAM 0x2025CF) is stretched over the WLAN backplane instead, where BT RAM sits at 0x19000000.
// The channel map still follows the peer's channel classification reports.
// The offsets are for CYW4343A2 001.003.016.0065 (the SDK's cyw43_btfw_43439.h): the surrounding config
// is checked first, so any other firmware is left alone. 0x7FFF (~68 min) is the largest value that
// works: 0xFFFF hangs the controller. BT RAM is reloaded with the firmware, so it's redone each power on.
constexpr uint32_t AFH_CONFIG_ADDR = 0x19000000 + 0x2025CC;
constexpr uint16_t AFH_ASSESSMENT_TICKS = 0x7FFF;
const uint8_t s_afh_config_expected[8] = {0x10, 0x20, 0x01, 0x20, 0x00, 0x0f, 0x14, 0x1a};
btstack_packet_callback_registration_t s_afh_hci_registration;

void stretch_afh_assessment()
{
    uint8_t cfg[8];
    int err = cyw43_ll_read_backplane_mem(&cyw43_state.cyw43_ll, AFH_CONFIG_ADDR, sizeof(cfg), cfg);
    if (err)
    {
        printf("bt afh read fail %d\r\n", err);
        return;
    }
    // bytes 3-4 are the interval, already stretched if the controller wasn't reset since
    bool interval_ok = (cfg[3] == 0x20 && cfg[4] == 0x00) ||
                       (cfg[3] == (AFH_ASSESSMENT_TICKS & 0xff) && cfg[4] == (AFH_ASSESSMENT_TICKS >> 8));
    if (!interval_ok || memcmp(cfg, s_afh_config_expected, 3) != 0 ||
        memcmp(cfg + 5, s_afh_config_expected + 5, 3) != 0)
    {
        printf("bt afh unknown fw %02x%02x%02x%02x%02x%02x%02x%02x\r\n", cfg[0], cfg[1], cfg[2], cfg[3], cfg[4],
               cfg[5], cfg[6], cfg[7]);
        return;
    }
    cfg[3] = AFH_ASSESSMENT_TICKS & 0xff;
    cfg[4] = AFH_ASSESSMENT_TICKS >> 8;
    err = cyw43_ll_write_backplane_mem(&cyw43_state.cyw43_ll, AFH_CONFIG_ADDR, sizeof(cfg), cfg);
    printf("bt afh assessment stretched %d\r\n", err);
}

// runs on the CYW43's async context, which BTstack uses, so the bus is already ours
void afh_hci_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    (void)channel;
    (void)size;
    if (packet_type == HCI_EVENT_PACKET && hci_event_packet_get_type(packet) == BTSTACK_EVENT_STATE &&
        btstack_event_state_get_state(packet) == HCI_STATE_WORKING)
    {
        stretch_afh_assessment();
    }
}
}

// The context BTstack runs on: the CYW43's, or our own when using a USB bluetooth adapter
static async_context_t *s_context = nullptr;
static async_context_poll_t s_poll_context;

BtStackLock::BtStackLock() : m_context(s_context)
{
    if (m_context)
    {
        async_context_acquire_lock_blocking(m_context);
    }
}

BtStackLock::~BtStackLock()
{
    if (m_context)
    {
        async_context_release_lock(m_context);
    }
}

bool Cyw43Pins::valid() const
{
    const uint8_t pins[] = {reg_on, data, cs, clock};
    for (size_t i = 0; i < 4; i++)
    {
        if (pins[i] >= gpio_count())
        {
            return false;
        }
        for (size_t j = i + 1; j < 4; j++)
        {
            if (pins[i] == pins[j])
            {
                return false;
            }
        }
    }
    // As cyw43_pins_valid checks (with an assert in debug builds), so bad pins never reach the driver
    return (data < 32 && clock < 32) || (data >= 16 && clock >= 16);
}

bool BluetoothStack::is_cyw43_pin(uint8_t pin) const
{
    return pin == m_pins.reg_on || pin == m_pins.data || pin == m_pins.cs || pin == m_pins.clock;
}

bool BluetoothStack::set_cyw43_pins(const Cyw43Pins &pins)
{
    m_cyw43_pins_pending = false;
    if (pins == m_pins)
    {
        return true;
    }
    if (m_initialized)
    {
        m_cyw43_pins_pending = true;
        return false;
    }
    m_pins = pins;
    return true;
}

// The CYW43 driver's deinit frees its PIO and DMA but leaves the pins as it set them up: power and
// chip select driven high, the clock on the PIO with a pull-down and a stronger drive. Put them back
// to how they come out of reset
void BluetoothStack::release_cyw43_pins()
{
    const uint8_t pins[] = {m_pins.reg_on, m_pins.data, m_pins.cs, m_pins.clock};
    for (uint8_t pin : pins)
    {
        if (pin >= NUM_BANK0_GPIOS)
        {
            continue;
        }
        gpio_set_function(pin, GPIO_FUNC_NULL);
        gpio_set_dir(pin, GPIO_IN);
        gpio_put(pin, false);
        pads_bank0_hw->io[pin] = PADS_BANK0_GPIO0_RESET;
    }
}

BluetoothStack &BluetoothStack::instance()
{
    static BluetoothStack stack;
    return stack;
}

bool BluetoothStack::begin()
{
    if (m_initialized)
    {
        return true;
    }

    bool use_cyw43 = false;
#ifndef BT_FORCE_USB_DONGLE
    int cyw43_err = PICO_ERROR_INVALID_ARG;
    bool cyw43_tried = false;
    if (m_pins.valid() && !radio_fw_cyw43_present())
    {
        // Missing, or the configurator's write of it didn't finish. It can be written again over USB
        printf("bt no cyw43 fw\r\n");
    }
    else if (m_pins.valid())
    {
        uint wl_pins[CYW43_PIN_INDEX_WL_COUNT];
        wl_pins[CYW43_PIN_INDEX_WL_REG_ON] = m_pins.reg_on;
        wl_pins[CYW43_PIN_INDEX_WL_DATA_OUT] = m_pins.data;
        wl_pins[CYW43_PIN_INDEX_WL_DATA_IN] = m_pins.data;
        wl_pins[CYW43_PIN_INDEX_WL_HOST_WAKE] = m_pins.data;
        wl_pins[CYW43_PIN_INDEX_WL_CLOCK] = m_pins.clock;
        wl_pins[CYW43_PIN_INDEX_WL_CS] = m_pins.cs;
        printf("bt cyw43 on=%d data=%d cs=%d clk=%d\r\n", m_pins.reg_on, m_pins.data, m_pins.cs,
               m_pins.clock);
        cyw43_tried = true;
        cyw43_err = cyw43_set_pins_wl(wl_pins);
        if (cyw43_err == 0)
        {
            cyw43_err = cyw43_arch_init();
        }
    }
    else
    {
        printf("bt cyw43 bad pins %d %d %d %d\r\n", m_pins.reg_on, m_pins.data, m_pins.cs, m_pins.clock);
    }
    if (cyw43_err == 0)
    {
        s_context = cyw43_arch_async_context();
        {
            BtStackLock lock;
            disable_classic_secure_connections();
            s_afh_hci_registration.callback = afh_hci_handler;
            hci_add_event_handler(&s_afh_hci_registration);
            cyw43_err = hci_power_control(HCI_POWER_ON);
        }
        if (cyw43_err == 0)
        {
            use_cyw43 = true;
            m_powered = true;
        }
        else
        {
            printf("bt cyw43 hci open fail %d, use usb dongle\r\n", cyw43_err);
            {
                BtStackLock lock;
                hci_remove_event_handler(&s_afh_hci_registration);
            }
            cyw43_arch_deinit();
            s_context = nullptr;
        }
    }
    else if (cyw43_tried)
    {
        printf("bt cyw43 init fail %d\r\n", cyw43_err);
    }
    if (!use_cyw43 && m_pins.valid())
    {
        release_cyw43_pins();
        m_cyw43_pins_released = true;
    }
#endif
    if (!use_cyw43)
    {
        // Use the USB adapter when the CYW43 HCI transport is unavailable. BTstack gets its own
        // context, polled from the main loop like TinyUSB, so the two never run at the same time.
        printf(usb_dongle_present() ? "bt usb dongle\r\n"
                                    : "bt no cyw43, wait usb dongle\r\n");
        if (!async_context_poll_init_with_defaults(&s_poll_context))
        {
            printf("bt ctx create fail\r\n");
            return false;
        }
        s_context = &s_poll_context.core;
        m_usb_dongle = true;
        btstack_memory_init();
        btstack_run_loop_init(btstack_run_loop_async_context_get_instance(s_context));
        hci_init(usb_dongle_transport_instance(), NULL);
        disable_classic_secure_connections();
        // BTstack's own hardware error handling leaves HCI off, so restart it properly instead
        hci_set_hardware_error_callback(usb_dongle_hardware_error);
    }
    printf("bt stack up\r\n");
#ifdef BT_HCI_DUMP
    // very verbose, logs every HCI packet, including the controller's startup sequence
    hci_dump_init(hci_dump_embedded_stdout_get_instance());
#endif

    l2cap_init();

    // Setup persistent TLV storage for BTstack bonding
    const btstack_tlv_t *tlv_impl = BtTlvStorage::instance().btstack_tlv();
    void *tlv_context = &BtTlvStorage::instance();
    btstack_tlv_set_instance(tlv_impl, tlv_context);
    const btstack_link_key_db_t *link_key_db = btstack_link_key_db_tlv_get_instance(tlv_impl, tlv_context);
    hci_set_link_key_db(link_key_db);
    le_device_db_tlv_configure(tlv_impl, tlv_context);
    // keeps the bonds made as each kind of peripheral apart
    bt_identity_init();

    ble_main();
    btstack_classic_main(true);

    if (m_wiimote_report)
    {
        wiimote_emulator_set_led(wiimote_led_on, wiimote_led_off);
        wiimote_emulator(m_wiimote_report);
    }

    m_initialized = true;
    return true;
}

void BluetoothStack::power_on()
{
    BtStackLock lock;
    if (m_initialized && !m_powered)
    {
        int err = hci_power_control(HCI_POWER_ON);
        printf("bt pwr on %d\r\n", err);
        m_powered = true;
        // In case powering the radio back up reset the CYW43's LED
        m_led_known = false;
    }
}

void BluetoothStack::power_off()
{
    BtStackLock lock;
    if (m_initialized && m_powered)
    {
        printf("bt pwr off\r\n");
        // HCI is reset with no event for a scan it cuts off
        bt_discovery_stop();
        m_watchdog.reset();
        hci_power_control(HCI_POWER_OFF);
        m_powered = false;
    }
}

void BluetoothStack::request_wiimote(void *report)
{
    BtStackLock lock;
    m_wiimote_report = report;
    btstack_classic_set_accept_incoming(false);
    if (m_initialized)
    {
        wiimote_emulator_set_led(wiimote_led_on, wiimote_led_off);
        wiimote_emulator(report);
    }
}

void BluetoothStack::update_wiimote_report(void *report)
{
    BtStackLock lock;
    m_wiimote_report = report;
    if (m_initialized)
    {
        wiimote_emulator_update_report(report);
    }
}

void BluetoothStack::release_wiimote()
{
    BtStackLock lock;
    if (m_wiimote_report)
    {
        wiimote_emulator_shutdown();
        m_wiimote_report = nullptr;
        btstack_classic_set_accept_incoming(true);
    }
}

bool BluetoothStack::controller_available() const
{
    return m_initialized && (!m_usb_dongle || usb_dongle_present());
}

bool BluetoothStack::initialized() const
{
    return m_initialized;
}

bool BluetoothStack::set_cyw43_led(bool on)
{
#ifdef CYW43_WL_GPIO_LED_PIN
    if (!m_initialized || m_usb_dongle)
    {
        return false;
    }
    // Each write is a transaction with the CYW43
    if (!m_led_known || m_led != on)
    {
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
        m_led_known = true;
        m_led = on;
    }
    return true;
#else
    return false;
#endif
}

bool BluetoothStack::vbus_present(bool &present, uint32_t now)
{
#ifdef CYW43_WL_GPIO_VBUS_PIN
    if (!m_initialized || m_usb_dongle)
    {
        return false;
    }
    // Each read is a WLAN ioctl, ~1.3ms holding the CYW43 (and our main loop), which delays bluetooth
    // packets both ways. Every 10ms that was 13% of the time and ~0.2ms of average latency on a bluetooth
    // link; unplugging only needs noticing within UsbHostPresence::NO_VBUS_MS or so.
    if (!m_vbus_read_ms || now - m_vbus_read_ms >= 100)
    {
        m_vbus_read_ms = now ? now : 1;
        m_vbus = cyw43_arch_gpio_get(CYW43_WL_GPIO_VBUS_PIN);
    }
    present = m_vbus;
    return true;
#else
    return false;
#endif
}

bool BluetoothStack::local_address(uint8_t addr[6]) const
{
    if (!m_initialized || !m_powered || hci_get_state() != HCI_STATE_WORKING)
    {
        return false;
    }
    bd_addr_t local;
    gap_local_bd_addr(local);
    memcpy(addr, local, sizeof(local));
    return true;
}

// Restarts HCI: power off (which gives up on a controller that isn't answering after a second), then once it is
// off, power on again. Without a USB adapter that then waits for one to reset
void BluetoothStack::continue_restart()
{
    BtStackLock lock;
    if (!m_restarting || !m_powered)
    {
        return;
    }
    if (hci_get_state() == HCI_STATE_OFF)
    {
        int err = hci_power_control(HCI_POWER_ON);
        printf("bt restart %d\r\n", err);
        m_restarting = false;
        m_led_known = false;
    }
    else if (hci_get_state() != HCI_STATE_HALTING)
    {
        bt_discovery_stop();
        hci_power_control(HCI_POWER_OFF);
    }
}

void BluetoothStack::update_watchdog()
{
    if (!m_powered)
    {
        return;
    }
    BtStackLock lock;
    uint16_t opcode = 0;
    uint8_t inquiry_state = 0;
    const bool pending = hci_command_pending(&opcode, &inquiry_state);
    switch (m_watchdog.update(hci_get_state() == HCI_STATE_WORKING, pending, to_ms_since_boot(get_absolute_time())))
    {
    case HciWatchdog::Action::Restart:
        printf("bt hung: cmd %04x inq %02x, restart\r\n", opcode, inquiry_state);
        m_restarting = true;
        m_reboot_logged = false;
        break;
    case HciWatchdog::Action::Reboot: {
        // An adapter may just be unplugged, and a reboot wouldn't power cycle it anyway
        if (m_usb_dongle)
        {
            break;
        }
        const bool hold = !bt_reboot_allowed();
        if (!m_reboot_logged)
        {
            printf("bt still hung: cmd %04x state %d, reboot%s\r\n", opcode, hci_get_state(),
                   hold ? " once tool closes" : "");
            m_reboot_logged = true;
        }
        // Each call would start the delay over
        if (!hold && !m_rebooting)
        {
            m_rebooting = true;
            watchdog_reboot(0, 0, 200);
        }
        break;
    }
    case HciWatchdog::Action::None:
        break;
    }
}

void BluetoothStack::tick()
{
    if (m_initialized)
    {
        if (m_usb_dongle)
        {
            async_context_poll(s_context);
            BtStackLock lock;
            if (usb_dongle_take_restart())
            {
                m_restarting = true;
            }
        }
        update_watchdog();
        continue_restart();
        // log HCI state changes from here, so they show up even if nothing was registered for the event yet
        static HCI_STATE last_state = HCI_STATE_OFF;
        static bool logged = false;
        HCI_STATE state;
        {
            BtStackLock lock;
            state = hci_get_state();
        }
        if (!logged || state != last_state)
        {
            static const char *const names[] = {"off", "initializing", "working", "halting", "sleeping", "falling asleep"};
            printf("bt hci %s pwr=%d\r\n", state < 6 ? names[state] : "?", m_powered);
            if (state == HCI_STATE_WORKING)
            {
                bd_addr_t local;
                {
                    BtStackLock lock;
                    gap_local_bd_addr(local);
                }
                printf("bt addr %s\r\n", bd_addr_to_str(local));
            }
            last_state = state;
            logged = true;
        }
        // creating hosts, sending reports etc. all go through BTstack
        BtStackLock lock;
        btc_tick();
        ble_tick();
    }
}

bool bluetooth_connected()
{
    if (!BluetoothStack::instance().initialized())
    {
        return false;
    }
    BtStackLock lock;
    return bt_gamepad_connected() || wiimote_emulator_connected() || btc_has_connected_device() || ble_has_connected_device();
}

bool bluetooth_host_connected()
{
    if (!BluetoothStack::instance().initialized())
    {
        return false;
    }
    BtStackLock lock;
    return bt_peripheral_connected() || bt_gamepad_connected() || wiimote_emulator_connected();
}
