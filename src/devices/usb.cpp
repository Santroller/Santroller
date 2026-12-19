#include "devices/usb.hpp"
#include "managers/device_manager.hpp"

#include "usb/auth_broker.h"
#include "tusb.h"
#include "pio_usb.h"
#include "host/usbh_pvt.h"
#include "host/hcd.h"
#include "devices/usb/host/xinput_host.h"
#include "devices/usb/host/hid/hid_host.h"
#include "devices/usb/host/midi_host.h"
#include "devices/usb/host/mic_host.h"
#include "devices/usb/host/pdloader_host.h"
#include "devices/usb/host/ogxbox_host.h"
#include "devices/usb/host/xone_host.h"
#include "devices/usb/host/xbox_wireless_host.h"
#include "hardware/pio.h"
#include "config/config.hpp"
#include "managers/config_manager.hpp"
#include "emulation/usb/hid_device.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/timer.h"
#include <algorithm>
#include <vector>
#include "utils.h"
#include "devices/usb/host/bt_dongle_host.h"
#include "devices/bt/bluetooth_stack.hpp"
#include "devices/usb/host/switch2_command_host.h"
#include "devices/usb/host/gamecube_adapter_host.h"
#include "usb/pio_hub/pio_usb_hub.hpp"
#include "devices/secondary_pico.hpp"

static constexpr uint16_t GAMESIR_VID = 0x3537;
static constexpr uint16_t GAMESIR_G7_PRO_HID_PID = 0x1022;
static constexpr uint16_t GAMESIR_G7_PRO_HID_CONFIG_LENGTH = 73;
static constexpr uint32_t GAMESIR_RESET_DELAY_MS = 100;
static constexpr uint32_t USB_RESET_DURATION_MS = 50;
static constexpr uint32_t USB_RESET_RECOVERY_MS = 10;

static uint8_t usb_host_id;
static bool m_initialized = false;
// The device the running host belongs to. A replacement on the same pins adopts the host rather than
// restarting it, so only the current owner may tear it down (eg not the old device's late destructor)
static const USBHostHardwareDevice *s_host_owner = nullptr;
static int8_t m_last_first_pin = -1;
static bool m_last_dp_first = false;
static int8_t m_last_second_pin = -1;
static bool m_last_second_dm_first = false;
static volatile uint32_t m_devices_changed = 0;
static uint32_t m_host_started_at = 0;
uint32_t usb_host_started_at()
{
    return m_host_started_at;
}
enum class GameSirResetStage : uint8_t
{
    Idle,
    Scheduled,
    ResetAsserted,
    VerifyPending,
    HubResetPending
};
static GameSirResetStage gamesir_reset_stage = GameSirResetStage::Idle;
static tuh_bus_info_t gamesir_bus_info = {};
static uint8_t gamesir_reset_dev_addr = 0;
static uint32_t gamesir_reset_at = 0;
static bool gamesir_hub_retry_used = false;
static std::array<bool, 127> gamesir_reset_attempted = {};
std::array<std::shared_ptr<UsbHostDevice>, 127> host_devices;

static int8_t second_port_pin(const proto_UsbHostDevice &device)
{
    return device.has_secondFirstPin ? (int8_t)device.secondFirstPin : -1;
}

// tuh_rhport_reset_bus() only takes the port usbh was initialised on, but a second PIO-USB port is a root port of
// that same controller, so reset it through the HCD directly
static void root_port_reset(uint8_t rhport, bool active)
{
    if (active)
    {
        hcd_port_reset(rhport);
    }
    else
    {
        hcd_port_reset_end(rhport);
    }
}

// SOF is sent from a hardware alarm with its own handler in RAM, rather than an alarm pool. The pool's
// IRQ handler runs from flash, and is usually evicted from the cache by the time the next frame comes
// around, so SOF went out late by however long it took to read back in. The 360 wireless receiver seems
// to drop controllers when SOF is late.
static constexpr uint32_t SOF_INTERVAL_US = 1000;
static int s_sof_alarm = -1;
static uint32_t s_sof_target;

static void __not_in_flash_func(sof_alarm_irq)(void)
{
    hw_clear_bits(&timer_hw->intr, 1u << s_sof_alarm);
    // Scheduled from the last target rather than now, so the interval doesn't drift
    s_sof_target += SOF_INTERVAL_US;
    uint32_t now = timer_hw->timerawl;
    // Interrupts were off for longer than a frame (eg a flash erase, where core 1 sends SOF instead).
    // An alarm set in the past wouldn't fire until the timer wraps, and catching up would burst SOFs,
    // so start again from now
    if (static_cast<int32_t>(s_sof_target - now) < 2)
    {
        s_sof_target = now + SOF_INTERVAL_US;
    }
    timer_hw->alarm[s_sof_alarm] = s_sof_target;
    pio_usb_host_frame();
}

static void sof_alarm_start(void)
{
    s_sof_alarm = hardware_alarm_claim_unused(true);
    uint irq = hardware_alarm_get_irq_num(s_sof_alarm);
    irq_set_exclusive_handler(irq, sof_alarm_irq);
    // At the default priority the native USB device IRQ can't be preempted by it and SOF goes out late
    irq_set_priority(irq, PICO_HIGHEST_IRQ_PRIORITY);
    hw_set_bits(&timer_hw->inte, 1u << s_sof_alarm);
    irq_set_enabled(irq, true);
    s_sof_target = timer_hw->timerawl + SOF_INTERVAL_US;
    timer_hw->alarm[s_sof_alarm] = s_sof_target;
}

