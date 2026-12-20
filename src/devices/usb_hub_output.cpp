#include "devices/usb_hub_output.hpp"
#include <string.h>
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/structs/usb.h"
#include "pio_usb.h"
#include "tusb.h"
#include "managers/config_manager.hpp"
#include "usb/pio_hub/pio_usb_hub.hpp"

UsbHubOutputDevice::UsbHubOutputDevice(proto_UsbHubOutputDevice device, uint16_t id)
    : Device(id), m_device(device)
{
    s_configured++;
}

// The PHY controls the hub output takes over from the native port when they share D+/D-: its
// drivers and both pull-downs, its D- pull-up, and powering its transmitter and receiver down
static constexpr uint32_t NATIVE_PHY_OVERRIDES =
    USB_USBPHY_DIRECT_OVERRIDE_TX_DP_OE_OVERRIDE_EN_BITS | USB_USBPHY_DIRECT_OVERRIDE_TX_DM_OE_OVERRIDE_EN_BITS |
    USB_USBPHY_DIRECT_OVERRIDE_DP_PULLUP_EN_OVERRIDE_EN_BITS | USB_USBPHY_DIRECT_OVERRIDE_DM_PULLUP_OVERRIDE_EN_BITS |
    USB_USBPHY_DIRECT_OVERRIDE_DP_PULLDN_EN_OVERRIDE_EN_BITS | USB_USBPHY_DIRECT_OVERRIDE_DM_PULLDN_EN_OVERRIDE_EN_BITS |
    USB_USBPHY_DIRECT_OVERRIDE_TX_PD_OVERRIDE_EN_BITS | USB_USBPHY_DIRECT_OVERRIDE_RX_PD_OVERRIDE_EN_BITS;

// Silences the native port's PHY: whatever its controller does, it can't drive the shared lines
// or hear the hub's traffic (and answer it on address 0). Its D+ pull-up is left for the hub.
static void native_phy_release(bool pullup)
{
    usb_hw->phy_direct = USB_USBPHY_DIRECT_TX_PD_BITS | USB_USBPHY_DIRECT_RX_PD_BITS |
                         (pullup ? USB_USBPHY_DIRECT_DP_PULLUP_EN_BITS : 0);
    usb_hw->phy_direct_override = NATIVE_PHY_OVERRIDES;
}

static void native_phy_restore()
{
    usb_hw->phy_direct_override = 0;
    usb_hw->phy_direct = 0;
}

UsbHubOutputDevice *UsbHubOutputDevice::s_sharing = nullptr;
int UsbHubOutputDevice::s_configured = 0;

bool UsbHubOutputDevice::sharing_native_port()
{
    return s_sharing != nullptr;
}

void UsbHubOutputDevice::native_stack_started()
{
    if (!s_sharing)
    {
        return;
    }
    // Initialising it reset the controller, which turned its pull-up on and dropped the overrides
    tud_disconnect();
    native_phy_release(true);
}

bool UsbHubOutputDevice::wanted()
{
    // Devices load before profiles, so this is the detected mode, or the one a profile forced on the
    // last load (a reload resets the requested mode to the detected one first)
    auto &config_mgr = ConfigManager::instance();
    return PioUsbHub::carries_mode(config_mgr.get_requested_mode()) ||
           PioUsbHub::carries_mode(config_mgr.get_last_profile_mode());
}

bool UsbHubOutputDevice::matches_reload_config(const proto_Device &config) const
{
    // Kept only while it should stay as it is: a reload into a mode it doesn't carry stops it, and one
    // back into a mode it does starts it again
    return config.which_device == proto_Device_usbHubOutput_tag &&
           memcmp(&m_device, &config.device.usbHubOutput, sizeof(m_device)) == 0 && m_started == wanted();
}

void UsbHubOutputDevice::begin()
{
    if (m_started || m_device.firstPin < 0)
    {
        return;
    }
    if (!wanted())
    {
        // The native port has the console until it's detected as one the hub carries
        printf("hub out idle mode=%d\r\n", ConfigManager::instance().get_requested_mode());
        return;
    }
    // PIO-USB can be a host or the hub output, not both
    if (tuh_inited())
    {
        printf("hub out not started: usbh has PIO-USB\r\n");
        return;
    }
    // Like the USB host: PIO-USB's programs fill a whole PIO's instruction memory, so look for a block
    // nothing has loaded anything into, from pio0 up as everything else allocates from the top down
    static const uint16_t whole_pio[PIO_INSTRUCTION_COUNT] = {};
    static const pio_program_t whole_pio_program = {
        .instructions = whole_pio,
        .length = PIO_INSTRUCTION_COUNT,
        .origin = 0,
    };
    int tx_ch = dma_claim_unused_channel(false);
    if (tx_ch < 0)
    {
        printf("hub out fail: no DMA ch\r\n");
        return;
    }
    PIO pio = nullptr;
    int tx_sm = -1, rx_sm = -1, eop_sm = -1;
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
        for (int sm : {tx_sm, rx_sm, eop_sm})
        {
            if (sm >= 0)
            {
                pio_sm_unclaim(candidate, sm);
            }
        }
    }
    // PIO-USB claims them itself
    dma_channel_unclaim(tx_ch);
    if (!pio)
    {
        printf("hub out fail: no free PIO\r\n");
        return;
    }
    pio_sm_unclaim(pio, tx_sm);
    pio_sm_unclaim(pio, rx_sm);
    pio_sm_unclaim(pio, eop_sm);

    // TX and RX on the same block, so the receiver can be released at our EOP by the PIO itself
    pio_usb_configuration_t config = {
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
        skip_alarm_pool : true,
        pinout : m_device.dmFirst ? PIO_USB_PINOUT_DMDP : PIO_USB_PINOUT_DPDM,
    };
    const int8_t pullup = m_device.has_pullupPin ? (int8_t)m_device.pullupPin : -1;
    const bool shared = shares_native_pins();
    if (shared)
    {
        // Off the bus first, so the host sees the native device leave before the hub arrives
        tud_disconnect();
        native_phy_release(false);
    }
    m_started = PioUsbHub::instance().start(config, pullup);
    if (shared)
    {
        if (m_started)
        {
            // The native PHY's D+ pull-up is on the same wire, so it announces the hub
            native_phy_release(true);
            s_sharing = this;
        }
        else
        {
            native_phy_restore();
            tud_connect();
        }
    }
    printf("hub out pio%u %s%s\r\n", pio_get_index(pio), m_started ? "started" : "failed",
           shared ? " (sharing the native port's pins)" : "");
}

void UsbHubOutputDevice::end(bool full)
{
    (void)full;
    if (m_started)
    {
        const bool shared = shares_native_pins();
        if (shared)
        {
            // The hub leaves the bus before it stops answering
            native_phy_release(false);
        }
        PioUsbHub::instance().stop();
        m_started = false;
        if (shared)
        {
            s_sharing = nullptr;
            native_phy_restore();
            tud_connect();
        }
    }
}

void UsbHubOutputDevice::update(bool full_poll, bool send_events)
{
    (void)full_poll;
    (void)send_events;
    PioUsbHub::instance().task();
}

bool UsbHubOutputDevice::using_pin(uint8_t pin)
{
    if (m_device.firstPin < 0)
    {
        return false;
    }
    return pin == m_device.firstPin || pin == m_device.firstPin + 1 ||
           (m_device.has_pullupPin && pin == m_device.pullupPin);
}
