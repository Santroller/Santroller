#pragma once
#include "base.hpp"
#include "device.pb.h"

// The PIO-USB hub a console plugs into (see PioUsbHub). Profiles loaded while it
// runs each become a device on one of its ports.
class UsbHubOutputDevice : public Device
{
public:
    UsbHubOutputDevice(proto_UsbHubOutputDevice device, uint16_t id);
    ~UsbHubOutputDevice() { s_configured--; }
    void begin();
    void end(bool full);
    void update(bool full_poll, bool send_events);
    bool using_pin(uint8_t pin);
    bool matches_reload_config(const proto_Device &config) const override;

    // Whether a running hub output has the native port's pins (sharesNativePins), which leaves the
    // native port out of use: its device stack shouldn't be restarted
    static bool sharing_native_port();
    // The native device stack was just (re)initialised, which resets the controller and with it the
    // PHY overrides keeping the native port off the shared pins: puts them back
    static void native_stack_started();
    // Whether the config has a hub output, running or not: it starts once the console is detected as
    // one it carries, so this is what can be checked before then
    static bool configured() { return s_configured > 0; }

private:
    bool shares_native_pins() const { return m_device.has_sharesNativePins && m_device.sharesNativePins; }
    // Whether the console mode being loaded is one the hub carries (see PioUsbHub::carries_mode)
    static bool wanted();

    proto_UsbHubOutputDevice m_device;
    bool m_started = false;
    static UsbHubOutputDevice *s_sharing;
    static int s_configured;
};
