#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vector>
#include <memory>
#include <unordered_map>
#include <algorithm>
#include "pico/stdlib.h"
#include "hardware/i2c.h"
#include "hardware/gpio.h"
#include "hardware/adc.h"
#include "hardware/pwm.h"
#include "pico/i2c_slave.h"
#include "pico_fota_bootloader/core.h"
#include "events.pb.h"
#include "device.pb.h"
#include "input.pb.h"
#include <pb_encode.h>
#include <pb_decode.h>
#include "secondary_pico.hpp"
#include "config/device_factory.hpp"
#include "config/input_factory.hpp"
#include "devices/base.hpp"
#include "input/input.hpp"
#include "profiles/profile.hpp"
#include "mappings/base_mapping.hpp"
#include "leds/led_mappings.hpp"
#include "usb/auth_broker.h"
#include "xgip_protocol.h"
#include "utils.h"
#include "protocols/toy_portal.hpp"
#include "tusb.h"
#include "devices/usb/host/host.hpp"

#define SECONDARY_PICO_BASE_ADDR 0x75

#define SLAVE_CMD_CONFIG              0x01
#define SLAVE_CMD_GET_EVENTS          0x02
#define SLAVE_CMD_GET_VERSION         0x03
#define SLAVE_CMD_AUTH_REQUEST        0x04
#define SLAVE_CMD_AUTH_RESULT         0x05
#define SLAVE_CMD_INITIALISE          0x0D
#define SLAVE_CMD_OTA_BEGIN           0x80
#define SLAVE_CMD_OTA_CHUNK           0x81
#define SLAVE_CMD_OTA_FINISH          0x82
// How many bytes the master reads for each GET_EVENTS, keep in sync with include/devices/secondary_pico.hpp
#define SECONDARY_PICO_EVENTS_SIZE    256
// GET_VERSION answers with the first 8 characters of the git hash, then the chip it runs on, keep in
// sync with include/devices/secondary_pico.hpp
#define SECONDARY_PICO_VERSION_HASH_SIZE 8
#define SECONDARY_PICO_VERSION_SIZE   (SECONDARY_PICO_VERSION_HASH_SIZE + 1)
#define SECONDARY_PICO_CHIP_RP2040    0x01
#define SECONDARY_PICO_CHIP_RP2350    0x02
#if PICO_RP2350
#define SECONDARY_PICO_OWN_CHIP SECONDARY_PICO_CHIP_RP2350
#else
#define SECONDARY_PICO_OWN_CHIP SECONDARY_PICO_CHIP_RP2040
#endif

// An auth request is [cmd, tag, mode, op, report id, len, data...] and its result
// [tag, state, len, data...], keep in sync with include/devices/secondary_pico.hpp
#define SECONDARY_PICO_AUTH_REQUEST_HEADER 6
#define SECONDARY_PICO_AUTH_RESULT_HEADER 3
#define SECONDARY_PICO_AUTH_IDLE 0
#define SECONDARY_PICO_AUTH_BUSY 1
#define SECONDARY_PICO_AUTH_OK 2
#define SECONDARY_PICO_AUTH_FAILED 3

// Xbox One auth messages are passed through whole, in pieces. To the secondary:
// [cmd, GIP header (4), total length (2), offset (2), data...]. From it, written [cmd, done id, offset (2)]
// and read [id, GIP header (4), total length (2), data...], id 0 when there's nothing, and done id the
// last one taken whole. Keep in sync with include/devices/secondary_pico.hpp
#define SLAVE_CMD_XB1_AUTH_TO 0x06
#define SLAVE_CMD_XB1_AUTH_FROM 0x07
#define SECONDARY_PICO_XB1_PIECE 240
#define SECONDARY_PICO_XB1_TO_HEADER 9
#define SECONDARY_PICO_XB1_FROM_HEADER 7
#define SECONDARY_PICO_XB1_MAX 1024

// The USB host interfaces on the secondary pico, so profiles here can be assigned to them. USB_LIST reads
// [count, entries...], each [dev addr, interface, subtype, flags, vid (2), pid (2), hardware id (8)].
// USB_SUBSCRIBE writes [cmd, first index, count, entries...], each [dev addr, interface, kind << 6 | output
// tag, output value (2)]: the output to read from that interface, as a button (kind 0), an axis (1) or an
// axis as a button (2). Each comes back as a button or axis event with id USB_ID_BASE + its index. A count of
// 0 from index 0 clears them. USB_OUTPUT writes [cmd, dev addr, interface, rumble left, right, player led].
// Keep in sync with include/devices/secondary_pico.hpp
#define SLAVE_CMD_USB_LIST 0x08
#define SLAVE_CMD_USB_SUBSCRIBE 0x09
#define SLAVE_CMD_USB_OUTPUT 0x0A
#define SLAVE_CMD_USB_POWER_OFF 0x0B
#define SECONDARY_PICO_USB_MAX 12
#define SECONDARY_PICO_USB_ENTRY 16
#define SECONDARY_PICO_USB_LIST_SIZE (1 + SECONDARY_PICO_USB_MAX * SECONDARY_PICO_USB_ENTRY)
#define SECONDARY_PICO_USB_SUBS_MAX 128
#define SECONDARY_PICO_USB_SUB_ENTRY 5
#define SECONDARY_PICO_USB_SUBS_PER_WRITE 48
#define SECONDARY_PICO_USB_ID_BASE 0x10000
#define SECONDARY_PICO_USB_NINTENDO_LAYOUT 0x01
#define SECONDARY_PICO_USB_MOTION 0x02
#define SECONDARY_PICO_USB_WHEEL 0x04
#define SECONDARY_PICO_USB_HARDWARE_ID 0x08
#define SECONDARY_PICO_USB_RUMBLE 0x10
#define SECONDARY_PICO_USB_PLAYER_LED 0x20

// LED_OUTPUT writes [cmd, count, entries...], each [pin, analog, level (2)]: every pin here that LED mappings
// on the master drive, as PWM (analog) or on / off (level non zero). Pins driven before that aren't listed
// are let go. Keep in sync with include/devices/secondary_pico.hpp
#define SLAVE_CMD_LED_OUTPUT 0x0C
#define SECONDARY_PICO_LED_MAX 48
#define SECONDARY_PICO_LED_ENTRY 4
#define SECONDARY_PICO_LED_MSG (2 + SECONDARY_PICO_LED_MAX * SECONDARY_PICO_LED_ENTRY)

