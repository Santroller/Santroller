#pragma once
#include "tusb_config.h"
#include "tusb.h"
#include "device.pb.h"
#include "devices/base.hpp"
#include "devices/midi.hpp"
#include <vector>
#include <memory>
#include <array>

#include "protocols/stagekit.hpp"
#include "protocols/pro_instrument_midi.hpp"
class KeyboardHost;
class UsbHostInterface : public MidiDevice
{
public:
    virtual ~UsbHostInterface() { printf("~UsbHostInterface()\r\n"); };

    UsbHostInterface(uint8_t d_addr, uint8_t interface, uint16_t id) : MidiDevice(nullptr, id, true, m_midi_buffers.config()), m_dev_addr(d_addr), m_interface(interface)
    {
        memset(m_name, 0, sizeof(m_name));
    }
    virtual bool set_config();
    virtual bool xfer_cb(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) = 0;
    bool mark_channel_seen(uint8_t channel) override;
    uint8_t dev_addr()
    {
        return m_dev_addr;
    }
    void begin() {};
    void end(bool full) {};
    virtual void disconnect();
    // Tell the config tool about this interface, e.g. when a wireless controller links
    // to or drops from a receiver slot after enumeration
    void send_hotplug_event(bool connected);
    // Whether the last hotplug event said connected, so it can be said again (eg to a master pico that
    // reconnected) without announcing interfaces that never were
    bool announced() const { return m_announced; }
    // Something the tool shows as a connected controller. Not, say, the security interface of a 360
    // controller, which is updated with the rest of its device but has nothing to show
    virtual bool is_controller() const { return true; }
    // Read the product string, then send a hotplug event (straight away if there isn't one)
    void request_name();
    virtual bool tick_digital(proto_Output &type) = 0;
    virtual uint16_t tick_analog(proto_Output &type) = 0;
    virtual bool tick_axis_digital(proto_Output &type) { return tick_analog(type) != 0; }
    // For USB mice and keyboards plugged into the host port
    virtual bool mouse_button(MouseButtonType button) { return false; }
    virtual uint16_t mouse_axis(MouseAxisType axis) { return UINT16_MAX / 2; }
    virtual bool key_pressed(uint8_t keycode) { return false; }
    virtual uint16_t tick_button_pressure(proto_Output &type) { return tick_digital(type) ? UINT16_MAX : 0; }
    // Whether Gamepad_A / B / X / Y read the legends of a Nintendo style pad (A east, B south, X north, Y west)
    virtual bool nintendo_face_layout() const { return false; }
    // Whether Gamepad_Accel / Gamepad_Gyro read real motion
    virtual bool has_motion() const { return false; }
    // Whether Wheel axes read the wheel's own report. Otherwise they are read as the gamepad axes
    // an XInput wheel sends them on
    virtual bool decodes_wheel() const { return false; }
    // Outputs read for the first time are still on their way (an interface on a secondary pico), so they
    // don't read as they will yet
    virtual bool settling() const { return false; }
    virtual void update(bool full_poll, bool send_events);
    bool is_wii_extension(WiiExtType type)
    {
        return false;
    }
    bool is_usb_device(proto_SpecificUsbDevice type)
    {
        // A chatpad shares its controller's VID / PID, so the keyboard and the controller are told apart by type
        if (type.has_subtype && (type.subtype == SubType_KeyboardMouse) != (m_subtype == SubType_KeyboardMouse))
        {
            return false;
        }
        return m_vid == type.vid && m_pid == type.pid;
    }
    bool is_usb_type(SubType type)
    {
        return type == m_subtype;
    }
    bool is_assignable() const override
    {
        return true;
    }
    bool is_usb_host_interface() const override { return true; }
    static constexpr DeviceSlotKind SLOT_KIND = DeviceSlotKind::USB;
    static bool is_instance(const Device &device) { return device.is_usb_host_interface(); }
    // Shown as a bluetooth adapter in the config tool's list of USB devices
    virtual bool is_bluetooth_adapter() const { return false; }
    // A Switch 2 controller's gyro bias, read on its command interface for its HID interface
    virtual void set_switch2_gyro_bias(const float bias[3]) { (void)bias; }
    bool is_bluetooth_device(proto_SpecificBluetoothDevice type)
    {
        return false;
    }
    bool is_bluetooth_type(SubType type)
    {
        return false;
    }
    bool is_ps2_device(PS2ControllerType type)
    {
        return false;
    }
    bool using_pin(uint8_t pin)
    {
        return false;
    }