static void sof_alarm_stop(void)
{
    if (s_sof_alarm < 0)
    {
        return;
    }
    uint irq = hardware_alarm_get_irq_num(s_sof_alarm);
    irq_set_enabled(irq, false);
    hw_clear_bits(&timer_hw->inte, 1u << s_sof_alarm);
    // Writing a 1 to armed disarms it
    timer_hw->armed = 1u << s_sof_alarm;
    hw_clear_bits(&timer_hw->intr, 1u << s_sof_alarm);
    irq_remove_handler(irq, sof_alarm_irq);
    hardware_alarm_unclaim(s_sof_alarm);
    s_sof_alarm = -1;
}

static std::vector<std::shared_ptr<UsbHostInterface>> usb_assignable_interfaces;
static std::vector<std::shared_ptr<UsbHostInterface>> usb_enumerating_interfaces;
static std::vector<UsbHostInterface *> usb_pending_promotions;

template <typename Predicate>
static void erase_usb_interfaces_if(std::vector<std::shared_ptr<UsbHostInterface>> &interfaces, Predicate predicate)
{
    interfaces.erase(std::remove_if(interfaces.begin(), interfaces.end(), predicate), interfaces.end());
}

void usb_host_add_assignable_interface(std::shared_ptr<UsbHostInterface> device)
{
    if (!device)
    {
        return;
    }
    erase_usb_interfaces_if(usb_enumerating_interfaces, [&device](const auto &candidate) { return candidate.get() == device.get() ||
                                                                                                  (candidate->dev_addr() == device->dev_addr() && candidate->interface() == device->interface()); });
    erase_usb_interfaces_if(usb_assignable_interfaces, [&device](const auto &candidate) { return candidate.get() == device.get() ||
                                                                                                 (candidate->dev_addr() == device->dev_addr() && candidate->interface() == device->interface()); });
    usb_assignable_interfaces.push_back(device);
}

void usb_host_add_enumerating_interface(std::shared_ptr<UsbHostInterface> device)
{
    if (!device)
    {
        return;
    }
    for (const auto &candidate : usb_assignable_interfaces)
    {
        if (candidate.get() == device.get() ||
            (candidate->dev_addr() == device->dev_addr() && candidate->interface() == device->interface()))
        {
            return;
        }
    }
    erase_usb_interfaces_if(usb_enumerating_interfaces, [&device](const auto &candidate) { return candidate.get() == device.get() ||
                                                                                                  (candidate->dev_addr() == device->dev_addr() && candidate->interface() == device->interface()); });
    usb_enumerating_interfaces.push_back(device);
}

void usb_host_promote_interface(UsbHostInterface *device)
{
    if (std::find(usb_pending_promotions.begin(), usb_pending_promotions.end(), device) == usb_pending_promotions.end())
    {
        usb_pending_promotions.push_back(device);
    }
}

bool UsbHostInterface::mark_channel_seen(uint8_t channel)
{
    if (!MidiDevice::mark_channel_seen(channel))
    {
        return false;
    }

    usb_host_promote_interface(this);
    return true;
}

void usb_host_remove_assignable_interface(UsbHostInterface *device)
{
    erase_usb_interfaces_if(usb_assignable_interfaces, [device](const auto &candidate) { return candidate.get() == device; });
}

void usb_host_remove_enumerating_interface(UsbHostInterface *device)
{
    erase_usb_interfaces_if(usb_enumerating_interfaces, [device](const auto &candidate) { return candidate.get() == device; });
}

void usb_host_remove_interfaces_by_address(uint8_t dev_addr)
{
    erase_usb_interfaces_if(usb_assignable_interfaces, [dev_addr](const auto &device) { return device->dev_addr() == dev_addr; });
    erase_usb_interfaces_if(usb_enumerating_interfaces, [dev_addr](const auto &device) { return device->dev_addr() == dev_addr; });
}

void usb_host_power_off(uint32_t source_id)
{
    for (const auto &device : usb_assignable_interfaces)
    {
        if (device->source_id() == source_id && device->can_power_off())
        {
            device->power_off();
        }
    }
    // A controller on a secondary pico's USB host: its hotplug event was passed on with the source id it
    // has there, the id of the USB host device running on it, then its address and interface
    DeviceManager::instance().for_each_active_device([source_id](const std::shared_ptr<Device> &device) {
        if (device->owns_sub_device(source_id >> 16))
        {
            std::static_pointer_cast<SecondaryPicoDevice>(device)->remote_power_off((source_id >> 8) & 0xFF,
                                                                                    source_id & 0xFF);
        }
    });
}

const std::vector<std::shared_ptr<UsbHostInterface>> &usb_host_assignable_interfaces()
{
    return usb_assignable_interfaces;
}

size_t usb_host_assignable_interface_count()
{
    return usb_assignable_interfaces.size();
}

void usb_host_add_assignable_devices(bool rescan)
{
    for (size_t i = 0; i < usb_assignable_interfaces.size(); ++i)
    {
        auto device = usb_assignable_interfaces[i];
        device->still_connected = true;

        if (rescan && device->subtype() == SubType_Midi)
        {
            for (uint8_t channel = 0; channel < 18; ++channel)
            {
                if (device->has_midi_channel(channel))
                {
                    DeviceManager::instance().add_assignable_device(device);
                    printf("usb midi restore ch=%u dev=%u\r\n", channel, device->m_id);
                }
            }
            continue;
        }

        DeviceManager::instance().add_assignable_device(device);
        if (rescan)
        {
            device->rescan(true);
        }
    }
}

