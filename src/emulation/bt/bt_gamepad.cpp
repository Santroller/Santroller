#include "emulation/santroller_commands.hpp"
#include "devices/bt/bluetooth_status.hpp"
#include "managers/battery_manager.hpp"
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ble/gatt-service/battery_service_server.h"
#include "ble/gatt-service/device_information_service_server.h"
#include "ble/gatt-service/hids_device.h"
#include <pico/unique_id.h>
#include "emulation/bt/bt_profile.h"
#include "emulation/bt/bt_descriptors.h"
#include "emulation/bt/bt_gamepad.h"
#include "emulation/bt/bt_config_service.h"
#include "emulation/bt/bt_gatt_changes.h"
#include "emulation/bt/bt_identity.h"
#include "subtype_numbering.hpp"

// bt_gatt_changes relies on the Generic Attribute service being at the same handles in every database
static_assert(ATT_SERVICE_GATT_SERVICE_START_HANDLE == BT_GATT_SERVICE_START_HANDLE, "GATT service moved");
static_assert(ATT_SERVICE_GATT_SERVICE_END_HANDLE == BT_GATT_SERVICE_END_HANDLE, "GATT service moved");
static_assert(ATT_CHARACTERISTIC_GATT_SERVICE_CHANGED_01_VALUE_HANDLE == BT_GATT_SERVICE_CHANGED_VALUE_HANDLE, "Service Changed moved");
static_assert(ATT_CHARACTERISTIC_GATT_SERVICE_CHANGED_01_CLIENT_CONFIGURATION_HANDLE == BT_GATT_SERVICE_CHANGED_CLIENT_CONFIGURATION_HANDLE, "Service Changed moved");
static_assert(ATT_CHARACTERISTIC_GAP_DEVICE_NAME_01_VALUE_HANDLE == BT_GAP_DEVICE_NAME_VALUE_HANDLE, "GAP device name moved");
#include "managers/config_manager.hpp"
#include "devices/bt/bluetooth_stack.hpp"
#include "btstack.h"
#include "utils.h"
#include "enums.pb.h"
#include "devices/usb/host/gh_slider_helpers.h"
#include "devices/bt/bt_classic_rx.hpp"
#include "config/device_factory.hpp"
#include "managers/inactivity_manager.hpp"
#define SIZE_OF_BD_ADDRESS 18
// static btstack_timer_source_t heartbeat;
static btstack_packet_callback_registration_t hci_event_callback_registration;
static btstack_packet_callback_registration_t sm_event_callback_registration;
static uint8_t battery = 100;
static hci_con_handle_t con_handle = HCI_CON_HANDLE_INVALID;
// a host connected to us, from the moment it connects (con_handle is only set once it subscribes to reports)
static hci_con_handle_t peripheral_handle = HCI_CON_HANDLE_INVALID;
static uint8_t protocol_mode = 1;
// A capabilities request is waiting for HIDS_SUBEVENT_CAN_SEND_NOW
static bool s_capabilities_pending = false;
static BTGamepadDevice *s_instance = nullptr;
static hids_device_report_t report_storage[6];
static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);
static void get_report_callback(hci_con_handle_t con_hdl, hid_report_type_t report_type, uint16_t report_id, uint16_t max_report_size, uint8_t *out_report);
// Appearance HID - Keyboard (Category 15, Sub-Category 1)
#define APPEARANCE_KEYBOARD 0x03C1
// Appearance HID - Gamepad (Category 15, Sub-Category 4)
#define APPEARANCE_GAMEPAD 0x03C4
// Appearance HID - Generic (Category 15)
#define APPEARANCE_GENERIC_HID 0x03C0
// What hosts list us as: the name of the profile using bluetooth, otherwise the device name, or SantrollerBT when
// there isn't one
static char s_name[sizeof(Profile::name)] = "SantrollerBT";
// gap_advertisements_set_data and gap_scan_response_set_data keep the pointers, so these must outlive advertising
static uint8_t s_adv_data[LE_ADVERTISING_DATA_SIZE];
static uint8_t s_scan_response[LE_ADVERTISING_DATA_SIZE];
// What set_advertisement last advertised as, so the name can be changed without restarting
static uint16_t s_appearance = APPEARANCE_GENERIC_HID;

static uint8_t add_ad_field(uint8_t *dest, uint8_t pos, uint8_t type, const void *data, uint8_t len)
{
    dest[pos++] = len + 1;
    dest[pos++] = type;
    memcpy(dest + pos, data, len);
    return pos + len;
}

// Advertises as discoverable HID with the given appearance, plus the config service so the configurator can find us
// whatever we're named. Browsers only filter on the advertisement, not the scan response, and that leaves no room for
// the name, so it goes in the scan response, which hosts ask for before listing us (ble_rx waits for it too).
static void set_advertisement(uint16_t appearance)
{
    s_appearance = appearance;
    static const uint8_t flags = 0x06; // general discoverable, BR/EDR not supported
    static const uint8_t uuids[] = {ORG_BLUETOOTH_SERVICE_HUMAN_INTERFACE_DEVICE & 0xff, ORG_BLUETOOTH_SERVICE_HUMAN_INTERFACE_DEVICE >> 8};
    const uint8_t appearance_le[] = {(uint8_t)(appearance & 0xff), (uint8_t)(appearance >> 8)};
    uint8_t adv_len = 0;
    adv_len = add_ad_field(s_adv_data, adv_len, BLUETOOTH_DATA_TYPE_FLAGS, &flags, sizeof(flags));
    adv_len = add_ad_field(s_adv_data, adv_len, BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS, uuids, sizeof(uuids));
    adv_len = add_ad_field(s_adv_data, adv_len, BLUETOOTH_DATA_TYPE_APPEARANCE, appearance_le, sizeof(appearance_le));
    adv_len = add_ad_field(s_adv_data, adv_len, BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS,
                           santroller_config_service_uuid_le, sizeof(santroller_config_service_uuid_le));

    uint8_t name_len = strlen(s_name);
    uint8_t name_room = sizeof(s_scan_response) - 2;
    uint8_t scan_len = add_ad_field(s_scan_response, 0, name_len <= name_room ? BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME : BLUETOOTH_DATA_TYPE_SHORTENED_LOCAL_NAME,
                                    s_name, btstack_min(name_len, name_room));
    gap_advertisements_set_data(adv_len, s_adv_data);
    gap_scan_response_set_data(scan_len, s_scan_response);
}