    // Getters for protected members
    uint8_t dev_addr() const { return m_dev_addr; }
    uint8_t interface() const { return m_interface; }
    SubType subtype() const { return m_subtype; }
    uint16_t vid() const { return m_vid; }
    uint16_t pid() const { return m_pid; }
    void set_subtype(SubType type) { m_subtype = type; }
    uint32_t source_id() const { return (static_cast<uint32_t>(m_id) << 16) | (static_cast<uint32_t>(m_dev_addr) << 8) | m_interface; }
    // The device's iSerialNumber, if it has one. Interfaces that know something better override this
    std::optional<uint64_t> hardware_id() const override;

protected:
    uint8_t m_dev_addr;
    uint8_t m_interface;
    SubType m_subtype = SubType_Gamepad;

private:
    // A Pro Keys or Pro Guitar plays the MIDI its own MIDI out would, while a MIDI passthrough reads it
    void update_pro_instrument_midi();
    std::unique_ptr<ProInstrumentMidi> m_pro_midi;
    SubType m_pro_midi_subtype = SubType_Gamepad;
    uint32_t m_pro_midi_refreshed = 0;

protected:
    bool m_sent_type = false;
    bool m_announced = false;
    bool m_has_name = false;
    bool m_delayed_init = false;
    uint16_t m_vid = 0;
    uint16_t m_pid = 0;
    CFG_TUSB_MEM_ALIGN char m_name[128] = {0};
    uint32_t send_ctrl_xfer(tusb_control_request_t setup, void *buffer, bool *status);
    bool send_intr_xfer(uint8_t endpoint, const void *buffer, uint8_t len);
    MidiStaticBuffers<64, 0, 64, 1> m_midi_buffers;
};

// For a keyboard passthrough input, which reads as held while any key is
inline bool any_key_pressed(UsbHostInterface &device)
{
    for (uint16_t key = 0x04; key <= 0xE7; key++)
    {
        if (device.key_pressed(key))
        {
            return true;
        }
    }
    return false;
}

void usb_host_add_assignable_interface(std::shared_ptr<UsbHostInterface> device);
void usb_host_add_enumerating_interface(std::shared_ptr<UsbHostInterface> device);
void usb_host_promote_interface(UsbHostInterface *device);
void usb_host_remove_assignable_interface(UsbHostInterface *device);
void usb_host_remove_enumerating_interface(UsbHostInterface *device);
void usb_host_remove_interfaces_by_address(uint8_t dev_addr);
size_t usb_host_assignable_interface_count();
// When this pico last started its USB host, so a device can tell one that was already plugged in from a hotplug
uint32_t usb_host_started_at();
// What profiles can be assigned to on this pico's USB host, for a secondary pico to pass on to its master
const std::vector<std::shared_ptr<UsbHostInterface>> &usb_host_assignable_interfaces();
// Turns off the wireless controller with this hotplug event sourceId, if it can be
void usb_host_power_off(uint32_t source_id);
void usb_host_add_assignable_devices(bool rescan);
void usb_host_update_interfaces(bool full_poll, bool send_events);

class UsbHostDevice : public Device
{
public:
    ~UsbHostDevice() {}

    UsbHostDevice(uint8_t d_addr, uint16_t id) : Device(id), m_dev_addr(d_addr)
    {
    }
    void disconnect();
    void begin() {};
    void end(bool full) {};
    uint8_t dev_addr()
    {
        return m_dev_addr;
    }
    void update(bool full_poll, bool send_events)
    {
    }
    bool is_wii_extension(WiiExtType type)
    {
        return false;
    }
    bool is_usb_device(proto_SpecificUsbDevice type)
    {
        return false;
    }
    bool is_usb_type(SubType type)
    {
        return false;
    }
    bool is_bluetooth_device(proto_SpecificBluetoothDevice type)
    {
        return false;
    }
    bool is_bluetooth_type(SubType type)
    {
        return false;
    }
    bool is_ps2_device(PS2ControllerType type)
    {
        return false;
    }
    bool using_pin(uint8_t pin)
    {
        return false;
    }
    std::array<std::shared_ptr<UsbHostInterface>, 30> host_devices_by_itf;
    std::array<std::shared_ptr<UsbHostInterface>, 16> host_devices_by_endpoint_in;
    std::array<std::shared_ptr<UsbHostInterface>, 16> host_devices_by_endpoint_out;
    // the device's first keyboard interface, which any later ones (e.g. an NKRO interface) report through
    std::weak_ptr<KeyboardHost> keyboard;
    // a hash of the iSerialNumber string, read once by the first interface to be configured
    std::optional<uint32_t> serial_string_hash;
    bool serial_string_read = false;

protected:
    uint8_t m_dev_addr;
};