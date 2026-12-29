#include <btstack_tlv.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memory>
#include <unordered_map>
#include <vector>

#include "ble/gatt-service/battery_service_server.h"
#include "ble/gatt-service/device_information_service_server.h"
#include "ble/le_device_db.h"
#include "btstack.h"
#include "btstack_config.h"
#include "gap.h"
#include "hidparser.h"
#ifdef BT_HCI_DUMP
#include "hci_dump_embedded_stdout.h"
#endif
#include "devices/bt/bluetooth_stack.hpp"
#include "devices/usb/host/xinput_wireless_status.hpp"

#include "devices/bt/bt_host.hpp"
#include "devices/bt/bt_ble_host.hpp"
#include "devices/bt/bt_classic_rx.hpp"
#include "emulation/usb/usb_devices.h"
#include "managers/device_manager.hpp"
#include "config/device_factory.hpp"
#include "devices/bluetooth.hpp"
#include "protocols/ble_midi.hpp"
#include "emulation/bt/bt_config_service.h"

// ---------------------------------------------------------------------------
// Per-Connection State
// ---------------------------------------------------------------------------

#define SIZE_OF_BD_ADDRESS 18
#define MAX_DEVICES_TO_SCAN 10

static hid_protocol_mode_t protocol_mode = HID_PROTOCOL_MODE_REPORT;
// Shared by every connected HIDS host. A Santroller alone has two report maps (gamepad + config,
// ~415 bytes), and a truncated one loses the capabilities usage it is told apart from a Santroller 1 by
static uint8_t hid_descriptor_storage[MAX_NR_HIDS_HOSTS * 512];

// Guitar Hero Live iOS BLE Guitar characteristic UUID: 533e1524-3abe-f33f-cd00-594e8b0a8ea3
static const uint8_t ghl_ios_char_uuid[16] = {
    0x53, 0x3E, 0x15, 0x24, 0x3A, 0xBE, 0xF3, 0x3F,
    0xCD, 0x00, 0x59, 0x4E, 0x8B, 0x0A, 0x8E, 0xA3};

// Valve Steam Controller BLE characteristic UUID: 100f6c34-1735-4313-b402-38567131e5f3
static const uint8_t steam_ble_char_uuid[16] = {
    0x10, 0x0F, 0x6C, 0x34, 0x17, 0x35, 0x43, 0x13,
    0xB4, 0x02, 0x38, 0x56, 0x71, 0x31, 0xE5, 0xF3};
#define MAX_BLE_CONNECTIONS 4
#ifndef MAX_BLE_RECONNECT_CANDIDATES
#define MAX_BLE_RECONNECT_CANDIDATES 8 // match/exceed NVM_NUM_DEVICE_DB_ENTRIES
#endif
// Everything defaults to zero, as anything else would store the whole pool (3KB) in flash. ble_context_alloc sets
// the real starting values.
struct BleConnectionContext
{
    bool in_use = false;
    bool pending_destroy = false;

    hci_con_handle_t con_handle = 0;
    uint16_t hids_cid = 0;
    bd_addr_t addr = {};
    bd_addr_type_t addr_type = BD_ADDR_TYPE_LE_PUBLIC;
    uint16_t vid = 0;
    uint16_t pid = 0;
    uint16_t version = 0;
    uint16_t device_id = 0;
    bool is_ghl_guitar = false;
    bool found_ghl_char = false;
    // The portal and gamepad for Skylanders Trap Team on tablets, which use the ghl characteristic and notification
    // too. probe is which of their characteristics is being looked for, 0 until they are.
    bool is_skylanders = false;
    uint8_t skylanders_probe = 0;
    uint16_t skylanders_out_handle = 0;
    bool is_steam_controller = false;
    bool found_steam_char = false;
    // After the report characteristic is found, probe for the 2026 Steam Controller's input
    // characteristics: 1 = report 0x45, 2 = report 0x47
    uint8_t steam_probe = 0;
    bool found_triton_char = false;
    uint8_t triton_report_id = 0;
    bool is_midi = false;
    bool found_midi_char = false;
    SubType known_subtype = {};
    char paired_name[32] = {};
    gatt_client_characteristic_t ghl_characteristic = {};
    gatt_client_notification_t ghl_notification = {};
    gatt_client_characteristic_t steam_characteristic = {};
    gatt_client_notification_t steam_notification = {};
    gatt_client_characteristic_t triton_characteristic = {};
    gatt_client_notification_t triton_notification = {};
    gatt_client_characteristic_t midi_characteristic = {};
    gatt_client_notification_t midi_notification = {};

    bool pending_host_create = false;
    bool host_create_queued = false;
    uint16_t pending_hids_cid = 0;
    uint8_t desc_copy[512] = {};
    uint16_t desc_len = 0;
    // A Santroller with no profile using bluetooth, serving only its config service. Kept connected without a
    // host, so it isn't taken for the controller it was paired as. It drops us once a profile starts using
    // bluetooth, and is reconnected to then.
    bool config_only = false;

    std::shared_ptr<BluetoothHostInterface> host; // never touched by reset — see below
};

static BleConnectionContext s_context_pool[MAX_BLE_CONNECTIONS];

static BleConnectionContext *ble_context_alloc()
{
    for (auto &ctx : s_context_pool)
    {
        if (!ctx.in_use)
        {
            if (ctx.host)
            {
                printf("BUG: ble ctx reused with host set\r\n");
            }

            ctx.pending_destroy = false;
            ctx.con_handle = HCI_CON_HANDLE_INVALID;
            ctx.hids_cid = 0;
            memset(ctx.addr, 0, sizeof(ctx.addr));
            ctx.addr_type = BD_ADDR_TYPE_LE_PUBLIC;
            ctx.vid = 0;
            ctx.pid = 0;
            ctx.version = 0;
            ctx.device_id = 0;
            ctx.is_ghl_guitar = false;
            ctx.found_ghl_char = false;
            ctx.is_skylanders = false;
            ctx.skylanders_probe = 0;
            ctx.skylanders_out_handle = 0;
            ctx.is_steam_controller = false;
            ctx.found_steam_char = false;
            ctx.steam_probe = 0;
            ctx.found_triton_char = false;
            ctx.triton_report_id = 0;
            ctx.is_midi = false;
            ctx.found_midi_char = false;
            ctx.known_subtype = SubType_Unknown;
            ctx.paired_name[0] = '\0';
            memset(&ctx.ghl_characteristic, 0, sizeof(ctx.ghl_characteristic));
            memset(&ctx.ghl_notification, 0, sizeof(ctx.ghl_notification));
            memset(&ctx.steam_characteristic, 0, sizeof(ctx.steam_characteristic));
            memset(&ctx.steam_notification, 0, sizeof(ctx.steam_notification));
            memset(&ctx.triton_characteristic, 0, sizeof(ctx.triton_characteristic));
            memset(&ctx.triton_notification, 0, sizeof(ctx.triton_notification));
            memset(&ctx.midi_characteristic, 0, sizeof(ctx.midi_characteristic));
            memset(&ctx.midi_notification, 0, sizeof(ctx.midi_notification));

            ctx.pending_host_create = false;
            ctx.host_create_queued = false;
            ctx.pending_hids_cid = 0;
            ctx.desc_len = 0;
            ctx.config_only = false;

            ctx.in_use = true;
            return &ctx;
        }
    }
    printf("ble conn pool full\r\n");
    return nullptr;
}
static void ble_context_free(BleConnectionContext *ctx)
{
    ctx->in_use = false;
}

