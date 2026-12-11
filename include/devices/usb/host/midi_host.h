#pragma once
#include "devices/usb/host/host.hpp"
#include "host/usbh.h"
#include "host/usbh_pvt.h"

class MidiHost : public UsbHostInterface
{
public:
    ~MidiHost();
    MidiHost(uint8_t dev_addr, uint8_t interface, uint16_t id);
    bool set_config();
    void update(bool full_poll, bool send_events) override;
    bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    static std::shared_ptr<UsbHostInterface> open(std::shared_ptr<UsbHostDevice> list, tusb_desc_interface_t const *itf_desc, uint16_t max_len, uint16_t *out_len);
    bool tick_digital(proto_Output &type);
    uint16_t tick_analog(proto_Output &type);

private:
    static constexpr uint32_t MIDI_RX_RETRY_MS = 10;
    void arm_rx();
    bool m_rx_rearm = false;
    uint32_t m_rx_rearm_at = 0;
    uint8_t m_ep_in;
    uint8_t m_ep_out;
    uint8_t m_ep_in_size;
    uint8_t m_ep_out_size;
    uint8_t rx_cable_count; // IN endpoint CS descriptor bNumEmbMIDIJack value
    uint8_t tx_cable_count; // OUT endpoint CS descriptor bNumEmbMIDIJack value
    MidiStaticBuffers<512, 512, TUH_EPSIZE_BULK_MAX, 16> m_host_buffers;
};