#pragma once

#include "base.hpp"
#include "device.pb.h"
#include "input.pb.h"
#include "events.pb.h"
#include "i2c.hpp"
#include "usb/auth_source.hpp"
#include <memory>
#include <unordered_map>
#include <vector>

#define SECONDARY_PICO_BASE_ADDR 0x75

#define SLAVE_CMD_CONFIG 0x01
#define SLAVE_CMD_GET_EVENTS 0x02
#define SLAVE_CMD_GET_VERSION 0x03
#define SLAVE_CMD_AUTH_REQUEST 0x04
#define SLAVE_CMD_AUTH_RESULT 0x05
#define SLAVE_CMD_INITIALISE 0x0D
#define SLAVE_CMD_OTA_BEGIN 0x80
#define SLAVE_CMD_OTA_CHUNK 0x81
#define SLAVE_CMD_OTA_FINISH 0x82

// GET_VERSION answers with the first 8 characters of the git hash, then the chip it runs on. Older
// firmware sends only the hash, so the chip byte reads as 0 (or a hash character) from those
#define SECONDARY_PICO_VERSION_HASH_SIZE 8
#define SECONDARY_PICO_VERSION_SIZE (SECONDARY_PICO_VERSION_HASH_SIZE + 1)
#define SECONDARY_PICO_CHIP_RP2040 0x01
#define SECONDARY_PICO_CHIP_RP2350 0x02
#if PICO_RP2350
#define SECONDARY_PICO_OWN_CHIP SECONDARY_PICO_CHIP_RP2350
#else
#define SECONDARY_PICO_OWN_CHIP SECONDARY_PICO_CHIP_RP2040
#endif

#define SECONDARY_PICO_CONFIG_SIZE 512
#define SECONDARY_PICO_OTA_CHUNK_SIZE 256
// How many bytes are read for each GET_EVENTS, the secondary pico only sends what fits in this
#define SECONDARY_PICO_EVENTS_SIZE 256
// Inputs set up on the secondary pico report their events with their index from here
#define SECONDARY_PICO_INPUT_ID_BASE 0x100
// Largest single transfer: the config write
#define SECONDARY_PICO_MAX_TRANSFER SECONDARY_PICO_CONFIG_SIZE

// An auth request is [cmd, tag, mode, op, report id, len, data...] (data only for a set) and its
// result [tag, state, len, data...], keep in sync with lib/secondary_pico/secondary_pico.cpp
#define SECONDARY_PICO_AUTH_REQUEST_HEADER 6
#define SECONDARY_PICO_AUTH_RESULT_HEADER 3
#define SECONDARY_PICO_AUTH_IDLE 0
#define SECONDARY_PICO_AUTH_BUSY 1
#define SECONDARY_PICO_AUTH_OK 2
#define SECONDARY_PICO_AUTH_FAILED 3

// Xbox One auth messages are passed through whole, in pieces. To the secondary:
// [cmd, GIP header (4), total length (2), offset (2), data...]. From it, written [cmd, done id, offset (2)]
// and read [id, GIP header (4), total length (2), data...], id 0 when there's nothing, and done id the
// last one taken whole. Keep in sync with lib/secondary_pico/secondary_pico.cpp
#define SLAVE_CMD_XB1_AUTH_TO 0x06
#define SLAVE_CMD_XB1_AUTH_FROM 0x07
#define SECONDARY_PICO_XB1_PIECE 240
#define SECONDARY_PICO_XB1_TO_HEADER 9
#define SECONDARY_PICO_XB1_FROM_HEADER 7
#define SECONDARY_PICO_XB1_MAX 1024

class SecondaryPicoDevice;

// Something plugged into a secondary pico that signs console auth challenges, reached over I2C
class PeripheralAuthSource : public AuthSource
{
public:
    PeripheralAuthSource(SecondaryPicoDevice *device, uint8_t mode) : m_device(device), m_mode(mode) {}

protected:
    void start(AuthRequest &request) override;
    void abort(AuthRequest &request) override;

private:
    SecondaryPicoDevice *m_device;
    uint8_t m_mode;
};

// The devices configured to run on a secondary pico, collected while its config is decoded (see
// load_device_dev) so they can be passed on to it as they are
struct SecondaryPicoSubDevices
{
    // Each device's encoded proto_Device, length prefixed
    std::vector<uint8_t> encoded;
    std::vector<uint32_t> ids;
};