static BleConnectionContext *ble_context_by_handle(hci_con_handle_t handle)
{
    for (auto &ctx : s_context_pool)
        if (ctx.in_use && ctx.con_handle == handle)
            return &ctx;
    return nullptr;
}

static BleConnectionContext *ble_context_by_cid(uint16_t cid)
{
    for (auto &ctx : s_context_pool)
        if (ctx.in_use && ctx.hids_cid == cid)
            return &ctx;
    return nullptr;
}

// Scan result tracking
typedef struct
{
    bd_addr_t addr;
    bd_addr_type_t addr_type;
    char name_buffer[100];
    bool is_midi;
    bool is_skylanders;
} scan_data_t;

static scan_data_t scan_devices[MAX_DEVICES_TO_SCAN];
static uint8_t devices_found = 0;

// Central coordinator state
static bool s_ble_scanning = false;
static bool s_whitelist_active = false;
static bool s_direct_connect_pending = false;
// A Santroller advertises the config service, and puts its name in the scan response, so its advertisement is
// held off until the scan response names it
static bool s_awaiting_scan_response = false;
static bd_addr_t s_awaiting_scan_response_addr;
// background reconnect state, see ble_sync_reconnect / ble_tick
static uint32_t s_fast_reconnect_until = 0;
static bool s_whitelist_fast = false;
static bool s_want_whitelist = false;
static bool s_reconnect_paused = false;
static bool s_reconnect_allowed = true;

static btstack_timer_source_t s_scan_timer;
static btstack_timer_source_t s_direct_connect_timer;

// BTstack event registrations
static btstack_packet_callback_registration_t hci_event_callback_registration;
static btstack_packet_callback_registration_t sm_event_callback_registration;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// known is set to false when it had to be guessed, for something that was never bonded
static bd_addr_type_t ble_resolve_addr_type(const bd_addr_t mac, bool &known)
{
    known = true;
    int max_entries = le_device_db_max_count();
    for (int i = 0; i < max_entries; i++)
    {
        int db_addr_type = 0;
        bd_addr_t db_addr = {};
        le_device_db_info(i, &db_addr_type, db_addr, nullptr);
        if (bd_addr_cmp(db_addr, mac) == 0)
        {
            return (bd_addr_type_t)db_addr_type;
        }
    }
    known = false;
    // In BLE, static random addresses have the two MSBs set: 0b11xxxxxx (0xC0)
    if ((mac[0] & 0xC0) == 0xC0)
    {
        return BD_ADDR_TYPE_LE_RANDOM;
    }
    return BD_ADDR_TYPE_LE_PUBLIC;
}

static bool ble_is_mac_connected(const bd_addr_t mac)
{
    for (const auto &ctx : s_context_pool)
    {
        // a disconnected context lingers until ble_tick frees it, and mustn't keep its controller off the whitelist
        if (ctx.in_use && !ctx.pending_destroy && bd_addr_cmp(ctx.addr, mac) == 0)
        {
            return true;
        }
    }
    return false;
}

static void ble_sync_reconnect(void);

// Controllers disconnected on purpose aren't reconnected to for a while, as some keep
// advertising for a bit afterwards and would just be reconnected instead of turning off
#define BLE_DISCONNECT_HOLD_OFF_MS 15000
struct BleHoldOff
{
    bool active = false;
    bd_addr_t addr = {};
    uint32_t until = 0;
};
static BleHoldOff s_hold_offs[MAX_BLE_RECONNECT_CANDIDATES];

static bool ble_is_held_off(const bd_addr_t addr)
{
    for (const auto &hold_off : s_hold_offs)
    {
        if (hold_off.active && bd_addr_cmp(hold_off.addr, addr) == 0)
        {
            return true;
        }
    }
    return false;
}

static void ble_hold_off(const bd_addr_t addr)
{
    BleHoldOff *slot = nullptr;
    for (auto &hold_off : s_hold_offs)
    {
        if (hold_off.active && bd_addr_cmp(hold_off.addr, addr) == 0)
        {
            slot = &hold_off;
            break;
        }
        if (!hold_off.active && !slot)
        {
            slot = &hold_off;
        }
    }
    if (!slot)
    {
        slot = &s_hold_offs[0];
    }
    slot->active = true;
    bd_addr_copy(slot->addr, addr);
    slot->until = millis() + BLE_DISCONNECT_HOLD_OFF_MS;
}

static void ble_expire_hold_offs()
{
    bool expired = false;
    for (auto &hold_off : s_hold_offs)
    {
        if (hold_off.active && (int32_t)(millis() - hold_off.until) >= 0)
        {
            hold_off.active = false;
            expired = true;
        }
    }
    if (expired)
    {
        ble_sync_reconnect();
    }
}

void ble_disconnect(const bd_addr_t addr)
{
    for (const auto &ctx : s_context_pool)
    {
        if (ctx.in_use && bd_addr_cmp(ctx.addr, addr) == 0 && ctx.con_handle != HCI_CON_HANDLE_INVALID)
        {
            ble_hold_off(addr);
            gap_disconnect(ctx.con_handle);
        }
    }
}

static void ble_direct_connect_timeout(btstack_timer_source_t *ts)
{
    UNUSED(ts);
    printf("ble direct conn timeout\r\n");
    if (s_direct_connect_pending)
    {
        s_direct_connect_pending = false;
        gap_connect_cancel();
        ble_sync_reconnect();
    }
}

static void bt_stop_scan_timer(btstack_timer_source_t *ts)
{
    UNUSED(ts);
    printf("ble scan timeout\r\n");
    gap_stop_scan();
    s_ble_scanning = false;
    ble_sync_reconnect();
}

void ble_stop_scan()
{
    BtStackLock lock;
    btstack_run_loop_remove_timer(&s_scan_timer);
    gap_stop_scan();
    s_ble_scanning = false;
    ble_sync_reconnect();
}

void ble_start_scan()
{
    BtStackLock lock;
    printf("ble scan\r\n");
    devices_found = 0;
    if (s_direct_connect_pending)
    {
        s_direct_connect_pending = false;
        btstack_run_loop_remove_timer(&s_direct_connect_timer);
        gap_connect_cancel();
    }
    if (s_whitelist_active)
    {
        s_whitelist_active = false;
        gap_connect_cancel();
    }
    s_ble_scanning = true;
    s_awaiting_scan_response = false;
    gap_set_scan_parameters(1, 48, 48);
    gap_start_scan();
    btstack_run_loop_set_timer(&s_scan_timer, 5000);
    btstack_run_loop_set_timer_handler(&s_scan_timer, &bt_stop_scan_timer);
    btstack_run_loop_add_timer(&s_scan_timer);
}

bool ble_is_connecting()
{
    if (s_ble_scanning || s_direct_connect_pending)
        return true;
    for (const auto &ctx : s_context_pool)
    {
        if (ctx.in_use && !ctx.host && !ctx.config_only)
            return true;
    }
    return false;
}

bool ble_background_scan_active()
{
    return s_whitelist_active;
}

bool ble_discovery_active()
{
    return s_ble_scanning;
}

bool ble_has_connected_device()
{
    for (const auto &ctx : s_context_pool)
    {
        if (ctx.in_use && ctx.host && ctx.host->is_ready())
            return true;
    }
    return false;
}