// Toy portal messages (see protocols/toy_portal.hpp). PORTAL_TO writes [cmd, dev addr, interface, message], and
// PORTAL_FROM writes [cmd, done id] and reads [id, dev addr, interface, message], id 0 when there's nothing, and
// done id the last one taken. PORTAL_AUDIO is PORTAL_TO with
// the speaker's audio as G.721 instead of a message. Keep in sync with include/devices/secondary_pico.hpp
#define SLAVE_CMD_PORTAL_TO 0x0E
#define SLAVE_CMD_PORTAL_FROM 0x0F
#define SLAVE_CMD_PORTAL_AUDIO 0x10
#define SECONDARY_PICO_PORTAL_HEADER 3
#define SECONDARY_PICO_PORTAL_SIZE (SECONDARY_PICO_PORTAL_HEADER + SKYLANDERS_MESSAGE_SIZE)

#define EVENT_QUEUE_MAX 32
// Inputs configured on the secondary pico report with their index from here, keep in sync with
// include/devices/secondary_pico.hpp
#define SECONDARY_PICO_INPUT_ID_BASE  0x100

static uint8_t g_event_head = 0;
static uint8_t g_event_tail = 0;

static uint32_t g_ota_expected_size = 0;

static bool g_is_secondary_pico_mode = false;
static i2c_inst_t *g_slave_i2c = nullptr;
static uint g_slave_sda = 0;
static uint g_slave_scl = 0;
// Negative when there is no ID pin, so the address is always 0x75
static int g_slave_id_pin = -1;

static size_t g_rx_len = 0;
static size_t g_tx_len = 0;
static size_t g_tx_ptr = 0;
// The command a read is for. The master writes it and then reads with a repeated start, which the
// SDK reports as the end of the write (I2C_SLAVE_FINISH), so g_bufs->rx_buf is already cleared by the time
// the read request comes in
static uint8_t g_read_cmd = 0;
static bool g_reading = false;

static size_t g_pending_config_len = 0;
static volatile bool g_config_pending = false;

// The auth request the master sent, run from the main loop against whatever signs for its mode here
static volatile bool g_auth_pending = false;
static uint8_t g_auth_tag = 0;
static uint8_t g_auth_mode = 0;
static AuthRequest g_auth_request;
// What the master reads back: [tag, state, len, data...]. The state goes last once the rest is written
static uint8_t g_auth_result[SECONDARY_PICO_AUTH_RESULT_HEADER + AuthRequest::MAX_LEN];
static volatile uint8_t g_auth_state = SECONDARY_PICO_AUTH_IDLE;
// The modes last told to the master, all ones to tell it again, and the PS4 signer's ids sent with them
static uint32_t g_auth_modes_sent = 0xFFFFFFFF;
static uint32_t g_auth_ids_sent = 0;

// The Xbox One auth message coming in from the master, handed to the controller here from the main loop
struct Xb1Message
{
    uint8_t id;
    GipHeader_t header;
    uint16_t len;
    uint8_t data[SECONDARY_PICO_XB1_MAX];
};
static volatile bool g_xb1_in_pending = false;
// What the controller answered, until the master takes each whole. Filled from the main loop, emptied
// from the I2C interrupt
static volatile uint8_t g_xb1_out_head = 0;
static volatile uint8_t g_xb1_out_tail = 0;
static uint8_t g_xb1_next_id = 0;
static uint16_t g_xb1_read_off = 0;

// The USB host interfaces here, for the master to assign profiles to. Built from the main loop into the
// buffer the I2C interrupt isn't reading from
static volatile uint8_t g_usb_list_cur = 0;
static uint32_t g_usb_list_built = 0;
// Toy portal messages: from the master, filled from the I2C interrupt and emptied from the main loop, and for it,
// the other way around. Each is laid out as it's sent, with the audio and messages coming in kept in order
#define SECONDARY_PICO_PORTAL_QUEUE 8
static volatile uint8_t g_portal_in_head = 0;
static volatile uint8_t g_portal_in_tail = 0;
static volatile uint8_t g_portal_out_head = 0;
static volatile uint8_t g_portal_out_tail = 0;
static uint8_t g_portal_next_id = 0;
// What the master reads from them. Written from the I2C interrupt, read from the main loop
struct UsbSubscription
{
    uint8_t dev_addr;
    uint8_t interface;
    uint8_t kind_tag;
    uint16_t value;
    // Not sent since the master asked for it
    volatile bool fresh;
    uint16_t last;
};
static volatile uint8_t g_usb_sub_count = 0;
// What only secondary mode uses, 10KB of it, so it's allocated by secondary_pico_slave_init (before the I2C
// handler that fills it is installed) rather than costing every board. Secondary mode lasts until a reboot,
// so it's never freed
struct SecondaryBuffers
{
    // First, as the I2C handler uses them most and Thumb loads only reach small offsets
    uint8_t rx_buf[512];
    uint8_t tx_buf[512];
    proto_Event event_queue[EVENT_QUEUE_MAX];
    uint8_t ota_buffer[256];
    uint8_t pending_config_buf[512];
    Xb1Message xb1_in;
    // What the controller answered, until the master takes each whole. Filled from the main loop, emptied
    // from the I2C interrupt
    Xb1Message xb1_out[2];
    // Built from the main loop into the one the I2C interrupt isn't reading from
    uint8_t usb_list[2][SECONDARY_PICO_USB_LIST_SIZE];
    // Written from the I2C interrupt, read from the main loop
    UsbSubscription usb_subs[SECONDARY_PICO_USB_SUBS_MAX];
    XGIPProtocol xb1_packet;
    // The master's latest LED_OUTPUT, written from the I2C interrupt and applied from the main loop
    uint8_t led_msg[SECONDARY_PICO_LED_MSG];
    // How each pin is driven as an LED: 0 not, 1 on / off, 2 PWM
    uint8_t led_mode[NUM_BANK0_GPIOS];
    uint8_t portal_in[SECONDARY_PICO_PORTAL_QUEUE][SECONDARY_PICO_PORTAL_SIZE];
    uint8_t portal_out[SECONDARY_PICO_PORTAL_QUEUE][SECONDARY_PICO_PORTAL_SIZE];
};
static SecondaryBuffers *g_bufs = nullptr;
static uint32_t g_usb_subs_polled = 0;
// Rumble and player LEDs from the master, applied from the main loop
struct UsbOutput
{
    uint8_t dev_addr;
    uint8_t interface;
    uint8_t left;
    uint8_t right;
    uint8_t player;
    bool used;
    volatile bool dirty;
};
static UsbOutput g_usb_outputs[4];
// Interfaces the master asked to turn off, dev addr << 8 | interface, turned off from the main loop
static volatile uint16_t g_usb_power_off[4];
static volatile uint8_t g_usb_power_off_count = 0;
static volatile uint8_t g_led_msg_len = 0;