void usb_host_update_interfaces(bool full_poll, bool send_events)
{
    for (size_t i = 0; i < usb_enumerating_interfaces.size();)
    {
        auto device = usb_enumerating_interfaces[i];
        device->update(full_poll, send_events);
        if (i < usb_enumerating_interfaces.size() && usb_enumerating_interfaces[i] == device)
        {
            ++i;
        }
    }

    for (size_t i = 0; i < usb_assignable_interfaces.size();)
    {
        auto device = usb_assignable_interfaces[i];
        device->update(full_poll, send_events);
        if (i < usb_assignable_interfaces.size() && usb_assignable_interfaces[i] == device)
        {
            ++i;
        }
    }

    for (auto *device : usb_pending_promotions)
    {
        auto it = std::find_if(usb_enumerating_interfaces.begin(), usb_enumerating_interfaces.end(),
                               [device](const auto &candidate) { return candidate.get() == device; });
        if (it == usb_enumerating_interfaces.end())
        {
            continue;
        }

        auto promoted = *it;
        usb_enumerating_interfaces.erase(it);
        usb_host_add_assignable_interface(promoted);
        printf("usb midi itf assignable %u:%u\r\n", device->dev_addr(), device->interface());
    }
    usb_pending_promotions.clear();
}

void process_delayed_init()
{
    // Debounce delayed inits (e.g. multiple wireless controllers turning on or reconnecting)
    // so we don't reload and restart the device stack repeatedly while controllers are still linking up
    uint32_t target = millis() + 1200;
    if (m_devices_changed < target)
    {
        m_devices_changed = target;
    }
}
USBHostHardwareDevice::USBHostHardwareDevice(proto_UsbHostDevice device, uint16_t id) : UsbHostInterface(0, 0, id), m_device(device)
{
    printf("usbh dev %p\r\n", this);
}

bool USBHostHardwareDevice::matches_reload_config(const proto_Device &config) const
{
    if (config.which_device != proto_Device_usbHost_tag)
    {
        return false;
    }
    const auto &device = config.device.usbHost;
    return m_device.firstPin == device.firstPin &&
           m_device.enable5v == device.enable5v &&
           m_device.dmFirst == device.dmFirst &&
           m_device.mappingMode == device.mappingMode &&
           m_device.has_noteHoldTime == device.has_noteHoldTime &&
           (!device.has_noteHoldTime || m_device.noteHoldTime == device.noteHoldTime) &&
           second_port_pin(m_device) == second_port_pin(device) &&
           (second_port_pin(device) < 0 || m_device.secondDmFirst == device.secondDmFirst);
}