// LE connection scan settings (units of 0.625ms). The CYW43 has one radio shared with
// classic links, and BTstack's default 30ms-in-60ms connection scan running forever for
// an absent BLE device starves e.g. a DS3 to one burst of reports every ~60ms. Background
// reconnects scan at a low duty cycle instead; a direct connect (pairing) stays fast.
static void ble_set_connection_scan(uint16_t interval, uint16_t window)
{
    gap_set_connection_parameters(interval, window,
                                  0x0008, 0x0018, 4, 0x0048, 0, 0); // BTstack's defaults for the rest
}
#define BLE_BACKGROUND_SCAN_INTERVAL 0x0280 // 400ms
#define BLE_BACKGROUND_SCAN_WINDOW 0x0030   // 30ms
// Controllers advertise hardest just after they are switched on, so background reconnects only scan at
// the rate above for a while after something likely brings one back (the stack starting, a controller
// disconnecting, or scanning resuming), then drop to a much lower duty cycle
#define BLE_SLOW_SCAN_INTERVAL 0x0640 // 1s
#define BLE_SLOW_SCAN_WINDOW 0x0018   // 15ms
#define BLE_FAST_RECONNECT_MS 60000
#define BLE_DIRECT_SCAN_INTERVAL 0x0060 // 60ms
#define BLE_DIRECT_SCAN_WINDOW 0x0030   // 30ms

static bool ble_reconnect_should_pause()
{
    // 360 wireless controllers share 2.4GHz with us and drop their link when we scan over them, so
    // don't scan in the background while one is linked. ble_tick resumes it afterwards.
    return !s_reconnect_allowed || xinput_wireless_controller_linked();
}

static void ble_sync_reconnect(void)
{
    if (s_ble_scanning || s_direct_connect_pending)
    {
        return;
    }
    // The CYW43 shares its radio, and even a low duty background scan for an absent BLE
    // device delays classic input reports (measured 60-70ms spikes on a DS3). Pause it
    // while a classic controller is connected; btc resyncs us when that changes.
    s_reconnect_paused = ble_reconnect_should_pause();
    if (btc_has_connected_device() || s_reconnect_paused)
    {
        if (s_whitelist_active)
        {
            gap_connect_cancel();
            s_whitelist_active = false;
        }
        return;
    }

    struct Candidate
    {
        bd_addr_t addr;
        bd_addr_type_t addr_type;
        bool type_known;
    };
    static Candidate candidates[MAX_BLE_RECONNECT_CANDIDATES];
    uint8_t candidate_count = 0;

    auto candidate_exists = [&](const bd_addr_t addr) {
        for (uint8_t i = 0; i < candidate_count; i++)
            if (bd_addr_cmp(candidates[i].addr, addr) == 0)
                return true;
        return false;
    };

    auto try_add_candidate = [&](const bd_addr_t addr) {
        if (candidate_count >= MAX_BLE_RECONNECT_CANDIDATES)
            return;
        if (candidate_exists(addr) || ble_is_held_off(addr))
            return;
        bd_addr_copy(candidates[candidate_count].addr, addr);
        candidates[candidate_count].addr_type = ble_resolve_addr_type(addr, candidates[candidate_count].type_known);
        candidate_count++;
    };

    // Only reconnect to controllers we have actually set up
    DeviceFactory::foreach_bluetooth_pairing_state([&](int32_t id, const DeviceFactory::BluetoothPairingStateData &state) {
        UNUSED(id);
        if (state.ble && !btstack_is_null_bd_addr(state.mac) && !ble_is_mac_connected(state.mac))
        {
            try_add_candidate(state.mac);
        } });

    // le_device_db isn't used as a fallback here: it also holds hosts (e.g. a PC) that bonded with
    // our bluetooth gamepad, and connecting out to those collides with them connecting to us

    s_want_whitelist = candidate_count > 0;
    if (candidate_count == 0)
    {
        if (s_whitelist_active)
        {
            gap_connect_cancel();
            s_whitelist_active = false;
        }
        return;
    }

    const bool fast = (int32_t)(s_fast_reconnect_until - millis()) > 0;
    if (s_whitelist_active && s_whitelist_fast != fast)
    {
        // switch scan rate: cancel now, ble_tick starts it again with the new rate
        gap_connect_cancel();
        s_whitelist_active = false;
        return;
    }

    gap_whitelist_clear();
    for (uint8_t i = 0; i < candidate_count; i++)
    {
        const auto &c = candidates[i];
        printf("ble reconn cand %s t=%d\r\n", bd_addr_to_str(c.addr), c.addr_type);
        gap_whitelist_add(c.addr_type, c.addr);
        if (!c.type_known && c.addr_type == BD_ADDR_TYPE_LE_RANDOM)
        {
            // A public address can look like a random one, so look for it as both
            gap_whitelist_add(BD_ADDR_TYPE_LE_PUBLIC, c.addr);
        }
    }

    if (!s_whitelist_active)
    {
        if (fast)
        {
            ble_set_connection_scan(BLE_BACKGROUND_SCAN_INTERVAL, BLE_BACKGROUND_SCAN_WINDOW);
        }
        else
        {
            ble_set_connection_scan(BLE_SLOW_SCAN_INTERVAL, BLE_SLOW_SCAN_WINDOW);
        }
        uint8_t status = gap_connect_with_whitelist();
        printf("ble whitelist conn st=%02x (%s)\r\n", status, fast ? "fast" : "slow");
        if (status == ERROR_CODE_SUCCESS)
        {
            s_whitelist_active = true;
            s_whitelist_fast = fast;
        }
    }
}

static void handle_outgoing_connection_error(hci_con_handle_t con_handle)
{
    printf("ble err h=%04x, disc\r\n", con_handle);
    gap_disconnect(con_handle);
}

// A Santroller 1 only reports its subtype through the PnP ID version, and it can be
// reconfigured as something else after pairing, so it needs reading on every connection
static bool ble_can_skip_dis(const BleConnectionContext *ctx)
{
    return ctx->vid != 0 && ctx->vid != SANTROLLER_VID;
}

static void ble_copy_descriptor(BleConnectionContext *ctx, uint16_t cid)
{
    const uint8_t *desc = hids_host_descriptor_storage_get_descriptor_data(cid, 0);
    uint16_t len = hids_host_descriptor_storage_get_descriptor_len(cid, 0);
    uint8_t status = hids_host_descriptor_storage_get_descriptor_status(cid, 0);
    if (status == ERROR_CODE_SUCCESS && desc && len > 0 && len <= sizeof(ctx->desc_copy))
    {
        memcpy(ctx->desc_copy, desc, len);
        ctx->desc_len = len;
    }
    else
    {
        // oversized, truncated or missing: create with no descriptor rather than parse part of one
        printf("ble report map bad cid=%04x len=%u st=%02x\r\n", cid, len, status);
        ctx->desc_len = 0;
    }
}

