
#define MAX_ATTRIBUTE_VALUE_SIZE 300
#define INQUIRY_INTERVAL 5
#define PERIPHERAL_COD ((1 << 8) | (1 << 10))
#define SIZE_OF_BD_ADDRESS 18
#define MAX_DEVICES_TO_SCAN 10

#include <inttypes.h>
#include <stdio.h>
#include <memory>
#include <unordered_map>
#include <vector>

#include "btstack.h"
#include "btstack_config.h"
#include "hidparser.h"
#include "devices/bt/bt_host.hpp"
#include "devices/bt/bt_classic_host.hpp"
#include "devices/bt/ble_rx.hpp"
#include "devices/bt/bt_classic_rx.hpp"
extern "C"
{
#include "wiimote_btstack.h"
}
#include "managers/device_manager.hpp"
#include "config/device_factory.hpp"
#include "devices/bluetooth.hpp"
#include "devices/bt/bluetooth_stack.hpp"
#include "emulation/usb/usb_devices.h"
#include "emulation/usb/usb_descriptors.h"

// ---------------------------------------------------------------------------
// Global state
// ---------------------------------------------------------------------------

// Forward declaration needed by hid_host_setup()
static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);

static btstack_packet_callback_registration_t hci_event_callback_registration;

// SDP
static uint8_t hid_descriptor_storage[2048];

#define MAX_DEVICES 10
#define BT_MAX_NAME_LEN 64
enum DEVICE_STATE
{
    REMOTE_NAME_REQUEST,
    REMOTE_NAME_INQUIRED,
    REMOTE_NAME_FETCHED
};
struct device
{
    bd_addr_t address;
    uint8_t pageScanRepetitionMode;
    uint16_t clockOffset;
    uint32_t cod;
    char name_buffer[BT_MAX_NAME_LEN + SIZE_OF_BD_ADDRESS + 4];
    enum DEVICE_STATE state;
};
static struct device devices[MAX_DEVICES];
static int deviceCount = 0;

// --- Multiple-connection tracking -------------------------------------------
// Maps hid_host_cid → BluetoothHostInterface
#define MAX_BT_CLASSIC_CONNECTIONS 4

enum class PendingAction
{
    None,
    CreateHost,
    UpdateDescriptor,
    SendInitPackets,
    FirstReport,
    Disconnected
};
struct BtClassicSlot
{
    bool in_use = false;
    uint16_t cid = 0;
    // The ACL link the HID connection runs over, so the slot is freed when it drops even if HID never reports closing
    hci_con_handle_t con_handle = HCI_CON_HANDLE_INVALID;
    std::shared_ptr<BluetoothHostInterface> host;
    bool pending_destroy = false;
    // We closed HID to turn the controller off, so the ACL link goes too once it's closed
    bool drop_acl = false;
    // Host still has to be created by btc_tick(). Kept apart from `action` so later
    // events (descriptor, set protocol) can't overwrite it before the tick runs.
    bool needs_host = false;

    PendingAction action = PendingAction::None;
    uint16_t vid = 0, pid = 0, version = 0;
    bd_addr_t addr = {};
    char name[64] = {};
    SubType known_subtype = SubType_Unknown;
    bool known_ready = false;
    BtControllerType known_controller_type = BtControllerType_BtControllerTypeGeneric;
    uint8_t desc_copy[512];
    uint16_t desc_len = 0;
};
static BtClassicSlot s_bt_slots[MAX_BT_CLASSIC_CONNECTIONS];

static BtClassicSlot *bt_slot_by_cid(uint16_t cid)
{
    for (auto &s : s_bt_slots)
        if (s.in_use && s.cid == cid)
            return &s;
    return nullptr;
}
static BtClassicSlot *bt_slot_alloc(uint16_t cid)
{
    for (auto &s : s_bt_slots)
    {
        if (!s.in_use)
        {
            s.in_use = true;
            s.cid = cid;
            s.con_handle = HCI_CON_HANDLE_INVALID;
            s.pending_destroy = false;
            s.drop_acl = false;
            s.action = PendingAction::None;
            s.needs_host = false;
            s.vid = 0;
            s.pid = 0;
            s.version = 0;
            memset(s.addr, 0, sizeof(s.addr));
            s.name[0] = '\0';
            s.known_subtype = SubType_Unknown;
            s.known_ready = false;
            s.known_controller_type = BtControllerType_BtControllerTypeGeneric;
            s.desc_len = 0;
            return &s;
        }
    }
    printf("classic conn pool full\r\n");
    return nullptr;
}

// Per-connection pending state (before the host object is created)
struct PendingConnection
{
    uint16_t vid = 0;
    uint16_t pid = 0;
    uint16_t version = 0;
    bool descriptor_available = false;
    bool hid_descriptor_parsed = false;
    HID_ReportInfo_t *info = nullptr;
    bd_addr_t addr = {};
    // HID cid this entry belongs to; 0 means the entry is free
    uint16_t cid = 0;
};
static PendingConnection s_pending_connections[MAX_BT_CLASSIC_CONNECTIONS];

static PendingConnection *pending_connection_by_cid(uint16_t cid)
{
    for (auto &s : s_pending_connections)
        if (s.cid != 0 && s.cid == cid)
            return &s;
    return nullptr;
}
static PendingConnection *pending_connection_alloc(uint16_t cid)
{
    // BTstack reuses cids, so replace anything left over from an earlier connection
    // on this cid rather than adding a second entry lookups could pick instead
    if (auto *existing = pending_connection_by_cid(cid))
    {
        *existing = PendingConnection{};
        existing->cid = cid;
        return existing;
    }
    for (auto &s : s_pending_connections)
    {
        if (s.cid == 0)
        {
            s = PendingConnection{};
            s.cid = cid;
            return &s;
        }
    }
    printf("classic pending pool full\r\n");
    return nullptr;
}
// static std::unordered_map<uint16_t, PendingConnection> pending_connections;

// Class of device from recent incoming connection requests. Inquiry only picks up peripherals, but anything can
// connect to us, e.g. a PC that still has us bonded as a Wii Remote opening HID as a host, which mustn't be taken
// for a controller (and saved as one).
struct IncomingCod
{
    bd_addr_t addr = {};
    uint32_t cod = 0;
    bool valid = false;
};
static IncomingCod s_incoming_cods[MAX_BT_CLASSIC_CONNECTIONS];
static uint8_t s_incoming_cod_next = 0;

static void remember_incoming_cod(const bd_addr_t addr, uint32_t cod)
{
    IncomingCod *entry = nullptr;
    for (auto &e : s_incoming_cods)
        if (e.valid && bd_addr_cmp(e.addr, addr) == 0)
            entry = &e;
    if (!entry)
    {
        entry = &s_incoming_cods[s_incoming_cod_next];
        s_incoming_cod_next = (s_incoming_cod_next + 1) % MAX_BT_CLASSIC_CONNECTIONS;
    }
    memcpy(entry->addr, addr, sizeof(bd_addr_t));
    entry->cod = cod;
    entry->valid = true;
}

static bool incoming_cod_for(const bd_addr_t addr, uint32_t &cod)
{
    for (const auto &e : s_incoming_cods)
    {
        if (e.valid && bd_addr_cmp(e.addr, addr) == 0)
        {
            cod = e.cod;
            return true;
        }
    }
    return false;
}

// The same check inquiry results go through: major device class 0x0500 is Peripheral (or PERIPHERAL_COD)
static bool is_peripheral_cod(uint32_t cod)
{
    return (cod & 0x1F00) == 0x0500 || (cod & PERIPHERAL_COD) == PERIPHERAL_COD;
}

// A DS3 / Navigation controller connects with exactly 0x000508: peripheral/gamepad and no service class
// bits. DS4s and Joy-Cons set limited discoverable (0x002508) and Wiimotes are 0x002504.
#define DS3_COD 0x000508
static bool is_unpaired_ds3_by_cod(const bd_addr_t addr)
{
    uint32_t cod;
    DeviceFactory::BluetoothPairingStateData state = {};
    return incoming_cod_for(addr, cod) && cod == DS3_COD && !DeviceFactory::find_bluetooth_pairing_state_by_mac(addr, state);
}

// PNP SDP query in progress (before HID CID is allocated)
struct PnpSdpState
{
    bd_addr_t addr = {};
    bool in_progress = false;
    uint16_t vid = 0;
    uint16_t pid = 0;
    uint16_t version = 0;
};
static PnpSdpState s_pnp_sdp;

static hid_protocol_mode_t hid_host_report_mode = HID_PROTOCOL_MODE_REPORT;

static btstack_timer_source_t s_classic_reconnect_timer;
static bool s_classic_reconnect_timer_active = false;
static bool s_inquiry_active = false;