USBHostHardwareDevice::~USBHostHardwareDevice()
{
    printf("usbh dev destroyed\r\n");
    // Don't deinit the host here. A reload destroys the old device after end(false) and the replacement
    // adopts the running host, so restarting it would disconnect everything plugged into it. Removing
    // the device from the config goes through end(true) instead
    if (s_host_owner == this)
    {
        s_host_owner = nullptr;
    }
}
void USBHostHardwareDevice::begin()
{
    printf("usbh begin %d %d %d %d\r\n", m_initialized, m_device.dmFirst, m_device.firstPin, m_device.firstPin + 1);
    if (m_device.firstPin == -1)
    {
        return;
    }
    // PIO-USB can be a host or the hub output, not both
    if (PioUsbHub::instance().running())
    {
        printf("usbh not started: hub output has PIO-USB\r\n");
        return;
    }
    if (m_initialized)
    {
        if (m_last_dp_first == m_device.dmFirst && m_last_first_pin == m_device.firstPin &&
            m_last_second_pin == second_port_pin(m_device) &&
            (m_last_second_pin < 0 || m_last_second_dm_first == m_device.secondDmFirst))
        {
            printf("usbhost init already done\r\n");
            s_host_owner = this;
            return;
        }
        // pins changed, need to deinit
        s_host_owner = this;
        end(true);
    }

    m_last_dp_first = m_device.dmFirst;
    m_last_first_pin = m_device.firstPin;
    m_last_second_pin = second_port_pin(m_device);
    m_last_second_dm_first = m_device.secondDmFirst;
    if (m_device.enable5v)
    {
        // Enable 5V power for the USB host for Adafruit feathers
        gpio_init(18);
        gpio_set_dir(18, true);
        gpio_put(18, 1);
    }
    printf("usbh init %d %d %d\r\n", m_device.dmFirst, m_device.firstPin, m_device.firstPin + 1);
    // PIO-USB's TX, NRZI decoder and edge detector programs fill a whole PIO's instruction memory, so it
    // needs a block nothing else has loaded anything into. Look from pio0 up, as everything else
    // allocates from the last PIO down, so the two only meet once every PIO is in use.
    static const uint16_t whole_pio[PIO_INSTRUCTION_COUNT] = {};
    static const pio_program_t whole_pio_program = {
        .instructions = whole_pio,
        .length = PIO_INSTRUCTION_COUNT,
        .origin = 0,
    };
    int8_t tx_ch = dma_claim_unused_channel(false);
    if (tx_ch < 0)
    {
        printf("usbh init fail: no DMA ch\r\n");
        m_last_first_pin = -1;
        return;
    }
    PIO pio = nullptr;
    int8_t tx_sm = -1;
    int8_t rx_sm = -1;
    int8_t eop_sm = -1;
    for (uint i = 0; i < NUM_PIOS && !pio; i++)
    {
        PIO candidate = pio_get_instance(i);
        if (!pio_can_add_program(candidate, &whole_pio_program))
        {
            continue;
        }
        tx_sm = pio_claim_unused_sm(candidate, false);
        rx_sm = pio_claim_unused_sm(candidate, false);
        eop_sm = pio_claim_unused_sm(candidate, false);
        if (tx_sm >= 0 && rx_sm >= 0 && eop_sm >= 0)
        {
            pio = candidate;
            break;
        }
        for (int8_t sm : {tx_sm, rx_sm, eop_sm})
        {
            if (sm >= 0)
            {
                pio_sm_unclaim(candidate, sm);
            }
        }
    }
    if (!pio)
    {
        printf("usbh init fail: no free PIO\r\n");
        dma_channel_unclaim(tx_ch);
        m_last_first_pin = -1;
        return;
    }
    printf("usbh pio%u\r\n", pio_get_index(pio));
    m_initialized = true;
    s_host_owner = this;
    pio_usb_configuration_t host_config = {
        pin_dp : (uint8_t)(m_device.firstPin + m_device.dmFirst),
        pio_tx_num : (uint8_t)pio_get_index(pio),
        sm_tx : (uint8_t)tx_sm,
        tx_ch : (uint8_t)tx_ch,
        pio_rx_num : (uint8_t)pio_get_index(pio),
        sm_rx : (uint8_t)rx_sm,
        sm_eop : (uint8_t)eop_sm,
        alarm_pool : nullptr,
        debug_pin_rx : -1,
        debug_pin_eop : -1,
        // SOF comes from sof_alarm_irq instead
        skip_alarm_pool : true,
        pinout : m_device.dmFirst ? PIO_USB_PINOUT_DMDP : PIO_USB_PINOUT_DPDM
    };
    const tusb_rhport_init_t rh_init = {
        .role = TUSB_ROLE_HOST,
        .speed = TUH_OPT_HIGH_SPEED ? TUSB_SPEED_HIGH : TUSB_SPEED_FULL,
    };
    usb_host_id = m_id;
    tuh_configure(TUH_OPT_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &host_config);
    dma_channel_unclaim(tx_ch);
    pio_sm_unclaim(pio, tx_sm);
    pio_sm_unclaim(pio, rx_sm);
    pio_sm_unclaim(pio, eop_sm);
    tusb_init(TUH_OPT_RHPORT, &rh_init);
    m_host_started_at = millis();
    // Before SOF starts, so no frame runs while the port is being added. Its devices show up as root port 2
    const int8_t second_pin = second_port_pin(m_device);
    if (second_pin >= 0 && abs(second_pin - m_device.firstPin) >= 2)
    {
        const PIO_USB_PINOUT second_pinout = m_device.secondDmFirst ? PIO_USB_PINOUT_DMDP : PIO_USB_PINOUT_DPDM;
        if (pio_usb_host_add_port((uint8_t)(second_pin + m_device.secondDmFirst), second_pinout) < 0)
        {
            printf("usbh 2nd port %d %d not added\r\n", second_pin, second_pin + 1);
        }
    }
    sof_alarm_start();
}
void usbh_close(uint8_t dev_addr);

void USBHostHardwareDevice::end(bool full)
{
    if (full && s_host_owner == this)
    {
        if (gamesir_reset_stage == GameSirResetStage::ResetAsserted)
        {
            root_port_reset(gamesir_bus_info.rhport, false);
        }
        if (gamesir_reset_stage == GameSirResetStage::ResetAsserted ||
            gamesir_reset_stage == GameSirResetStage::VerifyPending ||
            gamesir_reset_stage == GameSirResetStage::HubResetPending)
        {
            usbh_cancel_reenumeration(gamesir_reset_dev_addr);
        }
        gamesir_reset_stage = GameSirResetStage::Idle;
        gamesir_reset_dev_addr = 0;
        gamesir_hub_retry_used = false;

        printf("usbhost deinit\r\n");
        for (uint8_t dev_addr = 1; dev_addr < 127; dev_addr++)
        {
            if (host_devices[dev_addr])
            {
                usbh_close(dev_addr);
            }
        }
        // Before the bus goes away, so a frame can't run on it partway through
        sof_alarm_stop();
        tusb_deinit(TUH_OPT_RHPORT);
        // The host is down now, so the next begin() has to bring it back up even on the same pins
        m_initialized = false;
        s_host_owner = nullptr;
        // we are part way through a reload so we don't need to trigger a second one
        m_devices_changed = 0;
    }
}

bool USBHostHardwareDevice::needed_for_firmware_update(bool over_bluetooth) const
{
    return over_bluetooth && BluetoothStack::instance().uses_usb_dongle();
}