static uint16_t att_read_callback(hci_con_handle_t con_handle, uint16_t att_handle, uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
{
    UNUSED(con_handle);
    if (att_handle == BT_GAP_DEVICE_NAME_VALUE_HANDLE)
    {
        return att_read_callback_handle_blob((const uint8_t *)s_name, strlen(s_name), offset, buffer, buffer_size);
    }
    return 0;
}

// The PnP ID version for a subtype: 0xSS00. Versions are BCD (0xJJMN), and every subtype is valid BCD as it is
// (subtype_numbering.hpp), and matches Santroller 1's for the subtypes it had. Unknown isn't, so it sends 0.
static constexpr uint16_t pnp_version_for(SubType subtype)
{
    return subtype_is_bcd(subtype) ? (uint16_t)(subtype << 8) : 0;
}
static_assert(pnp_version_for(GuitarHeroGuitar) == 0x0300, "PnP version encoding");
static_assert(pnp_version_for(ProKeys) == 0x1000, "PnP version encoding");
static_assert(pnp_version_for(KeyboardMania) == 0x3200, "PnP version encoding");
static_assert(pnp_version_for(Unknown) == 0, "PnP version encoding");

// ---------------------------------------------------------------------------
// Bluetooth classic HID (BluetoothMode BTClassic). Same reports as BLE, sent over an L2CAP interrupt channel.
// A report goes out as soon as the inputs change, latest wins: one still waiting for the radio is replaced
// by a newer one instead of queueing behind it. We're master on the link (classic_connection_filter, or a role
// switch once connected) with sniff off, so reports go out on the next slot instead of waiting to be polled.
// ---------------------------------------------------------------------------
// config.hpp pulls in TinyUSB's HID, whose names clash with BTstack's
void update_aux_bluetooth_pairing(uint32_t id, const uint8_t mac[6], const char *name, bool ble, SubType subtype,
                                  BtControllerType controller_type, uint16_t vid, uint16_t pid, const uint8_t *link_key);
void remove_aux_bluetooth_pairing(int32_t id);

static bool s_classic = false;
// The HID connection, from the moment we page the host or it connects, until it closes
static uint16_t s_classic_cid = 0;
// The host's channels are open, so it can be sent reports
static bool s_classic_open = false;
// Kept until the ACL link is gone, to tell why it went
static hci_con_handle_t s_classic_handle = HCI_CON_HANDLE_INVALID;
// Sniff off (and role switch, once we're master) still needs writing for the link
static bool s_classic_policy_pending = false;
// A new host should be sent the inputs as they are, not just their next change
static bool s_classic_fresh = false;
static bool s_classic_has_host = false;
static bd_addr_t s_classic_host;
static uint32_t s_classic_page_ms = 0;
// DATA | input header, report id, report
static uint8_t s_classic_report[2 + CFG_TUD_XINPUT_TX_BUFSIZE];
static uint8_t s_classic_report_len = 0;
static bool s_classic_pending = false;
static uint8_t s_classic_sdp_hid[400];
static uint8_t s_classic_sdp_did[100];
static uint32_t s_classic_hid_handle = 0;
static uint32_t s_classic_did_handle = 0;
static btstack_timer_source_t s_classic_page_timer;
// Hosts identify us by the Device ID record's version (the subtype), as with the BLE PnP ID. Hosts that
// couldn't tell otherwise get the class of device of a keyboard or a gamepad
#define CLASSIC_COD_GAMEPAD 0x002508
#define CLASSIC_COD_KEYBOARD 0x002540

static void classic_send_now()
{
    hid_device_send_interrupt_message(s_classic_cid, s_classic_report, s_classic_report_len);
}

static uint8_t classic_queue(uint8_t report_id, const uint8_t *data, uint16_t len)
{
    if (!s_classic_open)
    {
        return ERROR_CODE_UNKNOWN_CONNECTION_IDENTIFIER;
    }
    // Only a gamepad report replaces one that's waiting: the keyboard's and mouse's have to go out in order
    if (s_classic_pending && (report_id != ReportIdGamepad || s_classic_report[1] != report_id))
    {
        return BTSTACK_ACL_BUFFERS_FULL;
    }
    len = btstack_min(len, sizeof(s_classic_report) - 2);
    s_classic_report[0] = (HID_MESSAGE_TYPE_DATA << 4) | HID_REPORT_TYPE_INPUT;
    s_classic_report[1] = report_id;
    memcpy(s_classic_report + 2, data, len);
    s_classic_report_len = len + 2;
    if (s_classic_pending)
    {
        return ERROR_CODE_SUCCESS;
    }
    // Straight out when the controller has room: waiting for a can send now event added ~0.1ms
    if (hci_can_send_acl_packet_now(s_classic_handle))
    {
        classic_send_now();
        return ERROR_CODE_SUCCESS;
    }
    s_classic_pending = true;
    hid_device_request_can_send_now_event(s_classic_cid);
    return ERROR_CODE_SUCCESS;
}

// Discoverable, and the BLE config service advertised, only while no host is connected
static void classic_update_visibility()
{
    bool idle = s_classic && !s_classic_open;
    gap_discoverable_control(idle);
    gap_advertisements_enable(idle);
}

// Pages the host we last connected to. It holds the radio for up to the page timeout, so only when there's a
// reason to think the host is there: the stack coming up, the link dropping, or someone using the controller.
static void classic_connect_host()
{
    if (!s_classic || s_classic_cid || !s_classic_has_host || hci_get_state() != HCI_STATE_WORKING)
    {
        return;
    }
    s_classic_page_ms = millis();
    printf("bt classic page %s\r\n", bd_addr_to_str(s_classic_host));
    if (hid_device_connect(s_classic_host, &s_classic_cid) != ERROR_CODE_SUCCESS)
    {
        s_classic_cid = 0;
    }
}

static void classic_page_timer_handler(btstack_timer_source_t *timer)
{
    UNUSED(timer);
    classic_connect_host();
}

static void classic_write_link_policy()
{
    if (!s_classic_policy_pending || s_classic_handle == HCI_CON_HANDLE_INVALID || !hci_can_send_command_packet_now())
    {
        return;
    }
    s_classic_policy_pending = false;
    hci_connection_t *conn = hci_connection_for_handle(s_classic_handle);
    // No sniff, which hosts put HID links into when idle, delaying the next press. Role switch stays allowed
    // until we're master.
    hci_send_cmd(&hci_write_link_policy_settings, s_classic_handle,
                 conn && conn->role == HCI_ROLE_MASTER ? 0 : LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
}

static int classic_get_report(uint16_t cid, hid_report_type_t report_type, uint16_t report_id, int *out_report_size, uint8_t *out_report)
{
    UNUSED(cid);
    *out_report_size = 0;
    if (report_type == HID_REPORT_TYPE_INPUT && report_id == ReportIdSantrollerCapabilities && s_instance)
    {
        out_report[0] = s_instance->subtype;
        out_report[1] = s_instance->capabilities;
        *out_report_size = 2;
    }
    // with no report, the host is told the request isn't supported
    return 1;
}

static bool handle_output_report(uint8_t report_id, const uint8_t *report_data, uint16_t report_len);

static void classic_report_data(uint16_t cid, hid_report_type_t report_type, uint16_t report_id, int report_size, uint8_t *report)
{
    UNUSED(cid);
    if (report_type == HID_REPORT_TYPE_OUTPUT && handle_output_report(report_id, report, report_size) && s_instance)
    {
        const uint8_t caps[2] = {s_instance->subtype, s_instance->capabilities};
        classic_queue(ReportIdSantrollerCapabilities, caps, sizeof(caps));
    }
}

// SET_REPORT on the control channel, the report id first
static void classic_set_report(uint16_t cid, hid_report_type_t report_type, int report_size, uint8_t *report)
{
    if (report_size > 0)
    {
        classic_report_data(cid, report_type, report[0], report_size - 1, report + 1);
    }
}

static void classic_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    UNUSED(channel);
    UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_HID_META)
    {
        return;
    }
    switch (hci_event_hid_meta_get_subevent_code(packet))
    {
    case HID_SUBEVENT_CONNECTION_OPENED: {
        uint8_t status = hid_subevent_connection_opened_get_status(packet);
        if (status != ERROR_CODE_SUCCESS)
        {
            printf("bt classic conn fail st=%02x\r\n", status);
            s_classic_cid = 0;
            break;
        }
        bd_addr_t addr;
        hid_subevent_connection_opened_get_bd_addr(packet, addr);
        s_classic_cid = hid_subevent_connection_opened_get_hid_cid(packet);
        s_classic_handle = hid_subevent_connection_opened_get_con_handle(packet);
        s_classic_open = true;
        s_classic_fresh = true;
        s_classic_pending = false;
        hci_connection_t *conn = hci_connection_for_handle(s_classic_handle);
        bool slave = conn && conn->role == HCI_ROLE_SLAVE;
        printf("bt classic conn %s %s\r\n", bd_addr_to_str(addr), slave ? "slave" : "master");
        if (slave)
        {
            gap_request_role(addr, HCI_ROLE_MASTER);
        }
        s_classic_policy_pending = true;
        classic_write_link_policy();
        if (!s_classic_has_host || bd_addr_cmp(addr, s_classic_host) != 0)
        {
            memcpy(s_classic_host, addr, sizeof(bd_addr_t));
            s_classic_has_host = true;
            update_aux_bluetooth_pairing(DeviceFactory::kClassicGamepadHostPairingId, addr, "", false, SubType_Gamepad,
                                         BtControllerType_BtControllerTypeGeneric, 0, 0, nullptr);
        }
        classic_update_visibility();
        break;
    }
    case HID_SUBEVENT_CONNECTION_CLOSED:
        printf("bt classic disc\r\n");
        s_classic_cid = 0;
        s_classic_open = false;
        s_classic_pending = false;
        classic_update_visibility();
        break;
    case HID_SUBEVENT_CAN_SEND_NOW:
        if (s_classic_pending && s_classic_open)
        {
            s_classic_pending = false;
            classic_send_now();
        }
        break;
    default:
        break;
    }
}

