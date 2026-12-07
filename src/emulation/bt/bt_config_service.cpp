#include "emulation/bt/bt_config_service.h"
#include "devices/bt/bluetooth_stack.hpp"
#include "btstack.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

// set to 1 to log every config request made over bluetooth
#define BT_CONFIG_DEBUG 0
#if BT_CONFIG_DEBUG
#define config_debug(...) printf(__VA_ARGS__)
#else
#define config_debug(...)
#endif

// btstack's hids_device ignores read offsets and drops long writes, and calls into the app from the
// bluetooth stack. Config reports are 63 bytes and the config code expects to run from the main loop,
// so this service handles its own ATT requests: reads and writes are queued, answered as pending, and
// completed once the main loop has passed them to HIDConfigDevice.
// The same reports are also served from a plain GATT service for Web Bluetooth, which blocks HID services.

#define MAX_CONFIG_REPORTS 32
// Enough for a whole streamed firmware block (4096 bytes in 63 byte reports) and the feature report
// write that follows it. Streamed writes have no response to hold back, so nothing slows the host down
// until that feature report, and anything that doesn't fit is lost.
#define MAX_PENDING_WRITES 80
// largest config report, without the report id
#define MAX_REPORT_SIZE 64

// Web Bluetooth service 53414E54-524F-4C4C-4552-000000000000, with one characteristic per report id
// (the last byte of the UUID). Looked up by UUID, as the handles differ between the GATT databases.
static const uint8_t s_web_service_uuid[16] = {0x53, 0x41, 0x4E, 0x54, 0x52, 0x4F, 0x4C, 0x4C,
                                               0x45, 0x52, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const uint8_t s_web_report_ids[] = {0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x30, 0x31, 0x32, 0x33};
#define WEB_EVENTS_REPORT_ID 0x22
// Streamed firmware upload, written without response. The UUID ends in this instead of the report id.
#define WEB_STREAM_UUID_ID 0xB1
#define STREAM_REPORT_ID 0x31

// Somewhere config events can be notified to
struct EventTarget
{
    uint16_t value_handle;
    uint16_t client_configuration_handle;
    uint16_t notifications;
};

enum ConfigServiceType
{
    ServiceHid,
    ServiceWeb,
};

struct ConfigReport
{
    uint16_t value_handle;
    uint8_t id;
    hid_report_type_t type;
    uint16_t size;
    ConfigServiceType service;
    // only writable without response, so writes are never acknowledged
    bool streamed;
};

enum ReadState
{
    ReadIdle,
    // waiting for the main loop to fetch the report
    ReadQueued,
    // fetched, waiting for the ATT server to ask for it again
    ReadReady,
    // being sent, possibly over several blob reads
    ReadServing,
};

struct PendingWrite
{
    const ConfigReport *report;
    uint8_t data[MAX_REPORT_SIZE];
    uint16_t len;
    // false for executed long writes, which btstack can't delay the response for
    bool needs_ack;
};

static att_service_handler_t s_service_handler;
static att_service_handler_t s_web_service_handler;
static bool s_registered = false;
static ConfigReport s_reports[MAX_CONFIG_REPORTS];
static uint8_t s_report_count = 0;
static uint16_t s_report_map_handle = 0;
static uint16_t s_control_point_handle = 0;
// indexed by ConfigServiceType: the HID input report, and the Web Bluetooth events characteristic
static EventTarget s_event_targets[2];
// events go to whichever service the tool last made a request through
static ConfigServiceType s_active_service = ServiceHid;
static hci_con_handle_t s_con_handle = HCI_CON_HANDLE_INVALID;

static ReadState s_read_state = ReadIdle;
static const ConfigReport *s_read_report = nullptr;
static uint8_t s_read_buf[MAX_REPORT_SIZE];
static uint16_t s_read_len = 0;

// 5.8KB, so only allocated while the service is registered (bt_config_service_init to deinit). Swapped under
// BtStackLock, as the ATT server fills it from btstack's IRQ
static PendingWrite *s_writes = nullptr;
static uint8_t s_write_head = 0;
static uint8_t s_write_count = 0;
// a delayed write was handled, the ATT server will call back with it once more to send the response
static bool s_write_acked = false;
static uint16_t s_write_acked_handle = 0;
static uint8_t s_write_acked_error = 0;

static const ConfigReport *s_prepared_report = nullptr;
static uint8_t s_prepared_buf[MAX_REPORT_SIZE];
static uint16_t s_prepared_len = 0;
static bool s_prepared_invalid = false;

static EventTarget *event_target_for_client_configuration(uint16_t handle)
{
    for (auto &target : s_event_targets)
    {
        if (target.client_configuration_handle && target.client_configuration_handle == handle)
        {
            return &target;
        }
    }
    return nullptr;
}

static const ConfigReport *report_for_handle(uint16_t handle)
{
    for (uint8_t i = 0; i < s_report_count; i++)
    {
        if (s_reports[i].value_handle == handle)
        {
            return &s_reports[i];
        }
    }
    return nullptr;
}

static bool queue_write(const ConfigReport *report, const uint8_t *data, uint16_t len, bool needs_ack)
{
    if (!s_writes || s_write_count >= MAX_PENDING_WRITES)
    {
        return false;
    }
    PendingWrite &write = s_writes[(s_write_head + s_write_count) % MAX_PENDING_WRITES];
    write.report = report;
    write.len = btstack_min(len, sizeof(write.data));
    memcpy(write.data, data, write.len);
    write.needs_ack = needs_ack;
    s_write_count++;
    return true;
}

static void clear_prepared_write()
{
    s_prepared_report = nullptr;
    s_prepared_len = 0;
    s_prepared_invalid = false;
}

static uint16_t att_read_callback(hci_con_handle_t con_handle, uint16_t att_handle, uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
{
    if (att_handle == ATT_READ_RESPONSE_PENDING)
    {
        return 0;
    }
    s_con_handle = con_handle;
    if (att_handle == s_report_map_handle)
    {
        uint16_t len;
        const uint8_t *desc = hid_config_report_descriptor(&len);
        return att_read_callback_handle_blob(desc, len, offset, buffer, buffer_size);
    }
    EventTarget *target = event_target_for_client_configuration(att_handle);
    if (target)
    {
        return att_read_callback_handle_little_endian_16(target->notifications, offset, buffer, buffer_size);
    }
    const ConfigReport *report = report_for_handle(att_handle);
    if (!report)
    {
        return 0;
    }
    s_active_service = report->service;
    if (report->type != HID_REPORT_TYPE_FEATURE)
    {
        // input and output reports have nothing to read, same as over USB
        static const uint8_t empty[MAX_REPORT_SIZE] = {};
        return att_read_callback_handle_blob(empty, report->size, offset, buffer, buffer_size);
    }
    bool cached = s_read_report == report && (s_read_state == ReadReady || s_read_state == ReadServing);
    config_debug("BT config: att read 0x%02x offset %u %s size %u, state %d cached %d len %u mtu %u\r\n", report->id, offset,
                 buffer ? "data" : "length", buffer_size, s_read_state, cached, s_read_len, att_server_get_mtu(con_handle));
    if (!buffer)
    {
        // length request, made at the start of every read
        if (offset == 0 && !(cached && s_read_state == ReadReady))
        {
            // new read, let the main loop fetch it
            config_debug("BT config: read 0x%02x\r\n", report->id);
            s_read_report = report;
            s_read_state = ReadQueued;
            return ATT_READ_RESPONSE_PENDING;
        }
        if (!cached)
        {
            return 0;
        }
        s_read_state = ReadServing;
        return s_read_len;
    }
    if (!cached)
    {
        return 0;
    }
    return att_read_callback_handle_blob(s_read_buf, s_read_len, offset, buffer, buffer_size);
}

static int att_write_callback(hci_con_handle_t con_handle, uint16_t att_handle, uint16_t transaction_mode, uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
{
    // Long writes. btstack sends validate / execute / cancel to every service, so only act if they were ours
    switch (transaction_mode)
    {
    case ATT_TRANSACTION_MODE_VALIDATE:
        return s_prepared_report && s_prepared_invalid ? ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH : 0;
    case ATT_TRANSACTION_MODE_EXECUTE:
        if (s_prepared_report && !s_prepared_invalid)
        {
            queue_write(s_prepared_report, s_prepared_buf, s_prepared_len, false);
        }
        clear_prepared_write();
        return 0;
    case ATT_TRANSACTION_MODE_CANCEL:
        clear_prepared_write();
        return 0;
    default:
        break;
    }
    s_con_handle = con_handle;
    if (att_handle == s_control_point_handle)
    {
        // suspend / exit suspend, nothing to do
        return 0;
    }
    EventTarget *target = event_target_for_client_configuration(att_handle);
    if (target)
    {
        if (buffer_size >= 2)
        {
            target->notifications = little_endian_read_16(buffer, 0);
            printf("bt cfg events %s (%s)\r\n", target->notifications ? "on" : "off", target == &s_event_targets[ServiceWeb] ? "web" : "hid");
            if (target->notifications)
            {
                // The tool is connected. Every config request is a round trip, so ask for the same
                // short connection interval the gamepad uses, otherwise the host picks one (30-50ms on
                // linux) and reading the config or uploading firmware crawls
                gap_request_connection_parameter_update(con_handle, 6, 7, 0, 100);
            }
        }
        return 0;
    }
    const ConfigReport *report = report_for_handle(att_handle);
    if (!report || report->type == HID_REPORT_TYPE_INPUT)
    {
        printf("bt cfg write bad h=%04x\r\n", att_handle);
        return ATT_ERROR_WRITE_NOT_PERMITTED;
    }
    s_active_service = report->service;
    if (report->streamed)
    {
        // btstack refuses write requests for characteristics without WRITE, so this is a write
        // command: there is no response to hold back
        if (!queue_write(report, buffer, buffer_size, false))
        {
            printf("bt cfg write q full, drop stream\r\n");
        }
        return 0;
    }
    if (transaction_mode == ATT_TRANSACTION_MODE_ACTIVE)
    {
        // a prepared write, collect it until it is executed
        if (s_prepared_report && s_prepared_report != report)
        {
            s_prepared_invalid = true;
        }
        s_prepared_report = report;
        if (offset + buffer_size > sizeof(s_prepared_buf))
        {
            s_prepared_invalid = true;
            return ATT_ERROR_INVALID_OFFSET;
        }
        memcpy(s_prepared_buf + offset, buffer, buffer_size);
        s_prepared_len = btstack_max(s_prepared_len, offset + buffer_size);
        return 0;
    }
    if (s_write_acked && s_write_acked_handle == att_handle)
    {
        // the ATT server asking again for the result of a write we already handled
        s_write_acked = false;
        return s_write_acked_error;
    }
    config_debug("BT config: write 0x%02x len %u\r\n", report->id, buffer_size);
    if (!queue_write(report, buffer, buffer_size, true))
    {
        printf("bt cfg write q full\r\n");
        return ATT_ERROR_INSUFFICIENT_RESOURCES;
    }
    return ATT_ERROR_WRITE_RESPONSE_PENDING;
}

void bt_config_service_init(uint16_t start, uint16_t end)
{
    if (s_registered)
    {
        return;
    }
    if (!s_writes)
    {
        auto *writes = static_cast<PendingWrite *>(malloc(sizeof(PendingWrite) * MAX_PENDING_WRITES));
        BtStackLock lock;
        s_writes = writes;
        s_write_head = 0;
        s_write_count = 0;
    }
    uint16_t len;
    const uint8_t *desc = hid_config_report_descriptor(&len);
    memset(s_event_targets, 0, sizeof(s_event_targets));
    s_report_map_handle = gatt_server_get_value_handle_for_characteristic_with_uuid16(start, end, ORG_BLUETOOTH_CHARACTERISTIC_REPORT_MAP);
    s_control_point_handle = gatt_server_get_value_handle_for_characteristic_with_uuid16(start, end, ORG_BLUETOOTH_CHARACTERISTIC_HID_CONTROL_POINT);

    // find every report characteristic, the same way hids_device does
    s_report_count = 0;
    uint16_t chr_handle = start;
    while (chr_handle < end && s_report_count < MAX_CONFIG_REPORTS)
    {
        uint16_t value_handle = gatt_server_get_value_handle_for_characteristic_with_uuid16(chr_handle, end, ORG_BLUETOOTH_CHARACTERISTIC_REPORT);
        if (!value_handle)
        {
            break;
        }
        uint16_t reference_handle = gatt_server_get_descriptor_handle_for_characteristic_with_uuid16(chr_handle, end, ORG_BLUETOOTH_CHARACTERISTIC_REPORT, ORG_BLUETOOTH_DESCRIPTOR_REPORT_REFERENCE);
        if (!reference_handle)
        {
            break;
        }
        uint16_t reference_len;
        const uint8_t *reference = gatt_server_get_const_value_for_handle(reference_handle, &reference_len);
        if (!reference || reference_len != 2)
        {
            break;
        }
        ConfigReport &report = s_reports[s_report_count++];
        report.value_handle = value_handle;
        report.id = reference[0];
        report.type = (hid_report_type_t)reference[1];
        report.size = btstack_min(btstack_hid_get_report_size_for_id(report.id, report.type, desc, len), MAX_REPORT_SIZE);
        report.service = ServiceHid;
        // the firmware upload output report, see bt_config.gatt
        report.streamed = report.type == HID_REPORT_TYPE_OUTPUT;
        if (report.type == HID_REPORT_TYPE_INPUT)
        {
            s_event_targets[ServiceHid].value_handle = value_handle;
            s_event_targets[ServiceHid].client_configuration_handle = gatt_server_get_client_configuration_handle_for_characteristic_with_uuid16(chr_handle, end, ORG_BLUETOOTH_CHARACTERISTIC_REPORT);
        }
        chr_handle = reference_handle + 1;
    }

    // Web Bluetooth reads and writes are always feature reports
    uint16_t web_start = 0;
    uint16_t web_end = 0;
    if (!gatt_server_get_handle_range_for_service_with_uuid128(s_web_service_uuid, &web_start, &web_end))
    {
        printf("bt web cfg svc missing\r\n");
    }
    for (uint8_t id : s_web_report_ids)
    {
        if (!web_start || s_report_count >= MAX_CONFIG_REPORTS)
        {
            break;
        }
        uint8_t uuid[16];
        memcpy(uuid, s_web_service_uuid, sizeof(uuid));
        uuid[15] = id;
        uint16_t value_handle = gatt_server_get_value_handle_for_characteristic_with_uuid128(web_start, web_end, uuid);
        if (!value_handle)
        {
            continue;
        }
        ConfigReport &report = s_reports[s_report_count++];
        report.value_handle = value_handle;
        report.id = id;
        report.type = HID_REPORT_TYPE_FEATURE;
        report.size = btstack_min(btstack_hid_get_report_size_for_id(report.id, report.type, desc, len), MAX_REPORT_SIZE);
        report.service = ServiceWeb;
        report.streamed = false;
        if (id == WEB_EVENTS_REPORT_ID)
        {
            s_event_targets[ServiceWeb].value_handle = value_handle;
            s_event_targets[ServiceWeb].client_configuration_handle =
                gatt_server_get_client_configuration_handle_for_characteristic_with_uuid128(web_start, web_end, uuid);
        }
    }

    if (web_start && s_report_count < MAX_CONFIG_REPORTS)
    {
        uint8_t uuid[16];
        memcpy(uuid, s_web_service_uuid, sizeof(uuid));
        uuid[15] = WEB_STREAM_UUID_ID;
        uint16_t value_handle = gatt_server_get_value_handle_for_characteristic_with_uuid128(web_start, web_end, uuid);
        if (value_handle)
        {
            ConfigReport &report = s_reports[s_report_count++];
            report.value_handle = value_handle;
            report.id = STREAM_REPORT_ID;
            report.type = HID_REPORT_TYPE_OUTPUT;
            report.size = btstack_min(btstack_hid_get_report_size_for_id(report.id, report.type, desc, len), MAX_REPORT_SIZE);
            report.service = ServiceWeb;
            report.streamed = true;
        }
    }

    s_service_handler.start_handle = start;
    s_service_handler.end_handle = end;
    s_service_handler.read_callback = &att_read_callback;
    s_service_handler.write_callback = &att_write_callback;
    att_server_register_service_handler(&s_service_handler);
    if (web_start)
    {
        s_web_service_handler.start_handle = web_start;
        s_web_service_handler.end_handle = web_end;
        s_web_service_handler.read_callback = &att_read_callback;
        s_web_service_handler.write_callback = &att_write_callback;
        att_server_register_service_handler(&s_web_service_handler);
    }
    s_registered = true;
    printf("bt cfg svc %04x-%04x web %04x-%04x map %04x %u reports events %s\r\n",
           start, end, web_start, web_end, s_report_map_handle, s_report_count, s_event_targets[ServiceHid].value_handle ? "ok" : "missing");
}

void bt_config_service_deinit()
{
    bt_config_service_disconnected();
    s_registered = false;
    s_report_count = 0;
    PendingWrite *writes;
    {
        BtStackLock lock;
        writes = s_writes;
        s_writes = nullptr;
        s_write_count = 0;
    }
    free(writes);
}

void bt_config_service_disconnected()
{
    s_con_handle = HCI_CON_HANDLE_INVALID;
    for (auto &target : s_event_targets)
    {
        target.notifications = 0;
    }
    s_active_service = ServiceHid;
    s_read_state = ReadIdle;
    s_read_report = nullptr;
    s_write_count = 0;
    s_write_acked = false;
    clear_prepared_write();
}

void bt_config_service_handle_requests()
{
    if (!s_registered)
    {
        return;
    }
    // writes first, so a read always sees the result of the writes before it
    while (true)
    {
        PendingWrite write;
        {
            BtStackLock lock;
            if (!s_writes || !s_write_count)
            {
                break;
            }
            write = s_writes[s_write_head];
            s_write_head = (s_write_head + 1) % MAX_PENDING_WRITES;
            s_write_count--;
        }
        uint8_t buf[MAX_REPORT_SIZE + 1];
        buf[0] = write.report->id;
        memcpy(buf + 1, write.data, write.len);
        bool ok = hid_config_bt_set_report(write.report->id, write.report->type, buf, write.len + 1);
        if (write.needs_ack)
        {
            BtStackLock lock;
            s_write_acked = true;
            s_write_acked_handle = write.report->value_handle;
            s_write_acked_error = ok ? 0 : ATT_ERROR_VALUE_NOT_ALLOWED;
            if (att_server_response_ready(s_con_handle) != ERROR_CODE_SUCCESS)
            {
                s_write_acked = false;
            }
        }
    }

    const ConfigReport *read_report = nullptr;
    {
        BtStackLock lock;
        if (s_read_state == ReadQueued)
        {
            read_report = s_read_report;
        }
    }
    if (read_report)
    {
        uint8_t buf[MAX_REPORT_SIZE + 1] = {};
        // BlueZ (before 5.88) drops the last byte of numbered feature reports read over HID-over-GATT, and
        // macOS fails reads longer than the declared size. So reads through the HID service leave a byte
        // free, and a zero is added for BlueZ to drop. Other hosts pass it on, which the configurator
        // ignores like USB padding (ConfigInfo says how much of each config chunk is data).
        bool padded = read_report->service == ServiceHid;
        uint16_t len = hid_config_bt_get_report(read_report->id, read_report->type, buf, read_report->size + (padded ? 0 : 1));
        config_debug("BT config: read 0x%02x (%s) -> %u bytes: %02x %02x %02x %02x\r\n", read_report->id,
                     read_report->service == ServiceWeb ? "web" : "hid", len, buf[1], buf[2], buf[3], buf[4]);
        BtStackLock lock;
        // drop the report id. Only send what was actually returned, the same as USB does: padding it out
        // to the declared size breaks the configurator decoding reports like ConfigInfo, which are plain
        // protobuf (an odd number of trailing zeros reads as a truncated field)
        s_read_len = len > 1 ? btstack_min(len - 1, sizeof(s_read_buf)) : 0;
        // macOS allows up to the largest feature report (63 bytes), whatever this one is declared as
        if (padded && len > 1 && s_read_len < sizeof(s_read_buf) - 1)
        {
            s_read_len++;
        }
        memcpy(s_read_buf, buf + 1, s_read_len);
        // the request may have been dropped by a disconnect while it was fetched
        if (s_read_state == ReadQueued && s_read_report == read_report)
        {
            s_read_state = ReadReady;
            if (att_server_response_ready(s_con_handle) != ERROR_CODE_SUCCESS)
            {
                s_read_state = ReadIdle;
            }
        }
    }
}

void bt_config_service_process(bool full_poll, bool send_events)
{
    if (!s_registered)
    {
        return;
    }
    bt_config_service_handle_requests();
    hid_config_bt_process(full_poll, send_events);
}

bool bt_config_connected()
{
    BtStackLock lock;
    return s_con_handle != HCI_CON_HANDLE_INVALID;
}

bool bt_config_can_send_event()
{
    BtStackLock lock;
    const EventTarget &target = s_event_targets[s_active_service];
    return target.value_handle && s_con_handle != HCI_CON_HANDLE_INVALID &&
           (target.notifications & GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION) &&
           att_server_can_send_packet_now(s_con_handle);
}

uint16_t bt_config_max_event_size()
{
    BtStackLock lock;
    if (s_con_handle == HCI_CON_HANDLE_INVALID)
    {
        return 0;
    }
    uint16_t mtu = att_server_get_mtu(s_con_handle);
    return mtu > 3 ? mtu - 3 : 0;
}

bool bt_config_send_event(const uint8_t *data, uint16_t len)
{
    BtStackLock lock;
    const EventTarget &target = s_event_targets[s_active_service];
    if (!target.value_handle || s_con_handle == HCI_CON_HANDLE_INVALID)
    {
        return false;
    }
    return att_server_notify(s_con_handle, target.value_handle, data, len) == ERROR_CODE_SUCCESS;
}
