#pragma once
#include <memory>
#include <stdint.h>
#include "usb/pio_hub/control_pipe.hpp"
#include "usb/pio_hub/usb_port.hpp"

class UsbDevice;

// One emulated device behind the PIO-USB hub, on its own port and USB address.
// It does what tinyusb's device stack does for the native port (standard
// requests, configuring, routing class requests and transfers), for a single
// UsbDevice that owns every interface, and backs the tinyusb calls that device
// makes while its port is current.
class VirtualUsbDevice : public UsbPortBackend
{
public:
    // port is the hub port, 1 to usb_port::HUB_PORTS, and also the PIO-USB slot
    explicit VirtualUsbDevice(uint8_t port);

    uint8_t port() const { return m_port; }
    const std::shared_ptr<UsbDevice> &instance() const { return m_instance; }

    // Puts instance on this port. Returns true when the host has to enumerate
    // it again (it looks different), false when it could take over in place.
    bool bind(std::shared_ptr<UsbDevice> instance);
    void unbind();

    // The port was reset (or the bus was): unconfigured, at address 0
    void reset();
    void set_suspended(bool suspended) { m_suspended = suspended; }

    void handle_setup(const tusb_control_request_t &request);
    void handle_xfer_complete(uint8_t ep_addr, uint16_t len);

    // UsbPortBackend
    bool control_xfer(const tusb_control_request_t *request, void *buffer, uint16_t len) override;
    bool control_status(const tusb_control_request_t *request) override;
    bool edpt_open(const tusb_desc_endpoint_t *desc_ep) override;
    bool open_edpt_pair(const uint8_t *p_desc, uint8_t ep_count, uint8_t xfer_type, uint8_t *ep_out, uint8_t *ep_in) override;
    bool edpt_xfer(uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes) override;
    bool edpt_busy(uint8_t ep_addr) override;
    bool edpt_claim(uint8_t ep_addr) override;
    bool edpt_release(uint8_t ep_addr) override;
    void edpt_stall(uint8_t ep_addr) override;
    bool edpt_stalled(uint8_t ep_addr) override;
    void edpt_abort(uint8_t ep_addr) override;
    bool mounted() override { return m_cfg_num != 0; }
    bool suspended() override { return m_suspended; }
    bool remote_wakeup() override { return false; }

    // The descriptors this device shows, built from the instance
    static size_t device_descriptor(UsbDevice &instance, uint8_t *out);
    static size_t config_descriptor(UsbDevice &instance, uint8_t *out, size_t size);

private:
    bool process_request(const tusb_control_request_t &request);
    bool get_descriptor(const tusb_control_request_t &request);
    bool string_descriptor(uint8_t index);
    bool set_configuration(uint8_t cfg_num);
    // Opens the instance's interfaces from its config descriptor, as tinyusb's process_set_config does
    bool open_interfaces();
    void close_endpoints();
    bool forward_to_instance(const tusb_control_request_t &request);
    static bool instance_control_cb(void *context, uint8_t stage, const tusb_control_request_t *request);

    struct EndpointState
    {
        bool busy;
        bool claimed;
    };
    EndpointState &ep_state(uint8_t ep_addr) { return m_ep[ep_addr & 0x0f][(ep_addr & 0x80) ? 1 : 0]; }

    uint8_t m_port;
    std::shared_ptr<UsbDevice> m_instance;
    ControlPipe m_pipe;
    uint8_t m_cfg_num = 0;
    bool m_remote_wakeup_en = false;
    bool m_suspended = false;
    EndpointState m_ep[16][2] = {};
    // Descriptors and small replies, kept until the transfer reading them is done
    uint8_t m_desc[512];
    uint16_t m_str[64];
    // The product string, from the bound profile's name
    char m_product[32] = {};
    uint8_t m_reply[2];
};