static void classic_start(BTGamepadDevice *device)
{
    s_classic = true;
    // The HID PSMs are ours now, the HID host only gets the controllers it knows (hid_incoming_handler)
    btstack_classic_set_accept_incoming(false);
    const uint8_t *descriptor = device->subtype == SubType_KeyboardMouse ? desc_hid_report_keyboard
                                : device->subtype == SubType_Dancepad    ? desc_hid_report_buttons
                                                                         : desc_hid_report_hat;
    uint16_t descriptor_len = device->subtype == SubType_KeyboardMouse ? desc_hid_report_keyboard_len
                              : device->subtype == SubType_Dancepad    ? sizeof(desc_hid_report_buttons)
                                                                       : sizeof(desc_hid_report_hat);
    bool keyboard = device->subtype == SubType_KeyboardMouse;
    hid_device_init(false, descriptor_len, descriptor);
    // Santroller commands are shorter than the output report
    hid_device_accept_truncated_hid_reports(true);
    hid_device_register_packet_handler(classic_packet_handler);
    hid_device_register_report_request_callback(classic_get_report);
    hid_device_register_report_data_callback(classic_report_data);
    hid_device_register_set_report_callback(classic_set_report);

    // virtual cable, remote wake, reconnect initiate and normally connectable, like a Sixaxis or Xbox pad
    hid_sdp_record_t record = {(uint16_t)(keyboard ? 0x40 : 0x08), 0, 1, 1, 1, true, false, 0xFFFF, 0xFFFF, 0x0C80,
                               descriptor, descriptor_len, s_name};
    s_classic_hid_handle = sdp_create_service_record_handle();
    hid_create_sdp_record(s_classic_sdp_hid, s_classic_hid_handle, &record);
    btstack_assert(de_get_len(s_classic_sdp_hid) <= sizeof(s_classic_sdp_hid));
    sdp_register_service(s_classic_sdp_hid);
    s_classic_did_handle = sdp_create_service_record_handle();
    device_id_create_sdp_record(s_classic_sdp_did, s_classic_did_handle, DEVICE_ID_VENDOR_ID_SOURCE_USB,
                                0x1209, 0x2883, pnp_version_for(device->subtype));
    btstack_assert(de_get_len(s_classic_sdp_did) <= sizeof(s_classic_sdp_did));
    sdp_register_service(s_classic_sdp_did);

    gap_set_local_name(s_name);
    gap_set_class_of_device(keyboard ? CLASSIC_COD_KEYBOARD : CLASSIC_COD_GAMEPAD);
    // Pairs without asking to compare numbers, as there's nothing to show them on. Shared with the HID host,
    // so it is put back when we're done
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    gap_set_bondable_mode(1);

    DeviceFactory::BluetoothPairingStateData host;
    s_classic_has_host = DeviceFactory::get_bluetooth_pairing_state(DeviceFactory::kClassicGamepadHostPairingId, host) &&
                         !host.ble;
    if (s_classic_has_host)
    {
        memcpy(s_classic_host, host.mac, sizeof(bd_addr_t));
    }
    btstack_run_loop_set_timer_handler(&s_classic_page_timer, classic_page_timer_handler);
    classic_update_visibility();
    // otherwise done once the stack is up
    classic_connect_host();
}

static void classic_stop()
{
    if (!s_classic)
    {
        return;
    }
    s_classic = false;
    btstack_run_loop_remove_timer(&s_classic_page_timer);
    if (s_classic_cid)
    {
        hid_device_disconnect(s_classic_cid);
    }
    // Closing the HID channels leaves the ACL link up, and the host keeps it
    if (s_classic_handle != HCI_CON_HANDLE_INVALID)
    {
        gap_disconnect(s_classic_handle);
    }
    s_classic_cid = 0;
    s_classic_open = false;
    s_classic_pending = false;
    s_classic_handle = HCI_CON_HANDLE_INVALID;
    s_classic_policy_pending = false;
    gap_discoverable_control(0);
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_DISPLAY_YES_NO);
    gap_set_local_name("BTstack 00:00:00:00:00:00");
    gap_set_class_of_device(0x007a020c);
    hid_device_register_report_request_callback(nullptr);
    hid_device_register_report_data_callback(nullptr);
    hid_device_register_set_report_callback(nullptr);
    hid_device_register_packet_handler(nullptr);
    sdp_unregister_service(s_classic_hid_handle);
    sdp_unregister_service(s_classic_did_handle);
    s_classic_hid_handle = 0;
    s_classic_did_handle = 0;
    hid_device_deinit();
    btstack_classic_set_accept_incoming(true);
}