// An input set up on a secondary pico, encoded as it is sent, and how many inputs here use it
struct SecondaryPicoInputSlot
{
    std::vector<uint8_t> encoded;
    uint16_t users = 0;
};

class SecondaryPicoDevice : public Device, public I2CDMAInterface
{
public:
    SecondaryPicoDevice(proto_PeripheralDevice device, uint16_t id);
    // The Xbox One auth handler points back at this
    ~SecondaryPicoDevice() { set_auth_modes(0); }

    void begin();
    void end(bool full);
    void update(bool full_poll, bool send_events);
    bool using_pin(uint8_t pin);

    void process_data(uint8_t addr, bool running, bool timeout, bool abort_detected, bool stop_detected) override;

    bool read_digital_pin(uint32_t input_id);
    uint16_t read_analog_pin(uint32_t input_id);
    // Sets the input up on the secondary pico, returning the id its events come back with (0 if it
    // can't be). Inputs that are the same share one, and each register needs an unregister_input
    uint32_t register_input(const proto_Input &input);
    void unregister_input(uint32_t id);
    // Kept over a reload when nothing the secondary pico would have to set up again changed, so it
    // stays connected and what it reports as held survives, eg for an input that picks a profile
    bool matches_reload_config(const proto_Device &config) const override;
    // Whether this is one of the devices running on the secondary pico
    bool owns_sub_device(uint32_t device_id) const override;

    // Configurator driven OTA. These block until the transfer is done, as the host waits on each
    // report before sending the next, and pause polling until send_ota_finish
    bool send_ota_begin(uint32_t total_size);
    bool send_ota_chunk(uint32_t offset, const uint8_t *data, uint16_t length);
    bool send_ota_finish(uint32_t total_size);
    void cancel_host_ota() { m_host_ota = false; }

    inline bool is_connected() const { return m_connected; }

    // From PeripheralAuthSource: sends the request to the secondary pico and finishes it when its
    // result comes back. One at a time
    void start_auth(uint8_t mode, AuthRequest &request);
    void abort_auth(AuthRequest &request);

private:
    // There is one waiting transfer per address, so only one is in flight at a time. process_data
    // runs in the I2C IRQ and only records the result, update() acts on it and starts the next
    enum class Transfer : uint8_t
    {
        None,
        Version,
        Events,
        Config,
        OtaBegin,
        OtaChunk,
        OtaFinish,
        Host,
        AuthRequest,
        AuthResult,
        Xb1To,
        Xb1From,
    };
    enum class OtaStage : uint8_t
    {
        Begin,
        Chunks,
        Finish,
    };
    bool start_transfer(Transfer transfer, const uint8_t *wbuf, size_t wbuf_len, uint8_t *rbuf, size_t rbuf_len);
    void complete_transfer();
    void wait_idle();
    bool host_transfer(const uint8_t *wbuf, size_t wbuf_len);
    void transfer_failed(Transfer transfer);
    void transfer_succeeded(Transfer transfer);
    void send_config();
    void prune_inputs();
    void ota_step();
    void version_received();
    void decode_events();
    void send_sub_device_status();
    // Whether it's connected (and on the wrong chip), for the configurator
    void send_status_event();
    void sub_devices_lost();
    void send_ota_event(bool connected, bool updating, uint32_t progress, bool rebooting);
    // Starts the next step of the auth request in flight, if it's time to
    bool auth_step(uint32_t now);
    void auth_result_received();
    void finish_auth(bool ok);
    // The modes the secondary pico can sign for changed (1 << ConsoleMode)
    void set_auth_modes(uint32_t modes);
    // Sends the next piece of the Xbox One auth message for the secondary, or asks it for what its
    // controller answered while the console is authenticating
    bool xb1_step(uint32_t now);
    void xb1_received();

    I2CMasterInterface interface;
    proto_PeripheralDevice m_device;
    uint8_t address;
    bool m_connected = false;

    // What the inputs registered, by slot. An empty slot (nothing registered it any more) is sent as
    // an empty input so the slots after it keep their ids
    std::vector<SecondaryPicoInputSlot> m_inputs;
    SecondaryPicoSubDevices m_sub_devices;
    // The latest hotplug event of each kind from each sub-device, by event tag << 16 | device id
    std::unordered_map<uint32_t, proto_Event> m_sub_device_status;
    std::unordered_map<uint32_t, bool> m_digital_inputs;
    std::unordered_map<uint32_t, uint16_t> m_analog_inputs;

