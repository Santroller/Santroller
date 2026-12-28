#pragma once
#include <stdint.h>
#include <string.h>
#include <memory>
#include "config.pb.h"
#include "enums.pb.h"
#include "devices/midi.hpp"
#include "utils.h"

// Forward declaration
class BluetoothHostInterface;

// Registry functions (implemented in bt_host.cpp)
size_t bt_host_assignable_interface_count();
void bt_host_add_assignable_devices(bool rescan);
void bt_host_add_interface(std::shared_ptr<BluetoothHostInterface> device);
void bt_host_add_assignable_interface(std::shared_ptr<BluetoothHostInterface> device);
void bt_host_promote_if_ready(std::shared_ptr<BluetoothHostInterface> device);
void bt_host_remove_interface(BluetoothHostInterface *device);
void bt_host_remove_assignable_interface(BluetoothHostInterface *device);
void bt_host_update_interfaces(bool full_poll, bool send_events);
void bt_host_notify_devices_changed();
void bt_host_save_pairing(const std::shared_ptr<BluetoothHostInterface> &device, bool is_ble);
// A connected device's subtype changed (eg a Santroller reported a different one than it was paired as)
void bt_host_subtype_changed(BluetoothHostInterface *device);
// Forgets a paired controller: disconnects it, deletes its bond and removes (and saves) its pairing
void bt_forget_pairing(int32_t id);
// Turns off the controller with this hotplug event sourceId. Dropping the connection is what turns
// bluetooth controllers off, and BLE ones are held off from reconnecting for a while so they don't come back
void bt_host_power_off(uint32_t source_id);
// Disconnects every controller, turning them off
void bt_host_disconnect_all();
// Forgets the hosts we paired with as a controller: drops a connected host and deletes their bonds
void bt_forget_hosts();
// Fills in the CRC32 at the end of a DS4 (0x11) / DS5 (0x31) bluetooth output report. The report starts at
// the report id, and the CRC also covers the 0xA2 HID output header that BTstack adds in front of it.
void bt_host_set_output_crc32(uint8_t *report, uint16_t len);

// Avoid pulling btstack.h into the header (it conflicts with TinyUSB HID enum).
// The BTstack-facing fields use plain types; each .cpp that calls BTstack APIs
// includes btstack.h itself before including this header.
typedef uint8_t bt_addr_t[6];
typedef uint8_t bt_addr_type_t;

/**
 * BluetoothHostInterface — base class for all BT RX host implementations.
 *
 * Transport (BT Classic HID or BLE HIDS) provides raw HID report bytes via
 * handle_report().  Subclasses implement tick_digital() / tick_analog() by
 * casting the internal buffer to the appropriate protocol struct, exactly as
 * the USB host classes do.
 */
class BluetoothHostInterface : public MidiDevice
{
public:
    virtual ~BluetoothHostInterface() { printf("~BluetoothHostInterface()\r\n"); }

    BluetoothHostInterface(uint16_t id)
        : MidiDevice(nullptr, id, true, m_midi_buffers.config())
    {
        memset(m_name, 0, sizeof(m_name));
        memset(m_report_buf, 0, sizeof(m_report_buf));
    }

    // Called by btstack when an HID report arrives
    virtual void handle_report(const uint8_t *data, uint16_t len)
    {
        uint16_t copy_len = len < sizeof(m_report_buf) ? len : sizeof(m_report_buf);
        memcpy(m_report_buf, data, copy_len);
    }

    // Called when a feature report response arrives
    virtual void handle_feature_report(const uint8_t *data, uint16_t len) {}
    virtual void handle_feature_report_failed() { m_ready = true; }
    // Called each pass while the device is still waiting to become ready (update isn't yet)
    virtual void update_pending() {}
    // Called when a write started with hids_host_send_write_report has finished
    virtual void on_report_written() {}
    // True if a GET_REPORT response belongs to a read that was only sent to switch the report mode
    virtual bool consume_mode_switch_response() { return false; }
    virtual void send_init_packets() { m_init_packets_sent = true; }
    bool init_packets_sent() const { return m_init_packets_sent; }