void bt_classic_forget_host()
{
    DeviceFactory::BluetoothPairingStateData host;
    if (!DeviceFactory::get_bluetooth_pairing_state(DeviceFactory::kClassicGamepadHostPairingId, host))
    {
        return;
    }
    if (BluetoothStack::instance().initialized())
    {
        BtStackLock lock;
        if (s_classic_handle != HCI_CON_HANDLE_INVALID)
        {
            gap_disconnect(s_classic_handle);
        }
        gap_drop_link_key_for_bd_addr(host.mac);
    }
    s_classic_has_host = false;
    remove_aux_bluetooth_pairing(DeviceFactory::kClassicGamepadHostPairingId);
}

bool check_bluetooth_ready()
{
    return con_handle != HCI_CON_HANDLE_INVALID || s_classic_open;
}
int get_bt_address(uint8_t *addr)
{
    BtStackLock lock;
    bd_addr_t local_addr;
    gap_local_bd_addr(local_addr);
    memcpy(addr, bd_addr_to_str(local_addr), SIZE_OF_BD_ADDRESS);
    return SIZE_OF_BD_ADDRESS;
}
// One of the keyboard / mouse / media key reports, over whichever transport is in use
static uint8_t send_input(uint8_t report_id, const uint8_t *data, uint16_t len)
{
    return s_classic ? classic_queue(report_id, data, len) : hids_device_send_input_report_for_id(con_handle, report_id, data, len);
}

// Returns the HCI status, so a report that couldn't go out (e.g. no ACL buffers free) can be retried
static uint8_t send_report(uint8_t size, uint8_t *report)
{
    BtStackLock lock;
    if (s_classic)
    {
        return size ? classic_queue(report[0], report + 1, size - 1) : ERROR_CODE_SUCCESS;
    }
    if (con_handle == HCI_CON_HANDLE_INVALID)
    {
        return ERROR_CODE_UNKNOWN_CONNECTION_IDENTIFIER;
    }
    uint8_t status;
    if (size > 0 && report[0] == ReportIdSantrollerCapabilities)
    {
        status = hids_device_send_input_report_for_id(con_handle, ReportIdSantrollerCapabilities, report + 1, size - 1);
    }
    else
    {
        status = hids_device_send_input_report(con_handle, report + 1, size - 1);
    }
    // Logged when it changes, as a failing report is retried every loop
    static uint8_t s_last_status = ERROR_CODE_SUCCESS;
    if (status != s_last_status)
    {
        printf("bt in report st=%02x acl free=%d\r\n", status,
               hci_number_free_acl_slots_for_handle(con_handle));
        s_last_status = status;
    }
    return status;
}
static void get_report_callback(hci_con_handle_t con_hdl, hid_report_type_t report_type, uint16_t report_id, uint16_t max_report_size, uint8_t *out_report)
{
    UNUSED(con_hdl);
    UNUSED(report_type);
    if (report_id == ReportIdSantrollerCapabilities && s_instance)
    {
        if (max_report_size >= 2)
        {
            out_report[0] = s_instance->subtype;
            out_report[1] = s_instance->capabilities;
        }
    }
}

void set_battery_state(uint8_t state)
{
    BtStackLock lock;
    battery = state;
    battery_service_server_set_battery_value(state);
}
BTGamepadDevice::BTGamepadDevice(bool config_only, bool classic) : m_config_only(config_only), m_classic(classic && !config_only)
{
}
BTGamepadDevice::~BTGamepadDevice()
{
    deinitialize();
}

void BTGamepadDevice::deinitialize()
{
    BtStackLock lock;
    if (!m_initialized)
    {
        return;
    }
    // The GATT database may be about to change, so drop the host even if it never subscribed to reports
    if (peripheral_handle != HCI_CON_HANDLE_INVALID)
    {
        gap_disconnect(peripheral_handle);
    }
    else if (con_handle != HCI_CON_HANDLE_INVALID)
    {
        gap_disconnect(con_handle);
    }
    con_handle = HCI_CON_HANDLE_INVALID;
    peripheral_handle = HCI_CON_HANDLE_INVALID;
    classic_stop();
    s_instance = nullptr;
    hids_device_register_get_report_callback(nullptr);
    hids_device_register_packet_handler(nullptr);
    gap_advertisements_enable(0);
    gap_advertisements_set_data(0, nullptr);
    gap_scan_response_set_data(0, nullptr);
    hci_remove_event_handler(&hci_event_callback_registration);
    sm_remove_event_handler(&sm_event_callback_registration);
    sm_set_request_security(false);
    // clears every registered service handler, so the next init starts clean, possibly with the other database
    bt_config_service_deinit();
    bt_gatt_changes_deinit();
    att_server_deinit();
    m_initialized = false;
    printf("bt pad deinit\r\n");
}

// Sets s_name for this instance, returning true if it changed
bool BTGamepadDevice::update_name()
{
    const char *name = nullptr;
    if (!m_config_only && !profiles.empty() && profiles[0]->name[0])
    {
        name = profiles[0]->name;
    }
    else
    {
        name = ConfigManager::instance().get_device_name();
    }
    if (!name)
    {
        name = "SantrollerBT";
    }
    if (strncmp(s_name, name, sizeof(s_name) - 1) == 0)
    {
        return false;
    }
    strncpy(s_name, name, sizeof(s_name) - 1);
    s_name[sizeof(s_name) - 1] = '\0';
    return true;
}

void BTGamepadDevice::refresh_name()
{
    BtStackLock lock;
    if (m_initialized)
    {
        apply_name();
    }
}

void BTGamepadDevice::apply_name()
{
    if (!update_name())
    {
        return;
    }
    // The GAP name is read from s_name, so only the advertisement needs redoing. A connected host keeps the name it
    // has until it reads it again.
    set_advertisement(s_appearance);
    if (m_classic)
    {
        // btstack keeps the pointer, but only sends the name when it is set
        gap_set_local_name(s_name);
    }
    printf("bt adv as %s\r\n", s_name);
}

