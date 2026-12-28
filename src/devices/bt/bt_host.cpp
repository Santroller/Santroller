#include "devices/bt/bt_host.hpp"
#include "devices/bt/ble_rx.hpp"
#include "devices/bt/bt_classic_rx.hpp"
#include "devices/bt/bluetooth_stack.hpp"
#include "devices/bt/bluetooth_status.hpp"
#include "devices/bt/bt_tlv_storage.hpp"
#include "managers/device_manager.hpp"
#include "emulation/usb/hid_device.h"
#include "events.pb.h"
#include "config/config.hpp"
#include "config/device_factory.hpp"
#include "managers/config_manager.hpp"
#include "utils.h"
#include "gap.h"
#include "btstack_util.h"
#include "ble/le_device_db.h"
#include "emulation/bt/bt_identity.h"
#include "CRC32.h"

#include <vector>
#include <algorithm>
#include <memory>

// ------------------------------------------------------------------
// Global lists of BT host interfaces
// ------------------------------------------------------------------
static std::vector<std::shared_ptr<BluetoothHostInterface>> bt_pending_interfaces;
static std::vector<std::shared_ptr<BluetoothHostInterface>> bt_assignable_interfaces;

static uint32_t m_devices_changed = 0;
void bt_host_add_assignable_devices(bool rescan)
{
    for (const auto &device : bt_assignable_interfaces)
    {
        device->still_connected = true;
        DeviceManager::instance().add_assignable_device(device);
        if (rescan)
        {
            device->rescan(true);
        }
    }
}
size_t bt_host_assignable_interface_count()
{
    return bt_assignable_interfaces.size();
}

void bt_host_add_assignable_interface(std::shared_ptr<BluetoothHostInterface> device)
{
    bt_host_add_interface(device);
}

void bt_host_add_interface(std::shared_ptr<BluetoothHostInterface> device)
{
    if (device->is_ready())
    {
        if (!device->is_registered())
        {
            device->set_registered(true);
            bt_assignable_interfaces.push_back(device);
            device->notify_connected();
            m_devices_changed = millis() + 500;
            bt_host_save_pairing(device, device->is_ble());
        }
    }
    else
    {
        // Hold off on registering as assignable until subtype is fetched
        bt_pending_interfaces.push_back(device);
    }
}

void bt_host_promote_if_ready(std::shared_ptr<BluetoothHostInterface> device)
{
    if (!device || !device->is_ready() || device->is_registered())
        return;

    bt_pending_interfaces.erase(
        std::remove_if(bt_pending_interfaces.begin(), bt_pending_interfaces.end(),
                       [&device](const auto &d) { return d.get() == device.get(); }),
        bt_pending_interfaces.end());

    device->set_registered(true);
    bt_assignable_interfaces.push_back(device);
    device->notify_connected();
    m_devices_changed = millis() + 500;
    bt_host_save_pairing(device, device->is_ble());
}

void bt_host_remove_assignable_interface(BluetoothHostInterface *device)
{
    bt_host_remove_interface(device);
}

void bt_host_remove_interface(BluetoothHostInterface *device)
{
    bt_pending_interfaces.erase(
        std::remove_if(bt_pending_interfaces.begin(), bt_pending_interfaces.end(),
                       [device](const auto &d) { return d.get() == device; }),
        bt_pending_interfaces.end());

    bt_assignable_interfaces.erase(
        std::remove_if(bt_assignable_interfaces.begin(), bt_assignable_interfaces.end(),
                       [device](const auto &d) { return d.get() == device; }),
        bt_assignable_interfaces.end());

    DeviceManager::instance().remove_device(device);

    m_devices_changed = millis() + 500;
}

void bt_host_update_interfaces(bool full_poll, bool send_events)
{
    // Check pending interfaces for readiness or timeout
    auto it = bt_pending_interfaces.begin();
    while (it != bt_pending_interfaces.end())
    {
        auto device = *it;
        if (device->is_ready())
        {
            it = bt_pending_interfaces.erase(it);
            device->set_registered(true);
            bt_assignable_interfaces.push_back(device);
            device->notify_connected();
            m_devices_changed = millis() + 500;
            bt_host_save_pairing(device, device->is_ble());
        }
        else if (millis() - device->connected_at() > 3000)
        {
            printf("bt dev %lu ready timeout, subtype=%d\r\n",
                   (unsigned long)device->source_id(), (int)device->subtype());
            device->handle_feature_report_failed();
            it = bt_pending_interfaces.erase(it);
            device->set_registered(true);
            bt_assignable_interfaces.push_back(device);
            device->notify_connected();
            m_devices_changed = millis() + 500;
            bt_host_save_pairing(device, device->is_ble());
        }
        else
        {
            device->update_pending();
            ++it;
        }
    }

    for (const auto &device : bt_assignable_interfaces)
    {
        device->update(full_poll, send_events);
    }
    if (m_devices_changed && millis() > m_devices_changed)
    {
        m_devices_changed = 0;
        ConfigManager::instance().mark_mode_change_time(millis());
        reload();
    }
}