void USBHostHardwareDevice::update(bool full_poll, bool send_events)
{
    if (gamesir_reset_stage != GameSirResetStage::Idle &&
        (int32_t)(millis() - gamesir_reset_at) >= 0)
    {
        switch (gamesir_reset_stage)
        {
        case GameSirResetStage::Scheduled:
            if (!tuh_bus_info_get(gamesir_reset_dev_addr, &gamesir_bus_info))
            {
                printf("gamesir: bus info fail\r\n");
                gamesir_reset_stage = GameSirResetStage::Idle;
                break;
            }
            if (gamesir_bus_info.hub_addr)
            {
                if (!usbh_prepare_reenumeration(
                        gamesir_reset_dev_addr, GAMESIR_G7_PRO_HID_CONFIG_LENGTH))
                {
                    gamesir_reset_at = millis() + USB_RESET_RECOVERY_MS;
                    break;
                }
                if (!usbh_reenumerate_via_hub_reset(gamesir_reset_dev_addr))
                {
                    usbh_cancel_reenumeration(gamesir_reset_dev_addr);
                    printf("gamesir: hub port reset fail\r\n");
                    gamesir_reset_stage = GameSirResetStage::Idle;
                    break;
                }
                gamesir_reset_stage = GameSirResetStage::HubResetPending;
                gamesir_reset_at = millis() + USB_RESET_RECOVERY_MS;
                break;
            }
            if (!usbh_prepare_reenumeration(
                    gamesir_reset_dev_addr, GAMESIR_G7_PRO_HID_CONFIG_LENGTH))
            {
                gamesir_reset_at = millis() + USB_RESET_RECOVERY_MS;
                break;
            }
            root_port_reset(gamesir_bus_info.rhport, true);
            gamesir_reset_stage = GameSirResetStage::ResetAsserted;
            gamesir_reset_at = millis() + USB_RESET_DURATION_MS;
            break;
        case GameSirResetStage::ResetAsserted:
            root_port_reset(gamesir_bus_info.rhport, false);
            gamesir_reset_stage = GameSirResetStage::VerifyPending;
            gamesir_reset_at = millis() + USB_RESET_RECOVERY_MS;
            break;
        case GameSirResetStage::VerifyPending: {
            bool started = usbh_reenumerate_after_reset(gamesir_reset_dev_addr);
            if (!started)
            {
                usbh_cancel_reenumeration(gamesir_reset_dev_addr);
                printf("gamesir: verify after reset fail\r\n");
            }
            gamesir_reset_stage = GameSirResetStage::Idle;
            gamesir_reset_dev_addr = 0;
            break;
        }
        case GameSirResetStage::HubResetPending:
            if (usbh_reenumeration_active(gamesir_reset_dev_addr))
            {
                gamesir_reset_at = millis() + USB_RESET_RECOVERY_MS;
                break;
            }
            if (!gamesir_hub_retry_used)
            {
                gamesir_hub_retry_used = true;
                gamesir_reset_attempted[gamesir_reset_dev_addr] = false;
            }
            gamesir_reset_stage = GameSirResetStage::Idle;
            gamesir_reset_dev_addr = 0;
            break;
        case GameSirResetStage::Idle:
            break;
        }
        m_devices_changed = 0;
        return;
    }

    if (m_devices_changed && millis() > m_devices_changed)
    {
        printf("usbh changed %lu n=%d\r\n", static_cast<unsigned long>(millis()), usb_host_assignable_interface_count());
        m_devices_changed = 0;
        ConfigManager::instance().mark_mode_change_time(millis());
        reload();
    }
    if (full_poll)
    {
    }
    usb_host_update_interfaces(full_poll, send_events);
}
void USBHostHardwareDevice::rescan(bool first)
{
    if (first)
    {
        usb_host_add_assignable_devices(true);
        printf("usbh assignable=%d\r\n", usb_host_assignable_interface_count());
    }
}

bool USBHostHardwareDevice::using_pin(uint8_t pin)
{
    const int8_t second_pin = second_port_pin(m_device);
    return pin == m_device.firstPin || pin == m_device.firstPin + 1 ||
           (second_pin >= 0 && (pin == second_pin || pin == second_pin + 1));
}
bool usbh_init(void)
{
    printf("usbh init\r\n");
    return true;
}

void process_product_string(tuh_xfer_t *xfer)
{
    if (host_devices[xfer->daddr])
    {
        // send state change event
        for (auto &device : host_devices[xfer->daddr]->host_devices_by_itf)
        {
            if (device)
            {
                device->update(true, true);
            }
        }
    }
}
// Read before the name, since that read is asynchronous and holds the control endpoint
static void read_serial_string(UsbHostDevice &device, uint8_t dev_addr)
{
    if (device.serial_string_read)
    {
        return;
    }
    device.serial_string_read = true;
    tusb_desc_device_t desc;
    if (!tuh_descriptor_get_device_local(dev_addr, &desc) || !desc.iSerialNumber)
    {
        return;
    }
    CFG_TUSB_MEM_ALIGN uint16_t str[64] = {};
    if (tuh_descriptor_get_serial_string_sync(dev_addr, 0x0409, str, sizeof(str)) != XFER_RESULT_SUCCESS)
    {
        return;
    }
    // the first word is the descriptor's length and type
    const size_t chars = tu_min16((str[0] & 0xff) / 2, TU_ARRAY_SIZE(str));
    if (chars < 2)
    {
        return;
    }
    // FNV-1a
    uint32_t hash = 2166136261u;
    for (size_t i = 1; i < chars; i++)
    {
        hash = (hash ^ (str[i] & 0xff)) * 16777619u;
        hash = (hash ^ (str[i] >> 8)) * 16777619u;
    }
    device.serial_string_hash = hash;
}

std::optional<uint64_t> UsbHostInterface::hardware_id() const
{
    auto &device = host_devices[m_dev_addr];
    if (!device || !device->serial_string_hash)
    {
        return std::nullopt;
    }
    // Above the MAC and reported serial ranges. The interface tells apart the ports of an adapter with more
    // than one
    return (2ull << 48) | (static_cast<uint64_t>(m_interface) << 32) | *device->serial_string_hash;
}