static void ble_register_hids_host(BleConnectionContext *ctx, uint16_t cid)
{
    if (!ctx || ctx->host || ctx->config_only)
        return;

    HID_ReportInfo_t *info = nullptr;
    uint8_t parse_result = HID_PARSE_Successful;
    if (ctx->desc_len > 0)
        parse_result = USB_ProcessHIDReport(ctx->desc_copy, ctx->desc_len, &info);

    // The config only database's HID service carries only the vendor config reports, which hidparser keeps none of
    if (ctx->vid == SANTROLLER_VID && ctx->pid == SANTROLLER_PID && parse_result == HID_PARSE_NoUnfilteredReportItems)
    {
        printf("ble santroller %s no bt profile, waiting\r\n", bd_addr_to_str(ctx->addr));
        ctx->config_only = true;
        return;
    }

    uint16_t device_id = BluetoothStack::instance().device_id();
    auto host = ble_create_host(ctx->vid, ctx->pid, ctx->version, device_id, info, ctx->known_subtype);
    host->set_ble(true);

    memcpy(host->m_addr, ctx->addr, 6);
    host->m_addr_type = ctx->addr_type;
    host->m_cid = cid;
    if (ctx->paired_name[0] && !host->m_name[0])
        strncpy(host->m_name, ctx->paired_name, sizeof(host->m_name) - 1);

    ctx->host = host;
    host->on_connected();
    bt_host_add_interface(host);
    bt_host_save_pairing(host, true);
    printf("ble host added %04x:%04x '%s'\r\n",
           ctx->vid, ctx->pid, host->m_name);
}

static void handle_gatt_client_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);

static void ble_skylanders_discover(BleConnectionContext *ctx, uint8_t characteristic)
{
    // BTstack copies it
    uint8_t uuid[16];
    memcpy(uuid, ghl_ios_char_uuid, sizeof(uuid));
    uuid[3] = characteristic;
    ctx->skylanders_probe = characteristic;
    gatt_client_discover_characteristics_for_handle_range_by_uuid128(
        handle_gatt_client_event, ctx->con_handle, 0x0001, 0xffff, uuid);
}

// ---------------------------------------------------------------------------
// GATT client events — called for HID service + device information
// ---------------------------------------------------------------------------

