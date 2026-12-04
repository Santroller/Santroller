#pragma once
#include <stdint.h>
#include "tusb.h"

// The control transfers of one device on the PIO-USB hub port, the same as
// tinyusb's (usbd.c tud_control_xfer and usbd_control_xfer_cb): the data stage
// goes a packet at a time, so a short reply that's a whole number of packets
// ends with a zero length packet, then the status stage. Whoever handles a
// request can ask to hear about its DATA and ACK stages.
class ControlPipe
{
public:
    // Like a tinyusb class driver's control_xfer_cb. Returning false at the DATA stage stalls.
    using Callback = bool (*)(void *context, uint8_t stage, const tusb_control_request_t *request);

    explicit ControlPipe(uint8_t slot) : m_slot(slot) {}

    // A setup arrived: whatever transfer was going on is over
    void setup_received(const tusb_control_request_t &request);
    void set_callback(Callback callback, void *context);
    const tusb_control_request_t &request() const { return m_request; }

    // tud_control_xfer and tud_control_status
    bool xfer(const tusb_control_request_t *request, void *buffer, uint16_t len);
    bool status(const tusb_control_request_t *request);
    // Refuses the request, both directions as tinyusb does
    void stall();

    // A transfer on endpoint 0 or 0x80 finished
    void xfer_complete(uint8_t ep_addr, uint16_t len);
    bool in_busy() const;

private:
    bool data_stage_xact();
    bool status_stage_xact();

    uint8_t m_slot;
    tusb_control_request_t m_request = {};
    uint8_t *m_buffer = nullptr;
    uint16_t m_data_len = 0;
    uint16_t m_total_xferred = 0;
    Callback m_callback = nullptr;
    void *m_context = nullptr;
    // What goes over the wire, so the caller's buffer only has to last until the data stage is done with it
    uint8_t m_ep_buf[CFG_TUD_ENDPOINT0_SIZE];
};
