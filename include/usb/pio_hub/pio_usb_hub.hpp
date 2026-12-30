#pragma once
#include <memory>
#include <stdint.h>
#include "config/console_modes.hpp"
#include "enums.pb.h"
#include "pio_usb_configuration.h"
#include "usb/pio_hub/control_pipe.hpp"
#include "usb/pio_hub/virtual_usb_device.hpp"

class UsbDevice;

// A full speed four port USB hub on a PIO-USB port, with an emulated device on
// each port. The console sees every device as its own controller, instead of one
// composite device the way the native port shows them. Each instance created for
// a profile while the hub is running goes on the next port (see InstanceFactory).
//
// The packets are handled on core 1 (pio_usb_multi_device); everything here runs
// from task() on core 0.
class PioUsbHub
{
public:
    static PioUsbHub &instance();

    // Consoles the hub carries, one device per port. Before one is detected (HID mode) the native
    // port does the detecting, as only it can be the composite that detection needs (the 360
    // security interface, Windows' OS descriptors). A 360 and an Xbox One take several controllers on
    // one native device anyway, and PS5 auth relays every report through its adapter, which can't
    // be shared
    static bool carries_mode(ConsoleMode mode)
    {
        return is_ps3_mode(mode) || mode == ModePs4 || mode == ModeSwitch || mode == ModeWiiRb || mode == ModeOgXbox;
    }

    // pullup_pin drives the 1.5k resistor on D+ that announces the hub, -1 if
    // it's wired straight to 3.3V
    bool start(const pio_usb_configuration_t &config, int8_t pullup_pin);
    void stop();
    bool running() const { return m_running; }
    void task();

    // While profiles are being loaded: each instance claims the next port and
    // is bound to it, and ports nothing was bound to are emptied at the end
    void begin_rebuild();
    // A port for the controller key names, 0 if they're all taken. A key gets the port it had last time,
    // so the others stay put when one goes away; a new one takes an empty port first
    uint8_t claim_port(uint64_t key);
    void bind(uint8_t port, std::shared_ptr<UsbDevice> instance);
    void end_rebuild();

    // The hub port an instance is on, usb_port::NATIVE if it isn't on one
    uint8_t port_of(const void *instance) const;
    bool port_suspended(uint8_t port) const;
    // A host has configured the hub and is sending it frames, which counts as a USB host being there
    // just like the native port being in use
    bool host_active() const { return m_running && m_cfg_num != 0 && !m_bus_idle; }

private:
    PioUsbHub();

    struct Port
    {
        explicit Port(uint8_t number) : device(number) {}
        VirtualUsbDevice device;
        uint16_t status = 0;
        uint16_t change = 0;
        bool powered = false;
        bool bound_this_rebuild = false;
        bool claimed_this_rebuild = false;
        // The controller it was last claimed for, see claim_port
        uint64_t key = 0;
        bool has_key = false;
        bool resetting = false;
        uint32_t reset_at = 0;
        // Connects at this time, after a disconnect long enough for the host to notice
        bool connect_pending = false;
        uint32_t connect_at = 0;
    };

    bool has_ports() const;
    void create_ports();
    void handle_bus_reset();
    void handle_setup(const tusb_control_request_t &request);
    bool process_request(const tusb_control_request_t &request);
    bool hub_class_request(const tusb_control_request_t &request);
    bool set_port_feature(uint8_t number, uint16_t feature);
    bool clear_port_feature(uint8_t number, uint16_t feature);
    void handle_xfer_complete(uint8_t ep_addr, uint16_t len);
    void attach(uint8_t number);
    void detach(uint8_t number);
    void power_off(uint8_t number);
    void finish_resets(uint32_t now);
    void update_suspend(uint32_t now);
    void send_status_change(uint32_t now);
    Port &port(uint8_t number) { return *m_ports[number - 1]; }
    const Port &port(uint8_t number) const { return *m_ports[number - 1]; }

    bool m_running = false;
    int8_t m_pullup_pin = -1;
    std::unique_ptr<Port> m_ports[4];
    ControlPipe m_pipe;
    uint8_t m_cfg_num = 0;
    bool m_remote_wakeup_en = false;
    // Ports whose changes went in a status change report the host hasn't cleared yet
    uint8_t m_reported = 0;
    uint32_t m_reported_at = 0;
    uint8_t m_change_report = 0;
    uint8_t m_reply[4];
    uint32_t m_last_frame_count = 0;
    uint32_t m_last_frame_at = 0;
    bool m_bus_idle = false;
};