static void handle_gatt_client_event(uint8_t packet_type, uint16_t channel,
                                     uint8_t *packet, uint16_t size)
{
    UNUSED(packet_type);
    UNUSED(channel);
    UNUSED(size);

    uint8_t status = 0;
    uint8_t packet_type_code = hci_event_packet_get_type(packet);

    if (packet_type_code == GATT_EVENT_NOTIFICATION)
    {
        hci_con_handle_t handle = gatt_event_notification_get_handle(packet);
        auto ctx = ble_context_by_handle(handle);
        if (ctx && ctx->host)
        {
            ctx->host->handle_report(
                gatt_event_notification_get_value(packet),
                gatt_event_notification_get_value_length(packet));
        }
        return;
    }
    else if (packet_type_code == GATT_EVENT_CHARACTERISTIC_QUERY_RESULT)
    {
        hci_con_handle_t handle = gatt_event_characteristic_query_result_get_handle(packet);
        auto ctx = ble_context_by_handle(handle);
        // A repeat pairing/re-encryption reruns discovery, which mustn't clobber the characteristics in use
        if (ctx && !ctx->host)
        {
            if (ctx->is_midi)
            {
                gatt_event_characteristic_query_result_get_characteristic(packet, &ctx->midi_characteristic);
                ctx->found_midi_char = true;
                printf("ble midi char h=%04x val=%04x\r\n",
                       handle, ctx->midi_characteristic.value_handle);
            }
            else if (ctx->is_steam_controller && ctx->steam_probe)
            {
                gatt_event_characteristic_query_result_get_characteristic(packet, &ctx->triton_characteristic);
                ctx->found_triton_char = true;
                ctx->triton_report_id = ctx->steam_probe == 1 ? TRITON_REPORT_STATE_BLE : TRITON_REPORT_STATE_TIMESTAMP;
                printf("steam2026 char h=%04x val=%04x report=%02x\r\n",
                       handle, ctx->triton_characteristic.value_handle, ctx->triton_report_id);
            }
            else if (ctx->is_steam_controller)
            {
                gatt_event_characteristic_query_result_get_characteristic(packet, &ctx->steam_characteristic);
                ctx->found_steam_char = true;
                printf("steam char h=%04x val=%04x\r\n",
                       handle, ctx->steam_characteristic.value_handle);
            }
            else if (ctx->skylanders_probe == SKYLANDERS_BLE_PORTAL_OUT)
            {
                gatt_client_characteristic_t characteristic;
                gatt_event_characteristic_query_result_get_characteristic(packet, &characteristic);
                ctx->skylanders_out_handle = characteristic.value_handle;
            }
            else
            {
                gatt_event_characteristic_query_result_get_characteristic(packet, &ctx->ghl_characteristic);
                ctx->found_ghl_char = true;
                printf("ghl char h=%04x val=%04x\r\n",
                       handle, ctx->ghl_characteristic.value_handle);
            }
        }
        return;
    }
    else if (packet_type_code == GATT_EVENT_QUERY_COMPLETE)
    {
        hci_con_handle_t handle = gatt_event_query_complete_get_handle(packet);
        auto ctx = ble_context_by_handle(handle);
        if (!ctx)
            return;

        if (ctx->host)
        {
            // the CCCD write completing, nothing more to do
        }
        else if (ctx->found_midi_char)
        {
            printf("ble midi notif sub h=%04x\r\n", handle);
            gatt_client_listen_for_characteristic_value_updates(
                &ctx->midi_notification,
                handle_gatt_client_event,
                handle,
                &ctx->midi_characteristic);

            gatt_client_write_client_characteristic_configuration(
                handle_gatt_client_event,
                handle,
                &ctx->midi_characteristic,
                GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION);

            uint16_t device_id = BluetoothStack::instance().device_id();
            auto host = std::make_shared<BleMidiHost>(device_id);
            host->set_ble(true);
            memcpy(host->m_addr, ctx->addr, 6);
            host->m_addr_type = ctx->addr_type;
            host->m_cid = handle;
            strncpy(host->m_name, ctx->paired_name[0] ? ctx->paired_name : "BLE MIDI Device", sizeof(host->m_name) - 1);

            ctx->host = host;
            host->on_connected();
            bt_host_add_interface(host);
            bt_host_save_pairing(host, true);
        }
        else if (ctx->found_steam_char && !ctx->found_triton_char && ctx->steam_probe < 2)
        {
            // Check whether this is a 2026 Steam Controller before settling on the original protocol
            ctx->steam_probe++;
            gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                handle_gatt_client_event,
                handle,
                0x0001,
                0xffff,
                ctx->steam_probe == 1 ? TRITON_BLE_INPUT_0x45_UUID : TRITON_BLE_INPUT_0x47_UUID);
        }
        else if (ctx->found_triton_char)
        {
            printf("steam2026 notif sub h=%04x\r\n", handle);
            gatt_client_listen_for_characteristic_value_updates(
                &ctx->triton_notification,
                handle_gatt_client_event,
                handle,
                &ctx->triton_characteristic);

            gatt_client_write_client_characteristic_configuration(
                handle_gatt_client_event,
                handle,
                &ctx->triton_characteristic,
                GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION);

            uint16_t device_id = BluetoothStack::instance().device_id();
            auto host = std::make_shared<BleSteamTritonHost>(device_id);
            host->set_ble(true);
            memcpy(host->m_addr, ctx->addr, 6);
            host->m_addr_type = ctx->addr_type;
            host->m_cid = handle;
            host->m_con_handle = handle;
            host->m_input_handle = ctx->triton_characteristic.value_handle;
            host->m_input_report_id = ctx->triton_report_id;
            host->m_report_char_handle = ctx->steam_characteristic.value_handle;
            host->m_vid = VALVE_USB_VID;
            host->m_pid = VALVE_STEAM_TRITON_BLE_PID;
            strncpy(host->m_name, "Steam Controller", sizeof(host->m_name) - 1);

            ctx->host = host;
            host->on_connected();
            bt_host_add_interface(host);
            bt_host_save_pairing(host, true);
        }
        else if (ctx->found_steam_char)
        {
            printf("steam notif sub h=%04x\r\n", handle);
            gatt_client_listen_for_characteristic_value_updates(
                &ctx->steam_notification,
                handle_gatt_client_event,
                handle,
                &ctx->steam_characteristic);

            gatt_client_write_client_characteristic_configuration(
                handle_gatt_client_event,
                handle,
                &ctx->steam_characteristic,
                GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION);

            uint16_t device_id = BluetoothStack::instance().device_id();
            auto host = std::make_shared<BleSteamHost>(device_id);
            host->set_ble(true);
            memcpy(host->m_addr, ctx->addr, 6);
            host->m_addr_type = ctx->addr_type;
            host->m_cid = handle;
            host->m_con_handle = handle;
            host->m_char_handle = ctx->steam_characteristic.value_handle;
            host->m_vid = VALVE_USB_VID;
            host->m_pid = VALVE_STEAM_CONTROLLER_BLE_PID;
            strncpy(host->m_name, "Steam Controller", sizeof(host->m_name) - 1);

            ctx->host = host;
            host->on_connected();
            bt_host_add_interface(host);
            bt_host_save_pairing(host, true);
        }
        else if (ctx->skylanders_probe == SKYLANDERS_BLE_PORTAL_OUT)
        {
            // Only the portal can be written to
            ble_skylanders_discover(ctx, ctx->skylanders_out_handle ? SKYLANDERS_BLE_PORTAL_IN : SKYLANDERS_BLE_GAMEPAD_IN);
        }
        else if (ctx->found_ghl_char)
        {
            printf("ghl notif sub h=%04x\r\n", handle);
            gatt_client_listen_for_characteristic_value_updates(
                &ctx->ghl_notification,
                handle_gatt_client_event,
                handle,
                &ctx->ghl_characteristic);

            gatt_client_write_client_characteristic_configuration(
                handle_gatt_client_event,
                handle,
                &ctx->ghl_characteristic,
                GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION);

            uint16_t device_id = BluetoothStack::instance().device_id();
            std::shared_ptr<BluetoothHostInterface> host;
            const char *name = "GHL iOS Guitar";
            if (ctx->skylanders_out_handle)
            {
                host = std::make_shared<BleSkylandersPortalHost>(device_id, handle, ctx->skylanders_out_handle);
                name = "Skylanders Portal";
            }
            else if (ctx->is_skylanders)
            {
                host = std::make_shared<BleSkylandersGamepadHost>(device_id);
                name = "Skylanders GamePad";
            }
            else
            {
                host = std::make_shared<BleGhlIosHost>(device_id);
            }
            host->set_ble(true);
            memcpy(host->m_addr, ctx->addr, 6);
            host->m_addr_type = ctx->addr_type;
            host->m_cid = handle;
            strncpy(host->m_name, name, sizeof(host->m_name) - 1);

            ctx->host = host;
            host->on_connected();
            bt_host_add_interface(host);
            bt_host_save_pairing(host, true);
        }
        else
        {
            handle_outgoing_connection_error(handle);
        }
        return;
    }

    if (packet_type_code != HCI_EVENT_GATTSERVICE_META)
        return;

    switch (hci_event_gattservice_meta_get_subevent_code(packet))
    {
    case GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED: {
        status = gattservice_subevent_hid_service_connected_get_status(packet);
        uint16_t cid = gattservice_subevent_hid_service_connected_get_hids_cid(packet);
        auto ctx = ble_context_by_cid(cid);
        if (!ctx)
            break;

        if (status == ERROR_CODE_SUCCESS)
        {
            printf("hids conn cid=%04x n=%d\r\n", cid,
                   gattservice_subevent_hid_service_connected_get_num_instances(packet));

            if (!ctx->host && !ctx->host_create_queued)
            {
                ble_copy_descriptor(ctx, cid);
                ctx->pending_hids_cid = cid;
                ctx->pending_host_create = true;
                ctx->host_create_queued = true;
            }
            hids_host_get_hid_information(cid, 0);
        }
        else
        {
            printf("hids conn fail %02x, try direct char query\r\n", status);
            if (ctx->is_steam_controller)
            {
                gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                    handle_gatt_client_event,
                    ctx->con_handle,
                    0x0001,
                    0xffff,
                    steam_ble_char_uuid);
            }
            else
            {
                ctx->is_ghl_guitar = true;
                gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                    handle_gatt_client_event,
                    ctx->con_handle,
                    0x0001,
                    0xffff,
                    ghl_ios_char_uuid);
            }
        }
        break;
    }

    case GATTSERVICE_SUBEVENT_DEVICE_INFORMATION_PNP_ID: {
        status = gattservice_subevent_device_information_pnp_id_get_att_status(packet);
        if (status != ATT_ERROR_SUCCESS)
        {
            printf("pnp read fail att err %02x\n", status);
            break;
        }
        hci_con_handle_t handle = gattservice_subevent_device_information_pnp_id_get_con_handle(packet);
        auto ctx = ble_context_by_handle(handle);
        if (ctx)
        {
            ctx->vid = gattservice_subevent_device_information_pnp_id_get_vendor_id(packet);
            ctx->pid = gattservice_subevent_device_information_pnp_id_get_product_id(packet);
            ctx->version = gattservice_subevent_device_information_pnp_id_get_product_version(packet);
            printf("ble pnp h=%04x %04x:%04x\r\n", handle, ctx->vid, ctx->pid);
        }
        break;
    }

    case GATTSERVICE_SUBEVENT_DEVICE_INFORMATION_DONE: {
        hci_con_handle_t handle = gattservice_subevent_device_information_done_get_con_handle(packet);
        auto ctx = ble_context_by_handle(handle);
        if (ctx)
        {
            printf("dis done h=%04x\r\n", handle);
            uint16_t hids_cid = 0;
            uint8_t err = hids_host_connect(handle, handle_gatt_client_event, protocol_mode, &hids_cid);
            if (err != ERROR_CODE_SUCCESS)
            {
                printf("hids_host_connect fail %02x\r\n", err);
            }
            else
            {
                ctx->hids_cid = hids_cid;
            }
        }
        break;
    }

    case GATTSERVICE_SUBEVENT_HID_INFORMATION: {
        uint16_t cid = gattservice_subevent_hid_information_get_hids_cid(packet);
        auto ctx = ble_context_by_cid(cid);
        if (ctx && !ctx->host && !ctx->host_create_queued)
        {
            ble_copy_descriptor(ctx, cid);
            ctx->pending_hids_cid = cid;
            ctx->pending_host_create = true;
            ctx->host_create_queued = true;
        }
        break;
    }

    case GATTSERVICE_SUBEVENT_HID_REPORT: {
        uint16_t cid = gattservice_subevent_hid_report_get_hids_cid(packet);
        auto ctx = ble_context_by_cid(cid);
        if (ctx && ctx->host)
        {
            auto host = ctx->host;
            host->handle_report(
                gattservice_subevent_hid_report_get_report(packet),
                gattservice_subevent_hid_report_get_report_len(packet));
            if (!host->is_registered() && host->is_ready())
            {
                bt_host_promote_if_ready(host);
                bt_host_save_pairing(host, true);
            }
        }
        break;
    }

    case GATTSERVICE_SUBEVENT_HID_REPORT_WRITTEN: {
        auto ctx = ble_context_by_cid(gattservice_subevent_hid_report_written_get_hids_cid(packet));
        if (ctx && ctx->host)
            ctx->host->on_report_written();
        break;
    }

    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// HCI / GAP packet handler