void BTGamepadDevice::initialize()
{
    BtStackLock lock;
    if (m_initialized)
    {
        // Kept across a reload (ProfileManager::reuse_bt_gamepad_instance), the profile's name may have changed
        apply_name();
        return;
    }
    if (!ConfigManager::instance().has_bluetooth())
    {
        printf("bt pad off, bt disabled in cfg\r\n");
        return;
    }
    printf("bt pad init%s\r\n", m_config_only ? " (config only)" : m_classic ? " (classic)" : "");
    if (!BluetoothStack::instance().begin())
    {
        printf("bt pad off, stack start fail\r\n");
        return;
    }
    s_instance = this;
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    // The SM settings are shared with the BLE central (ble_main). No MITM: with no IO it is Just Works either way, but as
    // a central btstack would then re-pair a Just Works bond instead of re-encrypting it, which bonded devices reject
    sm_set_authentication_requirements(SM_AUTHREQ_SECURE_CONNECTION | SM_AUTHREQ_BONDING);
    // Ask hosts that connect to us to encrypt the link (only applies when we're the peripheral). macOS never pairs on
    // its own, and a host that forgot us re-pairs instead of hitting the encrypted reports without keys.
    sm_set_request_security(true);

    // setup ATT server. Each mode has its own database (bt.gatt, bt_keyboard.gatt, bt_config.gatt) whose HID
    // service only references the reports in that mode's report map. They're laid out differently, so a
    // bonded host is sent Service Changed when the mode changed since it last connected (bt_gatt_changes).
    uint16_t config_start = ATT_SERVICE_ORG_BLUETOOTH_SERVICE_HUMAN_INTERFACE_DEVICE_02_START_HANDLE;
    uint16_t config_end = ATT_SERVICE_ORG_BLUETOOTH_SERVICE_HUMAN_INTERFACE_DEVICE_02_END_HANDLE;
    const uint8_t *db = profile_data;
    // In classic mode BLE is only there for the configurator
    bool ble_config_only = m_config_only || m_classic;
    if (ble_config_only)
    {
        db = bt_config_only_profile(&config_start, &config_end);
    }
    else if (subtype == SubType_KeyboardMouse)
    {
        db = bt_keyboard_profile(&config_start, &config_end);
    }
    update_name();
    // Each database / report map, and each subtype (the PnP ID version), is advertised from its own address, as
    // hosts don't reliably notice any of them changing under the same one (bt_identity.h). Before the ATT server,
    // as it changes which hosts are bonded.
    bt_identity_set(subtype, ble_config_only);
    att_server_init(db, att_read_callback, NULL);
    att_server_register_packet_handler(packet_handler);
    bt_gatt_changes_init();

    // setup battery service
    battery_service_server_init(battery);

    // setup device information service
    device_information_service_server_init();
    // the version carries the subtype, as hosts that can't send the capabilities report (Wine's SDL backend) still get
    // the version. Only the subtype, as hosts only read it when they pair, and each subtype has its own identity
    // (bt_identity.h)
    device_information_service_server_set_pnp_id(DEVICE_ID_VENDOR_ID_SOURCE_USB, 0x1209, 0x2883,
                                                 ble_config_only ? 0 : pnp_version_for(subtype));
    // btstack keeps the pointer, so this has to outlive init
    static char id[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];
    pico_get_unique_board_id_string(id, sizeof(id));
    device_information_service_server_set_serial_number(id);
    memset(report_storage, 0, sizeof(report_storage));
    uint16_t num_reports = sizeof(report_storage) / sizeof(report_storage[0]);
    // the config only database has no gamepad HID service
    switch (ble_config_only ? SubType_Unknown : subtype)
    {
    case SubType_Unknown:
        break;
    case SubType_KeyboardMouse:
        hids_device_init_with_storage(0, desc_hid_report_keyboard, desc_hid_report_keyboard_len, num_reports, report_storage);
        break;
    case SubType_Dancepad:
        hids_device_init_with_storage(0, desc_hid_report_buttons, sizeof(desc_hid_report_buttons), num_reports, report_storage);
        break;
    default:
        hids_device_init_with_storage(0, desc_hid_report_hat, sizeof(desc_hid_report_hat), num_reports, report_storage);
        break;
    }
    if (!ble_config_only)
    {
        hids_device_register_get_report_callback(get_report_callback);
    }

    // lets the configurator talk to us over bluetooth
    bt_config_service_init(config_start, config_end);

    // setup advertisements, every 30ms, or about once a second when only the configurator needs to find us
    uint16_t adv_int_min = ble_config_only ? 0x0664 : 0x0030;
    uint16_t adv_int_max = adv_int_min;
    uint8_t adv_type = 0;
    bd_addr_t null_addr;
    memset(null_addr, 0, 6);
    gap_advertisements_set_params(adv_int_min, adv_int_max, adv_type, 0, null_addr, 0x07, 0x00);

    switch (ble_config_only ? SubType_Unknown : subtype)
    {
    case SubType_Unknown:
        // While only the configurator can connect, show up as a generic HID device rather than a gamepad
        set_advertisement(APPEARANCE_GENERIC_HID);
        break;
    case SubType_KeyboardMouse:
        set_advertisement(APPEARANCE_KEYBOARD);
        break;
    default:
        set_advertisement(APPEARANCE_GAMEPAD);
        break;
    }
    gap_advertisements_enable(1);
    {
        bd_addr_t local_addr;
        uint8_t local_addr_type;
        gap_le_get_own_advertisements_address(&local_addr_type, local_addr);
        printf("bt adv %s from %s, %s %d\r\n", s_name, bd_addr_to_str(local_addr), ble_config_only ? "cfg only, st" : "st", subtype);
    }
    if (m_classic)
    {
        classic_start(this);
    }

    // register for HCI events
    hci_event_callback_registration.callback = &packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);

    // register for SM events
    sm_event_callback_registration.callback = &packet_handler;
    sm_add_event_handler(&sm_event_callback_registration);

    // register for HIDS
    if (!ble_config_only)
    {
        hids_device_register_packet_handler(packet_handler);
    }

    memset(&m_initial_report, 0, sizeof(m_initial_report));
    switch (subtype)
    {
    case RockBandDrums: {
        XInputRockBandDrums_Data_t *report = (XInputRockBandDrums_Data_t *)&m_initial_report;
        report->redVelocity = -1;
        report->blueVelocity = -1;
        report->greenVelocity = 0;
        report->yellowVelocity = 0;
        break;
    }
    case GuitarHeroGuitar: {
        XInputGuitarHeroGuitar_Data_t *report = (XInputGuitarHeroGuitar_Data_t *)&m_initial_report;
        report->whammy = INT16_MIN;
        break;
    }
    case RockBandGuitar: {
        XInputRockBandGuitar_Data_t *report = (XInputRockBandGuitar_Data_t *)&m_initial_report;
        report->whammy = INT16_MIN;
        break;
    }
    case LiveGuitar: {
        XInputGHLGuitar_Data_t *report = (XInputGHLGuitar_Data_t *)&m_initial_report;
        // As on an Xbox 360 GHL guitar, whammy rests at 0
        report->whammy = 0;
        break;
    }
    case GuitarHeroDrums: {
        XInputGuitarHeroDrums_Data_t *report = (XInputGuitarHeroDrums_Data_t *)&m_initial_report;
        report->leftThumbClick = true;
        break;
    }
    case Wheel: {
        // the pedals rest at their minimum, see WheelAxisMapping::update_hid
        PCGamepadDpad_Data_t *report = (PCGamepadDpad_Data_t *)&m_initial_report;
        report->leftStickY = INT16_MIN;
        report->rightStickX = INT16_MIN;
        report->rightStickY = INT16_MIN;
        break;
    }
    default:
        break;
    }
    XInputGamepad_Data_t *gamepad = (XInputGamepad_Data_t *)m_initial_report;
    gamepad->rsize = sizeof(XInputGamepad_Data_t);
    m_reports.reset();
    m_initialized = true;
}