// Paging a Switch controller back after its own reconnect attempt drops.
// 5.12s instead of BTstack's 15s. Switch controllers page scan every 2.56s (R2), and both
// page trains have to fit.
#define CLASSIC_PAGE_TIMEOUT 0x2000
// Retry while another connection is being set up
#define SWITCH_PAGE_RETRY_MS 4000
// 6s, instead of the default 20s. Has to stay above CLASSIC_PAGE_TIMEOUT: a page that fails holds the
// radio that long, and connected controllers timed out under it (0x08)
#define CLASSIC_LINK_SUPERVISION_TIMEOUT 0x2580
static_assert(CLASSIC_LINK_SUPERVISION_TIMEOUT > CLASSIC_PAGE_TIMEOUT, "a failed page would drop connected controllers");
static bd_addr_t s_switch_wake_addr = {};
static bool s_switch_wake_pending = false;

#define SWITCH_PAGE_AFTER_DROP_MS 200

// Links to stored Switch controllers, to spot one dropping before HID opened.
// A Switch controller reconnecting by itself opens the HID control channel, then closes it
// again while opening the interrupt channel and drops the link (BlueZ sees the same).
// Paging it straight afterwards does work.
struct SwitchLink
{
    hci_con_handle_t handle = HCI_CON_HANDLE_INVALID;
    bd_addr_t addr = {};
};
static SwitchLink s_switch_links[MAX_BT_CLASSIC_CONNECTIONS];

static void track_switch_link(hci_con_handle_t handle, const bd_addr_t addr)
{
    for (auto &link : s_switch_links)
    {
        if (link.handle == HCI_CON_HANDLE_INVALID || link.handle == handle)
        {
            link.handle = handle;
            memcpy(link.addr, addr, sizeof(bd_addr_t));
            return;
        }
    }
}

// Returns true and the address if the handle was a Switch controller link that never got HID
static bool untrack_switch_link(hci_con_handle_t handle, bd_addr_t addr)
{
    for (auto &link : s_switch_links)
    {
        if (link.handle != handle)
            continue;
        link.handle = HCI_CON_HANDLE_INVALID;
        for (const auto &s : s_bt_slots)
        {
            // HID was up, it's a normal disconnect
            if (s.in_use && bd_addr_cmp(s.addr, link.addr) == 0)
                return false;
        }
        memcpy(addr, link.addr, sizeof(bd_addr_t));
        return true;
    }
    return false;
}

// Forward declaration needed by connect_to_discovered_device()
static void handle_sdp_client_query_result(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);

static bool is_already_connected_or_pending(const bd_addr_t addr)
{
    for (const auto &s : s_bt_slots)
    {
        // the host is only created by btc_tick(), the slot has the address from the start
        if (s.in_use && bd_addr_cmp(s.addr, addr) == 0)
            return true;
    }
    for (const auto &s : s_pending_connections)
    {
        // freed entries (cid 0) keep their address
        if (s.cid != 0 && bd_addr_cmp(s.addr, addr) == 0)
            return true;
    }
    if (s_pnp_sdp.in_progress && bd_addr_cmp(s_pnp_sdp.addr, addr) == 0)
        return true;
    return false;
}

static bool is_ds3_pairing(const DeviceFactory::BluetoothPairingStateData &state)
{
    return !state.ble && state.vid == SONY_VID &&
           (state.pid == SONY_DS3_PID || state.pid == SONY_PS3_NAV_PID);
}

static void classic_reconnect_timer_handler(btstack_timer_source_t *ts);

static void btc_schedule_reconnect(uint32_t delay_ms)
{
    if (s_classic_reconnect_timer_active)
    {
        btstack_run_loop_remove_timer(&s_classic_reconnect_timer);
        s_classic_reconnect_timer_active = false;
    }
    btstack_run_loop_set_timer(&s_classic_reconnect_timer, delay_ms);
    btstack_run_loop_set_timer_handler(&s_classic_reconnect_timer, classic_reconnect_timer_handler);
    btstack_run_loop_add_timer(&s_classic_reconnect_timer);
    s_classic_reconnect_timer_active = true;
}

static bool has_pending_connection(void)
{
    for (const auto &s : s_pending_connections)
        if (s.cid != 0)
            return true;
    return false;
}

static bool is_stored_switch_controller(const bd_addr_t addr)
{
    DeviceFactory::BluetoothPairingStateData state = {};
    return DeviceFactory::find_bluetooth_pairing_state_by_mac(addr, state) && !state.ble &&
           state.controller_type == BtControllerType_BtControllerTypeSwitch;
}

// Opens the HID channels to a stored Switch controller, paging it if there's no link yet.
// Skips SDP: a reconnecting Switch controller hung up partway through the query, BlueZ
// opens HID straight away instead, and BtSwitchHost doesn't need the descriptor.
static bool connect_stored_switch_controller(const bd_addr_t addr)
{
    uint16_t cid = 0;
    uint8_t status = hid_host_connect_without_sdp(const_cast<uint8_t *>(addr), &cid);
    if (status != ERROR_CODE_SUCCESS)
    {
        printf("classic sw conn %s start fail st=%02x\r\n", bd_addr_to_str(addr), status);
        return false;
    }
    printf("classic sw conn %s cid=%04x\r\n", bd_addr_to_str(addr), cid);
    PendingConnection *pending = pending_connection_alloc(cid);
    if (pending)
        memcpy(pending->addr, addr, sizeof(bd_addr_t));
    return true;
}

static void btc_sync_reconnect(void)
{
    // Controllers reconnect to us by themselves (a Wii Remote paired with 1+2 goes through
    // the config tool's sync), so they only need their stored link keys in BTstack to
    // authenticate when they do.
    // Switch controllers try to, but drop the link partway through opening HID, with BlueZ
    // too. Being paged by the host straight afterwards works, so only that one gets paged.
    // Nothing is paged in the background: it holds the radio for up to 5.12s at a time,
    // starving connected controllers, and a Switch controller that isn't paging us is asleep.
    if (s_classic_reconnect_timer_active)
    {
        btstack_run_loop_remove_timer(&s_classic_reconnect_timer);
        s_classic_reconnect_timer_active = false;
    }
    DeviceFactory::foreach_bluetooth_pairing_state([&](int32_t id, const DeviceFactory::BluetoothPairingStateData &state) {
        // Skip the hosts we connect to as a peripheral (Wiimote emulation, the classic gamepad)
        if (DeviceFactory::is_host_pairing_id(id)) return;
        if (state.ble || btstack_is_null_bd_addr(state.mac)) return;
        if (!state.has_link_key || btstack_is_null(state.link_key, 16)) return;
        link_key_t fetched_key;
        link_key_type_t key_type = INVALID_LINK_KEY;
        if (!gap_get_link_key_for_bd_addr(const_cast<uint8_t *>(state.mac), fetched_key, &key_type))
        {
            gap_store_link_key_for_bd_addr(const_cast<uint8_t *>(state.mac),
                                           const_cast<uint8_t *>(state.link_key),
                                           COMBINATION_KEY);
            printf("classic seed link key %s\r\n", bd_addr_to_str(const_cast<uint8_t *>(state.mac)));
        } });
    if (!s_switch_wake_pending)
        return;
    if (is_already_connected_or_pending(s_switch_wake_addr))
    {
        s_switch_wake_pending = false;
        return;
    }

    // Only one page at a time, and none while pairing or setting up another connection.
    // A finished connection attempt reschedules this.
    if (s_inquiry_active || s_pnp_sdp.in_progress || has_pending_connection())
    {
        btc_schedule_reconnect(SWITCH_PAGE_RETRY_MS);
        return;
    }

    s_switch_wake_pending = false;
    connect_stored_switch_controller(s_switch_wake_addr);
}

static void classic_reconnect_timer_handler(btstack_timer_source_t *ts)
{
    UNUSED(ts);
    s_classic_reconnect_timer_active = false;
    btc_sync_reconnect();
}