// ---------------------------------------------------------------------------

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    UNUSED(channel);
    UNUSED(size);
    uint8_t event;

    switch (packet_type)
    {
    case HCI_EVENT_PACKET:
        event = hci_event_packet_get_type(packet);
        switch (event)
        {
        case BTSTACK_EVENT_STATE: {
            uint8_t state = btstack_event_state_get_state(packet);
            printf("ble state %d (working=%d)\r\n", state, HCI_STATE_WORKING);
            if (state != HCI_STATE_WORKING)
                break;
            s_fast_reconnect_until = millis() + BLE_FAST_RECONNECT_MS;
            ble_sync_reconnect();
            break;
        }

        case GAP_EVENT_ADVERTISING_REPORT: {
            if (!s_ble_scanning)
                break;

            bd_addr_t address;
            gap_event_advertising_report_get_address(packet, address);
            bd_addr_type_t addr_type = (bd_addr_type_t)gap_event_advertising_report_get_address_type(packet);
            const uint8_t *adv_data = gap_event_advertising_report_get_data(packet);
            uint8_t adv_size = gap_event_advertising_report_get_data_length(packet);
            ad_context_t context;

            bool is_hid = false;
            bool is_midi = false;
            bool is_santroller = false;
            bool is_skylanders = false;
            uint16_t appearance = 0;
            char dev_name[100] = {};

            for (ad_iterator_init(&context, adv_size, adv_data);
                 ad_iterator_has_more(&context); ad_iterator_next(&context))
            {
                uint8_t data_type = ad_iterator_get_data_type(&context);
                uint8_t data_len = ad_iterator_get_data_len(&context);
                const uint8_t *data = ad_iterator_get_data(&context);

                switch (data_type)
                {
                case BLUETOOTH_DATA_TYPE_INCOMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS:
                case BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS:
                    for (uint8_t i = 0u; (i + 2u) <= data_len; i += 2u)
                    {
                        uint16_t uuid = (uint16_t)little_endian_read_16(data, (int)i);
                        if (uuid == ORG_BLUETOOTH_SERVICE_HUMAN_INTERFACE_DEVICE)
                        {
                            is_hid = true;
                        }
                        is_skylanders |= skylanders_ble_service(uuid);
                    }
                    break;
                case BLUETOOTH_DATA_TYPE_INCOMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS:
                case BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS:
                    for (uint8_t i = 0u; (i + 16u) <= data_len; i += 16u)
                    {
                        // Check for Steam Controller BLE service (little-endian wire format)
                        static const uint8_t steam_srv_le[16] = {
                            0xF3, 0xE5, 0x31, 0x71, 0x56, 0x38, 0x02, 0xB4,
                            0x13, 0x43, 0x35, 0x17, 0x32, 0x6C, 0x0F, 0x10};
                        if (memcmp(data + i, steam_srv_le, 16) == 0)
                        {
                            is_hid = true;
                        }
                        if (memcmp(data + i, ble_midi_service_uuid_le, 16) == 0)
                        {
                            is_hid = true;
                            is_midi = true;
                        }
                        if (memcmp(data + i, santroller_config_service_uuid_le, 16) == 0)
                        {
                            is_santroller = true;
                        }
                        is_skylanders |= skylanders_ble_service(data + i, ghl_ios_char_uuid);
                    }
                    break;
                case BLUETOOTH_DATA_TYPE_APPEARANCE: {
                    appearance = little_endian_read_16(data, 0);
                    if (appearance == 0x03C4 /* Gamepad */ || appearance == 0x03C5 /* Joystick */ || appearance == 0x03C6 /* Simulation */)
                    {
                        is_hid = true;
                    }
                    break;
                }
                case BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME:
                case BLUETOOTH_DATA_TYPE_SHORTENED_LOCAL_NAME: {
                    int copy = data_len < (int)sizeof(dev_name) - 1 ? data_len : (int)sizeof(dev_name) - 1;
                    memcpy(dev_name, data, copy);
                    dev_name[copy] = '\0';
                    if (strstr(dev_name, "Ble Guitar") != nullptr || strstr(dev_name, "8BitDo") != nullptr ||
                        strstr(dev_name, "Wireless") != nullptr || strstr(dev_name, "Gamepad") != nullptr ||
                        strstr(dev_name, "Controller") != nullptr || strstr(dev_name, "Steam") != nullptr ||
                        strstr(dev_name, "Switch") != nullptr || strstr(dev_name, "Joy-Con") != nullptr)
                    {
                        is_hid = true;
                    }
                    is_skylanders |= strncmp(dev_name, "Skylanders", 10) == 0;
                    break;
                }
                default:
                    break;
                }
            }
            is_hid |= is_skylanders;

            // A Santroller with no profile using bluetooth still advertises HID, so the configurator can
            // reach it over WebHID, but as a generic HID device rather than a gamepad. It has no controller
            // reports, and pairing to it would record it as a gamepad, so leave it alone. It advertises the config
            // service while like this, as it can be named anything (older firmware only had the name to go by).
            if (is_hid && appearance == 0x03C0 /* Generic HID */ && (is_santroller || strncmp(dev_name, "Santroller", 10) == 0))
            {
                is_hid = false;
            }

            // Only active scans get a scan response, which only a scannable advertisement (ADV_IND / ADV_SCAN_IND) has
            uint8_t event_type = gap_event_advertising_report_get_advertising_event_type(packet);
            if (event_type == 4 /* SCAN_RSP */)
            {
                if (s_awaiting_scan_response && bd_addr_cmp(address, s_awaiting_scan_response_addr) == 0)
                {
                    s_awaiting_scan_response = false;
                    is_hid = true;
                }
            }
            else if (is_hid && is_santroller && !dev_name[0] && (event_type == 0 || event_type == 2))
            {
                s_awaiting_scan_response = true;
                bd_addr_copy(s_awaiting_scan_response_addr, address);
                is_hid = false;
            }

            if (is_hid)
            {
                printf("ble found '%s' %s t=%d\r\n", dev_name, bd_addr_to_str(address), addr_type);
                gap_stop_scan();
                btstack_run_loop_remove_timer(&s_scan_timer);
                s_ble_scanning = false;
                // stopping discovery resyncs the background reconnect, which would take the controller's only
                // LE connect slot and make the gap_connect below fail, so mark the direct connect pending first
                s_direct_connect_pending = true;
                bt_discovery_on_device_found();

                devices_found = 1;
                memcpy(scan_devices[0].addr, address, sizeof(bd_addr_t));
                scan_devices[0].addr_type = addr_type;
                strncpy(scan_devices[0].name_buffer, dev_name[0] ? dev_name : is_midi ? "BLE MIDI Device"
                                                                                      : "BLE HID Device",
                        sizeof(scan_devices[0].name_buffer) - 1);
                scan_devices[0].is_midi = is_midi;
                scan_devices[0].is_skylanders = is_skylanders;

                printf("ble conn %s t=%d\r\n", bd_addr_to_str(address), addr_type);
                ble_set_connection_scan(BLE_DIRECT_SCAN_INTERVAL, BLE_DIRECT_SCAN_WINDOW);
                uint8_t status = gap_connect(address, addr_type);
                if (status != ERROR_CODE_SUCCESS)
                {
                    printf("ble direct conn start fail st=%02x\r\n", status);
                    s_direct_connect_pending = false;
                    ble_sync_reconnect();
                    break;
                }
                btstack_run_loop_set_timer(&s_direct_connect_timer, 10000);
                btstack_run_loop_set_timer_handler(&s_direct_connect_timer, ble_direct_connect_timeout);
                btstack_run_loop_add_timer(&s_direct_connect_timer);
            }
            break;
        }

        case HCI_EVENT_DISCONNECTION_COMPLETE: {
            hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);
            auto ctx = ble_context_by_handle(handle);
            if (ctx)
            {
                printf("ble disc h=%04x %s\r\n", handle, bd_addr_to_str(ctx->addr));
                // it is likely to come back soon, so look for it quickly for a while
                s_fast_reconnect_until = millis() + BLE_FAST_RECONNECT_MS;
                if (ctx->hids_cid != 0)
                {
                    hids_host_disconnect(ctx->hids_cid);
                }
                // The whitelist can reconnect it before ble_tick frees this context, and the new connection may
                // be given the same handle, so stop this one matching it
                ctx->con_handle = HCI_CON_HANDLE_INVALID;
                ctx->hids_cid = 0;
                ctx->pending_destroy = true;
                ble_sync_reconnect();
            }
            break;
        }

        case HCI_EVENT_META_GAP:
            if (hci_event_gap_meta_get_subevent_code(packet) != GAP_SUBEVENT_LE_CONNECTION_COMPLETE)
                break;

            // Connections where we are the peripheral are hosts (e.g. a PC) connecting to our
            // bluetooth gamepad, not controllers for us to read from, so leave those to the gamepad
            if (gap_subevent_le_connection_complete_get_status(packet) == ERROR_CODE_SUCCESS &&
                gap_subevent_le_connection_complete_get_role(packet) != HCI_ROLE_MASTER)
            {
                printf("ble h=%04x incoming, not a ctrl\r\n",
                       gap_subevent_le_connection_complete_get_connection_handle(packet));
                break;
            }

            if (s_direct_connect_pending)
            {
                s_direct_connect_pending = false;
                btstack_run_loop_remove_timer(&s_direct_connect_timer);
            }
            if (s_whitelist_active)
            {
                s_whitelist_active = false;
            }

            if (gap_subevent_le_connection_complete_get_status(packet) != ERROR_CODE_SUCCESS)
            {
                printf("ble conn fail st=%02x\r\n",
                       gap_subevent_le_connection_complete_get_status(packet));
                ble_sync_reconnect();
                return;
            }

            {
                hci_con_handle_t handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
                bd_addr_t peer_addr;
                gap_subevent_le_connection_complete_get_peer_address(packet, peer_addr);
                bd_addr_type_t peer_addr_type = (bd_addr_type_t)gap_subevent_le_connection_complete_get_peer_address_type(packet);

                auto ctx = ble_context_alloc();
                if (!ctx)
                {
                    gap_disconnect(handle);
                    break;
                }
                ctx->con_handle = handle;
                bd_addr_copy(ctx->addr, peer_addr);
                ctx->addr_type = peer_addr_type;
                ctx->device_id = BluetoothStack::instance().device_id();

                DeviceFactory::BluetoothPairingStateData paired_state = {};
                if (DeviceFactory::find_bluetooth_pairing_state_by_mac(peer_addr, paired_state) && paired_state.ble)
                {
                    printf("ble already paired '%s' t=%d %04x:%04x st=%d\r\n",
                           paired_state.name, (int)paired_state.controller_type, paired_state.vid, paired_state.pid, (int)paired_state.subtype);
                    ctx->vid = paired_state.vid;
                    ctx->pid = paired_state.pid;
                    ctx->known_subtype = paired_state.subtype;
                    strncpy(ctx->paired_name, paired_state.name, sizeof(ctx->paired_name) - 1);
                    if (paired_state.controller_type == BtControllerType_BtControllerTypeGhlIos)
                    {
                        ctx->is_ghl_guitar = true;
                    }
                    if (paired_state.controller_type == BtControllerType_BtControllerTypeSkylanders)
                    {
                        ctx->is_skylanders = true;
                    }
                    if (paired_state.subtype == SubType_Midi)
                    {
                        ctx->is_midi = true;
                    }
                    // Reconnect the 2026 Steam Controller the same way it was first paired, over the Valve service
                    if (paired_state.vid == VALVE_USB_VID && paired_state.pid == VALVE_STEAM_TRITON_BLE_PID)
                    {
                        ctx->is_steam_controller = true;
                    }
                }

                // Check if the connecting device was scanned as GHL guitar
                for (int i = 0; i < devices_found; i++)
                {
                    if (bd_addr_cmp(peer_addr, scan_devices[i].addr) == 0)
                    {
                        memcpy(ctx->paired_name, scan_devices[i].name_buffer, sizeof(ctx->paired_name) - 1);
                        ctx->paired_name[sizeof(ctx->paired_name) - 1] = '\0';
                        if (scan_devices[i].is_midi)
                        {
                            ctx->is_midi = true;
                            printf("ble is midi\r\n");
                            break;
                        }
                        else if (scan_devices[i].is_skylanders)
                        {
                            ctx->is_skylanders = true;
                            break;
                        }
                        else if (strstr(scan_devices[i].name_buffer, "Ble Guitar") != nullptr)
                        {
                            ctx->is_ghl_guitar = true;
                            printf("ble is ghl\r\n");
                            break;
                        }
                        else if (strstr(scan_devices[i].name_buffer, "Steam") != nullptr)
                        {
                            ctx->is_steam_controller = true;
                            printf("ble is steam\r\n");
                            break;
                        }
                    }
                }

                printf("ble conn h=%04x %s t=%d\r\n",
                       handle, bd_addr_to_str(peer_addr), peer_addr_type);
                if (ctx->is_skylanders)
                {
                    // These are used without pairing. BTstack pairs by itself if one turns out to want it
                    printf("ble is skylanders\r\n");
                    ble_skylanders_discover(ctx, SKYLANDERS_BLE_PORTAL_OUT);
                }
                else
                {
                    sm_request_pairing(handle);
                }
                ble_sync_reconnect();
            }
            break;

        case HCI_EVENT_LE_META:
            switch (hci_event_le_meta_get_subevent_code(packet))
            {
            case HCI_SUBEVENT_LE_CONNECTION_COMPLETE: {
                uint16_t conn_interval = hci_subevent_le_connection_complete_get_conn_interval(packet);
                printf("ble interval %u.%02ums\r\n",
                       conn_interval * 125 / 100, 25 * (conn_interval & 3));
                break;
            }
            default:
                break;
            }
            break;

        default:
            break;
        }
        break;

    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// SM (security manager) packet handler
