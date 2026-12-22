#pragma once
#include <memory>
#include <map>
#include <vector>
#include <functional>
#include "devices/base.hpp"
#include "device.pb.h"
#include "enums.pb.h"

class DeviceFactory
{
public:
    // Create a device from protobuf, optionally restoring a small logical state snapshot
    static std::shared_ptr<Device> create_device(
        const proto_Device &proto_device,
        uint32_t device_id,
        const DeviceReloadState *previous_state = nullptr);

    // Cycle state management
    static void set_cycle_state(int32_t id, int32_t state);
    static int32_t get_cycle_state(int32_t id);
    static void add_last_cycle_state(uint32_t state);
    static void clear_cycle_states();
    static void foreach_cycle_state(std::function<void(int32_t id, int32_t state)> callback);

    // Toggle state management
    static void set_toggle_state(int32_t id, bool state);
    static bool get_toggle_state(int32_t id);
    static void clear_toggle_states();
    static void foreach_toggle_state(std::function<void(int32_t id, bool state)> callback);

    // Bluetooth pairing state management (e.g. last-connected host, to reconnect after reboot)
    // The hosts we connect to as a peripheral are kept under these, and the rest are controllers we host. As an
    // int32_t they're negative, so find_bluetooth_pairing_id_by_mac() < 0 holds for them too.
    static constexpr uint32_t kWiimoteHostPairingId = 0xFFFFFFFEu;
    static constexpr uint32_t kClassicGamepadHostPairingId = 0xFFFFFFFDu;
    static bool is_host_pairing_id(int32_t id) { return static_cast<uint32_t>(id) >= kClassicGamepadHostPairingId; }
    struct BluetoothPairingStateData
    {
        uint8_t mac[6];
        char name[32];
        bool ble;
        SubType subtype;
        BtControllerType controller_type;
        uint16_t vid;
        uint16_t pid;
        bool has_link_key;
        uint8_t link_key[16];
    };
    static void set_bluetooth_pairing_state(int32_t id, const uint8_t mac[6], const char *name, bool ble,
                                            SubType subtype = SubType_Gamepad,
                                            BtControllerType controller_type = BtControllerType_BtControllerTypeGeneric,
                                            uint16_t vid = 0, uint16_t pid = 0,
                                            const uint8_t *link_key = nullptr);
    static void set_bluetooth_pairing_link_key(int32_t id, const uint8_t key[16]);
    static bool get_bluetooth_pairing_state(int32_t id, BluetoothPairingStateData &out);
    static int32_t find_bluetooth_pairing_id_by_mac(const uint8_t mac[6]);
    static bool find_bluetooth_pairing_state_by_mac(const uint8_t mac[6], BluetoothPairingStateData &out);
    static int32_t allocate_bluetooth_pairing_id();
    static void remove_bluetooth_pairing_state(int32_t id);
    static void clear_bluetooth_pairing_states();
    static void foreach_bluetooth_pairing_state(std::function<void(int32_t id, const BluetoothPairingStateData &state)> callback);

    // Guitar Hero Arcade cabinet side (1 left, 2 right), left until the cabinet says otherwise
    static void set_arcade_side(uint8_t side);
    static uint8_t get_arcade_side();
    static void clear_arcade_side();

    // The last console auth trace saved (see AuthTrace), kept for the aux block
    static void set_auth_trace(const proto_AuthTrace &trace);
    static bool get_auth_trace(proto_AuthTrace &out);
    static void clear_auth_trace();

    // Get last cycle states for device creation
    static const std::vector<uint32_t> &get_last_cycle_states();
};