static void connect_to_discovered_device(const bd_addr_t addr, const char *name)
{
    if (is_already_connected_or_pending(addr))
    {
        return;
    }

    printf("classic conn %s (%s)\r\n", name ? name : "", bd_addr_to_str(addr));
    // It was found by discovery, so it's in pairing mode and has forgotten any key it had with
    // us. Offering the old one fails authentication and makes pairing take a second attempt.
    gap_drop_link_key_for_bd_addr(const_cast<uint8_t *>(addr));

    if (!s_pnp_sdp.in_progress)
    {
        memcpy(s_pnp_sdp.addr, addr, sizeof(bd_addr_t));
        s_pnp_sdp.in_progress = true;
        s_pnp_sdp.vid = 0;
        s_pnp_sdp.pid = 0;
        s_pnp_sdp.version = 0;

        uint8_t err = sdp_client_query_uuid16(&handle_sdp_client_query_result, const_cast<uint8_t *>(addr),
                                              BLUETOOTH_SERVICE_CLASS_PNP_INFORMATION);
        if (err == ERROR_CODE_SUCCESS)
        {
            bt_discovery_on_device_found();
            return;
        }
        printf("sdp start fail %02x, conn direct\r\n", err);
        s_pnp_sdp.in_progress = false;
    }

    // Connect directly if SDP query could not be started or is already busy
    uint16_t cid = 0;
    uint8_t status = hid_host_connect(const_cast<uint8_t *>(addr), hid_host_report_mode, &cid);
    if (status == ERROR_CODE_SUCCESS)
    {
        PendingConnection &pending = *pending_connection_alloc(cid);
        memcpy(pending.addr, addr, 6);
        bt_discovery_on_device_found();
    }
    else
    {
        printf("hid conn fail st=%02x\r\n", status);
    }
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static int getDeviceIndexForAddress(bd_addr_t addr)
{
    for (int j = 0; j < deviceCount; j++)
    {
        if (bd_addr_cmp(addr, devices[j].address) == 0)
            return j;
    }
    return -1;
}

// Switch controllers share Nintendo's VID, so check the PID too
static bool is_wii_vid_pid(uint16_t vid, uint16_t pid)
{
    return vid == NINTENDO_VID && (pid == WII_REMOTE_PID || pid == WII_U_PRO_PID);
}

static bool is_wii_device(const bd_addr_t addr)
{
    int index = getDeviceIndexForAddress(const_cast<uint8_t *>(addr));
    if (index >= 0 && strstr(devices[index].name_buffer, "RVL") != nullptr)
    {
        return true;
    }
    if (s_pnp_sdp.in_progress && bd_addr_cmp(s_pnp_sdp.addr, addr) == 0 && is_wii_vid_pid(s_pnp_sdp.vid, s_pnp_sdp.pid))
    {
        return true;
    }
    for (const auto &pair : s_pending_connections)
    {
        if (pair.cid != 0 && bd_addr_cmp(pair.addr, addr) == 0 && is_wii_vid_pid(pair.vid, pair.pid))
        {
            return true;
        }
    }
    DeviceFactory::BluetoothPairingStateData paired_state = {};
    if (DeviceFactory::find_bluetooth_pairing_state_by_mac(addr, paired_state) && !paired_state.ble)
    {
        if (is_wii_vid_pid(paired_state.vid, paired_state.pid) ||
            paired_state.controller_type == BtControllerType_BtControllerTypeWii ||
            strstr(paired_state.name, "RVL") != nullptr)
        {
            return true;
        }
    }
    return false;
}

// Whether a classic address belongs to a controller we host, rather than a console connecting to the
// Wiimote emulator. Both share the radio, and so their pairing events.
static bool is_host_peer(const uint8_t *addr)
{
    if (is_already_connected_or_pending(addr) || getDeviceIndexForAddress(const_cast<uint8_t *>(addr)) >= 0)
        return true;
    bool stored = false;
    DeviceFactory::foreach_bluetooth_pairing_state([&](int32_t id, const DeviceFactory::BluetoothPairingStateData &state) {
        // the console the emulator bonded with, and the classic gamepad's host, are kept under their own IDs
        if (!DeviceFactory::is_host_pairing_id(id) && !state.ble && bd_addr_cmp(state.mac, addr) == 0)
            stored = true;
    });
    return stored;
}

// Set while a local HID device (the Wiimote emulator, or the classic gamepad) owns the HID PSMs in place of
// the HID host, see btstack_classic_set_accept_incoming
static bool s_local_hid_device = false;
static bool s_reconnect_allowed = true;

// While a local HID device owns the HID PSMs, a controller reconnecting by itself (Joy-Con, Wii Remote)
// would open its channels into that device, which takes it for its host. Hand those to the HID host instead.
static btstack_packet_handler_t hid_incoming_handler(const bd_addr_t address, uint16_t psm, btstack_packet_handler_t handler)
{
    if ((psm == PSM_HID_CONTROL || psm == PSM_HID_INTERRUPT) && s_local_hid_device && is_host_peer(address))
    {
        return hid_host_get_routed_incoming_handler();
    }
    return handler;
}

// A DS3 never authenticates (a PS3 doesn't ask it to), so requiring LEVEL_2 on the HID
// PSMs makes us demand a PIN it can't give and the connection dies. Let known DS3s in
// without security; everything else keeps the configured level. A DS3 paired to us from a PC
// (sixaxispairer etc.) has no stored pairing, so recognise those by their class of device.
static gap_security_level_t hid_incoming_security_level(const bd_addr_t address, uint16_t psm, gap_security_level_t required_level)
{
    if (psm != PSM_HID_CONTROL && psm != PSM_HID_INTERRUPT)
    {
        return required_level;
    }
    DeviceFactory::BluetoothPairingStateData state = {};
    if (DeviceFactory::find_bluetooth_pairing_state_by_mac(address, state) && is_ds3_pairing(state))
    {
        return LEVEL_0;
    }
    if (is_unpaired_ds3_by_cod(address))
    {
        printf("classic %s ds3 cod unpaired, hid no sec\r\n", bd_addr_to_str(address));
        return LEVEL_0;
    }
    return required_level;
}

// A Wii Remote reconnecting pages us, so it starts the link as master. A Wii console always takes
// master on those links, and the remote only seems to open its HID channels once it is slave; staying
// slave (the default below, for the DS3) leaves it re-paging until a role switch happens to go through.
// BTstack sends the accept with the current policy straight after this filter runs, so set it per link.
// A host connecting to the classic gamepad gets the same: as slave our reports wait for the host to poll
// us, up to ~25ms on an idle link.
static int classic_connection_filter(bd_addr_t addr, hci_link_type_t link_type)
{
    bool acl = link_type == HCI_LINK_TYPE_ACL;
    // Without a local HID device only controllers have anything to connect to here, but hosts bonded with
    // the emulator keep paging us (e.g. blueman's auto connect). Turn those away before the link comes up,
    // by the same peripheral class rule the HID host declines them with. Stored controllers always get in.
    if (acl && !s_local_hid_device)
    {
        uint32_t cod = gap_classic_incoming_class_of_device();
        if (!is_peripheral_cod(cod) && DeviceFactory::find_bluetooth_pairing_id_by_mac(addr) < 0)
        {
            printf("classic refuse %s cod=%06lx\r\n", bd_addr_to_str(addr), (unsigned long)cod);
            return 0;
        }
    }
    // Hosts connecting to a local HID device aren't controllers, so they still get in
    if (acl && !s_reconnect_allowed && (!s_local_hid_device || is_host_peer(addr)))
    {
        printf("classic refuse %s usb host off\r\n", bd_addr_to_str(addr));
        return 0;
    }
    bool wii = acl && is_wii_device(addr);
    bool gamepad_host = acl && s_local_hid_device && !wiimote_emulator_active() && !is_host_peer(addr);
    hci_set_master_slave_policy(wii || gamepad_host ? HCI_ROLE_MASTER : HCI_ROLE_SLAVE);
    if (wii)
    {
        printf("classic accept wii %s as master\r\n", bd_addr_to_str(addr));
    }
    return 1;
}

// Wii device links where we're still slave after connecting: switch role before authenticating,
// so the two LMP procedures don't collide.
static bd_addr_t s_wii_role_pending_addr;
static bool s_wii_role_pending = false;

// Controllers reconnecting by themselves (a Wii Remote after a button press) only page for a short burst,
// which the standard page scan (11.25ms every 1.28s) mostly misses, so with nothing connected we scan like
// BlueZ's fast connectable mode: interlaced, every 160ms. That costs any connected link 22.5ms of radio
// time every 160ms (a DualSense's reports stop for ~23ms six times a second), so once a classic link is up
// the standard scan is used instead: others can still reconnect, a bit less reliably.
static hci_con_handle_t s_classic_links[MAX_NR_HCI_CONNECTIONS];
static uint8_t s_classic_link_count = 0;
static bool s_page_scan_fast = false;

static void update_page_scan()
{
    bool fast = s_classic_link_count == 0;
    if (fast == s_page_scan_fast)
    {
        return;
    }
    s_page_scan_fast = fast;
    printf("classic page scan %s\r\n", fast ? "fast" : "standard");
    gap_set_page_scan_type(fast ? PAGE_SCAN_MODE_INTERLACED : PAGE_SCAN_MODE_STANDARD);
    gap_set_page_scan_activity(fast ? 0x0100 : 0x0800, 0x0012);
}

static void track_classic_link(hci_con_handle_t handle, bool up)
{
    for (uint8_t i = 0; i < s_classic_link_count; i++)
    {
        if (s_classic_links[i] == handle)
        {
            if (!up)
            {
                s_classic_links[i] = s_classic_links[--s_classic_link_count];
                update_page_scan();
            }
            return;
        }
    }
    if (up && s_classic_link_count < MAX_NR_HCI_CONNECTIONS)
    {
        s_classic_links[s_classic_link_count++] = handle;
        update_page_scan();
    }
}

// A DualSense reconnecting by itself opens SDP before anything else, and hangs up (0x13) when the PSM is
// refused, as it was outside Wiimote emulation (the only thing that ran an SDP server). So keep one up
// for the HID host, with a Device ID record like BlueZ has. That record is taken down while the Wiimote
// emulator runs: hosts identify a Wiimote by its own PnP record, so there must only be the one.
static uint8_t s_host_did_record[100];
static uint32_t s_host_did_handle;
static bool s_host_sdp_ready;
static bool s_host_did_wanted = true;

static void apply_host_did_record()
{
    if (!s_host_sdp_ready)
        return;
    if (s_host_did_wanted && !s_host_did_handle)
    {
        // the emulator's sdp_init() can run in between, which resets the handle counter, so ask each time
        s_host_did_handle = sdp_create_service_record_handle();
        device_id_create_sdp_record(s_host_did_record, s_host_did_handle, DEVICE_ID_VENDOR_ID_SOURCE_USB,
                                    USB_VID, USB_PID, 0x0100);
        btstack_assert(de_get_len(s_host_did_record) <= sizeof(s_host_did_record));
        sdp_register_service(s_host_did_record);
    }
    else if (!s_host_did_wanted && s_host_did_handle)
    {
        sdp_unregister_service(s_host_did_handle);
        s_host_did_handle = 0;
    }
}

static void hid_host_setup(void)
{
    sdp_init();
    s_host_sdp_ready = true;
    apply_host_did_record();
#ifdef ENABLE_BLE
    sm_init();
#endif
    hid_host_init(hid_descriptor_storage, sizeof(hid_descriptor_storage));
    hid_host_register_packet_handler(packet_handler);
    l2cap_set_classic_incoming_security_level_override(&hid_incoming_security_level);
    wiimote_emulator_set_host_peer_filter(&is_host_peer);
    l2cap_set_classic_incoming_handler_override(&hid_incoming_handler);

    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_SNIFF_MODE |
                                         LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
    // Stay slave on incoming connections, like BlueZ does. Forcing master left the DS3
    // only transmitting when polled, which with the CYW43 meant one report every ~33ms
    // instead of streaming. Connections we make ourselves (pairing) still make us master.
    hci_set_master_slave_policy(HCI_ROLE_SLAVE);
    gap_register_classic_connection_filter(&classic_connection_filter);
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_DISPLAY_YES_NO);
    gap_set_page_timeout(CLASSIC_PAGE_TIMEOUT);
    // Controllers turned off just stop transmitting, so this is how long it takes to notice.
    // Only applies where we're master, see the role switch for Switch controllers.
    gap_set_link_supervision_timeout(CLASSIC_LINK_SUPERVISION_TIMEOUT);

    hid_host_set_accept_incoming(true);

    hci_event_callback_registration.callback = &packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);
}