static std::vector<std::shared_ptr<Device>> g_secondary_sub_devices;
// Each sub-device's encoded proto_Device, so one a new config leaves as it was is kept rather than built again
static std::vector<std::vector<uint8_t>> g_secondary_sub_device_configs;
// The previous config's sub-devices, while a new one is decoded
static std::vector<std::shared_ptr<Device>> g_previous_sub_devices;
static std::vector<std::vector<uint8_t>> g_previous_sub_device_configs;
// Holds the sub-devices by their ids, so inputs on them are built against them like on the master
static std::shared_ptr<Profile> g_secondary_profile;
static std::vector<std::unique_ptr<Input>> g_secondary_inputs;
static std::unordered_map<uint32_t, bool> g_last_input_buttons;
static std::unordered_map<uint32_t, uint16_t> g_last_input_axes;

bool is_secondary_pico_mode()
{
    return g_is_secondary_pico_mode;
}

i2c_inst_t* get_secondary_pico_slave_i2c()
{
    return g_slave_i2c;
}

uint get_secondary_pico_slave_sda()
{
    return g_slave_sda;
}

uint get_secondary_pico_slave_scl()
{
    return g_slave_scl;
}

int get_secondary_pico_slave_id_pin()
{
    return g_slave_id_pin;
}

bool secondary_pico_enqueue_event(const proto_Event *event)
{
    uint8_t next_head = (g_event_head + 1) % EVENT_QUEUE_MAX;
    if (next_head == g_event_tail)
        return false; // Queue full
    g_bufs->event_queue[g_event_head] = *event;
    g_event_head = next_head;
    return true;
}

size_t secondary_pico_handle_get_events(uint8_t *tx_buf, size_t max_len)
{
    // Anything past what the master reads would be lost
    if (max_len > SECONDARY_PICO_EVENTS_SIZE)
        max_len = SECONDARY_PICO_EVENTS_SIZE;
    pb_ostream_t stream = pb_ostream_from_buffer(tx_buf, max_len);
    while (g_event_head != g_event_tail)
    {
        // Only take an event off the queue once it's known to fit, the rest go in the next read
        const proto_Event *event = &g_bufs->event_queue[g_event_tail];
        size_t size = 0;
        if (!pb_get_encoded_size(&size, proto_Event_fields, event))
            break;
        pb_ostream_t sizing = PB_OSTREAM_SIZING;
        pb_encode_varint(&sizing, size);
        if (stream.bytes_written + sizing.bytes_written + size > max_len)
            break;
        if (!pb_encode_delimited(&stream, proto_Event_fields, event))
            break;
        g_event_tail = (g_event_tail + 1) % EVENT_QUEUE_MAX;
    }
    return stream.bytes_written;
}

void secondary_pico_handle_ota_command(const uint8_t *rx_buf, size_t rx_len)
{
    if (rx_len < 1) return;
    uint8_t cmd = rx_buf[0];

    if (cmd == SLAVE_CMD_OTA_BEGIN && rx_len >= 5)
    {
        memcpy(&g_ota_expected_size, &rx_buf[1], 4);
        pfb_initialize_download_slot();
    }
    else if (cmd == SLAVE_CMD_OTA_CHUNK && rx_len >= 5)
    {
        uint32_t offset = 0;
        memcpy(&offset, &rx_buf[1], 4);
        size_t chunk_len = rx_len - 5;
        if (chunk_len <= sizeof(g_bufs->ota_buffer))
        {
            memcpy(g_bufs->ota_buffer, &rx_buf[5], chunk_len);
            pfb_write_to_flash_aligned_256_bytes(g_bufs->ota_buffer, offset, chunk_len);
        }
    }
    else if (cmd == SLAVE_CMD_OTA_FINISH && rx_len >= 5)
    {
        uint32_t total_size = 0;
        memcpy(&total_size, &rx_buf[1], 4);
        if (pfb_firmware_sha256_check(total_size) == 0)
        {
            pfb_mark_download_slot_as_valid();
            pfb_perform_update();
        }
        else
        {
            printf("2nd pico: fw verify fail\r\n");
        }
    }
}

// The config streams are read from a buffer, so the device's encoded bytes are what's left of its substream
static std::vector<uint8_t> sub_device_config(const pb_istream_t *stream)
{
    const uint8_t *start = static_cast<const uint8_t *>(stream->state);
    return std::vector<uint8_t>(start, start + stream->bytes_left);
}

// First pass: only notes each device's config
static bool collect_sub_device_callback(pb_istream_t *stream, const pb_field_t *field, void **arg)
{
    static_cast<std::vector<std::vector<uint8_t>> *>(*arg)->push_back(sub_device_config(stream));
    return pb_read(stream, nullptr, stream->bytes_left);
}

static bool decode_sub_device_callback(pb_istream_t *stream, const pb_field_t *field, void **arg)
{
    std::vector<uint8_t> config = sub_device_config(stream);
    proto_Device dev = proto_Device_init_zero;
    if (!pb_decode(stream, proto_Device_fields, &dev))
    {
        return false;
    }
    // Its id from the master's config, which the inputs on it refer to it by
    uint16_t dev_id = static_cast<uint16_t>(dev.deviceid);
    std::shared_ptr<Device> sub_dev;
    for (size_t i = 0; i < g_previous_sub_devices.size(); i++)
    {
        // Unchanged, so kept as it is: a USB host restarting would disconnect everything plugged into it
        if (g_previous_sub_devices[i] && g_previous_sub_device_configs[i] == config)
        {
            sub_dev = std::move(g_previous_sub_devices[i]);
            break;
        }
    }
    if (!sub_dev)
    {
        sub_dev = DeviceFactory::create_device(dev, dev_id, nullptr);
        if (sub_dev)
        {
            sub_dev->begin();
        }
    }
    if (sub_dev)
    {
        g_secondary_sub_devices.push_back(sub_dev);
        g_secondary_sub_device_configs.push_back(std::move(config));
        g_secondary_profile->devices.emplace(dev_id, sub_dev);
    }
    return true;
}

static bool decode_sub_input_callback(pb_istream_t *stream, const pb_field_t *field, void **arg)
{
    proto_Input in = proto_Input_init_zero;
    if (!pb_decode(stream, proto_Input_fields, &in))
    {
        return false;
    }
    // The master knows inputs by their index, so one that can't be used still takes its slot
    if (in.which_input == proto_Input_gpio_tag && in.input.gpio.pin >= 0 &&
        ((uint)in.input.gpio.pin == g_slave_sda || (uint)in.input.gpio.pin == g_slave_scl || in.input.gpio.pin == g_slave_id_pin))
    {
        // setting it up would take the pin away from the link to the master
        g_secondary_inputs.push_back(nullptr);
        return true;
    }
    g_secondary_inputs.push_back(InputFactory::create_input(in, g_secondary_profile));
    return true;
}