bool UsbHostInterface::set_config()
{
    still_connected = true;

    tuh_vid_pid_get(m_dev_addr, &m_vid, &m_pid);
    if (host_devices[m_dev_addr])
    {
        read_serial_string(*host_devices[m_dev_addr], m_dev_addr);
    }
    request_name();
    usbh_driver_set_config_complete(m_dev_addr, m_interface);
    if (!m_delayed_init)
    {
        m_devices_changed = millis() + 500;
    }
    return true;
}

void UsbHostInterface::request_name()
{
    // TODO: get lang id and use it
    tusb_desc_device_t desc;
    if (m_has_name || !tuh_descriptor_get_device_local(m_dev_addr, &desc) || !desc.iProduct)
    {
        // nothing to wait for, so tell the config tool now, without a name
        update(true, true);
        return;
    }
    // If this fails another interface on the device is already reading the name, and
    // process_product_string updates every interface on the device once it's in
    tuh_descriptor_get_product_string(m_dev_addr, 0x0409, m_name, sizeof(m_name), process_product_string, (uintptr_t)this);
}

void UsbHostInterface::update(bool full_poll, bool send_events)
{
    still_connected = true;
    MidiDevice::update(full_poll, send_events);
    update_pro_instrument_midi();
    if (send_events && full_poll)
    {
        m_sent_type = true;
        send_hotplug_event(true);
    }
}

static proto_Output pro_output(pb_size_t tag, int32_t value)
{
    proto_Output output = {};
    output.which_mapping = tag;
    switch (tag)
    {
    case proto_Output_proKeySingle_tag:
        output.mapping.proKeySingle = value;
        break;
    case proto_Output_proKeyboardAxis_tag:
        output.mapping.proKeyboardAxis = (ProKeyboardAxisType)value;
        break;
    case proto_Output_proAxis_tag:
        output.mapping.proAxis = (ProGuitarAxisType)value;
        break;
    case proto_Output_proButton_tag:
        output.mapping.proButton = (ProGuitarButtonType)value;
        break;
    default:
        output.mapping.gamepadButton = (GamepadButtonType)value;
        break;
    }
    return output;
}

void UsbHostInterface::update_pro_instrument_midi()
{
    bool keys = m_subtype == ProKeys;
    bool guitar = m_subtype == ProGuitarMustang || m_subtype == ProGuitarSquier;
    auto emit = [this](const uint8_t *data, uint8_t size) { emit_raw(data, size); };
    if (m_pro_midi && m_pro_midi_subtype != m_subtype)
    {
        // a wireless receiver slot can link a different controller
        m_pro_midi->release_all(emit);
        m_pro_midi.reset();
    }
    if ((!keys && !guitar) || !raw_messages_wanted())
    {
        m_pro_midi.reset();
        return;
    }
    if (!m_pro_midi)
    {
        m_pro_midi = std::make_unique<ProInstrumentMidi>();
        m_pro_midi_subtype = m_subtype;
        m_pro_midi_refreshed = millis();
    }
    // for anything that started listening since (like RPCS3 when a game starts)
    if (millis() - m_pro_midi_refreshed >= 500)
    {
        m_pro_midi_refreshed = millis();
        m_pro_midi->refresh(emit);
    }
    if (keys)
    {
        ProInstrumentMidi::ProKeys state = {};
        for (uint8_t key = 0; key < ProInstrumentMidi::KEYS; key++)
        {
            proto_Output output = pro_output(proto_Output_proKeySingle_tag, key + 1);
            if (tick_digital(output))
            {
                state.keys |= 1u << key;
                state.velocities[key] = tick_button_pressure(output) >> 9;
            }
        }
        proto_Output pedal = pro_output(proto_Output_proKeyboardAxis_tag, ProKeyboardPedal);
        proto_Output touch = pro_output(proto_Output_proKeyboardAxis_tag, ProKeyboardTouchPad);
        state.pedal = tick_analog(pedal);
        state.touch = tick_analog(touch) >> 9;
        proto_Output overdrive = {};
        overdrive.which_mapping = proto_Output_proKeyboardButton_tag;
        overdrive.mapping.proKeyboardButton = ProKeyboardOverdrive;
        auto button = [this](GamepadButtonType type) {
            proto_Output output = pro_output(proto_Output_gamepadButton_tag, type);
            return tick_digital(output);
        };
        using M = ProInstrumentMidi;
        const std::pair<GamepadButtonType, uint16_t> buttons[] = {
            {Gamepad_Back, M::KeysSelect},      {Gamepad_Y, M::KeysTriangle},      {Gamepad_DpadLeft, M::KeysDpadLeft},
            {Gamepad_X, M::KeysSquare},         {Gamepad_DpadRight, M::KeysDpadRight}, {Gamepad_DpadUp, M::KeysDpadUp},
            {Gamepad_B, M::KeysCircle},         {Gamepad_DpadDown, M::KeysDpadDown}, {Gamepad_A, M::KeysCross},
            {Gamepad_Start, M::KeysStart},
        };
        for (const auto &[type, bit] : buttons)
        {
            if (button(type))
            {
                state.buttons |= bit;
            }
        }
        if (tick_digital(overdrive))
        {
            state.buttons |= M::KeysOverdrive;
        }
        m_pro_midi->update(state, emit);
        return;
    }
    ProInstrumentMidi::ProGuitar state = {};
    // the axes go low E first, the MIDI from high E
    static constexpr ProGuitarAxisType frets[] = {ProGuitar_HighEFret, ProGuitar_BFret, ProGuitar_GFret,
                                                  ProGuitar_DFret, ProGuitar_AFret, ProGuitar_LowEFret};
    static constexpr ProGuitarAxisType velocities[] = {ProGuitar_HighEFretVelocity, ProGuitar_BFretVelocity,
                                                       ProGuitar_GFretVelocity, ProGuitar_DFretVelocity,
                                                       ProGuitar_AFretVelocity, ProGuitar_LowEFretVelocity};
    for (uint8_t string = 0; string < ProInstrumentMidi::STRINGS; string++)
    {
        proto_Output fret = pro_output(proto_Output_proAxis_tag, frets[string]);
        proto_Output velocity = pro_output(proto_Output_proAxis_tag, velocities[string]);
        state.frets[string] = tick_analog(fret) >> 11;
        state.velocities[string] = tick_analog(velocity) >> 9;
    }
    auto button = [this](GamepadButtonType type) {
        proto_Output output = pro_output(proto_Output_gamepadButton_tag, type);
        return tick_digital(output);
    };
    proto_Output tilt = pro_output(proto_Output_proAxis_tag, ProGuitar_Tilt);
    proto_Output pedal = pro_output(proto_Output_proButton_tag, ProGuitar_Pedal);
    ProInstrumentMidi::guitar_buttons(state.buttons, button(Gamepad_A), button(Gamepad_B), button(Gamepad_X),
                                      button(Gamepad_Y), button(Gamepad_Back), button(Gamepad_Start),
                                      button(Gamepad_Guide), button(Gamepad_DpadUp), button(Gamepad_DpadDown),
                                      button(Gamepad_DpadLeft), button(Gamepad_DpadRight),
                                      tick_analog(tilt) > 0xC000);
    state.pedal = tick_digital(pedal);
    state.squier = m_subtype == ProGuitarSquier;
    m_pro_midi->update(state, emit);
}