void btc_start_scan(uint32_t lap)
{
    BtStackLock lock;
    printf("inquiry start lap=%06lx\r\n", (unsigned long)lap);
    if (s_classic_reconnect_timer_active)
    {
        btstack_run_loop_remove_timer(&s_classic_reconnect_timer);
        s_classic_reconnect_timer_active = false;
    }
    deviceCount = 0;
    gap_inquiry_set_lap(lap);
    int err = gap_inquiry_start(INQUIRY_INTERVAL);
    if (err)
    {
        printf("inquiry refused %02x\r\n", err);
    }
    s_inquiry_active = true;
}

void btc_stop_scan(void)
{
    BtStackLock lock;
    printf("inquiry stop\r\n");
    gap_inquiry_stop();
    s_inquiry_active = false;
    btc_schedule_reconnect(2000);
}

static int has_more_remote_name_requests(void)
{
    for (int i = 0; i < deviceCount; i++)
        if (devices[i].state == REMOTE_NAME_REQUEST)
            return 1;
    return 0;
}

static void do_next_remote_name_request(void)
{
    for (int i = 0; i < deviceCount; i++)
    {
        if (devices[i].state == REMOTE_NAME_REQUEST)
        {
            devices[i].state = REMOTE_NAME_INQUIRED;
            printf("get name %s\r\n", bd_addr_to_str(devices[i].address));
            gap_remote_name_request(devices[i].address,
                                    devices[i].pageScanRepetitionMode,
                                    devices[i].clockOffset | 0x8000);
            return;
        }
    }
}

static void continue_remote_names(void)
{
    if (has_more_remote_name_requests())
        do_next_remote_name_request();
}

// ---------------------------------------------------------------------------
// SDP query result — extracts VID/PID for the pending connection
// ---------------------------------------------------------------------------
static uint8_t attribute_value[1000];

static void handle_sdp_client_query_result(uint8_t packet_type, uint16_t channel,
                                           uint8_t *packet, uint16_t size)
{
    UNUSED(packet_type);
    UNUSED(channel);
    UNUSED(size);

    switch (hci_event_packet_get_type(packet))
    {
    case SDP_EVENT_QUERY_ATTRIBUTE_VALUE:
        attribute_value[sdp_event_query_attribute_byte_get_data_offset(packet)] =
            sdp_event_query_attribute_byte_get_data(packet);

        if ((uint16_t)(sdp_event_query_attribute_byte_get_data_offset(packet) + 1) ==
            sdp_event_query_attribute_byte_get_attribute_length(packet))
        {
            unsigned int pos = de_get_header_size(attribute_value);
            uint16_t attr_id = sdp_event_query_attribute_byte_get_attribute_id(packet);
            if (attr_id == BLUETOOTH_ATTRIBUTE_VENDOR_ID)
                s_pnp_sdp.vid = big_endian_read_16(attribute_value, pos);
            if (attr_id == BLUETOOTH_ATTRIBUTE_PRODUCT_ID)
                s_pnp_sdp.pid = big_endian_read_16(attribute_value, pos);
            if (attr_id == BLUETOOTH_ATTRIBUTE_VERSION)
                s_pnp_sdp.version = big_endian_read_16(attribute_value, pos);
        }
        break;

    case SDP_EVENT_QUERY_COMPLETE:
        if (sdp_event_query_complete_get_status(packet))
        {
            printf("sdp fail %02x, conn anyway\r\n", sdp_event_query_complete_get_status(packet));
        }
        else
        {
            printf("sdp %04x:%04x\r\n", s_pnp_sdp.vid, s_pnp_sdp.pid);
        }
        {
            bd_addr_t target_addr;
            memcpy(target_addr, s_pnp_sdp.addr, sizeof(bd_addr_t));
            uint16_t vid = s_pnp_sdp.vid;
            uint16_t pid = s_pnp_sdp.pid;
            uint16_t version = s_pnp_sdp.version;
            s_pnp_sdp.in_progress = false;

            uint16_t allocated_cid = 0;
            uint8_t status = hid_host_connect(target_addr, hid_host_report_mode, &allocated_cid);
            if (status == ERROR_CODE_SUCCESS)
            {
                PendingConnection &pending = *pending_connection_alloc(allocated_cid);
                pending.vid = vid;
                pending.pid = pid;
                pending.version = version;
                memcpy(pending.addr, target_addr, 6);
            }
            else
            {
                printf("hid conn fail (sdp) st=%02x\r\n", status);
            }
        }
        break;

    default:
        break;
    }
}

static bool upgrade_to_ps4(uint16_t cid, std::shared_ptr<BluetoothHostInterface> old_host)
{
    printf("classic cid=%04x -> ds4\r\n", cid);
    uint16_t vid = old_host->m_vid ? old_host->m_vid : SONY_VID;
    uint16_t pid = old_host->m_pid ? old_host->m_pid : SONY_DS4_PID_1;
    bool is_inst = (vid == MADCATZ_VID && (pid == PS4_STRAT_PID || pid == PS4_MADCATZ_DRUM_PID)) ||
                   (vid == PDP_VID && (pid == PS4_JAG_PID || pid == PS4_PDP_DRUM_PID));
    SubType sub = SubType_Gamepad;
    if (is_inst)
    {
        sub = ((vid == MADCATZ_VID && pid == PS4_MADCATZ_DRUM_PID) || (vid == PDP_VID && pid == PS4_PDP_DRUM_PID))
                  ? RockBandDrums
                  : RockBandGuitar;
    }
    else if (old_host->subtype() != SubType_Gamepad && old_host->subtype() != SubType_Unknown)
    {
        sub = old_host->subtype();
    }

    auto new_host = std::make_shared<BtDs4Host>(
        BluetoothStack::instance().device_id(),
        sub,
        is_inst,  // third_party
        !is_inst, // sensors
        !is_inst, // lightbar
        !is_inst, // vibration
        !is_inst, // touchpad
        vid,
        pid);
    memcpy(new_host->m_addr, old_host->m_addr, 6);
    new_host->m_addr_type = old_host->m_addr_type;
    new_host->m_cid = cid;
    if (old_host->m_name[0])
    {
        strncpy(new_host->m_name, old_host->m_name, sizeof(new_host->m_name) - 1);
    }

    bt_host_remove_interface(old_host.get());
    // swap the host in the connection's existing slot rather than leaving a second slot on the same cid
    auto slot = bt_slot_by_cid(cid);
    if (!slot)
        slot = bt_slot_alloc(cid);
    if (!slot)
        return false;
    slot->host = new_host;
    new_host->on_connected();
    bt_host_add_interface(new_host);
    return true;
}