void BTGamepadDevice::process_keyboard_mouse(bool full_poll, bool send_events)
{
    for (const auto &profile : profiles)
    {
        profile->reset_drum_state();
        profile->keyboard_state().clear_all();
        profile->mouse_state().clear_all();
        profile->consumer_state().clear_all();
        for (const auto &mapping : profile->mappings)
        {
            mapping->update(full_poll, send_events);
            mapping->update_hid(m_epin_buffer);
        }
        for (const auto &led : profile->leds)
        {
            led->update(full_poll, send_events);
        }
    }
    m_reports.collect(profiles);
    BtStackLock lock;
    if (!bt_gamepad_connected())
    {
        return;
    }
    // Reports that can't go out yet (no ACL buffers) stay pending and are retried next loop
    KeyboardReport keyboard;
    if (m_reports.keyboard_pending(keyboard))
    {
        uint8_t status = !protocol_mode ? hids_device_send_boot_keyboard_input_report(con_handle, (const uint8_t *)&keyboard, KEYBOARD_BOOT_REPORT_SIZE)
                                        : send_input(KEYBOARD_REPORT_ID, (const uint8_t *)&keyboard, sizeof(keyboard));
        if (status == ERROR_CODE_SUCCESS)
        {
            m_reports.keyboard_sent(keyboard);
        }
        return;
    }
    // boot protocol only has a keyboard and mouse, so media keys need report protocol
    ConsumerReport consumer;
    // one report per pass, but a media key report that can't go out doesn't hold the mouse back
    if (protocol_mode && m_reports.consumer_pending(consumer) &&
        send_input(CONSUMER_REPORT_ID, (const uint8_t *)&consumer, sizeof(consumer)) == ERROR_CODE_SUCCESS)
    {
        m_reports.consumer_sent(consumer);
        return;
    }
    MouseReport mouse;
    if (protocol_mode && m_reports.mouse_pending(mouse) &&
        send_input(MOUSE_REPORT_ID, (const uint8_t *)&mouse, sizeof(mouse)) == ERROR_CODE_SUCCESS)
    {
        m_reports.mouse_sent(mouse);
    }
}

bool bt_gamepad_connected()
{
    return con_handle != HCI_CON_HANDLE_INVALID || s_classic_open;
}

bool bt_peripheral_connected()
{
    return peripheral_handle != HCI_CON_HANDLE_INVALID;
}

void bt_peripheral_disconnect()
{
    BtStackLock lock;
    if (peripheral_handle != HCI_CON_HANDLE_INVALID)
    {
        gap_disconnect(peripheral_handle);
    }
}

bool bt_gamepad_advertising()
{
    // BTstack advertises while it has room for another peripheral connection, which is only ever one here.
    // The classic gamepad is discoverable instead, until its host connects.
    return s_instance && peripheral_handle == HCI_CON_HANDLE_INVALID && !s_classic_open &&
           BluetoothStack::instance().is_powered() && hci_get_state() == HCI_STATE_WORKING;
}

void BTGamepadDevice::process(bool full_poll, bool send_events)
{
    if (m_initialized)
    {
        bt_config_service_process(full_poll, send_events);
    }
    // the battery service starts with the current level, so only changes after that need sending
    uint8_t level = BatteryManager::instance().level();
    if (m_initialized && level != battery)
    {
        set_battery_state(level);
    }
    if (m_config_only)
    {
        return;
    }
    if (m_classic)
    {
        BtStackLock lock;
        // Someone picking up the controller is the time to look for its host, like a real one does
        if (!s_classic_cid && s_classic_has_host && millis() - s_classic_page_ms > 5000 &&
            InactivityManager::instance().idle_ms(millis()) < 100)
        {
            classic_connect_host();
        }
        if (s_classic_fresh)
        {
            s_classic_fresh = false;
            memset(m_last_report, 0, sizeof(m_last_report));
        }
        classic_write_link_policy();
    }
    if (!bt_gamepad_connected())
    {
        // Nothing to send to, but the inputs still need reading so presses count as activity,
        // which is what turns bluetooth back on after it times out
        for (const auto &profile : profiles)
        {
            for (const auto &mapping : profile->mappings)
            {
                mapping->update(full_poll, send_events);
            }
            for (const auto &led : profile->leds)
            {
                led->update(full_poll, send_events);
            }
        }
        return;
    }
    if (subtype == SubType_KeyboardMouse)
    {
        process_keyboard_mouse(full_poll, send_events);
        return;
    }
    {
        update_stagekit();
        PCGamepadDpad_Data_t *report = (PCGamepadDpad_Data_t *)m_epin_buffer;
        memcpy(m_epin_buffer, m_initial_report, sizeof(m_epin_buffer));
        report->rid = ReportIdGamepad;
        report->rsize = sizeof(PCGamepadDpad_Data_t);

        // Profiles are attached after construction, so this can't be cached in the constructor
        bool has_slider = false;
        for (const auto &profile : profiles)
        {
            has_slider |= profile->supports_slider;
            profile->reset_drum_state();
            for (const auto &mapping : profile->mappings)
            {
                mapping->update(full_poll, send_events);
                mapping->update_hid(m_epin_buffer);
            }
            for (const auto &led : profile->leds)
            {
                led->update(full_poll, send_events);
            }
        }
        // dance pads need to report the dpad as buttons, so skip the conversion to hat
        if (subtype != Dancepad)
        {
            // convert bitmask dpad to actual hid dpad
            report->dpad = GamepadButtonMapping::dpad_bindings[report->dpad];
        }
        if (subtype == GuitarHeroGuitar && has_slider)
        {
            // convert bitmask slider to actual hid slider
            XInputGuitarHeroGuitar_Data_t *reportGh = (XInputGuitarHeroGuitar_Data_t *)report;
            reportGh->slider = -((int8_t)(encode_gh5_slider(reportGh->slider) ^ 0x80) * -257);
        }
        // Only counted as sent once it goes out, so one that couldn't is retried next loop
        if (memcmp(m_last_report, m_epin_buffer, sizeof(XInputGamepad_Data_t)) != 0 &&
            send_report(sizeof(XInputGamepad_Data_t), m_epin_buffer) == ERROR_CODE_SUCCESS)
        {
            memcpy(m_last_report, m_epin_buffer, sizeof(XInputGamepad_Data_t));
        }
    }
}