// ---------------------------------------------------------------------------

static void sm_packet_handler(uint8_t packet_type, uint16_t channel,
                              uint8_t *packet, uint16_t size)
{
    UNUSED(channel);
    UNUSED(size);

    if (packet_type != HCI_EVENT_PACKET)
        return;

    switch (hci_event_packet_get_type(packet))
    {
    case SM_EVENT_JUST_WORKS_REQUEST:
        printf("ble just works\r\n");
        sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
        break;
    case SM_EVENT_NUMERIC_COMPARISON_REQUEST:
        printf("ble numeric cmp %" PRIu32 "\r\n",
               sm_event_numeric_comparison_request_get_passkey(packet));
        sm_numeric_comparison_confirm(sm_event_passkey_display_number_get_handle(packet));
        break;
    case SM_EVENT_PASSKEY_DISPLAY_NUMBER:
        printf("ble passkey %" PRIu32 "\r\n",
               sm_event_passkey_display_number_get_passkey(packet));
        break;
    case SM_EVENT_PAIRING_COMPLETE: {
        hci_con_handle_t handle = sm_event_pairing_complete_get_handle(packet);
        auto ctx = ble_context_by_handle(handle);
        // Discovery is already under way for these, see the connection complete event
        if (!ctx || ctx->is_skylanders)
            break;

        uint8_t status = sm_event_pairing_complete_get_status(packet);
        uint8_t reason = sm_event_pairing_complete_get_reason(packet);
        if (status == ERROR_CODE_SUCCESS || ctx->is_ghl_guitar || ctx->is_steam_controller || ctx->is_midi || reason == SM_REASON_PAIRING_NOT_SUPPORTED)
        {
            printf("ble pair done h=%04x st=%02x reason=%02x\r\n", handle, status, reason);
            if (ctx->is_midi)
            {
                printf("ble midi gatt conn\r\n");
                gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                    handle_gatt_client_event,
                    handle,
                    0x0001,
                    0xffff,
                    ble_midi_char_uuid);
            }
            else if (ctx->is_steam_controller)
            {
                printf("steam gatt conn\r\n");
                gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                    handle_gatt_client_event,
                    handle,
                    0x0001,
                    0xffff,
                    steam_ble_char_uuid);
            }
            else if (ctx->is_ghl_guitar)
            {
                printf("ghl gatt conn\r\n");
                gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                    handle_gatt_client_event,
                    handle,
                    0x0001,
                    0xffff,
                    ghl_ios_char_uuid);
            }
            else if (ble_can_skip_dis(ctx))
            {
                printf("ble paired, skip dis, hids direct\r\n");
                uint16_t hids_cid = 0;
                uint8_t err = hids_host_connect(handle, handle_gatt_client_event, protocol_mode, &hids_cid);
                if (err != ERROR_CODE_SUCCESS)
                {
                    printf("hids_host_connect fail %02x\r\n", err);
                }
                else
                {
                    ctx->hids_cid = hids_cid;
                }
            }
            else
            {
                device_information_service_client_query(handle, handle_gatt_client_event);
            }
        }
        else
        {
            printf("ble pair fail h=%04x st=%02x reason=%02x\r\n", handle, status, reason);
            gap_disconnect(handle);
        }
        break;
    }
    case SM_EVENT_REENCRYPTION_COMPLETE: {
        hci_con_handle_t handle = sm_event_reencryption_complete_get_handle(packet);
        auto ctx = ble_context_by_handle(handle);
        if (!ctx)
            break;

        uint8_t status = sm_event_reencryption_complete_get_status(packet);
        if (status != ERROR_CODE_SUCCESS)
        {
            printf("ble reenc fail h=%04x st=%02x\r\n", handle, status);
            if (status == ERROR_CODE_PIN_OR_KEY_MISSING)
            {
                printf("ble remote lost bond, re-pair\r\n");
                gap_delete_bonding(ctx->addr_type, ctx->addr);
                sm_request_pairing(handle);
            }
            else
            {
                gap_disconnect(handle);
            }
            break;
        }

        printf("ble reenc done h=%04x\r\n", handle);
        if (ctx->is_skylanders)
            break;
        if (ctx->is_midi)
        {
            printf("ble midi gatt conn\r\n");
            gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                handle_gatt_client_event,
                handle,
                0x0001,
                0xffff,
                ble_midi_char_uuid);
        }
        else if (ctx->is_steam_controller)
        {
            printf("steam gatt conn\r\n");
            gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                handle_gatt_client_event,
                handle,
                0x0001,
                0xffff,
                steam_ble_char_uuid);
        }
        else if (ctx->is_ghl_guitar)
        {
            gatt_client_discover_characteristics_for_handle_range_by_uuid128(
                handle_gatt_client_event,
                handle,
                0x0001,
                0xffff,
                ghl_ios_char_uuid);
        }
        else if (ble_can_skip_dis(ctx))
        {
            printf("ble paired, skip dis, hids direct\r\n");
            uint16_t hids_cid = 0;
            uint8_t err = hids_host_connect(handle, handle_gatt_client_event, protocol_mode, &hids_cid);
            if (err != ERROR_CODE_SUCCESS)
            {
                printf("hids_host_connect fail %02x\r\n", err);
            }
            else
            {
                ctx->hids_cid = hids_cid;
            }
        }
        else
        {
            device_information_service_client_query(handle, handle_gatt_client_event);
        }
        break;
    }
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