    // Readiness: whether this host can be registered as an assignable device immediately.
    // 3rd-party PS4/PS5 controllers hold off until feature report 0x03 provides their true subtype.
    virtual bool is_ready() const { return m_ready; }
    void set_ready(bool ready = true) { m_ready = ready; }
    bool is_registered() const { return m_registered; }
    void set_registered(bool reg = true) { m_registered = reg; }
    uint32_t connected_at() const { return m_connected_at; }

    // Called once connection info is ready
    virtual void on_connected()
    {
        m_connected_at = millis();
    }

    // Emits initial device connected event or updated info
    void notify_connected();
    void notify_subtype_changed() { notify_connected(); }

    // Called when the connection drops (fires the device-removed event)
    virtual void on_disconnected();
    // Drop the connection, eg so the controller turns off while the host is asleep
    void disconnect();
    // Dropping the connection is what turns a bluetooth controller off
    bool can_power_off() const override { return true; }
    void power_off() override { disconnect(); }

    // Tick interface — same as UsbHostInterface
    virtual bool tick_digital(proto_Output &type) = 0;
    virtual uint16_t tick_analog(proto_Output &type) = 0;
    virtual bool tick_axis_digital(proto_Output &type) { return tick_analog(type) != 0; }
    virtual uint16_t tick_button_pressure(proto_Output &type) { return tick_digital(type) ? UINT16_MAX : 0; }
    // Whether Gamepad_A / B / X / Y read the legends of a Nintendo style pad (A east, B south, X north, Y west)
    virtual bool nintendo_face_layout() const { return false; }
    // Whether Gamepad_Accel / Gamepad_Gyro read real motion
    virtual bool has_motion() const { return false; }

    // Device lifecycle (mirrors UsbHostInterface)
    virtual void update(bool full_poll, bool send_events);
    void begin() {}
    void end(bool full) {}
    bool is_assignable() const override { return true; }
    bool is_bluetooth_host_interface() const override { return true; }
    static constexpr DeviceSlotKind SLOT_KIND = DeviceSlotKind::Bluetooth;
    static bool is_instance(const Device &device) { return device.is_bluetooth_host_interface(); }
    bool using_pin(uint8_t pin) { return false; }
    bool is_usb_type(SubType type) { return false; }
    bool is_bluetooth_type(SubType type) { return type == m_subtype; }
    bool is_bluetooth_device(proto_SpecificBluetoothDevice type) { return m_vid == type.vid && m_pid == type.pid; }
    bool is_usb_device(proto_SpecificUsbDevice type) { return false; }
    bool is_wii_extension(WiiExtType type) { return false; }
    bool is_ps2_device(PS2ControllerType type) { return false; }

    SubType subtype() const { return m_subtype; }
    virtual BtControllerType controller_type() const { return BtControllerType_BtControllerTypeGeneric; }
    uint16_t vid() const { return m_vid; }
    uint16_t pid() const { return m_pid; }
    bool is_ble() const { return m_is_ble; }
    void set_ble(bool ble = true) { m_is_ble = ble; }

    // Human-readable source ID for events  (id in high 16 bits, addr in low 16)
    uint32_t source_id() const override
    {
        // Use the lower 4 bytes of the BT address as a unique identifier
        return (static_cast<uint32_t>(m_id) << 16) |
               (static_cast<uint32_t>(m_addr[4]) << 8) |
               static_cast<uint32_t>(m_addr[5]);
    }

    std::optional<uint64_t> hardware_id() const override { return hardware_id_from_mac(m_addr); }

    // BT address + transport info set by the Classic/BLE rx code before calling on_connected()
    bt_addr_t m_addr = {};
    bt_addr_type_t m_addr_type = 0; // 0 = public
    uint16_t m_cid = 0;             // BT Classic: hid_host_cid; BLE: hids_cid
    uint16_t m_vid = 0;
    uint16_t m_pid = 0;

    // These are public so bt_classic_rx.cpp/ble_rx.cpp can populate them after creation
    SubType m_subtype = SubType_Gamepad;
    char m_name[100] = {};
    bool m_is_ble = false;

protected:
    bool m_ready = true;
    bool m_registered = false;
    bool m_init_packets_sent = false;
    uint32_t m_connected_at = 0;
    bool m_sent_type = false;
    uint8_t m_report_buf[128] = {}; // large enough for any HID report we handle

    MidiStaticBuffers<64, 0, 64, 1> m_midi_buffers;
};