static bool upgrade_to_ps5(uint16_t cid, std::shared_ptr<BluetoothHostInterface> old_host)
{
    printf("classic cid=%04x -> ds5\r\n", cid);
    uint16_t vid = old_host->m_vid ? old_host->m_vid : SONY_VID;
    uint16_t pid = old_host->m_pid ? old_host->m_pid : SONY_DS5_PID;
    SubType sub = (old_host->subtype() != SubType_Gamepad && old_host->subtype() != SubType_Unknown)
                      ? old_host->subtype()
                      : SubType_Gamepad;

    auto new_host = std::make_shared<BtDs5Host>(
        BluetoothStack::instance().device_id(),
        sub,
        false, // third_party
        true,  // sensors
        true,  // lightbar
        true,  // vibration
        true,  // touchpad
        vid,
        pid);
    memcpy(new_host->m_addr, old_host->m_addr, 6);
    new_host->m_addr_type = old_host->m_addr_type;
    new_host->m_cid = cid;
    if (old_host->m_name[0])
    {
        strncpy(new_host->m_name, old_host->m_name, sizeof(new_host->m_name) - 1);
    }

    bt_host_remove_interface(old_host.get());
    auto slot = bt_slot_by_cid(cid);
    if (!slot)
        slot = bt_slot_alloc(cid);
    if (!slot)
        return false;
    slot->host = new_host;
    new_host->on_connected();
    bt_host_add_interface(new_host);
    return true;
}