static void secondary_pico_handle_config_command(const uint8_t *rx_buf, size_t rx_len)
{
    // Which devices the new config still has as they are. Anything else is ended before the new ones begin,
    // as they may want the same pins or PIO
    std::vector<std::vector<uint8_t>> configs;
    if (rx_len > 1)
    {
        proto_PeripheralDevice scan = proto_PeripheralDevice_init_zero;
        scan.devices.funcs.decode = &collect_sub_device_callback;
        scan.devices.arg = &configs;
        pb_istream_t stream = pb_istream_from_buffer(rx_buf + 1, rx_len - 1);
        pb_decode_delimited(&stream, proto_PeripheralDevice_fields, &scan);
    }
    // inputs first, they hold on to the devices
    g_secondary_inputs.clear();
    g_previous_sub_devices = std::move(g_secondary_sub_devices);
    g_previous_sub_device_configs = std::move(g_secondary_sub_device_configs);
    g_secondary_sub_devices.clear();
    g_secondary_sub_device_configs.clear();
    for (size_t i = 0; i < g_previous_sub_devices.size(); i++)
    {
        auto it = std::find(configs.begin(), configs.end(), g_previous_sub_device_configs[i]);
        if (it != configs.end())
        {
            // Each new device only keeps one old one
            configs.erase(it);
            continue;
        }
        if (g_previous_sub_devices[i])
        {
            g_previous_sub_devices[i]->end(true);
        }
        g_previous_sub_devices[i].reset();
    }
    g_secondary_profile = std::make_shared<Profile>();
    g_last_input_buttons.clear();
    g_last_input_axes.clear();

    if (rx_len > 1)
    {
        proto_PeripheralDevice peripheral_config = proto_PeripheralDevice_init_zero;
        peripheral_config.devices.funcs.decode = &decode_sub_device_callback;
        peripheral_config.inputs.funcs.decode = &decode_sub_input_callback;

        pb_istream_t stream = pb_istream_from_buffer(rx_buf + 1, rx_len - 1);
        pb_decode_delimited(&stream, proto_PeripheralDevice_fields, &peripheral_config);
    }
    // Only left if the decode stopped short of the device that was going to keep it
    for (auto &dev : g_previous_sub_devices)
    {
        if (dev)
        {
            dev->end(true);
        }
    }
    g_previous_sub_devices.clear();
    g_previous_sub_device_configs.clear();
}

static inline void __not_in_flash_func(secondary_slave_receive)(i2c_inst_t *i2c)
{
    uint8_t const byte = i2c_read_byte_raw(i2c);
    if (g_rx_len < sizeof(g_bufs->rx_buf))
    {
        g_bufs->rx_buf[g_rx_len++] = byte;
    }
}

// [cmd, done id, offset (2)]: drops what the master took whole, and says where the next read starts
static void secondary_pico_xb1_read_request(const uint8_t *buf, size_t len)
{
    if (len < 4)
        return;
    uint8_t const tail = g_xb1_out_tail;
    if (tail != g_xb1_out_head && buf[1] == g_bufs->xb1_out[tail].id)
    {
        g_xb1_out_tail = tail ^ 1;
    }
    memcpy(&g_xb1_read_off, buf + 2, 2);
}

static void secondary_pico_xb1_piece(const uint8_t *buf, size_t len)
{
    if (len < SECONDARY_PICO_XB1_TO_HEADER || g_xb1_in_pending)
        return;
    uint16_t total, off;
    memcpy(&total, buf + 5, 2);
    memcpy(&off, buf + 7, 2);
    size_t const piece = len - SECONDARY_PICO_XB1_TO_HEADER;
    // Each message starts again from offset 0, and anything out of order waits for that
    if (off == 0)
    {
        memcpy(&g_bufs->xb1_in.header, buf + 1, sizeof(GipHeader_t));
        g_bufs->xb1_in.len = 0;
    }
    if (off != g_bufs->xb1_in.len || total > SECONDARY_PICO_XB1_MAX || off + piece > total)
        return;
    memcpy(g_bufs->xb1_in.data + off, buf + SECONDARY_PICO_XB1_TO_HEADER, piece);
    g_bufs->xb1_in.len = off + piece;
    if (g_bufs->xb1_in.len == total)
    {
        g_xb1_in_pending = true;
    }
}

// [cmd, done id]: drops what the master took
static void secondary_pico_portal_read_request(const uint8_t *buf, size_t len)
{
    uint8_t const tail = g_portal_out_tail;
    if (len >= 2 && tail != g_portal_out_head && buf[1] == g_bufs->portal_out[tail][0])
    {
        g_portal_out_tail = (tail + 1) % SECONDARY_PICO_PORTAL_QUEUE;
    }
}

static void secondary_pico_portal_message(const uint8_t *buf, size_t len)
{
    uint8_t const head = g_portal_in_head;
    uint8_t const next = (head + 1) % SECONDARY_PICO_PORTAL_QUEUE;
    if (len != SECONDARY_PICO_PORTAL_SIZE || next == g_portal_in_tail)
        return;
    memcpy(g_bufs->portal_in[head], buf, SECONDARY_PICO_PORTAL_SIZE);
    __dmb();
    g_portal_in_head = next;
}

static void secondary_pico_usb_subscribe(const uint8_t *buf, size_t len)
{
    if (len < 3)
        return;
    uint8_t const first = buf[1];
    uint8_t const count = buf[2];
    if (!count)
    {
        if (!first)
            g_usb_sub_count = 0;
        return;
    }
    if (len < 3 + (size_t)count * SECONDARY_PICO_USB_SUB_ENTRY || first + count > SECONDARY_PICO_USB_SUBS_MAX ||
        first > g_usb_sub_count)
        return;
    const uint8_t *entry = buf + 3;
    for (uint8_t i = first; i < first + count; i++, entry += SECONDARY_PICO_USB_SUB_ENTRY)
    {
        UsbSubscription &sub = g_bufs->usb_subs[i];
        sub.dev_addr = entry[0];
        sub.interface = entry[1];
        sub.kind_tag = entry[2];
        memcpy(&sub.value, entry + 3, 2);
        sub.fresh = true;
    }
    __dmb();
    if (first + count > g_usb_sub_count)
        g_usb_sub_count = first + count;
}

