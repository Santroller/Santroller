#include "usb/pio_hub/usb_port.hpp"
#include "device/usbd_pvt.h"

namespace usb_port
{
static uint8_t s_current = NATIVE;

uint8_t current()
{
    return s_current;
}

Scope::Scope(uint8_t port) : m_previous(s_current)
{
    s_current = port;
}

Scope::~Scope()
{
    s_current = m_previous;
}
} // namespace usb_port

static UsbPortBackend *s_backends[usb_port::HUB_PORTS + 1] = {};

UsbPortBackend *usb_port_backend(uint8_t port)
{
    return port <= usb_port::HUB_PORTS ? s_backends[port] : nullptr;
}

void set_usb_port_backend(uint8_t port, UsbPortBackend *backend)
{
    if (port != usb_port::NATIVE && port <= usb_port::HUB_PORTS)
    {
        s_backends[port] = backend;
    }
}

// The real tinyusb functions, under the names --wrap gives them
extern "C"
{
    bool __real_tud_control_xfer(uint8_t rhport, tusb_control_request_t const *request, void *buffer, uint16_t len);
    bool __real_tud_control_status(uint8_t rhport, tusb_control_request_t const *request);
    bool __real_usbd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes, bool is_isr);
    bool __real_usbd_edpt_busy(uint8_t rhport, uint8_t ep_addr);
    bool __real_usbd_edpt_claim(uint8_t rhport, uint8_t ep_addr);
    bool __real_usbd_edpt_release(uint8_t rhport, uint8_t ep_addr);
    bool __real_usbd_open_edpt_pair(uint8_t rhport, uint8_t const *p_desc, uint8_t ep_count, uint8_t xfer_type, uint8_t *ep_out, uint8_t *ep_in);
    bool __real_usbd_edpt_open(uint8_t rhport, tusb_desc_endpoint_t const *desc_ep);
    void __real_usbd_edpt_stall(uint8_t rhport, uint8_t ep_addr);
    bool __real_usbd_edpt_stalled(uint8_t rhport, uint8_t ep_addr);
    void __real_usbd_edpt_abort(uint8_t rhport, uint8_t ep_addr);
    bool __real_tud_mounted(void);
    bool __real_tud_suspended(void);
    bool __real_tud_remote_wakeup(void);
}

// The current port's backend, or null for the native port. A hub port with
// nothing on it acts as a port that refuses everything.
static inline bool on_hub(UsbPortBackend *&backend)
{
    uint8_t port = usb_port::current();
    if (port == usb_port::NATIVE)
    {
        return false;
    }
    backend = usb_port_backend(port);
    return true;
}

extern "C"
{
    bool __wrap_tud_control_xfer(uint8_t rhport, tusb_control_request_t const *request, void *buffer, uint16_t len)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_tud_control_xfer(rhport, request, buffer, len);
        }
        return backend && backend->control_xfer(request, buffer, len);
    }

    bool __wrap_tud_control_status(uint8_t rhport, tusb_control_request_t const *request)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_tud_control_status(rhport, request);
        }
        return backend && backend->control_status(request);
    }

    bool __wrap_usbd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes, bool is_isr)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_usbd_edpt_xfer(rhport, ep_addr, buffer, total_bytes, is_isr);
        }
        return backend && backend->edpt_xfer(ep_addr, buffer, total_bytes);
    }

    bool __wrap_usbd_edpt_busy(uint8_t rhport, uint8_t ep_addr)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_usbd_edpt_busy(rhport, ep_addr);
        }
        // Nothing there to send to, so report busy and nobody tries
        return !backend || backend->edpt_busy(ep_addr);
    }

    bool __wrap_usbd_edpt_claim(uint8_t rhport, uint8_t ep_addr)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_usbd_edpt_claim(rhport, ep_addr);
        }
        return backend && backend->edpt_claim(ep_addr);
    }

    bool __wrap_usbd_edpt_release(uint8_t rhport, uint8_t ep_addr)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_usbd_edpt_release(rhport, ep_addr);
        }
        return backend && backend->edpt_release(ep_addr);
    }

    bool __wrap_usbd_open_edpt_pair(uint8_t rhport, uint8_t const *p_desc, uint8_t ep_count, uint8_t xfer_type, uint8_t *ep_out, uint8_t *ep_in)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_usbd_open_edpt_pair(rhport, p_desc, ep_count, xfer_type, ep_out, ep_in);
        }
        return backend && backend->open_edpt_pair(p_desc, ep_count, xfer_type, ep_out, ep_in);
    }

    bool __wrap_usbd_edpt_open(uint8_t rhport, tusb_desc_endpoint_t const *desc_ep)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_usbd_edpt_open(rhport, desc_ep);
        }
        return backend && backend->edpt_open(desc_ep);
    }

    void __wrap_usbd_edpt_stall(uint8_t rhport, uint8_t ep_addr)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            __real_usbd_edpt_stall(rhport, ep_addr);
            return;
        }
        if (backend)
        {
            backend->edpt_stall(ep_addr);
        }
    }

    bool __wrap_usbd_edpt_stalled(uint8_t rhport, uint8_t ep_addr)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_usbd_edpt_stalled(rhport, ep_addr);
        }
        return backend && backend->edpt_stalled(ep_addr);
    }

    void __wrap_usbd_edpt_abort(uint8_t rhport, uint8_t ep_addr)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            __real_usbd_edpt_abort(rhport, ep_addr);
            return;
        }
        if (backend)
        {
            backend->edpt_abort(ep_addr);
        }
    }

    bool __wrap_tud_mounted(void)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_tud_mounted();
        }
        return backend && backend->mounted();
    }

    bool __wrap_tud_suspended(void)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_tud_suspended();
        }
        return backend && backend->suspended();
    }

    bool __wrap_tud_remote_wakeup(void)
    {
        UsbPortBackend *backend;
        if (!on_hub(backend))
        {
            return __real_tud_remote_wakeup();
        }
        return backend && backend->remote_wakeup();
    }
}