// ---------------------------------------------------------------------------
// Packet handler
// ---------------------------------------------------------------------------
static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    UNUSED(channel);
    UNUSED(size);

    uint8_t event;
    bd_addr_t event_addr;
    uint8_t status;
    bd_addr_t addr;
    int index;

    switch (packet_type)
    {
    case HCI_EVENT_PACKET:
        event = hci_event_packet_get_type(packet);

        switch (event)
        {
        case BTSTACK_EVENT_STATE: {
            uint8_t st = btstack_event_state_get_state(packet);
            printf("classic state %d (working=%d)\r\n", st, HCI_STATE_WORKING);
            if (st == HCI_STATE_WORKING)
            {
                // Set here rather than at setup: the HCI reset on every power on clears pending page scan writes
                s_classic_link_count = 0;
                s_page_scan_fast = false;
                update_page_scan();
                gap_connectable_control(1);
                btc_sync_reconnect();
            }
            break;
        }

        case GAP_EVENT_INQUIRY_RESULT:
            if (deviceCount >= MAX_DEVICES)
                break;
            gap_event_inquiry_result_get_bd_addr(packet, addr);
            index = getDeviceIndexForAddress(addr);
            if (index >= 0)
                break;
            {
                uint32_t cod = gap_event_inquiry_result_get_class_of_device(packet);
                // Major device class 0x0500 is Peripheral (or PERIPHERAL_COD)
                if ((cod & 0x1F00) != 0x0500 && (cod & PERIPHERAL_COD) != PERIPHERAL_COD)
                    break;

                printf("inquiry found %s cod=%06lx\r\n", bd_addr_to_str(addr), (unsigned long)cod);
                memcpy(devices[deviceCount].address, addr, 6);
                devices[deviceCount].pageScanRepetitionMode =
                    gap_event_inquiry_result_get_page_scan_repetition_mode(packet);
                devices[deviceCount].clockOffset =
                    gap_event_inquiry_result_get_clock_offset(packet);
                devices[deviceCount].cod = cod;

                if (gap_event_inquiry_result_get_name_available(packet))
                {
                    int name_len = gap_event_inquiry_result_get_name_len(packet);
                    if (name_len > BT_MAX_NAME_LEN)
                    {
                        name_len = BT_MAX_NAME_LEN;
                    }
                    memcpy(devices[deviceCount].name_buffer,
                           gap_event_inquiry_result_get_name(packet), name_len);
                    devices[deviceCount].name_buffer[name_len] = ' ';
                    devices[deviceCount].name_buffer[name_len + 1] = '(';
                    memcpy(devices[deviceCount].name_buffer + name_len + 2,
                           bd_addr_to_str(addr), SIZE_OF_BD_ADDRESS);
                    devices[deviceCount].name_buffer[name_len + SIZE_OF_BD_ADDRESS + 1] = ')';
                    devices[deviceCount].name_buffer[name_len + SIZE_OF_BD_ADDRESS + 2] = 0;
                    printf("found '%s'\r\n", devices[deviceCount].name_buffer);
                    devices[deviceCount].state = REMOTE_NAME_FETCHED;
                }
                else
                {
                    devices[deviceCount].state = REMOTE_NAME_REQUEST;
                }
                deviceCount++;
            }
            break;

        case GAP_EVENT_INQUIRY_COMPLETE:
            s_inquiry_active = false;
            printf("inquiry done, %d devs\r\n", deviceCount);
            for (int i = 0; i < deviceCount; i++)
                if (devices[i].state == REMOTE_NAME_INQUIRED)
                    devices[i].state = REMOTE_NAME_REQUEST;
            if (has_more_remote_name_requests())
            {
                continue_remote_names();
            }
            else if (deviceCount > 0)
            {
                // Connect to the first discovered un-connected device
                bool connected_any = false;
                for (int i = 0; i < deviceCount; i++)
                {
                    if (!is_already_connected_or_pending(devices[i].address))
                    {
                        connect_to_discovered_device(devices[i].address, devices[i].name_buffer);
                        connected_any = true;
                        break;
                    }
                }
                if (!connected_any)
                {
                    bt_classic_on_inquiry_complete_empty();
                }
            }
            else
            {
                bt_classic_on_inquiry_complete_empty();
            }
            break;

        case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE:
            hci_event_remote_name_request_complete_get_bd_addr(packet, addr);
            index = getDeviceIndexForAddress(addr);
            if (index >= 0)
            {
                if (packet[2] == 0)
                {
                    const char *name = hci_event_remote_name_request_complete_get_remote_name(packet);
                    int name_len = strlen(name);
                    if (name_len > BT_MAX_NAME_LEN)
                    {
                        name_len = BT_MAX_NAME_LEN;
                    }
                    memcpy(devices[index].name_buffer, name, name_len);
                    devices[index].name_buffer[name_len] = 0;
                    printf("found '%s'\r\n", devices[index].name_buffer);
                    devices[index].state = REMOTE_NAME_FETCHED;

                    if (!is_already_connected_or_pending(devices[index].address))
                    {
                        connect_to_discovered_device(devices[index].address, devices[index].name_buffer);
                        break;
                    }
                }
                else
                {
                    printf("get name fail: page timeout\r\n");
                    if (!is_already_connected_or_pending(devices[index].address))
                    {
                        connect_to_discovered_device(devices[index].address, devices[index].name_buffer);
                        break;
                    }
                }
            }
            continue_remote_names();
            break;

        case HCI_EVENT_CONNECTION_REQUEST: {
            hci_event_connection_request_get_bd_addr(packet, event_addr);
            remember_incoming_cod(event_addr, hci_event_connection_request_get_class_of_device(packet));
            break;
        }

        case HCI_EVENT_CONNECTION_COMPLETE: {
            status = hci_event_connection_complete_get_status(packet);
            hci_event_connection_complete_get_bd_addr(packet, event_addr);
            if (status == ERROR_CODE_SUCCESS)
            {
                hci_con_handle_t handle = hci_event_connection_complete_get_connection_handle(packet);
                printf("classic acl conn %s h=%04x\r\n", bd_addr_to_str(event_addr), handle);
                track_classic_link(handle, true);
                // Incoming connections (a DS3 connects to us) otherwise keep the controller's
                // default packet types, which can force the remote into single-slot packets
                // and several polls per input report.
                gap_request_all_acl_packet_types(handle);
                if (is_wii_device(event_addr))
                {
                    hci_connection_t *conn = hci_connection_for_handle(handle);
                    printf("wii %s conn role=%s\r\n", bd_addr_to_str(event_addr),
                           conn && conn->role == HCI_ROLE_MASTER ? "master" : "slave");
                    if (conn && conn->role == HCI_ROLE_SLAVE &&
                        gap_request_role(event_addr, HCI_ROLE_MASTER) == ERROR_CODE_SUCCESS)
                    {
                        // security is requested once the role change event arrives
                        memcpy(s_wii_role_pending_addr, event_addr, sizeof(bd_addr_t));
                        s_wii_role_pending = true;
                    }
                    else
                    {
                        printf("wii %s req sec lvl2\r\n", bd_addr_to_str(event_addr));
                        gap_request_security_level(handle, LEVEL_2);
                    }
                }
                // Only links the controller opened: our own page already has its pending connection here,
                // and paging back after one of those failed (e.g. the controller lost our link key) would loop
                if (is_stored_switch_controller(event_addr) && !is_already_connected_or_pending(event_addr))
                {
                    track_switch_link(handle, event_addr);
                }
            }
            else if (status != ERROR_CODE_PAGE_TIMEOUT)
            {
                printf("classic acl conn fail %s st=%02x\r\n", bd_addr_to_str(event_addr), status);
            }
            break;
        }

        case HCI_EVENT_MODE_CHANGE: {
            // 0 active, 2 sniff: in sniff a link only gets a slot every interval, which shows up as input lag
            hci_con_handle_t handle = hci_event_mode_change_get_handle(packet);
            hci_connection_t *conn = hci_connection_for_handle(handle);
            printf("classic mode %s st=%02x mode=%u int=%u\r\n",
                   conn ? bd_addr_to_str(conn->address) : "?", hci_event_mode_change_get_status(packet),
                   hci_event_mode_change_get_mode(packet), hci_event_mode_change_get_interval(packet));
            break;
        }

        case HCI_EVENT_ROLE_CHANGE:
            hci_event_role_change_get_bd_addr(packet, event_addr);
            printf("classic role %s st=%02x now %s\r\n", bd_addr_to_str(event_addr),
                   hci_event_role_change_get_status(packet),
                   hci_event_role_change_get_role(packet) == HCI_ROLE_MASTER ? "master" : "slave");
            if (s_wii_role_pending && bd_addr_cmp(s_wii_role_pending_addr, event_addr) == 0)
            {
                // authenticate whether or not the switch worked, the link still needs it
                s_wii_role_pending = false;
                hci_connection_t *conn = hci_connection_for_bd_addr_and_type(event_addr, BD_ADDR_TYPE_ACL);
                if (conn)
                {
                    printf("wii %s req sec lvl2\r\n", bd_addr_to_str(event_addr));
                    gap_request_security_level(conn->con_handle, LEVEL_2);
                }
            }
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE: {
            printf("classic disc h=%04x st=%02x reason=%02x\r\n",
                   hci_event_disconnection_complete_get_connection_handle(packet),
                   hci_event_disconnection_complete_get_status(packet),
                   hci_event_disconnection_complete_get_reason(packet));
            {
                // HID_SUBEVENT_CONNECTION_CLOSED doesn't always follow (e.g. a connection that failed after it
                // opened), which would leave the slot taken for good
                hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);
                if (hci_event_disconnection_complete_get_status(packet) == ERROR_CODE_SUCCESS)
                    track_classic_link(handle, false);
                for (auto &s : s_bt_slots)
                {
                    if (!s.in_use || s.con_handle != handle || s.action == PendingAction::Disconnected)
                        continue;
                    if (auto *pending = pending_connection_by_cid(s.cid))
                        pending->cid = 0;
                    s.cid = 0;
                    s.action = PendingAction::Disconnected;
                }
            }
            if (s_wii_role_pending)
            {
                hci_connection_t *conn = hci_connection_for_bd_addr_and_type(s_wii_role_pending_addr, BD_ADDR_TYPE_ACL);
                if (!conn || conn->con_handle == hci_event_disconnection_complete_get_connection_handle(packet))
                    s_wii_role_pending = false;
            }
            bd_addr_t link_addr;
            if (untrack_switch_link(hci_event_disconnection_complete_get_connection_handle(packet), link_addr) &&
                !is_already_connected_or_pending(link_addr))
            {
                // The link dropped without HID coming up, which is how a Switch controller
                // reconnecting by itself ends. Right after that it answers pages, so page it now.
                printf("classic sw %s dropped pre-hid, paging\r\n", bd_addr_to_str(link_addr));
                memcpy(s_switch_wake_addr, link_addr, sizeof(bd_addr_t));
                s_switch_wake_pending = true;
                btc_schedule_reconnect(SWITCH_PAGE_AFTER_DROP_MS);
            }
            break;
        }

        case HCI_EVENT_AUTHENTICATION_COMPLETE_EVENT: {
            status = hci_event_authentication_complete_get_status(packet);
            hci_con_handle_t handle = hci_event_authentication_complete_get_connection_handle(packet);
            printf("classic auth h=%04x st=%02x\r\n", handle, status);
            if (status == ERROR_CODE_AUTHENTICATION_FAILURE || status == ERROR_CODE_PIN_OR_KEY_MISSING)
            {
                hci_connection_t *conn = hci_connection_for_handle(handle);
                if (conn)
                {
                    printf("auth fail (bad pin/key), drop link key %s\r\n", bd_addr_to_str(conn->address));
                    gap_drop_link_key_for_bd_addr(conn->address);
                    int32_t pairing_id = DeviceFactory::find_bluetooth_pairing_id_by_mac(conn->address);
                    if (pairing_id >= 0)
                    {
                        DeviceFactory::set_bluetooth_pairing_link_key(pairing_id, nullptr);
                    }
                }
            }
            break;
        }

        case GAP_EVENT_SECURITY_LEVEL: {
            hci_con_handle_t handle = gap_event_security_level_get_handle(packet);
            gap_security_level_t sec_level = (gap_security_level_t)gap_event_security_level_get_security_level(packet);
            status = gap_event_security_level_get_status(packet);
            printf("gap sec h=%04x lvl=%d st=%02x\r\n", handle, (int)sec_level, status);
            break;
        }

        case HCI_EVENT_PIN_CODE_REQUEST: {
            // While emulating a Wiimote, its handler answers the console with the console's reversed address.
            // It skips controllers we host, so those still get answered here. With the emulator up SSP is
            // off, so controllers that normally use SSP (Joy-Cons) come through here as well.
            hci_event_pin_code_request_get_bd_addr(packet, event_addr);
            if (wiimote_emulator_active() && !is_host_peer(event_addr))
                break;
            if (is_wii_device(event_addr))
            {
                printf("pin req wii %s, reversed host addr\r\n", bd_addr_to_str(event_addr));
                static bd_addr_t pin_code;
                bd_addr_t local_addr;
                gap_local_bd_addr(local_addr);
                reverse_bd_addr(local_addr, pin_code);
                gap_pin_code_response_binary(event_addr, pin_code, sizeof(pin_code));
            }
            else
            {
                printf("pin req %s, 0000\r\n", bd_addr_to_str(event_addr));
                gap_pin_code_response(event_addr, "0000");
            }
            break;
        }

        case HCI_EVENT_LINK_KEY_REQUEST: {
            // btstack has already loaded the key into the connection and replies from hci_run with the
            // same test as here
            hci_event_link_key_request_get_bd_addr(packet, event_addr);
            hci_connection_t *conn = hci_connection_for_bd_addr_and_type(event_addr, BD_ADDR_TYPE_ACL);
            if (!conn)
                break;
            bool have = conn->link_key_type != INVALID_LINK_KEY;
            bool ok = have && gap_security_level_for_link_key_type(conn->link_key_type) >= conn->requested_security_level;
            printf("lk req %s t=%u lvl=%u %02x%02x%02x%02x %s\r\n", bd_addr_to_str(event_addr),
                   conn->link_key_type, conn->requested_security_level, conn->link_key[0], conn->link_key[1],
                   conn->link_key[2], conn->link_key[3], ok ? "reply" : "neg");
            break;
        }

        case HCI_EVENT_LINK_KEY_NOTIFICATION:
            hci_event_link_key_request_get_bd_addr(packet, event_addr); // same offset
            printf("lk new %s t=%u %02x%02x%02x%02x\r\n", bd_addr_to_str(event_addr), packet[24], packet[8],
                   packet[9], packet[10], packet[11]);
            break;

        case HCI_EVENT_USER_CONFIRMATION_REQUEST: {
            hci_event_user_confirmation_request_get_bd_addr(packet, event_addr);
            printf("ssp auto accept %s\r\n", bd_addr_to_str(event_addr));
            gap_ssp_confirmation_response(event_addr);
            break;
        }

        case HCI_EVENT_SIMPLE_PAIRING_COMPLETE: {
            status = hci_event_simple_pairing_complete_get_status(packet);
            hci_event_simple_pairing_complete_get_bd_addr(packet, event_addr);
            printf("classic ssp done %s st=%02x\r\n", bd_addr_to_str(event_addr), status);
            break;
        }

        case HCI_EVENT_HID_META:
            switch (hci_event_hid_meta_get_subevent_code(packet))
            {
            case HID_SUBEVENT_INCOMING_CONNECTION: {
                uint16_t cid = hid_subevent_incoming_connection_get_hid_cid(packet);
                bd_addr_t in_addr = {};
                hid_subevent_incoming_connection_get_address(packet, in_addr);
                printf("classic hid incoming %s cid=%04x\r\n", bd_addr_to_str(in_addr), cid);
                uint32_t in_cod;
                if (incoming_cod_for(in_addr, in_cod) && !is_peripheral_cod(in_cod))
                {
                    printf("classic hid decline %s cod=%06lx not periph\r\n",
                           bd_addr_to_str(in_addr), (unsigned long)in_cod);
                    hid_host_decline_connection(cid);
                    break;
                }
                // Track the address so reconnect logic doesn't race this connection,
                // and so VID/PID from a previous pairing can be matched later.
                if (PendingConnection *pending = pending_connection_alloc(cid))
                {
                    memcpy(pending->addr, in_addr, 6);
                    DeviceFactory::BluetoothPairingStateData paired_state = {};
                    if (DeviceFactory::find_bluetooth_pairing_state_by_mac(in_addr, paired_state) && !paired_state.ble)
                    {
                        pending->vid = paired_state.vid;
                        pending->pid = paired_state.pid;
                    }
                    else if (is_unpaired_ds3_by_cod(in_addr))
                    {
                        // never went through inquiry, so there's no name to detect it by either
                        pending->vid = SONY_VID;
                        pending->pid = SONY_DS3_PID;
                    }
                }
                // Like paging one, skip SDP for a Switch controller reconnecting by itself: it has hung up
                // partway through the query, rejects SET_PROTOCOL, and BtSwitchHost doesn't need the descriptor
                if (is_stored_switch_controller(in_addr))
                    hid_host_accept_connection_without_sdp(cid);
                else
                    hid_host_accept_connection(cid, hid_host_report_mode);
                break;
            }

            case HID_SUBEVENT_CONNECTION_OPENED: {
                uint16_t cid = hid_subevent_connection_opened_get_hid_cid(packet);
                status = hid_subevent_connection_opened_get_status(packet);
                if (status != ERROR_CODE_SUCCESS)
                {
                    bd_addr_t fail_addr = {};
                    hid_subevent_connection_opened_get_bd_addr(packet, fail_addr);
                    if (status != ERROR_CODE_PAGE_TIMEOUT)
                    {
                        printf("hid conn fail %s st=%02x\r\n", bd_addr_to_str(fail_addr), status);
                    }
                    if ((status == 0x67 || status == 0x66) && is_wii_device(fail_addr))
                    {
                        printf("l2cap sec/res refused, drop link key wii %s\r\n", bd_addr_to_str(fail_addr));
                        gap_drop_link_key_for_bd_addr(fail_addr);
                        int32_t pairing_id = DeviceFactory::find_bluetooth_pairing_id_by_mac(fail_addr);
                        if (pairing_id >= 0)
                        {
                            DeviceFactory::set_bluetooth_pairing_link_key(pairing_id, nullptr);
                        }
                    }

                    PendingConnection *pending = pending_connection_by_cid(cid);
                    if (pending)
                        pending->cid = 0;
                    btc_schedule_reconnect(SWITCH_PAGE_RETRY_MS);
                    return;
                }
                {
                    bd_addr_t opened_addr;
                    hid_subevent_connection_opened_get_bd_addr(packet, opened_addr);
                    hci_connection_t *opened = hci_connection_for_bd_addr_and_type(opened_addr, BD_ADDR_TYPE_ACL);
                    printf("hid conn cid=%04x we=%s\r\n", cid,
                           opened && opened->role == HCI_ROLE_MASTER ? "master" : "slave");
                }

                bd_addr_t connected_addr = {};
                hid_subevent_connection_opened_get_bd_addr(packet, connected_addr);

                // A Switch controller that reconnected by itself leaves us as slave, where we can't
                // set the supervision timeout and it takes 20s to notice it turning off. Like a
                // Switch console, take over as master, now that HID is up and it can't upset that.
                if (is_stored_switch_controller(connected_addr))
                {
                    hci_connection_t *conn = hci_connection_for_bd_addr_and_type(connected_addr, BD_ADDR_TYPE_ACL);
                    if (conn && conn->role == HCI_ROLE_SLAVE)
                    {
                        gap_request_role(connected_addr, HCI_ROLE_MASTER);
                    }
                }

                // Move VID/PID from the pending map to a real host object
                PendingConnection *pending = pending_connection_by_cid(cid);

                if (!pending)
                    return;

                // Check if this device is already paired in config
                DeviceFactory::BluetoothPairingStateData paired_state = {};
                bool is_paired = DeviceFactory::find_bluetooth_pairing_state_by_mac(connected_addr, paired_state) && !paired_state.ble;

                uint16_t vid = pending->vid;
                uint16_t pid = pending->pid;
                SubType known_subtype = SubType_Unknown;
                bool known_ready = false;
                BtControllerType known_controller_type = BtControllerType_BtControllerTypeGeneric;

                if (is_paired)
                {
                    printf("already paired %04x:%04x st=%d t=%d\r\n",
                           paired_state.vid, paired_state.pid, (int)paired_state.subtype, (int)paired_state.controller_type);
                    if (!vid && paired_state.vid)
                        vid = paired_state.vid;
                    if (!pid && paired_state.pid)
                        pid = paired_state.pid;
                    known_subtype = paired_state.subtype;
                    known_ready = true;
                    known_controller_type = paired_state.controller_type;
                }
                auto slot = bt_slot_alloc(cid);
                if (!slot)
                {
                    printf("classic no slot cid=%04x, disc\r\n", cid);
                    hid_host_disconnect(cid);
                    break;
                }
                memcpy(slot->addr, connected_addr, sizeof(slot->addr));
                {
                    hci_connection_t *acl = hci_connection_for_bd_addr_and_type(connected_addr, BD_ADDR_TYPE_ACL);
                    slot->con_handle = acl ? acl->con_handle : HCI_CON_HANDLE_INVALID;
                }
                // a classic controller is up: pause the BLE background reconnect
                ble_resync_reconnect();
                // Parse HID descriptor if available in storage (SDP populated this during hid_host_connect)
                const uint8_t *desc = hid_descriptor_storage_get_descriptor_data(cid);
                uint16_t desc_len = hid_descriptor_storage_get_descriptor_len(cid);
                slot->desc_len = desc_len < sizeof(slot->desc_copy) ? desc_len : sizeof(slot->desc_copy);
                memcpy(slot->desc_copy, desc, slot->desc_len);

                const char *dev_name = "";
                index = getDeviceIndexForAddress(connected_addr);
                if (index >= 0 && devices[index].name_buffer[0])
                    dev_name = devices[index].name_buffer;
                else if (is_paired && paired_state.name[0])
                    dev_name = paired_state.name;

                // Fallback detection from device name if SDP didn't populate VID/PID
                if (!vid || !pid)
                {
                    if (strstr(dev_name, "RVL-CNT-01-UC") != nullptr)
                    {
                        vid = NINTENDO_VID;
                        pid = WII_U_PRO_PID;
                    }
                    else if (strstr(dev_name, "RVL") != nullptr)
                    {
                        vid = NINTENDO_VID;
                        pid = WII_REMOTE_PID;
                    }
                    else if (is_switch_name(dev_name))
                    {
                        vid = NINTENDO_VID;
                        pid = switch_pid_from_name(dev_name);
                    }
                    else if (strstr(dev_name, "PLAYSTATION(R)3") != nullptr)
                    {
                        vid = SONY_VID;
                        pid = SONY_DS3_PID;
                    }
                    else if (strstr(dev_name, "Navigation Controller") != nullptr)
                    {
                        vid = SONY_VID;
                        pid = SONY_PS3_NAV_PID;
                    }
                    else if (strstr(dev_name, "Xbox Wireless Controller") != nullptr)
                    {
                        vid = XBOX_VID;
                        pid = XBOX_BT_PID;
                    }
                    else if (strstr(dev_name, "DualSense") != nullptr)
                    {
                        vid = SONY_VID;
                        pid = SONY_DS5_PID;
                    }
                    else if (strstr(dev_name, "DualShock 4") != nullptr ||
                             strstr(dev_name, "DUALSHOCK 4") != nullptr ||
                             strstr(dev_name, "Wireless Controller") != nullptr)
                    {
                        vid = SONY_VID;
                        pid = SONY_DS4_PID_1;
                    }
                }
                slot->vid = vid;
                slot->pid = pid;
                strncpy(slot->name, dev_name, sizeof(slot->name) - 1);
                slot->name[sizeof(slot->name) - 1] = '\0';
                slot->known_controller_type = known_controller_type;
                slot->known_subtype = known_subtype;
                slot->known_ready = known_ready;
                slot->needs_host = true;

                pending->cid = 0;
                btc_schedule_reconnect(1000);
                break;
            }

            case HID_SUBEVENT_DESCRIPTOR_AVAILABLE: {
                uint16_t cid = hid_subevent_descriptor_available_get_hid_cid(packet);
                status = hid_subevent_descriptor_available_get_status(packet);
                if (status == ERROR_CODE_SUCCESS)
                {
                    printf("hid desc ok cid=%04x\r\n", cid);
                    const uint8_t *desc = hid_descriptor_storage_get_descriptor_data(cid);
                    uint16_t desc_len = hid_descriptor_storage_get_descriptor_len(cid);
                    auto slot = bt_slot_by_cid(cid);
                    if (slot)
                    {
                        slot->desc_len = desc_len < sizeof(slot->desc_copy) ? desc_len : sizeof(slot->desc_copy);
                        memcpy(slot->desc_copy, desc, slot->desc_len);
                        slot->action = PendingAction::UpdateDescriptor;
                    }
                }
                else
                {
                    printf("hid desc fail %02x\r\n", status);
                }
                break;
            }

            case HID_SUBEVENT_REPORT: {
                uint16_t cid = hid_subevent_report_get_hid_cid(packet);
                auto slot = bt_slot_by_cid(cid);
                if (slot)
                {
                    const uint8_t *report = hid_subevent_report_get_report(packet);
                    uint16_t report_len = hid_subevent_report_get_report_len(packet);
                    if (report_len > 0 && report[0] == 0xa1)
                    {
                        report++;
                        report_len--;
                    }
                    // The host is only created later from btc_tick(), and controllers like the
                    // DS5 start streaming as soon as the channel opens, so it can still be null.
                    if (slot->host)
                    {
                        // Don't clobber a pending action (eg a descriptor that just arrived), the next
                        // report asks for the init packets again
                        if (!slot->host->init_packets_sent() && slot->action == PendingAction::None)
                        {
                            slot->action = PendingAction::SendInitPackets;
                        }
                        slot->host->handle_report(report, report_len);
                    }
                }
                else
                {
#ifdef ENABLE_PRINTF_HEXDUMP
                    printf_hexdump(hid_subevent_report_get_report(packet),
                                   hid_subevent_report_get_report_len(packet));
#endif
                }
                break;
            }

            case HID_SUBEVENT_CONNECTION_CLOSED: {
                uint16_t cid = hid_subevent_connection_closed_get_hid_cid(packet);
                auto slot = bt_slot_by_cid(cid);
                if (slot)
                {
                    // Detach from the cid now: BTstack can hand the same cid to the next
                    // connection before btc_tick() gets to free this slot.
                    slot->cid = 0;
                    slot->action = PendingAction::Disconnected;
                    // BTstack leaves the ACL link up with no channels on it (its idle check only runs once,
                    // 10s after connecting), and controllers only turn off when the link drops. BlueZ drops
                    // it as soon as the last channel closes.
                    if (slot->drop_acl && slot->con_handle != HCI_CON_HANDLE_INVALID)
                    {
                        printf("classic drop acl h=%04x\r\n", slot->con_handle);
                        gap_disconnect(slot->con_handle);
                    }
                }
                auto pending = pending_connection_by_cid(cid);
                if (pending)
                    pending->cid = 0;
                printf("hid disc cid=%04x\r\n", cid);
                btc_schedule_reconnect(1000);
                break;
            }

            case HID_SUBEVENT_GET_REPORT_RESPONSE: {
                uint16_t cid = hid_subevent_get_report_response_get_hid_cid(packet);
                status = hid_subevent_get_report_response_get_handshake_status(packet);
                auto slot = bt_slot_by_cid(cid);
                if (slot && slot->host)
                {
                    // Reads that only exist to switch the controller's report mode, nothing to parse or save
                    if (slot->host->consume_mode_switch_response())
                        break;
                    if (status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL)
                    {
                        printf("get report err cid=%04x st=%02x\r\n", cid, status);
                        slot->host->handle_feature_report_failed();
                    }
                    else
                    {
                        uint16_t len = hid_subevent_get_report_response_get_report_len(packet);
                        const uint8_t *report = hid_subevent_get_report_response_get_report(packet);
                        slot->host->handle_feature_report(report, len);
                    }
                    bt_host_promote_if_ready(slot->host);
                    if (slot->host->is_ready())
                    {
                        bt_host_save_pairing(slot->host, false);
                    }
                }
                break;
            }

            case HID_SUBEVENT_SET_PROTOCOL_RESPONSE: {
                uint16_t cid = hid_subevent_set_protocol_response_get_hid_cid(packet);
                status = hid_subevent_set_protocol_response_get_handshake_status(packet);
                printf("set proto cid=%04x st=%02x\r\n", cid, status);
                if (status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL)
                    printf("set proto err st=%02x\r\n", status);
                auto slot = bt_slot_by_cid(cid);
                if (slot)
                    slot->action = PendingAction::SendInitPackets;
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
// Entry point
// ---------------------------------------------------------------------------
int btstack_classic_main(bool enable_hid_host)
{
    printf("classic init\r\n");
    if (enable_hid_host)
        hid_host_setup();
    hci_set_inquiry_mode(INQUIRY_MODE_RSSI_AND_EIR);
    return 0;
}

void btstack_classic_set_accept_incoming(bool accept)
{
    BtStackLock lock;
    hid_host_set_accept_incoming(accept);
    // only turned off for a local HID device (the Wiimote emulator or the classic gamepad), which has its own
    s_host_did_wanted = accept;
    s_local_hid_device = !accept;
    apply_host_did_record();
}

void btc_set_reconnect_allowed(bool allowed)
{
    BtStackLock lock;
    s_reconnect_allowed = allowed;
    if (!allowed)
    {
        // it only gets paged as it had just tried to connect
        s_switch_wake_pending = false;
    }
}

bool btc_inquiry_active()
{
    return s_inquiry_active;
}

bool btc_has_connected_device()
{
    for (const auto &s : s_bt_slots)
        if (s.in_use)
            return true;
    return false;
}

void btc_disconnect(uint16_t hid_cid)
{
    if (auto slot = bt_slot_by_cid(hid_cid))
        slot->drop_acl = true;
    hid_host_disconnect(hid_cid);
}

void btc_tick()
{
    for (auto &s : s_bt_slots)
    {
        if (!s.in_use)
            continue;
        // Create the host before acting on anything else queued for this connection
        if (s.needs_host && s.action != PendingAction::Disconnected)
        {
            s.needs_host = false;
            HID_ReportInfo_t *info = nullptr;
            if (s.desc_len > 0)
                USB_ProcessHIDReport(s.desc_copy, s.desc_len, &info);
            auto host = bt_classic_create_host(s.vid, s.pid, s.version,
                                               BluetoothStack::instance().device_id(), info,
                                               s.known_subtype, s.known_ready, s.name, s.known_controller_type);
            memcpy(host->m_addr, s.addr, 6);
            host->m_addr_type = BD_ADDR_TYPE_ACL;
            host->m_cid = s.cid;
            if (s.name[0])
                strncpy(host->m_name, s.name, sizeof(host->m_name) - 1);
            s.host = host;
            host->on_connected();
            bt_host_add_interface(host);
        }
        switch (s.action)
        {
        case PendingAction::Disconnected:
            if (s.host)
                s.host->on_disconnected();
            s.host.reset();
            s.in_use = false;
            // may have been the last classic controller, so BLE reconnect can resume
            ble_resync_reconnect();
            break;
        case PendingAction::SendInitPackets:
            if (s.host)
                s.host->send_init_packets();
            break;
        case PendingAction::UpdateDescriptor: /* re-run USB_ProcessHIDReport + assign into s.host */
            if (s.host && s.desc_len > 0)
            {
                HID_ReportInfo_t *info = nullptr;
                USB_ProcessHIDReport(s.desc_copy, s.desc_len, &info);
                if (info)
                {
                    if (s.host->controller_type() == BtControllerType_BtControllerTypeGeneric)
                    {
                        if (info->foundPS4Usage)
                        {
                            upgrade_to_ps4(s.cid, s.host);
                            USB_FreeReportInfo(info);
                        }
                        else if (info->foundPS5Usage)
                        {
                            upgrade_to_ps5(s.cid, s.host);
                            USB_FreeReportInfo(info);
                        }
                        else
                        {
                            static_cast<BtGenericHost *>(s.host.get())->set_report_info(info);
                            bt_host_promote_if_ready(s.host);
                        }
                    }
                    else if (s.host->controller_type() == BtControllerType_BtControllerTypeXboxOne)
                    {
                        // Decides whether the controller has a Share button
                        static_cast<BtXboxHost *>(s.host.get())->set_report_info(info);
                    }
                    else
                    {
                        USB_FreeReportInfo(info);
                    }
                }
            }
            break;
        default:
            break;
        }
        s.action = PendingAction::None;
    }
}