void bt_host_notify_devices_changed()
{
}

void bt_forget_pairing(int32_t id)
{
    DeviceFactory::BluetoothPairingStateData state;
    if (!DeviceFactory::get_bluetooth_pairing_state(id, state))
    {
        return;
    }
    printf("bt forget %ld %s\r\n", (long)id, bd_addr_to_str(state.mac));
    {
        BtStackLock lock;
        if (state.ble)
        {
            // also holds off reconnecting, so it doesn't come straight back
            ble_disconnect(state.mac);
            // btstack keeps its own copy of the bond, which would let it reconnect without pairing
            for (int i = 0; i < le_device_db_max_count(); i++)
            {
                int addr_type = BD_ADDR_TYPE_UNKNOWN;
                bd_addr_t addr;
                le_device_db_info(i, &addr_type, addr, nullptr);
                if (addr_type != BD_ADDR_TYPE_UNKNOWN && bd_addr_cmp(addr, state.mac) == 0)
                {
                    gap_delete_bonding((bd_addr_type_t)addr_type, addr);
                }
            }
        }
        else
        {
            for (const auto &list : {bt_assignable_interfaces, bt_pending_interfaces})
            {
                for (const auto &device : list)
                {
                    if (!device->is_ble() && bd_addr_cmp(device->m_addr, state.mac) == 0)
                    {
                        device->disconnect();
                    }
                }
            }
            gap_drop_link_key_for_bd_addr(state.mac);
        }
    }
    // removes the keys we saved for it too
    remove_aux_bluetooth_pairing(id);
    ble_resync_reconnect();
}

void bt_host_power_off(uint32_t source_id)
{
    for (const auto &device : bt_assignable_interfaces)
    {
        if (device->source_id() == source_id)
        {
            device->power_off();
            return;
        }
    }
}

void bt_host_disconnect_all()
{
    for (const auto *list : {&bt_assignable_interfaces, &bt_pending_interfaces})
    {
        for (const auto &device : *list)
        {
            device->disconnect();
        }
    }
}

void bt_forget_hosts()
{
    printf("bt forget hosts\r\n");
    bt_classic_forget_host();
    // Bonds for controllers we paired with as a receiver are left for bt_forget_pairing
    auto is_host = [](const uint8_t *mac) { return DeviceFactory::find_bluetooth_pairing_id_by_mac(mac) < 0; };
    BtStackLock lock;
    if (!BluetoothStack::instance().initialized())
    {
        // btstack hasn't loaded the bonds yet, so they're only in the store
        BtTlvStorage::instance().delete_le_bonds_if(is_host);
        return;
    }
    // it would otherwise stay connected with the keys it has
    bt_peripheral_disconnect();
    // hosts bonded with the other kinds of peripheral we can be are hidden from btstack
    bt_identity_filter_bonds(false);
    for (int i = 0; i < le_device_db_max_count(); i++)
    {
        int addr_type = BD_ADDR_TYPE_UNKNOWN;
        bd_addr_t addr;
        le_device_db_info(i, &addr_type, addr, nullptr);
        if (addr_type != BD_ADDR_TYPE_UNKNOWN && is_host(addr))
        {
            // by index, the same host can be bonded once per identity
            le_device_db_remove(i);
        }
    }
    bt_identity_filter_bonds(true);
}

void bt_host_subtype_changed(BluetoothHostInterface *device)
{
    // Not registered yet means it is still waiting on its subtype, and registering saves it
    if (!device || !device->is_registered())
        return;
    for (const auto &registered : bt_assignable_interfaces)
    {
        if (registered.get() == device)
        {
            // The pairing remembers the subtype for the next connection, which would otherwise
            // start out as whatever the device was when it was first paired
            bt_host_save_pairing(registered, registered->is_ble());
            registered->notify_connected();
            // Profiles pick devices by subtype, so they need picking again
            m_devices_changed = millis() + 500;
            return;
        }
    }
}

#include "gap.h"

void bt_host_set_output_crc32(uint8_t *report, uint16_t len)
{
    CRC32 crc;
    crc.update((uint8_t)0xA2);
    crc.update(report, len - 4);
    uint32_t value = crc.finalize();
    report[len - 4] = value;
    report[len - 3] = value >> 8;
    report[len - 2] = value >> 16;
    report[len - 1] = value >> 24;
}