int ble_main(void)
{
    printf("ble init\r\n");

    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_SECURE_CONNECTION | SM_AUTHREQ_BONDING);
    sm_set_secure_connections_only_mode(false);
    gatt_client_init();

    hids_host_init(hid_descriptor_storage, sizeof(hid_descriptor_storage));
    device_information_service_client_init();

    hci_event_callback_registration.callback = &packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);

    sm_event_callback_registration.callback = &sm_packet_handler;
    sm_add_event_handler(&sm_event_callback_registration);

    return 0;
}
void ble_resync_reconnect()
{
    ble_sync_reconnect();
}

void ble_set_reconnect_allowed(bool allowed)
{
    // ble_tick picks up the change
    s_reconnect_allowed = allowed;
}

void ble_tick()
{
    ble_expire_hold_offs();
    // Keep the background reconnect scan in step with things that change outside of BTstack events: a
    // 360 wireless controller linking or going away, the USB host turning on or off, the fast reconnect window running out, or an
    // earlier attempt to start the scan not taking
    static uint32_t next_check = 0;
    const uint32_t now = millis();
    if ((int32_t)(now - next_check) >= 0)
    {
        next_check = now + 250;
        const bool paused = ble_reconnect_should_pause();
        const bool fast = (int32_t)(s_fast_reconnect_until - now) > 0;
        if (paused != s_reconnect_paused)
        {
            if (!paused)
            {
                // controllers may have been switched on while we weren't looking
                s_fast_reconnect_until = now + BLE_FAST_RECONNECT_MS;
            }
            ble_sync_reconnect();
        }
        else if (!paused && s_want_whitelist && (!s_whitelist_active || s_whitelist_fast != fast))
        {
            ble_sync_reconnect();
        }
    }
    for (auto &ctx : s_context_pool)
    {
        if (ctx.in_use && ctx.pending_host_create)
        {
            ctx.pending_host_create = false;
            ble_register_hids_host(&ctx, ctx.pending_hids_cid);
        }
        if (ctx.in_use && ctx.pending_destroy)
        {
            if (ctx.host)
            {
                ctx.host->on_disconnected();
                ctx.host.reset();
            }
            ctx.in_use = false;
        }
    }
}