void UsbHostInterface::send_hotplug_event(bool connected)
{
    if (!is_controller())
    {
        return;
    }
    m_announced = connected;
    proto_Event event = {which_event : proto_Event_usb_tag, event : {usb : {m_id, connected ? m_subtype : SubType_Gamepad, m_dev_addr, m_interface, connected}}};
    event.event.usb.has_sourceId = true;
    event.event.usb.sourceId = source_id();
    if (is_bluetooth_adapter())
    {
        event.event.usb.has_bluetoothAdapter = true;
        event.event.usb.bluetoothAdapter = true;
    }
    else if (connected)
    {
        event.event.usb.has_vid = true;
        event.event.usb.vid = m_vid;
        event.event.usb.has_pid = true;
        event.event.usb.pid = m_pid;
        event.event.usb.has_canTurnOff = can_power_off();
        event.event.usb.canTurnOff = can_power_off();
    }
    if (connected)
    {
        // name is a nanopb static "string" field (nul-terminated, no length
        // counter) - always leave room for the terminator or encoding reads
        // past the array looking for one.
        size_t max_len = sizeof(event.event.usb.name) - 1;
        for (size_t i = 0; i < max_len; i++)
        {
            // skip header
            event.event.usb.name[i] = m_name[(i + 1) * 2];
        }
        event.event.usb.name[max_len] = '\0';
    }
    HIDConfigDevice::send_event(event, true);
}

bool UsbHostInterface::send_intr_xfer(uint8_t endpoint, const void *buffer, uint8_t len)
{
    TU_VERIFY(usbh_edpt_claim(m_dev_addr, endpoint));
    if (!usbh_edpt_xfer(m_dev_addr, endpoint, (uint8_t *)buffer, len))
    {
        usbh_edpt_release(m_dev_addr, endpoint);
        return false;
    }
    return true;
}

uint32_t UsbHostInterface::send_ctrl_xfer(tusb_control_request_t setup, void *buffer, bool *status)
{
    tuh_xfer_t xfer = {};
    xfer.daddr = m_dev_addr;
    xfer.ep_addr = 0;
    xfer.setup = &setup;
    xfer.buffer = (uint8_t *)buffer;
    xfer.complete_cb = NULL;
    xfer.user_data = 0;
    // A transfer that never started (device gone, SETUP not sent) leaves xfer as it was, and its zeroed
    // result reads as success. Callers would take that for an empty reply, a blank PS4 auth page say
    if (!tuh_control_xfer(&xfer) || xfer.result != XFER_RESULT_SUCCESS)
    {
        if (status)
        {
            *status = false;
        }
        return false;
    }
    return xfer.actual_len;
}

static std::shared_ptr<UsbHostInterface> (*host_device_types[])(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len) = {
    XInputGamepadHost::open,
    XInputAudioHost::open,
    XInputModuleHost::open,
    XInputSecurityHost::open,
    XInputBigButtonHost::open,
    XInputWirelessGamepadHost::open,
    XInputWirelessAudioHost::open,
    OGXboxHost::open,
    XboxOneHost::open,
    XboxWirelessHost::open,
    PDLoaderHost::open,
    BtDongleHost::open,
    // before HidHost, whose generic matcher would otherwise take them
    GameCubeAdapterHost::open,
    Switch2CommandHost::open,
    HidHost::open,
    // before MidiHost, which would otherwise look at every Audio Control interface
    MicHost::open,
    MidiHost::open};