    // dmaWriteRead keeps the buffer pointers until the transfer starts, so everything handed to it
    // lives here rather than on the stack. Transfers over I2C_MAX_TRANSFER_SIZE also need m_cmds
    uint16_t m_cmds[SECONDARY_PICO_MAX_TRANSFER];
    uint8_t m_config_buf[SECONDARY_PICO_CONFIG_SIZE];
    uint8_t m_ota_chunk_buf[5 + SECONDARY_PICO_OTA_CHUNK_SIZE];
    uint8_t m_ota_cmd_buf[5];
    uint8_t tx_buf[8];
    uint8_t rx_buf[SECONDARY_PICO_EVENTS_SIZE];
    uint8_t m_version_cmd_buf[1] = {SLAVE_CMD_GET_VERSION};
    uint8_t m_version_rx_buf[16] = {0};
    // The secondary runs on a different chip, so it can't be sent this firmware
    bool m_wrong_chip = false;

    Transfer m_transfer = Transfer::None;
    volatile bool m_transfer_pending = false;
    volatile bool m_transfer_done = false;
    volatile bool m_transfer_ok = false;
    bool m_last_failed = false;
    uint8_t m_fail_streak = 0;
    bool m_config_dirty = false;
    // Some slot lost its last user, see unregister_input
    bool m_prune_inputs = false;
    bool m_host_ota = false;

    uint32_t m_last_poll = 0;
    uint32_t m_last_recv = 0;
    bool m_version_checked = false;
    bool m_ota_in_progress = false;
    // Automatic updates started since begin(), so one that never takes doesn't loop forever
    static constexpr uint8_t max_auto_ota_attempts = 3;
    uint8_t m_auto_ota_attempts = 0;
    OtaStage m_ota_stage = OtaStage::Begin;
    bool m_rebooting = false;
    uint32_t m_ota_offset = 0;
    // When the next OTA transfer can go, after the secondary has written the last chunk to flash.
    // A sector erase is typically 45ms, a page program well under 3ms
    static constexpr uint32_t ota_erase_ms = 100;
    static constexpr uint32_t ota_program_ms = 4;
    uint32_t m_ota_next = 0;
    uint32_t m_ota_total_size = 0;
    uint8_t m_ota_sha256[32] = {};
    uint32_t m_last_ota_percent = 0;

    std::shared_ptr<PeripheralAuthSource> m_ps4_auth_source;
    ::AuthRequest *m_auth_request = nullptr;
    uint8_t m_auth_mode = 0;
    uint8_t m_auth_tag = 0;
    bool m_auth_sent = false;
    uint32_t m_auth_started = 0;
    uint32_t m_auth_last_poll = 0;
    uint8_t m_auth_tx[SECONDARY_PICO_AUTH_REQUEST_HEADER + ::AuthRequest::MAX_LEN];
    uint8_t m_auth_cmd[1] = {SLAVE_CMD_AUTH_RESULT};
    uint8_t m_auth_rx[SECONDARY_PICO_AUTH_RESULT_HEADER + ::AuthRequest::MAX_LEN];

    // Xbox One auth passed through to a controller on the secondary pico
    bool m_xb1_registered = false;
    uint16_t m_xb1_tx_len = 0;
    uint16_t m_xb1_tx_off = 0;
    bool m_xb1_tx_pending = false;
    uint8_t m_xb1_tx_hdr[4];
    uint8_t m_xb1_tx_data[SECONDARY_PICO_XB1_MAX];
    uint8_t m_xb1_tx[SECONDARY_PICO_XB1_TO_HEADER + SECONDARY_PICO_XB1_PIECE];
    uint32_t m_xb1_active = 0;
    uint32_t m_xb1_last_poll = 0;
    uint8_t m_xb1_cmd[4];
    uint8_t m_xb1_rx[SECONDARY_PICO_XB1_FROM_HEADER + SECONDARY_PICO_XB1_PIECE];
    uint8_t m_xb1_rx_id = 0;
    uint8_t m_xb1_done = 0;
    uint16_t m_xb1_rx_off = 0;
    uint8_t m_xb1_rx_data[SECONDARY_PICO_XB1_MAX];
};
