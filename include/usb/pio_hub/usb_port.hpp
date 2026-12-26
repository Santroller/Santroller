#pragma once
#include <stdint.h>
#include "tusb.h"

// Which USB device the code running now is talking to. Port 0 is the native USB
// port with tinyusb's device stack, the rest are the devices behind the PIO-USB
// hub (see PioUsbHub).
//
// The emulated devices call tinyusb with TUD_OPT_RHPORT whichever port they're
// on, so the calls they make are wrapped (--wrap in CMakeLists.txt) and sent to
// the current port's UsbPortBackend instead when it isn't the native one. A
// UsbPortScope sets the current port around anything that calls into an
// emulated device. Only core 0 touches any of this.
namespace usb_port
{
constexpr uint8_t NATIVE = 0;
// Ports behind the hub are 1 to this
constexpr uint8_t HUB_PORTS = 4;

uint8_t current();
// The current port's frame number (11 bits): the native port's SOF count, or the frames the hub has
// seen, as the native port's count stands still while only the hub is in use
uint16_t frame_number();

class Scope
{
public:
    explicit Scope(uint8_t port);
    ~Scope();
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;

private:
    uint8_t m_previous;
};
} // namespace usb_port

using UsbPortScope = usb_port::Scope;

// What a port that isn't the native one does for the tinyusb calls the emulated
// devices make, with tinyusb's meaning for each
class UsbPortBackend
{
public:
    virtual ~UsbPortBackend() {}
    virtual bool control_xfer(const tusb_control_request_t *request, void *buffer, uint16_t len) = 0;
    virtual bool control_status(const tusb_control_request_t *request) = 0;
    virtual bool edpt_open(const tusb_desc_endpoint_t *desc_ep) = 0;
    virtual bool open_edpt_pair(const uint8_t *p_desc, uint8_t ep_count, uint8_t xfer_type, uint8_t *ep_out, uint8_t *ep_in) = 0;
    virtual bool edpt_xfer(uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes) = 0;
    virtual bool edpt_busy(uint8_t ep_addr) = 0;
    virtual bool edpt_claim(uint8_t ep_addr) = 0;
    virtual bool edpt_release(uint8_t ep_addr) = 0;
    virtual void edpt_stall(uint8_t ep_addr) = 0;
    virtual bool edpt_stalled(uint8_t ep_addr) = 0;
    virtual void edpt_abort(uint8_t ep_addr) = 0;
    virtual bool mounted() = 0;
    virtual bool suspended() = 0;
    virtual bool remote_wakeup() = 0;
};

// The backend for a hub port, null for the native port or a port with nothing on it
UsbPortBackend *usb_port_backend(uint8_t port);
void set_usb_port_backend(uint8_t port, UsbPortBackend *backend);