uint16_t usbh_open(uint8_t rhport, uint8_t dev_addr, tusb_desc_interface_t const *desc_itf, uint16_t max_len)
{
    if (!host_devices[dev_addr])
    {
        host_devices[dev_addr] = std::make_shared<UsbHostDevice>(dev_addr, usb_host_id);
    }
    auto device_container = host_devices[dev_addr];
    if (TUSB_CLASS_HUB == desc_itf->bInterfaceClass)
    {
        return 0;
    }
    for (auto &open_device : host_device_types)
    {
        uint16_t out_len;
        auto dev = open_device(device_container, desc_itf, max_len, &out_len);
        if (host_devices[dev_addr] != device_container)
        {
            return 0;
        }
        if (dev)
        {
            auto existing = device_container->host_devices_by_itf[desc_itf->bInterfaceNumber];
            if (existing && existing != dev)
            {
                usb_host_remove_assignable_interface(existing.get());
                usb_host_remove_enumerating_interface(existing.get());
                DeviceManager::instance().remove_device(existing.get());
            }
            device_container->host_devices_by_itf[desc_itf->bInterfaceNumber] = dev;
            return out_len;
        }
    }
    return 0;
}

bool usbh_set_config(uint8_t dev_addr, uint8_t itf_num)
{
    if (!host_devices[dev_addr])
    {
        return false;
    }
    if (!host_devices[dev_addr]->host_devices_by_itf[itf_num])
    {
        // Bound by an open() whose length ran into this interface without taking it. Hand on to the next
        // interface anyway, as the device never finishes enumerating otherwise, and the hub it is on stops
        // reporting plugs and unplugs until then
        printf("usbh no driver itf=%d dev=%d\r\n", itf_num, dev_addr);
        usbh_driver_set_config_complete(dev_addr, itf_num);
        return true;
    }
    bool reenumerating_after_reset = usbh_reenumeration_active(dev_addr);
    bool configured = host_devices[dev_addr]->host_devices_by_itf[itf_num]->set_config();

    if (configured && itf_num == 0)
    {
        uint16_t vid;
        uint16_t pid;
        if (tuh_vid_pid_get(dev_addr, &vid, &pid) &&
            vid == GAMESIR_VID && pid == GAMESIR_G7_PRO_HID_PID &&
            gamesir_reset_stage == GameSirResetStage::Idle)
        {
            if (!reenumerating_after_reset)
            {
                gamesir_reset_attempted[dev_addr] = false;
                gamesir_hub_retry_used = false;
            }
            if (!gamesir_reset_attempted[dev_addr])
            {
                gamesir_reset_attempted[dev_addr] = true;
                gamesir_reset_dev_addr = dev_addr;
                gamesir_reset_at = millis() + GAMESIR_RESET_DELAY_MS;
                gamesir_reset_stage = GameSirResetStage::Scheduled;
                m_devices_changed = 0;
            }
        }
    }

    return configured;
}

bool usbh_xfer_cb(uint8_t dev_addr, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (!host_devices[dev_addr])
    {
        return false;
    }
    std::shared_ptr<UsbHostInterface> dev;
    if (ep_addr & 0x80)
    {
        dev = host_devices[dev_addr]->host_devices_by_endpoint_in[ep_addr & (~0x80)];
    }
    else
    {
        dev = host_devices[dev_addr]->host_devices_by_endpoint_out[ep_addr];
    }
    if (!dev)
    {
        return false;
    }
    return dev->xfer_cb(ep_addr, result, xferred_bytes);
}

void usbh_close(uint8_t dev_addr)
{
    printf("usbh close %d\r\n", dev_addr);
    if (!usbh_reenumeration_active(dev_addr))
    {
        if (dev_addr == gamesir_reset_dev_addr)
        {
            if (gamesir_reset_stage == GameSirResetStage::ResetAsserted)
            {
                root_port_reset(gamesir_bus_info.rhport, false);
            }
            if (gamesir_reset_stage == GameSirResetStage::ResetAsserted ||
                gamesir_reset_stage == GameSirResetStage::VerifyPending ||
                gamesir_reset_stage == GameSirResetStage::HubResetPending)
            {
                usbh_cancel_reenumeration(dev_addr);
            }
            gamesir_reset_stage = GameSirResetStage::Idle;
            gamesir_reset_dev_addr = 0;
        }
        gamesir_reset_attempted[dev_addr] = false;
    }
    if (host_devices[dev_addr])
    {
        host_devices[dev_addr]->disconnect();
        for (auto &device : host_devices[dev_addr]->host_devices_by_itf)
        {
            DeviceManager::instance().remove_device(device.get());
        }
        for (auto &device : host_devices[dev_addr]->host_devices_by_endpoint_in)
        {
            DeviceManager::instance().remove_device(device.get());
        }
        for (auto &device : host_devices[dev_addr]->host_devices_by_endpoint_out)
        {
            DeviceManager::instance().remove_device(device.get());
        }
        usb_host_remove_interfaces_by_address(dev_addr);
        m_devices_changed = millis() + 500;
        host_devices[dev_addr] = nullptr;
    }
    // Auth handlers are automatically unregistered by auth_broker when needed
}

void UsbHostDevice::disconnect()
{
    printf("disconnect\r\n");
    for (auto &device : host_devices_by_itf)
    {
        if (device)
        {
            device->disconnect();
        }
    }
}

void UsbHostInterface::disconnect()
{
    still_connected = false;
    send_hotplug_event(false);
}

static const usbh_class_driver_t driver_host[] = {
    {
#if CFG_TUSB_DEBUG >= 2
        .name = "Santroller_Host",
#endif
        .init = usbh_init,
        .open = usbh_open,
        .set_config = usbh_set_config,
        .xfer_cb = usbh_xfer_cb,
        .close = usbh_close}};

usbh_class_driver_t const *usbh_app_driver_get_cb(uint8_t *driver_count)
{
    *driver_count = TU_ARRAY_SIZE(driver_host);
    return driver_host;
}