static void secondary_pico_usb_output(const uint8_t *buf, size_t len)
{
    if (len < 6)
        return;
    // Its own slot if it has one, otherwise one no one has
    UsbOutput *slot = nullptr;
    for (auto &out : g_usb_outputs)
    {
        if (out.used && out.dev_addr == buf[1] && out.interface == buf[2])
        {
            slot = &out;
            break;
        }
        if (!out.used && !slot)
            slot = &out;
    }
    if (!slot)
        return;
    slot->used = true;
    slot->dev_addr = buf[1];
    slot->interface = buf[2];
    slot->left = buf[3];
    slot->right = buf[4];
    slot->player = buf[5];
    slot->dirty = true;
}

static void secondary_pico_usb_power_off(const uint8_t *buf, size_t len)
{
    if (len < 3 || g_usb_power_off_count >= std::size(g_usb_power_off))
        return;
    g_usb_power_off[g_usb_power_off_count] = static_cast<uint16_t>(buf[1] << 8 | buf[2]);
    __dmb();
    g_usb_power_off_count = g_usb_power_off_count + 1;
}

static void secondary_pico_led_output(const uint8_t *buf, size_t len)
{
    if (len < 2 || len > SECONDARY_PICO_LED_MSG || len < 2 + (size_t)buf[1] * SECONDARY_PICO_LED_ENTRY)
        return;
    memcpy(g_bufs->led_msg, buf, len);
    g_led_msg_len = len;
}

// Drives the pins the master's LEDs are on, and lets go of ones it no longer uses
static void secondary_pico_led_task()
{
    uint8_t msg[SECONDARY_PICO_LED_MSG];
    uint32_t const saved = save_and_disable_interrupts();
    size_t const len = g_led_msg_len;
    memcpy(msg, g_bufs->led_msg, len);
    g_led_msg_len = 0;
    restore_interrupts(saved);
    if (!len)
        return;
    uint8_t mode[NUM_BANK0_GPIOS] = {};
    uint16_t level[NUM_BANK0_GPIOS];
    for (uint8_t i = 0; i < msg[1]; i++)
    {
        const uint8_t *entry = msg + 2 + i * SECONDARY_PICO_LED_ENTRY;
        uint8_t const pin = entry[0];
        // The link to the master keeps its pins
        if (pin >= NUM_BANK0_GPIOS || pin == g_slave_sda || pin == g_slave_scl || pin == g_slave_id_pin)
            continue;
        mode[pin] = entry[1] ? 2 : 1;
        memcpy(&level[pin], entry + 2, 2);
    }
    uint8_t *current = g_bufs->led_mode;
    for (uint pin = 0; pin < NUM_BANK0_GPIOS; pin++)
    {
        if (mode[pin] != current[pin])
        {
            // Only if it's still an LED, an input in a new config may have it now
            auto const func = gpio_get_function(pin);
            if ((current[pin] == 2 && func == GPIO_FUNC_PWM) ||
                (current[pin] == 1 && func == GPIO_FUNC_SIO && gpio_is_dir_out(pin)))
                gpio_deinit(pin);
            current[pin] = mode[pin];
            if (mode[pin] == 2)
            {
                gpio_set_function(pin, GPIO_FUNC_PWM);
                pwm_set_enabled(pwm_gpio_to_slice_num(pin), true);
            }
            else if (mode[pin] == 1)
            {
                gpio_init(pin);
                gpio_set_dir(pin, true);
            }
        }
        if (mode[pin] == 2)
            pwm_set_gpio_level(pin, level[pin]);
        else if (mode[pin] == 1)
            gpio_put(pin, level[pin] != 0);
    }
}