// An output report from the host, BLE or classic, without its report id. Returns whether it asks for the
// capabilities report.
static bool handle_output_report(uint8_t report_id, const uint8_t *report_data, uint16_t report_len)
{
    if (!s_instance)
    {
        return false;
    }
    if (s_instance->subtype == SubType_KeyboardMouse)
    {
        // the lock lights, with or without the report id in front
        if (report_len >= 2 && report_data[0] == KEYBOARD_REPORT_ID)
            s_instance->set_keyboard_leds(report_data[1]);
        else if (report_len >= 1)
            s_instance->set_keyboard_leds(report_data[0]);
        return false;
    }
    if (report_id == ReportIdGamepad && santroller_handle_output_command(*s_instance, report_data, report_len))
    {
        // rumble / player LED / RGB / stage kit command
    }
    else if (report_id == ReportIdGamepad)
    {
        if (report_len >= 5)
        {
            uint8_t left = report_data[4] ? report_data[4] : report_data[1];
            uint8_t right = report_data[2];
            s_instance->set_rumble(left, right);
        }
        else if (report_len >= 3)
        {
            s_instance->set_rumble(report_data[1], report_data[2]);
        }
    }
    return report_id == ReportIdSantrollerCapabilities || (report_len > 0 && report_data[0] == ReportIdSantrollerCapabilities);
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    UNUSED(channel);
    UNUSED(size);

    if (packet_type != HCI_EVENT_PACKET)
        return;
    classic_write_link_policy();
    switch (hci_event_packet_get_type(packet))
    {
    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING)
        {
            bd_addr_t local_addr;
            gap_local_bd_addr(local_addr);
            printf("bt stack up, addr %s\r\n", bd_addr_to_str(local_addr));
            classic_connect_host();
        }
        else
        {
            // Powering the radio off drops everything without telling the HID device
            s_classic_cid = 0;
            s_classic_open = false;
            s_classic_pending = false;
            s_classic_handle = HCI_CON_HANDLE_INVALID;
        }
        break;
    case HCI_EVENT_ROLE_CHANGE: {
        bd_addr_t addr;
        hci_event_role_change_get_bd_addr(packet, addr);
        if (s_classic_open && bd_addr_cmp(addr, s_classic_host) == 0)
        {
            printf("bt classic role st=%02x %s\r\n", hci_event_role_change_get_status(packet),
                   hci_event_role_change_get_role(packet) == HCI_ROLE_MASTER ? "master" : "slave");
            // now without role switch, if we're master
            s_classic_policy_pending = true;
        }
        break;
    }
    case HCI_EVENT_META_GAP:
        if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE &&
            gap_subevent_le_connection_complete_get_status(packet) == ERROR_CODE_SUCCESS &&
            gap_subevent_le_connection_complete_get_role(packet) != HCI_ROLE_MASTER)
        {
            peripheral_handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
        }
        break;
    case HCI_EVENT_DISCONNECTION_COMPLETE: {
        hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);
        // 0x05 auth failure, 0x08 supervision timeout, 0x13 remote closed, 0x16 we closed, 0x3d MIC failure (bad keys)
        printf("bt disc h=%04x reason=%02x\r\n", handle, hci_event_disconnection_complete_get_reason(packet));
        if (handle == s_classic_handle)
        {
            s_classic_handle = HCI_CON_HANDLE_INVALID;
            s_classic_policy_pending = false;
            // Out of range or the host went to sleep: look for it again, as a real controller does. A host
            // that disconnected us on purpose (0x13) is left alone.
            if (s_classic && hci_event_disconnection_complete_get_reason(packet) == ERROR_CODE_CONNECTION_TIMEOUT)
            {
                btstack_run_loop_remove_timer(&s_classic_page_timer);
                btstack_run_loop_set_timer(&s_classic_page_timer, 1000);
                btstack_run_loop_add_timer(&s_classic_page_timer);
            }
            break;
        }
        // Every connection's disconnects come through here, including classic ones (e.g. a host reconnecting to a
        // bonded Wii Remote at the public address), which mustn't drop the host we're sending reports to
        if (handle != peripheral_handle && handle != con_handle)
        {
            break;
        }
        peripheral_handle = HCI_CON_HANDLE_INVALID;
        con_handle = HCI_CON_HANDLE_INVALID;
        s_capabilities_pending = false;
        bt_config_service_disconnected();
        break;
    }
    case HCI_EVENT_ENCRYPTION_CHANGE:
        printf("bt enc change h=%04x st=%02x on=%u\r\n", hci_event_encryption_change_get_connection_handle(packet), hci_event_encryption_change_get_status(packet), hci_event_encryption_change_get_encryption_enabled(packet));
        break;
    case SM_EVENT_PAIRING_STARTED: {
        bd_addr_t addr;
        sm_event_pairing_started_get_address(packet, addr);
        printf("bt pair start %s\r\n", bd_addr_to_str(addr));
        break;
    }
    case SM_EVENT_REENCRYPTION_STARTED: {
        bd_addr_t addr;
        sm_event_reencryption_started_get_address(packet, addr);
        printf("bt reenc start %s\r\n", bd_addr_to_str(addr));
        break;
    }
    case SM_EVENT_REENCRYPTION_COMPLETE:
        // a failure here usually means one side lost the bond, remove the device on the host and pair again
        printf("bt reenc done st=%02x\r\n", sm_event_reencryption_complete_get_status(packet));
        break;
    case SM_EVENT_IDENTITY_RESOLVING_SUCCEEDED: {
        bd_addr_t addr;
        sm_event_identity_resolving_succeeded_get_address(packet, addr);
        printf("bt bonded id %s\r\n", bd_addr_to_str(addr));
        break;
    }
    case SM_EVENT_IDENTITY_RESOLVING_FAILED: {
        bd_addr_t addr;
        sm_event_identity_resolving_failed_get_address(packet, addr);
        printf("bt %s not bonded\r\n", bd_addr_to_str(addr));
        break;
    }
    case SM_EVENT_IDENTITY_CREATED: {
        bd_addr_t addr;
        sm_event_identity_created_get_address(packet, addr);
        printf("bt bond stored %s\r\n", bd_addr_to_str(addr));
        break;
    }
    case SM_EVENT_AUTHORIZATION_RESULT:
        printf("bt authz %u\r\n", sm_event_authorization_result_get_authorization_result(packet));
        break;
    case ATT_EVENT_CONNECTED:
        printf("bt att conn h=%04x\r\n", att_event_connected_get_handle(packet));
        break;
    case ATT_EVENT_DISCONNECTED:
        printf("bt att disc h=%04x\r\n", att_event_disconnected_get_handle(packet));
        break;
    case ATT_EVENT_MTU_EXCHANGE_COMPLETE:
        printf("bt mtu %u\r\n", att_event_mtu_exchange_complete_get_MTU(packet));
        break;
    case SM_EVENT_JUST_WORKS_REQUEST:
        printf("just works\r\n");
        sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
        break;
    case SM_EVENT_NUMERIC_COMPARISON_REQUEST:
        printf("numeric cmp %" PRIu32 "\r\n", sm_event_numeric_comparison_request_get_passkey(packet));
        sm_numeric_comparison_confirm(sm_event_passkey_display_number_get_handle(packet));
        break;
    case SM_EVENT_PASSKEY_DISPLAY_NUMBER:
        printf("passkey %" PRIu32 "\r\n", sm_event_passkey_display_number_get_passkey(packet));
        break;
    case SM_EVENT_PAIRING_COMPLETE:
        switch (sm_event_pairing_complete_get_status(packet))
        {
        case ERROR_CODE_SUCCESS:
            printf("pair ok\r\n");
            break;
        case ERROR_CODE_CONNECTION_TIMEOUT:
            printf("pair fail timeout\r\n");
            break;
        case ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION:
            printf("pair fail disc\r\n");
            break;
        case ERROR_CODE_AUTHENTICATION_FAILURE:
            // reason is an SM_REASON_* code, e.g. 0x05 pairing not supported, 0x08 unspecified, 0x0b DHKey check failed
            printf("pair fail auth reason=%02x\r\n", sm_event_pairing_complete_get_reason(packet));
            break;
        default:
            printf("pair fail st=%02x reason=%02x\r\n", sm_event_pairing_complete_get_status(packet), sm_event_pairing_complete_get_reason(packet));
            break;
        }
        break;
    case HCI_EVENT_LE_META:
        switch (hci_event_le_meta_get_subevent_code(packet))
        {
        case HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE_V1: {
            // used instead of LE_CONNECTION_COMPLETE when address resolution is enabled
            bd_addr_t addr;
            hci_subevent_le_enhanced_connection_complete_v1_get_peer_addresss(packet, addr);
            printf("bt le conn st=%02x h=%04x role=%u %s t=%u\r\n",
                   hci_subevent_le_enhanced_connection_complete_v1_get_status(packet),
                   hci_subevent_le_enhanced_connection_complete_v1_get_connection_handle(packet),
                   hci_subevent_le_enhanced_connection_complete_v1_get_role(packet),
                   bd_addr_to_str(addr),
                   hci_subevent_le_enhanced_connection_complete_v1_get_peer_address_type(packet));
            break;
        }
        case HCI_SUBEVENT_LE_CONNECTION_COMPLETE: {
            bd_addr_t addr;
            hci_subevent_le_connection_complete_get_peer_address(packet, addr);
            printf("bt le conn st=%02x h=%04x role=%u %s\r\n",
                   hci_subevent_le_connection_complete_get_status(packet),
                   hci_subevent_le_connection_complete_get_connection_handle(packet),
                   hci_subevent_le_connection_complete_get_role(packet),
                   bd_addr_to_str(addr));
            // print connection parameters (without using float operations)
            uint16_t conn_interval = hci_subevent_le_connection_complete_get_conn_interval(packet);
            printf("le conn done\r\n");
            printf(" interval %u.%02ums\r\n", conn_interval * 125 / 100, 25 * (conn_interval & 3));
            printf(" latency %u\r\n", hci_subevent_le_connection_complete_get_conn_latency(packet));
            break;
        }
        case HCI_SUBEVENT_LE_CONNECTION_UPDATE_COMPLETE: {
            // print connection parameters (without using float operations)
            uint16_t conn_interval = hci_subevent_le_connection_update_complete_get_conn_interval(packet);
            printf("le conn update\r\n");
            printf(" interval %u.%02ums\r\n", conn_interval * 125 / 100, 25 * (conn_interval & 3));
            printf(" latency %u\r\n", hci_subevent_le_connection_update_complete_get_conn_latency(packet));
            break;
        }
        default:
            break;
        }
        break;
    case HCI_EVENT_HIDS_META:
        switch (hci_event_hids_meta_get_subevent_code(packet))
        {
        case HIDS_SUBEVENT_INPUT_REPORT_ENABLE:
            con_handle = hids_subevent_input_report_enable_get_con_handle(packet);
            gap_request_connection_parameter_update(con_handle, 6, 7, 0, 100);
            printf("in report sub %u\r\n", hids_subevent_input_report_enable_get_enable(packet));
            break;
        case HIDS_SUBEVENT_OUTPUT_REPORT_ENABLE:
            con_handle = hids_subevent_output_report_enable_get_con_handle(packet);
            printf("out report sub %u\r\n", hids_subevent_output_report_enable_get_enable(packet));
            break;
        case HIDS_SUBEVENT_FEATURE_REPORT_ENABLE:
            con_handle = hids_subevent_feature_report_enable_get_con_handle(packet);
            printf("feat report sub %u\r\n", hids_subevent_feature_report_enable_get_enable(packet));
            break;
        case HIDS_SUBEVENT_BOOT_KEYBOARD_INPUT_REPORT_ENABLE:
            con_handle = hids_subevent_boot_keyboard_input_report_enable_get_con_handle(packet);
            printf("boot kbd sub %u\r\n", hids_subevent_boot_keyboard_input_report_enable_get_enable(packet));
            break;
        case HIDS_SUBEVENT_PROTOCOL_MODE:
            protocol_mode = hids_subevent_protocol_mode_get_protocol_mode(packet);
            printf("proto mode %s\r\n", hids_subevent_protocol_mode_get_protocol_mode(packet) ? "Report" : "Boot");
            break;
        case HIDS_SUBEVENT_SET_REPORT: {
            uint8_t report_id = hids_subevent_set_report_get_report_id(packet);
            uint8_t report_type = hids_subevent_set_report_get_report_type(packet);
            uint8_t report_len = hids_subevent_set_report_get_report_length(packet);
            const uint8_t *report_data = hids_subevent_set_report_get_report_data(packet);

            // We are inside the ATT write callback, and the outgoing buffer is held for the write response, so a
            // capabilities notification sent now is dropped. Answer once btstack can send again.
            if (report_type == HID_REPORT_TYPE_OUTPUT && handle_output_report(report_id, report_data, report_len) && s_instance)
            {
                s_capabilities_pending = true;
                hids_device_request_can_send_now_event(hids_subevent_set_report_get_con_handle(packet));
            }
            break;
        }
        case HIDS_SUBEVENT_CAN_SEND_NOW: {
            printf("can send\r\n");
            if (s_capabilities_pending && s_instance)
            {
                const uint8_t caps[2] = {s_instance->subtype, s_instance->capabilities};
                s_capabilities_pending = false;
                hids_device_send_input_report_for_id(hids_subevent_can_send_now_get_con_handle(packet),
                                                     ReportIdSantrollerCapabilities, caps, sizeof(caps));
            }
            break;
        }
        default:
            break;
        }
        break;

    default:
        break;
    }
}