void bt_host_save_pairing(const std::shared_ptr<BluetoothHostInterface> &device, bool is_ble)
{
    if (!device)
        return;
    // a host that never learned its address would otherwise save a junk record
    if (btstack_is_null_bd_addr(device->m_addr))
        return;

    int32_t id = DeviceFactory::find_bluetooth_pairing_id_by_mac(device->m_addr);
    if (id < 0)
    {
        id = DeviceFactory::allocate_bluetooth_pairing_id();
    }
    DeviceFactory::BluetoothPairingStateData existing;
    bool have_existing = DeviceFactory::find_bluetooth_pairing_state_by_mac(device->m_addr, existing);
    const uint8_t *link_key = nullptr;
    if (have_existing && existing.has_link_key)
    {
        link_key = existing.link_key;
    }
    link_key_t fetched_key;
    link_key_type_t key_type = INVALID_LINK_KEY;
    if (!link_key && !is_ble && gap_get_link_key_for_bd_addr(const_cast<uint8_t *>(device->m_addr), fetched_key, &key_type))
    {
        link_key = fetched_key;
    }

    // Never let unknown values (SDP not run yet, name not resolved) clobber
    // details we already learned during a previous connection.
    uint16_t vid = device->vid();
    uint16_t pid = device->pid();
    const char *name = device->m_name;
    BtControllerType controller_type = device->controller_type();
    if (have_existing)
    {
        if (!vid && !pid)
        {
            vid = existing.vid;
            pid = existing.pid;
        }
        if (!name[0])
        {
            name = existing.name;
        }
        if (controller_type == BtControllerType_BtControllerTypeGeneric &&
            existing.controller_type != BtControllerType_BtControllerTypeGeneric)
        {
            controller_type = existing.controller_type;
        }
    }

    update_aux_bluetooth_pairing(id, device->m_addr, name, is_ble,
                                 device->subtype(), controller_type,
                                 vid, pid, link_key);
    printf("bt pair saved %ld %02x:%02x:%02x:%02x:%02x:%02x '%s' ble=%d st=%d t=%d %04x:%04x key=%d\r\n",
           (long)id, device->m_addr[0], device->m_addr[1], device->m_addr[2],
           device->m_addr[3], device->m_addr[4], device->m_addr[5],
           name, (int)is_ble, (int)device->subtype(), (int)controller_type,
           vid, pid, link_key != nullptr);
}

// ------------------------------------------------------------------
// BluetoothHostInterface member implementations
// ------------------------------------------------------------------

void BluetoothHostInterface::disconnect()
{
    BtStackLock lock;
    printf("bt disc ctrl %s\r\n", m_name);
    if (m_is_ble)
    {
        ble_disconnect(m_addr);
    }
    else
    {
        btc_disconnect(m_cid);
    }
}

void BluetoothHostInterface::on_disconnected()
{
    still_connected = false;
    if (m_registered)
    {
        proto_Event event = proto_Event_init_default;
        event.which_event = proto_Event_bt_tag;
        event.event.bt.id = m_id;
        event.event.bt.subtype = m_subtype;
        event.event.bt.connected = false;
        event.event.bt.has_sourceId = true;
        event.event.bt.sourceId = source_id();
        HIDConfigDevice::send_event(event, true);
    }

    bt_host_remove_interface(this);
}

void BluetoothHostInterface::update(bool full_poll, bool send_events)
{
    still_connected = true;
    MidiDevice::update(full_poll, send_events);
    if (send_events && full_poll)
    {
        notify_connected();
    }
    if (m_devices_changed && millis() > m_devices_changed)
    {
        m_devices_changed = 0;
        reload();
    }
}

void BluetoothHostInterface::notify_connected()
{
    m_sent_type = true;
    proto_Event event = proto_Event_init_default;
    event.which_event = proto_Event_bt_tag;
    event.event.bt.id = m_id;
    event.event.bt.subtype = m_subtype;
    event.event.bt.connected = true;
    event.event.bt.has_sourceId = true;
    event.event.bt.sourceId = source_id();
    event.event.bt.has_vid = true;
    event.event.bt.vid = m_vid;
    event.event.bt.has_pid = true;
    event.event.bt.pid = m_pid;

    size_t max_len = sizeof(event.event.bt.name) - 1;
    strncpy(event.event.bt.name, m_name, max_len);
    event.event.bt.name[max_len] = '\0';

    HIDConfigDevice::send_event(event, true);
}