static void i2c_slave_handler(i2c_inst_t *i2c, i2c_slave_event_t event)
{
    SecondaryBuffers &bufs = *g_bufs;
    switch (event)
    {
    case I2C_SLAVE_RECEIVE:
        // FINISH may have taken this byte already (see there)
        if (i2c_get_read_available(i2c))
        {
            secondary_slave_receive(i2c);
        }
        break;

    case I2C_SLAVE_REQUEST:
        if (!g_reading)
        {
            g_reading = true;
            // in case the write and the read did come in as one transfer
            uint8_t cmd = g_rx_len > 0 ? bufs.rx_buf[0] : g_read_cmd;
            g_tx_len = 0;
            if (cmd == SLAVE_CMD_GET_EVENTS)
            {
                g_tx_len = secondary_pico_handle_get_events(bufs.tx_buf, sizeof(bufs.tx_buf));
            }
            else if (cmd == SLAVE_CMD_AUTH_RESULT)
            {
                uint8_t const state = g_auth_state;
                __dmb();
                g_tx_len = SECONDARY_PICO_AUTH_RESULT_HEADER;
                if (state == SECONDARY_PICO_AUTH_OK)
                {
                    g_tx_len += g_auth_result[2];
                }
                memcpy(bufs.tx_buf, g_auth_result, g_tx_len);
                bufs.tx_buf[1] = state;
            }
            else if (cmd == SLAVE_CMD_XB1_AUTH_FROM)
            {
                if (g_rx_len > 0)
                {
                    secondary_pico_xb1_read_request(bufs.rx_buf, g_rx_len);
                }
                bufs.tx_buf[0] = 0;
                g_tx_len = 1;
                uint8_t const tail = g_xb1_out_tail;
                if (tail != g_xb1_out_head)
                {
                    Xb1Message const &msg = bufs.xb1_out[tail];
                    uint16_t piece = 0;
                    if (g_xb1_read_off < msg.len)
                    {
                        piece = msg.len - g_xb1_read_off;
                        if (piece > SECONDARY_PICO_XB1_PIECE)
                            piece = SECONDARY_PICO_XB1_PIECE;
                    }
                    bufs.tx_buf[0] = msg.id;
                    memcpy(bufs.tx_buf + 1, &msg.header, sizeof(GipHeader_t));
                    memcpy(bufs.tx_buf + 5, &msg.len, 2);
                    memcpy(bufs.tx_buf + SECONDARY_PICO_XB1_FROM_HEADER, msg.data + g_xb1_read_off, piece);
                    g_tx_len = SECONDARY_PICO_XB1_FROM_HEADER + piece;
                }
            }
            else if (cmd == SLAVE_CMD_PORTAL_FROM)
            {
                if (g_rx_len > 0)
                {
                    secondary_pico_portal_read_request(bufs.rx_buf, g_rx_len);
                }
                bufs.tx_buf[0] = 0;
                g_tx_len = 1;
                uint8_t const tail = g_portal_out_tail;
                if (tail != g_portal_out_head)
                {
                    memcpy(bufs.tx_buf, bufs.portal_out[tail], SECONDARY_PICO_PORTAL_SIZE);
                    g_tx_len = SECONDARY_PICO_PORTAL_SIZE;
                }
            }
            else if (cmd == SLAVE_CMD_USB_LIST)
            {
                memcpy(bufs.tx_buf, bufs.usb_list[g_usb_list_cur], SECONDARY_PICO_USB_LIST_SIZE);
                g_tx_len = SECONDARY_PICO_USB_LIST_SIZE;
            }
            else if (cmd == SLAVE_CMD_GET_VERSION)
            {
                // The master only sends this firmware on to a secondary with the same chip
                static const char version_hash[] = GIT_HASH;
                size_t len = strlen(version_hash);
                if (len > SECONDARY_PICO_VERSION_HASH_SIZE) len = SECONDARY_PICO_VERSION_HASH_SIZE;
                memset(bufs.tx_buf, 0, SECONDARY_PICO_VERSION_HASH_SIZE);
                memcpy(bufs.tx_buf, version_hash, len);
                bufs.tx_buf[SECONDARY_PICO_VERSION_HASH_SIZE] = SECONDARY_PICO_OWN_CHIP;
                g_tx_len = SECONDARY_PICO_VERSION_SIZE;
            }
            g_tx_ptr = 0;
        }
        if (g_tx_ptr < g_tx_len)
        {
            i2c_write_byte_raw(i2c, bufs.tx_buf[g_tx_ptr++]);
        }
        else
        {
            i2c_write_byte_raw(i2c, 0);
        }
        break;

    case I2C_SLAVE_FINISH:
        // The SDK reports the stop before the bytes still in the FIFO, which happens when this
        // interrupt runs late (behind PIO-USB's SOF, say), so take them now or the write comes up short
        // and they start the next one
        while (i2c_get_read_available(i2c))
        {
            secondary_slave_receive(i2c);
        }
        if (g_reading)
        {
            // a read only answers the command written just before it
            g_read_cmd = 0;
        }
        else if (g_rx_len > 0)
        {
            g_read_cmd = bufs.rx_buf[0];
        }
        g_reading = false;
        if (g_rx_len > 0)
        {
            if (bufs.rx_buf[0] & 0x80)
            {
                secondary_pico_handle_ota_command(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_AUTH_REQUEST && g_rx_len >= SECONDARY_PICO_AUTH_REQUEST_HEADER &&
                     !g_auth_pending)
            {
                uint8_t const len = bufs.rx_buf[5];
                if (len <= AuthRequest::MAX_LEN && g_rx_len >= SECONDARY_PICO_AUTH_REQUEST_HEADER + (size_t)(bufs.rx_buf[3] ? len : 0))
                {
                    g_auth_tag = bufs.rx_buf[1];
                    g_auth_mode = bufs.rx_buf[2];
                    g_auth_request = AuthRequest();
                    g_auth_request.op = bufs.rx_buf[3] ? AuthRequest::Op::Set : AuthRequest::Op::Get;
                    g_auth_request.report_id = bufs.rx_buf[4];
                    g_auth_request.len = len;
                    if (bufs.rx_buf[3])
                    {
                        memcpy(g_auth_request.data, bufs.rx_buf + SECONDARY_PICO_AUTH_REQUEST_HEADER, len);
                    }
                    g_auth_result[0] = g_auth_tag;
                    g_auth_state = SECONDARY_PICO_AUTH_BUSY;
                    g_auth_pending = true;
                }
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_USB_SUBSCRIBE)
            {
                secondary_pico_usb_subscribe(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_USB_OUTPUT)
            {
                secondary_pico_usb_output(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_USB_POWER_OFF)
            {
                secondary_pico_usb_power_off(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_LED_OUTPUT)
            {
                secondary_pico_led_output(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_XB1_AUTH_TO)
            {
                secondary_pico_xb1_piece(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_XB1_AUTH_FROM)
            {
                secondary_pico_xb1_read_request(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_PORTAL_TO || bufs.rx_buf[0] == SLAVE_CMD_PORTAL_AUDIO)
            {
                secondary_pico_portal_message(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_PORTAL_FROM)
            {
                secondary_pico_portal_read_request(bufs.rx_buf, g_rx_len);
            }
            else if (bufs.rx_buf[0] == SLAVE_CMD_CONFIG)
            {
                if (g_rx_len <= sizeof(bufs.pending_config_buf))
                {
                    memcpy(bufs.pending_config_buf, bufs.rx_buf, g_rx_len);
                    g_pending_config_len = g_rx_len;
                    g_config_pending = true;
                }
            }
        }
        g_rx_len = 0;
        g_tx_len = 0;
        g_tx_ptr = 0;
        break;
    }
}

void secondary_pico_slave_init(i2c_inst_t *i2c_block, uint sda_pin, uint scl_pin, int id_gpio)
{
    if (!g_bufs)
    {
        g_bufs = new SecondaryBuffers();
    }
    g_slave_i2c = i2c_block;
    g_slave_sda = sda_pin;
    g_slave_scl = scl_pin;
    g_slave_id_pin = id_gpio;

    // No ID pin reads as one left unconnected
    bool id_bit = true;
    if (id_gpio >= 0)
    {
        gpio_init(id_gpio);
        gpio_set_dir(id_gpio, false);
        gpio_set_pulls(id_gpio, true, false); // Pull-up

        sleep_ms(2);
        id_bit = gpio_get(id_gpio);
    }
    uint8_t slave_addr = SECONDARY_PICO_BASE_ADDR + (id_bit ? 0 : 1);

    gpio_set_function(sda_pin, GPIO_FUNC_I2C);
    gpio_set_function(scl_pin, GPIO_FUNC_I2C);
    gpio_pull_up(sda_pin);
    gpio_pull_up(scl_pin);

    i2c_init(i2c_block, 400000);
    i2c_slave_init(i2c_block, slave_addr, i2c_slave_handler);
    // Holds the bus rather than dropping bytes when the FIFO fills while interrupts are off (writing
    // flash for an OTA, say), so the master's transfer stretches instead of coming up short
    i2c_hw_t *hw = i2c_get_hw(i2c_block);
    hw->enable = 0;
    hw_set_bits(&hw->con, I2C_IC_CON_RX_FIFO_FULL_HLD_CTRL_BITS);
    hw->enable = 1;
    g_is_secondary_pico_mode = true;
}

// Runs the master's auth request, here and now: the master waits on it while its console waits on it
static void secondary_pico_run_auth()
{
    std::shared_ptr<AuthSource> source;
    if (g_auth_mode == ModePs4)
    {
        source = auth_broker.ps4_auth.source();
    }
    bool ok = false;
    if (source)
    {
        auto request = std::make_shared<AuthRequest>(g_auth_request);
        source->submit(request);
        // A local source runs it straight away, this only waits out one that doesn't
        uint32_t const start = millis();
        while (!request->finished() && millis() - start < 1000)
        {
            source->task();
        }
        ok = request->state == AuthRequest::State::Done;
        if (ok)
        {
            uint8_t const len = request->op == AuthRequest::Op::Get ? request->len : 0;
            g_auth_result[2] = len;
            memcpy(g_auth_result + SECONDARY_PICO_AUTH_RESULT_HEADER, request->data, len);
        }
    }
    __dmb();
    g_auth_state = ok ? SECONDARY_PICO_AUTH_OK : SECONDARY_PICO_AUTH_FAILED;
    g_auth_pending = false;
}

// The controller's answer to the console, kept until the master reads it (or dropped if it's behind)
static void secondary_pico_xb1_response(XGIPProtocol *packet)
{
    uint8_t const head = g_xb1_out_head;
    if ((head ^ 1) == g_xb1_out_tail)
        return;
    Xb1Message &msg = g_bufs->xb1_out[head];
    if (++g_xb1_next_id == 0)
        g_xb1_next_id = 1;
    msg.id = g_xb1_next_id;
    msg.header = packet->getHeader();
    msg.len = packet->getDataLength() > SECONDARY_PICO_XB1_MAX ? SECONDARY_PICO_XB1_MAX : packet->getDataLength();
    memcpy(msg.data, packet->getData(), msg.len);
    __dmb();
    g_xb1_out_head = head ^ 1;
}

// Hands the console's message to the Xbox One controller here
static void secondary_pico_run_xb1_auth()
{
    XGIPProtocol &packet = g_bufs->xb1_packet;
    // Only from now on, so a controller here is still authenticated on its own until a console asks
    if (!auth_broker.has_response_handler(ModeXboxOne))
    {
        auth_broker.register_response_handler(ModeXboxOne, secondary_pico_xb1_response);
    }
    packet.reset();
    packet.setHeader(g_bufs->xb1_in.header);
    packet.setData(g_bufs->xb1_in.data, g_bufs->xb1_in.len);
    // The console's auth-complete (01 00), as the master sees it. Without it this broker never counts
    // the console as authenticated, so a controller plugged in here afterwards is never told auth is
    // complete and sends nothing but guide. Any other message means the console is authenticating again
    bool const done = g_bufs->xb1_in.len == 2 && g_bufs->xb1_in.data[0] == 0x01 && g_bufs->xb1_in.data[1] == 0x00;
    auth_broker.set_auth_completed(ModeXboxOne, done);
    __dmb();
    g_xb1_in_pending = false;
    auth_broker.forward_auth(ModeXboxOne, &packet);
}

static UsbHostInterface *secondary_pico_usb_find(uint8_t dev_addr, uint8_t interface)
{
    for (const auto &device : usb_host_assignable_interfaces())
    {
        if (device->dev_addr() == dev_addr && device->interface() == interface)
            return device.get();
    }
    return nullptr;
}

// Passes messages between the master and the toy portals here
static void secondary_pico_portal_task()
{
    while (g_portal_in_tail != g_portal_in_head)
    {
        __dmb();
        uint8_t const tail = g_portal_in_tail;
        const uint8_t *entry = g_bufs->portal_in[tail];
        UsbHostInterface *device = secondary_pico_usb_find(entry[1], entry[2]);
        const uint8_t *data = entry + SECONDARY_PICO_PORTAL_HEADER;
        auto *portal = device ? device->toy_portal() : nullptr;
        if (portal && entry[0] == SLAVE_CMD_PORTAL_AUDIO)
        {
            portal->audio.push(PortalAudio::Format::G721, data, SKYLANDERS_MESSAGE_SIZE);
        }
        else if (portal)
        {
            portal->send(skylanders_message(data, SKYLANDERS_MESSAGE_SIZE));
        }
        __dmb();
        g_portal_in_tail = (tail + 1) % SECONDARY_PICO_PORTAL_QUEUE;
    }
    for (const auto &device : usb_host_assignable_interfaces())
    {
        auto *portal = device->toy_portal();
        while (portal && portal->from_portal.front())
        {
            uint8_t const head = g_portal_out_head;
            uint8_t const next = (head + 1) % SECONDARY_PICO_PORTAL_QUEUE;
            // Full, so they wait in the portal's own queue, which drops the oldest
            if (next == g_portal_out_tail)
                return;
            if (++g_portal_next_id == 0)
                g_portal_next_id = 1;
            uint8_t *entry = g_bufs->portal_out[head];
            entry[0] = g_portal_next_id;
            entry[1] = device->dev_addr();
            entry[2] = device->interface();
            memcpy(entry + SECONDARY_PICO_PORTAL_HEADER, portal->from_portal.front()->data, SKYLANDERS_MESSAGE_SIZE);
            portal->from_portal.pop();
            __dmb();
            g_portal_out_head = next;
        }
    }
}

// Keeps the list of USB host interfaces up to date, reads what the master asked for from them and passes its
// rumble and LEDs on
static void secondary_pico_usb_task()
{
    uint32_t const now = millis();
    if (now - g_usb_list_built >= 20)
    {
        g_usb_list_built = now;
        uint8_t *list = g_bufs->usb_list[g_usb_list_cur ^ 1];
        uint8_t count = 0;
        for (const auto &device : usb_host_assignable_interfaces())
        {
            if (count == SECONDARY_PICO_USB_MAX || device->is_bluetooth_adapter())
                continue;
            uint8_t *entry = list + 1 + count++ * SECONDARY_PICO_USB_ENTRY;
            auto const hardware_id = device->hardware_id();
            uint64_t const id = hardware_id.value_or(0);
            uint16_t const vid = device->vid();
            uint16_t const pid = device->pid();
            entry[0] = device->dev_addr();
            entry[1] = device->interface();
            entry[2] = device->subtype();
            entry[3] = (device->nintendo_face_layout() ? SECONDARY_PICO_USB_NINTENDO_LAYOUT : 0) |
                       (device->has_motion() ? SECONDARY_PICO_USB_MOTION : 0) |
                       (device->decodes_wheel() ? SECONDARY_PICO_USB_WHEEL : 0) |
                       (hardware_id ? SECONDARY_PICO_USB_HARDWARE_ID : 0) |
                       (device->has_rumble() ? SECONDARY_PICO_USB_RUMBLE : 0) |
                       (device->has_player_led() ? SECONDARY_PICO_USB_PLAYER_LED : 0);
            memcpy(entry + 4, &vid, 2);
            memcpy(entry + 6, &pid, 2);
            memcpy(entry + 8, &id, 8);
        }
        list[0] = count;
        __dmb();
        g_usb_list_cur ^= 1;
    }

    for (auto &out : g_usb_outputs)
    {
        if (!out.dirty)
            continue;
        out.dirty = false;
        if (UsbHostInterface *device = secondary_pico_usb_find(out.dev_addr, out.interface))
        {
            device->set_rumble(out.left, out.right);
            device->set_player_led(out.player);
        }
    }

    if (uint8_t const count = g_usb_power_off_count)
    {
        __dmb();
        for (uint8_t i = 0; i < count; i++)
        {
            UsbHostInterface *device = secondary_pico_usb_find(g_usb_power_off[i] >> 8, g_usb_power_off[i] & 0xFF);
            if (device && device->can_power_off())
                device->power_off();
        }
        // Taken whole with interrupts off, so one arriving meanwhile isn't lost
        uint32_t const saved = save_and_disable_interrupts();
        uint8_t const left = g_usb_power_off_count - count;
        for (uint8_t i = 0; i < left; i++)
            g_usb_power_off[i] = g_usb_power_off[count + i];
        g_usb_power_off_count = left;
        restore_interrupts(saved);
    }

    if (now == g_usb_subs_polled)
        return;
    g_usb_subs_polled = now;
    uint8_t const count = g_usb_sub_count;
    __dmb();
    for (uint8_t i = 0; i < count; i++)
    {
        UsbSubscription &sub = g_bufs->usb_subs[i];
        UsbHostInterface *device = secondary_pico_usb_find(sub.dev_addr, sub.interface);
        if (!device)
            continue;
        proto_Output output = proto_Output_init_zero;
        output.which_mapping = sub.kind_tag & 0x3F;
        output.mapping.keycode = sub.value;
        uint8_t const kind = sub.kind_tag >> 6;
        uint16_t const value = kind == 1   ? device->tick_analog(output)
                               : kind == 2 ? device->tick_axis_digital(output)
                                           : device->tick_digital(output);
        bool const fresh = sub.fresh;
        if (!fresh && value == sub.last)
            continue;
        // Small wobbles on an axis aren't worth the traffic, but where it rests is
        if (!fresh && kind == 1 && abs((int)value - (int)sub.last) < 32 && value != 0 && value != UINT16_MAX)
            continue;
        proto_Event event = proto_Event_init_zero;
        uint32_t const id = SECONDARY_PICO_USB_ID_BASE + i;
        if (kind == 1)
        {
            event.which_event = proto_Event_axis_tag;
            event.event.axis.id = id;
            event.event.axis.state = value;
            event.event.axis.stateRaw = value;
        }
        else
        {
            event.which_event = proto_Event_button_tag;
            event.event.button.id = id;
            event.event.button.state = value;
            event.event.button.stateRaw = value;
        }
        if (!secondary_pico_enqueue_event(&event))
            return;
        sub.last = value;
        sub.fresh = false;
    }
}

// Tells the master when what's plugged in here can sign auth challenges for something else
static void secondary_pico_report_auth_sources()
{
    uint32_t const modes = auth_broker.auth_source_modes();
    // A different PS4 signer plugged in is told about too, for the master's auth trace
    const auto &source = auth_broker.ps4_auth.source();
    uint32_t const ids = source ? (static_cast<uint32_t>(source->vid) << 16 | source->pid) : 0;
    if (modes == g_auth_modes_sent && ids == g_auth_ids_sent)
    {
        return;
    }
    proto_Event event = proto_Event_init_zero;
    event.which_event = proto_Event_authSource_tag;
    event.event.authSource.modes = modes;
    event.event.authSource.has_ps4Vid = event.event.authSource.has_ps4Pid = source != nullptr;
    event.event.authSource.ps4Vid = ids >> 16;
    event.event.authSource.ps4Pid = ids & 0xFFFF;
    if (secondary_pico_enqueue_event(&event))
    {
        g_auth_modes_sent = modes;
        g_auth_ids_sent = ids;
    }
}

void secondary_pico_coprocessor_loop()
{
    adc_init();

    while (1)
    {
        // A USB host configured on this pico (an auth controller, or instruments) needs its task run
        // here, the main loop never runs on a secondary
        tuh_task();
        if (g_config_pending)
        {
            g_config_pending = false;
            secondary_pico_handle_config_command(g_bufs->pending_config_buf, g_pending_config_len);
            // A new config means the master (re)connected, so it hears about these again
            g_auth_modes_sent = 0xFFFFFFFF;
            // and what's plugged in here, which is only announced as it connects
            for (const auto &device : usb_host_assignable_interfaces())
            {
                if (device->announced())
                {
                    device->send_hotplug_event(true);
                }
            }
        }
        if (g_auth_pending)
        {
            secondary_pico_run_auth();
        }
        if (g_xb1_in_pending)
        {
            secondary_pico_run_xb1_auth();
        }
        secondary_pico_usb_task();
        secondary_pico_portal_task();
        secondary_pico_led_task();
        secondary_pico_report_auth_sources();

        // 1. Update active sub-devices
        for (auto &dev : g_secondary_sub_devices)
        {
            if (dev)
            {
                dev->update(false, true);
            }
        }

        // 2. Tick inputs configured on coprocessor
        for (size_t i = 0; i < g_secondary_inputs.size(); i++)
        {
            auto &input = g_secondary_inputs[i];
            if (!input) continue;

            uint32_t input_id = static_cast<uint32_t>(SECONDARY_PICO_INPUT_ID_BASE + i);
            if (input->has_independent_analog_value())
            {
                uint16_t current_val = input->tick_analog();
                auto it = g_last_input_axes.find(input_id);
                uint16_t last_val = (it != g_last_input_axes.end()) ? it->second : 0;
                if (abs((int)current_val - (int)last_val) > 256)
                {
                    g_last_input_axes[input_id] = current_val;
                    proto_Event event = proto_Event_init_zero;
                    event.which_event = proto_Event_axis_tag;
                    event.event.axis.id = input_id;
                    event.event.axis.state = current_val;
                    event.event.axis.stateRaw = current_val;
                    secondary_pico_enqueue_event(&event);
                }
            }
            else
            {
                bool current_state = input->tick_digital();
                auto it = g_last_input_buttons.find(input_id);
                bool last_state = (it != g_last_input_buttons.end()) ? it->second : false;
                if (current_state != last_state)
                {
                    g_last_input_buttons[input_id] = current_state;
                    proto_Event event = proto_Event_init_zero;
                    event.which_event = proto_Event_button_tag;
                    event.event.button.id = input_id;
                    event.event.button.state = current_state;
                    event.event.button.stateRaw = current_state;
                    secondary_pico_enqueue_event(&event);
                }
            }
        }

        tight_loop_contents();
    }
}

uint32_t secondary_pico_get_digital_inputs()
{
    return sio_hw->gpio_in;
}