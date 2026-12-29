#include "devices/secondary_pico.hpp"
#include "events.pb.h"
#include "main.hpp"
#include "emulation/usb/hid_device.h"
#include "config/config.hpp"
#include "utils.h"
#include <pb_decode.h>
#include <pb_encode.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#include "usb/auth_broker.h"
#include "xgip_protocol.h"
#include "gip_packet_handler.h"
#include "devices/secondary_pico_usb.hpp"
#include <algorithm>
#include "managers/device_manager.hpp"
#include "managers/config_manager.hpp"

// Each slot's input, already encoded
static bool encode_inputs_callback(pb_ostream_t *stream, const pb_field_t *field, void *const *arg)
{
    const auto *inputs = static_cast<const std::vector<SecondaryPicoInputSlot> *>(*arg);
    if (!inputs)
        return true;

    for (const auto &input : *inputs)
    {
        if (!pb_encode_tag_for_field(stream, field))
            return false;
        if (!pb_encode_string(stream, input.encoded.data(), input.encoded.size()))
            return false;
    }
    return true;
}

// The sub-devices, passed on as they were in the config
static bool encode_sub_devices_callback(pb_ostream_t *stream, const pb_field_t *field, void *const *arg)
{
    const auto *devices = static_cast<const SecondaryPicoSubDevices *>(*arg);
    if (!devices)
        return true;

    pb_istream_t in = pb_istream_from_buffer(devices->encoded.data(), devices->encoded.size());
    while (in.bytes_left)
    {
        uint32_t len = 0;
        if (!pb_decode_varint32(&in, &len) || len > in.bytes_left)
            return false;
        const uint8_t *data = devices->encoded.data() + (devices->encoded.size() - in.bytes_left);
        if (!pb_encode_tag_for_field(stream, field) || !pb_encode_string(stream, data, len))
            return false;
        if (!pb_read(&in, nullptr, len))
            return false;
    }
    return true;
}

extern "C"
{
    extern uint32_t __FLASH_APP_START;
    extern uint32_t __flash_binary_end;
}

SecondaryPicoDevice::SecondaryPicoDevice(proto_PeripheralDevice device, uint16_t id)
    : Device(id),
      interface(device.i2c.block, device.i2c.sda, device.i2c.scl, device.i2c.clock),
      m_device(device),
      address(device.address > 0 ? device.address : SECONDARY_PICO_BASE_ADDR)
{
    // load_device_dev collected these while this device's config was decoded
    if (device.devices.arg)
    {
        m_sub_devices = *static_cast<const SecondaryPicoSubDevices *>(device.devices.arg);
    }
    m_device.devices = {};
    m_device.inputs = {};
}

bool SecondaryPicoDevice::owns_sub_device(uint32_t device_id) const
{
    for (auto id : m_sub_devices.ids)
    {
        if (id == device_id)
            return true;
    }
    return false;
}

uint32_t SecondaryPicoDevice::register_input(const proto_Input &input)
{
    size_t size = 0;
    if (!pb_get_encoded_size(&size, proto_Input_fields, &input) || size == 0)
        return 0;
    std::vector<uint8_t> encoded(size);
    pb_ostream_t stream = pb_ostream_from_buffer(encoded.data(), encoded.size());
    if (!pb_encode(&stream, proto_Input_fields, &input))
        return 0;

    size_t free_slot = m_inputs.size();
    for (size_t i = 0; i < m_inputs.size(); i++)
    {
        // A slot nothing uses keeps its input until update() prunes it, so a reload rebuilding the
        // profiles gets the same id back, along with whatever the secondary pico last said was held
        if (!m_inputs[i].encoded.empty() && m_inputs[i].encoded == encoded)
        {
            m_inputs[i].users++;
            return SECONDARY_PICO_INPUT_ID_BASE + i;
        }
        if (m_inputs[i].encoded.empty() && free_slot == m_inputs.size())
        {
            free_slot = i;
        }
    }
    if (free_slot == m_inputs.size())
    {
        m_inputs.emplace_back();
    }
    m_inputs[free_slot].encoded = std::move(encoded);
    m_inputs[free_slot].users = 1;
    m_config_dirty = true;
    return SECONDARY_PICO_INPUT_ID_BASE + free_slot;
}

void SecondaryPicoDevice::unregister_input(uint32_t id)
{
    if (id < SECONDARY_PICO_INPUT_ID_BASE || id - SECONDARY_PICO_INPUT_ID_BASE >= m_inputs.size())
        return;
    SecondaryPicoInputSlot &slot = m_inputs[id - SECONDARY_PICO_INPUT_ID_BASE];
    if (!slot.users || --slot.users)
        return;
    // Left for update() to free. A reload releases every profile before building them again, and an
    // input that comes straight back should keep its slot and state, eg one picking a profile
    m_prune_inputs = true;
}

void SecondaryPicoDevice::prune_inputs()
{
    m_prune_inputs = false;
    bool changed = false;
    for (size_t i = 0; i < m_inputs.size(); i++)
    {
        auto &slot = m_inputs[i];
        if (slot.users || slot.encoded.empty())
            continue;
        slot.encoded.clear();
        m_digital_inputs.erase(SECONDARY_PICO_INPUT_ID_BASE + i);
        m_analog_inputs.erase(SECONDARY_PICO_INPUT_ID_BASE + i);
        changed = true;
    }
    // Empty slots at the end don't need to be sent at all
    while (!m_inputs.empty() && m_inputs.back().encoded.empty())
    {
        m_inputs.pop_back();
    }
    if (changed)
        m_config_dirty = true;
}

bool SecondaryPicoDevice::matches_reload_config(const proto_Device &config) const
{
    if (config.which_device != proto_Device_peripheral_tag)
        return false;
    const auto &device = config.device.peripheral;
    if (m_device.i2c.block != device.i2c.block || m_device.i2c.sda != device.i2c.sda ||
        m_device.i2c.scl != device.i2c.scl || m_device.i2c.clock != device.i2c.clock ||
        m_device.address != device.address)
        return false;
    // load_device_dev collected the new config's sub-devices, which the secondary pico would have to
    // build again
    const auto *sub_devices = static_cast<const SecondaryPicoSubDevices *>(device.devices.arg);
    return sub_devices && sub_devices->encoded == m_sub_devices.encoded;
}

// A slave that stops answering is reported disconnected after this long
static constexpr uint32_t disconnect_timeout_ms = 500;
// An auto-OTA is abandoned (and restarted once the slave is back) after this long without progress
static constexpr uint32_t ota_timeout_ms = 2000;
static constexpr uint8_t host_transfer_attempts = 3;
// The secondary pico runs an auth request as a control transfer to what's plugged into it, which takes
// a few ms. One that takes longer than this failed
static constexpr uint32_t auth_timeout_ms = 500;

void PeripheralAuthSource::start(AuthRequest &request)
{
    if (!m_device)
    {
        request.state = AuthRequest::State::Failed;
        return;
    }
    m_device->start_auth(m_mode, request);
}

void PeripheralAuthSource::abort(AuthRequest &request)
{
    if (m_device)
    {
        m_device->abort_auth(request);
    }
}

static uint32_t firmware_size()
{
    const uint8_t *app_start = (const uint8_t *)&__FLASH_APP_START;
    const uint8_t *app_end = (const uint8_t *)&__flash_binary_end;
    return app_end > app_start ? static_cast<uint32_t>(app_end - app_start) : 0;
}

void SecondaryPicoDevice::begin()
{
    m_connected = false;
    m_last_poll = 0;
    m_last_recv = 0;
    m_digital_inputs.clear();
    m_analog_inputs.clear();
    m_version_checked = false;
    m_wrong_chip = false;
    m_ota_in_progress = false;
    m_auto_ota_attempts = 0;
    m_ota_offset = 0;
    m_host_ota = false;
    m_last_failed = false;
    m_config_dirty = true;
    m_transfer = Transfer::None;
    m_transfer_pending = false;
    m_transfer_done = false;
    memset(m_version_rx_buf, 0, sizeof(m_version_rx_buf));

    interface.dmaInit(address, this);
}

void SecondaryPicoDevice::end(bool full)
{
    m_connected = false;
    m_version_checked = false;
    m_ota_in_progress = false;
    m_host_ota = false;
    m_digital_inputs.clear();
    m_analog_inputs.clear();
    m_sub_device_status.clear();
    // m_inputs is kept, the inputs registered it when the profile was built and won't again
    interface.dmaDeinit(address);
    m_transfer = Transfer::None;
    m_transfer_pending = false;
    set_auth_modes(0);
}

// Called from the I2C IRQ, so only record the result; update() acts on it
void SecondaryPicoDevice::process_data(uint8_t addr, bool running, bool timeout, bool abort_detected, bool stop_detected)
{
    m_transfer_ok = stop_detected && !timeout && !abort_detected;
    m_transfer_done = true;
}

bool SecondaryPicoDevice::start_transfer(Transfer transfer, const uint8_t *wbuf, size_t wbuf_len, uint8_t *rbuf, size_t rbuf_len)
{
    m_transfer = transfer;
    m_transfer_done = false;
    m_transfer_pending = true;
    if (interface.dmaWriteRead(address, wbuf, wbuf_len, rbuf, rbuf_len, m_cmds))
        return true;
    m_transfer_pending = false;
    m_transfer = Transfer::None;
    return false;
}

void SecondaryPicoDevice::complete_transfer()
{
    Transfer transfer = m_transfer;
    m_transfer = Transfer::None;
    m_transfer_pending = false;
    if (m_transfer_ok)
        transfer_succeeded(transfer);
    else
        transfer_failed(transfer);
}

void SecondaryPicoDevice::wait_idle()
{
    while (m_transfer_pending)
    {
        if (m_transfer_done)
            complete_transfer();
        else
            tight_loop_contents();
    }
}

bool SecondaryPicoDevice::host_transfer(const uint8_t *wbuf, size_t wbuf_len)
{
    for (uint8_t attempt = 0; attempt < host_transfer_attempts; attempt++)
    {
        wait_idle();
        if (!start_transfer(Transfer::Host, wbuf, wbuf_len, nullptr, 0))
            return false;
        while (!m_transfer_done)
            tight_loop_contents();
        bool ok = m_transfer_ok;
        complete_transfer();
        if (ok)
            return true;
    }
    return false;
}

void SecondaryPicoDevice::send_ota_event(bool connected, bool updating, uint32_t progress, bool rebooting)
{
    proto_Event evt = proto_Event_init_zero;
    evt.which_event = proto_Event_device_tag;
    evt.event.device.id = m_id;
    evt.event.device.connected = connected;
    evt.event.device.has_updating = true;
    evt.event.device.updating = updating;
    evt.event.device.has_progress = true;
    evt.event.device.progress = progress;
    if (rebooting)
    {
        evt.event.device.has_rebooting = true;
        evt.event.device.rebooting = true;
    }
    HIDConfigDevice::send_event(evt, true);
}

void SecondaryPicoDevice::send_status_event()
{
    proto_Event event = proto_Event_init_zero;
    event.which_event = proto_Event_device_tag;
    event.event.device.id = m_id;
    event.event.device.connected = m_connected;
    if (m_rebooting)
    {
        event.event.device.has_rebooting = true;
        event.event.device.rebooting = true;
    }
    if (m_connected)
    {
        event.event.device.has_wrongChip = true;
        event.event.device.wrongChip = m_wrong_chip;
    }
    HIDConfigDevice::send_event(event, true);
}

void SecondaryPicoDevice::transfer_failed(Transfer transfer)
{
    m_last_failed = true;
    m_last_poll = millis();
    // It NACKs while it reboots, which can be over before the disconnect timeout, and it comes back
    // without its config. A run of failures like that has its version checked again, which sends it
    if (m_fail_streak < 255 && ++m_fail_streak == 20)
        m_version_checked = false;
    // Config and OTA steps are retried as they were never marked done
    if (transfer == Transfer::Config)
        m_config_dirty = true;
    if (transfer == Transfer::LedOutput)
        m_leds_dirty = true;

    if (m_ota_in_progress && (millis() - m_last_recv > ota_timeout_ms))
    {
        printf("2nd pico: no response in OTA\n");
        m_ota_in_progress = false;
        send_ota_event(false, false, m_last_ota_percent, false);
    }

    if (m_connected && (millis() - m_last_recv > disconnect_timeout_ms))
    {
        m_connected = false;
        // Only changes are sent, so anything held now would never be released
        m_digital_inputs.clear();
        m_analog_inputs.clear();
        sub_devices_lost();
        // What signed for us there is gone with it
        set_auth_modes(0);
        if (!m_usb_devices.empty())
        {
            for (auto &device : m_usb_devices)
                device->disconnect();
            m_usb_devices.clear();
            usb_subs_reset();
            reload();
        }
        // Whatever comes back may have rebooted, so check its version and send its config again
        m_version_checked = false;
        m_wrong_chip = false;
        proto_Event event = proto_Event_init_zero;
        event.which_event = proto_Event_device_tag;
        event.event.device.id = m_id;
        event.event.device.connected = false;
        if (m_rebooting)
        {
            event.event.device.has_rebooting = true;
            event.event.device.rebooting = true;
        }
        HIDConfigDevice::send_event(event, true);
    }
}

void SecondaryPicoDevice::transfer_succeeded(Transfer transfer)
{
    m_last_failed = false;
    m_fail_streak = 0;
    m_last_recv = millis();
    if (!m_connected)
    {
        m_connected = true;
        proto_Event event = proto_Event_init_zero;
        event.which_event = proto_Event_device_tag;
        event.event.device.id = m_id;
        event.event.device.connected = true;
        HIDConfigDevice::send_event(event, true);
    }

    switch (transfer)
    {
    case Transfer::Version:
        version_received();
        break;
    case Transfer::Events:
        decode_events();
        break;
    case Transfer::AuthRequest:
        m_auth_sent = true;
        m_auth_last_poll = millis();
        break;
    case Transfer::Config:
        // Inputs it sets up for the new config may have taken pins back, and one that rebooted has
        // nothing lit
        m_leds_dirty = !m_led_pins.empty();
        break;
    case Transfer::AuthResult:
        auth_result_received();
        break;
    case Transfer::Xb1To:
        m_xb1_tx_off += SECONDARY_PICO_XB1_PIECE;
        m_xb1_tx_pending = m_xb1_tx_off < m_xb1_tx_len;
        break;
    case Transfer::Xb1From:
        xb1_received();
        break;
    case Transfer::UsbList:
        usb_list_received();
        break;
    case Transfer::UsbSubscribe:
        if (m_usb_subs_clear)
            m_usb_subs_clear = false;
        else
            m_usb_subs_sent = std::min(m_usb_subs.size(), m_usb_subs_sent + SECONDARY_PICO_USB_SUBS_PER_WRITE);
        break;
    case Transfer::UsbPowerOff:
        if (!m_usb_power_off.empty())
            m_usb_power_off.erase(m_usb_power_off.begin());
        break;
    case Transfer::PortalTo:
        m_portal_tx_pending = false;
        break;
    case Transfer::PortalFrom:
        portal_received();
        break;
    case Transfer::OtaBegin:
        m_ota_stage = OtaStage::Chunks;
        m_ota_next = millis() + ota_erase_ms;
        break;
    case Transfer::OtaChunk: {
        // It writes each chunk from its I2C interrupt with interrupts off, erasing a sector first at
        // each sector start. Anything sent meanwhile overflows its FIFO and the chunk comes up short,
        // which it drops, so the next one waits that out
        m_ota_next = millis() + (m_ota_offset % 4096 == 0 ? ota_erase_ms : ota_program_ms);
        m_ota_offset += SECONDARY_PICO_OTA_CHUNK_SIZE;
        uint32_t percent = m_ota_total_size > 0 ? (m_ota_offset * 100) / m_ota_total_size : 0;
        if (percent > 100)
            percent = 100;
        if (percent != m_last_ota_percent && (percent % 5 == 0 || m_ota_offset >= m_ota_total_size))
        {
            m_last_ota_percent = percent;
            send_ota_event(true, true, percent, false);
            printf("2nd pico: OTA %u%%\n", (unsigned)percent);
        }
        if (m_ota_offset >= m_ota_total_size)
            m_ota_stage = OtaStage::Finish;
        break;
    }
    case Transfer::OtaFinish:
        printf("2nd pico: OTA done, rebooting\n");
        m_ota_in_progress = false;
        m_version_checked = false;
        m_rebooting = true;
        send_ota_event(false, false, 100, true);
        break;
    default:
        break;
    }
}

void SecondaryPicoDevice::version_received()
{
    // Right after it boots it can answer before it's ready (ff 00 00...), which would look like a
    // different version and start an update for nothing, so anything but a hash is asked again
    for (uint8_t i = 0; i < SECONDARY_PICO_VERSION_HASH_SIZE; i++)
    {
        uint8_t const c = m_version_rx_buf[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c == 0 && i > 0)))
            return;
    }
    m_version_checked = true;
    static const char main_ver[] = GIT_HASH;
    bool mismatch = memcmp(m_version_rx_buf, main_ver, std::min<size_t>(SECONDARY_PICO_VERSION_HASH_SIZE, strlen(main_ver))) != 0;
    // Older firmware doesn't say which chip it's on, and is updated as before
    const uint8_t chip = m_version_rx_buf[SECONDARY_PICO_VERSION_HASH_SIZE];
    const bool wrong_chip = (chip == SECONDARY_PICO_CHIP_RP2040 || chip == SECONDARY_PICO_CHIP_RP2350) &&
                            chip != SECONDARY_PICO_OWN_CHIP;
    if (wrong_chip != m_wrong_chip)
    {
        m_wrong_chip = wrong_chip;
        send_status_event();
    }
    if (!mismatch)
    {
        m_auto_ota_attempts = 0;
    }
    else if (m_wrong_chip)
    {
        // This firmware would never boot on it, so it's left as it is
        printf("2nd pico: other chip, no update\n");
    }
    else if (m_auto_ota_attempts >= max_auto_ota_attempts)
    {
        // Updating it isn't sticking (it rejected the image, or never reports this version), so
        // stop retrying rather than keeping its inputs frozen behind an endless update
        if (m_auto_ota_attempts == max_auto_ota_attempts)
        {
            m_auto_ota_attempts++;
            printf("2nd pico: mismatch after %u updates, giving up\n", (unsigned)max_auto_ota_attempts);
        }
    }
    else
    {
        printf("2nd pico: ver mismatch, auto-OTA\n");
        uint32_t raw_fw_size = firmware_size();
        if (raw_fw_size > 0 && raw_fw_size < 0x200000)
        {
            m_auto_ota_attempts++;
            const auto *app_start = reinterpret_cast<const uint8_t *>(&__FLASH_APP_START);
#if MBEDTLS_VERSION_MAJOR >= 3
            int result = mbedtls_sha256(app_start, raw_fw_size, m_ota_sha256, 0);
#else
            int result = mbedtls_sha256_ret(app_start, raw_fw_size, m_ota_sha256, 0);
#endif
            if (result || raw_fw_size % SECONDARY_PICO_OTA_CHUNK_SIZE)
            {
                printf("2nd pico: fw unaligned or sha fail (%d)\r\n", result);
                return;
            }
            // The running app has no on-flash hash trailer after a UF2 install, so generate it.
            m_ota_total_size = raw_fw_size + SECONDARY_PICO_OTA_CHUNK_SIZE;
            m_ota_offset = 0;
            m_ota_stage = OtaStage::Begin;
            m_ota_in_progress = true;
            m_last_ota_percent = 0;
            send_ota_event(true, true, 0, false);
            return;
        }
    }
    if (m_rebooting)
    {
        m_rebooting = false;
        proto_Event evt = proto_Event_init_zero;
        evt.which_event = proto_Event_device_tag;
        evt.event.device.id = m_id;
        evt.event.device.connected = true;
        evt.event.device.has_rebooting = true;
        evt.event.device.rebooting = false;
        HIDConfigDevice::send_event(evt, true);
    }
    // The slave only keeps its config until it reboots, and this runs after every (re)connect
    m_config_dirty = true;
    // and the same goes for what it was asked to read from its USB host
    m_usb_subs_sent = 0;
    m_usb_subs_clear = true;
    m_usb_out_dirty = true;
    m_usb_list_due = true;
    // Its ids start again if it rebooted
    m_portal_done = 0;
    m_portal_tx_pending = false;
}

// The device a hotplug event is about, and whether its latest one is kept to send again on a full poll
static bool hotplug_device(const proto_Event &event, uint32_t &id, bool &keep)
{
    keep = true;
    switch (event.which_event)
    {
    case proto_Event_device_tag:
        id = event.event.device.id;
        return true;
    case proto_Event_wii_tag:
        id = event.event.wii.id;
        return true;
    case proto_Event_ps2_tag:
        id = event.event.ps2.id;
        return true;
    case proto_Event_snes_tag:
        id = event.event.snes.id;
        return true;
    case proto_Event_joybus_tag:
        id = event.event.joybus.id;
        return true;
    case proto_Event_usb_tag:
        // one per USB device rather than one for the host, so just passed on
        keep = false;
        id = event.event.usb.id;
        return true;
    case proto_Event_bt_tag:
        keep = false;
        id = event.event.bt.id;
        return true;
    default:
        return false;
    }
}

void SecondaryPicoDevice::decode_events()
{
    pb_istream_t stream = pb_istream_from_buffer(rx_buf, sizeof(rx_buf));
    proto_Event event = proto_Event_init_default;
    // The secondary only fills what its events take, and the rest of the buffer is zeros. An event is
    // never empty, so a zero length is the end: decoding each zero as an empty event took ~7ms
    while (stream.bytes_left > 0 && rx_buf[sizeof(rx_buf) - stream.bytes_left] != 0 &&
           pb_decode_delimited(&stream, proto_Event_fields, &event))
    {
        uint32_t device_id = 0;
        bool keep = false;
        if (event.which_event == proto_Event_button_tag)
        {
            uint32_t id = event.event.button.id;
            m_digital_inputs[id] = event.event.button.state;
        }
        else if (event.which_event == proto_Event_axis_tag)
        {
            uint32_t id = event.event.axis.id;
            m_analog_inputs[id] = static_cast<uint16_t>(event.event.axis.state);
        }
        else if (event.which_event == proto_Event_authSource_tag)
        {
            // Only for us, not the tool
            const auto &source = event.event.authSource;
            set_auth_modes(source.modes, source.has_ps4Vid ? source.ps4Vid : 0, source.has_ps4Pid ? source.ps4Pid : 0);
        }
        else if (hotplug_device(event, device_id, keep) && owns_sub_device(device_id))
        {
            if (!keep)
            {
                track_sub_hotplug(event);
            }
            // A device on the secondary pico connecting, or what is plugged into it changing. Passed
            // on to the tool as if it came from a device here
            if (keep)
            {
                m_sub_device_status[(static_cast<uint32_t>(event.which_event) << 16) | device_id] = event;
            }
            // What profiles can be assigned to there may have changed
            if (event.which_event == proto_Event_usb_tag)
                m_usb_list_due = true;
            HIDConfigDevice::send_event(event, true);
        }
        event = proto_Event_init_default;
    }
}

// The same controller as in hotplug_device's per-controller events
static bool same_hotplug(const proto_Event &a, const proto_Event &b)
{
    if (a.which_event != b.which_event)
        return false;
    if (a.which_event == proto_Event_usb_tag)
    {
        return a.event.usb.id == b.event.usb.id && a.event.usb.port == b.event.usb.port &&
               a.event.usb.interface == b.event.usb.interface;
    }
    return a.event.bt.id == b.event.bt.id && a.event.bt.sourceId == b.event.bt.sourceId;
}

void SecondaryPicoDevice::track_sub_hotplug(const proto_Event &event)
{
    for (auto it = m_sub_hotplug.begin(); it != m_sub_hotplug.end(); ++it)
    {
        if (same_hotplug(*it, event))
        {
            m_sub_hotplug.erase(it);
            break;
        }
    }
    bool const connected = event.which_event == proto_Event_usb_tag ? event.event.usb.connected : event.event.bt.connected;
    // A host only has so many, so this can't grow past what's plugged in
    if (connected && m_sub_hotplug.size() < 16)
    {
        m_sub_hotplug.push_back(event);
    }
}

void SecondaryPicoDevice::send_sub_device_status()
{
    for (auto id : m_sub_devices.ids)
    {
        // Nothing heard from it yet, so it isn't connected as far as the tool is concerned
        if (!m_sub_device_status.count((static_cast<uint32_t>(proto_Event_device_tag) << 16) | id))
        {
            proto_Event event = proto_Event_init_zero;
            event.which_event = proto_Event_device_tag;
            event.event.device.id = id;
            event.event.device.connected = false;
            HIDConfigDevice::send_event(event, true);
        }
    }
    for (const auto &it : m_sub_device_status)
    {
        HIDConfigDevice::send_event(it.second, true);
    }
    for (const auto &event : m_sub_hotplug)
    {
        HIDConfigDevice::send_event(event, true);
    }
}

void SecondaryPicoDevice::sub_devices_lost()
{
    // Whatever was plugged into them is gone with them
    m_sub_device_status.clear();
    for (auto &event : m_sub_hotplug)
    {
        if (event.which_event == proto_Event_usb_tag)
            event.event.usb.connected = false;
        else
            event.event.bt.connected = false;
        HIDConfigDevice::send_event(event, true);
    }
    m_sub_hotplug.clear();
    send_sub_device_status();
}

void SecondaryPicoDevice::send_config()
{
    m_config_buf[0] = SLAVE_CMD_CONFIG;

    proto_PeripheralDevice periph = m_device;
    periph.inputs.funcs.encode = &encode_inputs_callback;
    const void *arg = &m_inputs;
    periph.inputs.arg = const_cast<void *>(arg);
    periph.devices.funcs.encode = &encode_sub_devices_callback;
    const void *devices_arg = &m_sub_devices;
    periph.devices.arg = const_cast<void *>(devices_arg);

    pb_ostream_t stream = pb_ostream_from_buffer(m_config_buf + 1, sizeof(m_config_buf) - 1);
    if (!pb_encode_delimited(&stream, proto_PeripheralDevice_fields, &periph))
    {
        printf("2nd pico: cfg > %u B\n", (unsigned)sizeof(m_config_buf));
        m_config_dirty = false;
        return;
    }
    // Cleared before it is sent so a full poll during the transfer queues another
    m_config_dirty = false;
    // A new config resets what the secondary pico last sent, so it only reports what is held from here
    m_digital_inputs.clear();
    m_analog_inputs.clear();
    if (!start_transfer(Transfer::Config, m_config_buf, stream.bytes_written + 1, nullptr, 0))
        m_config_dirty = true;
}

void SecondaryPicoDevice::ota_step()
{
    switch (m_ota_stage)
    {
    case OtaStage::Begin:
        m_ota_cmd_buf[0] = SLAVE_CMD_OTA_BEGIN;
        memcpy(&m_ota_cmd_buf[1], &m_ota_total_size, 4);
        start_transfer(Transfer::OtaBegin, m_ota_cmd_buf, sizeof(m_ota_cmd_buf), nullptr, 0);
        break;
    case OtaStage::Chunks: {
        const uint8_t *app_start = (const uint8_t *)&__FLASH_APP_START;
        uint32_t raw_fw_size = firmware_size();
        uint8_t *chunk = &m_ota_chunk_buf[5];
        memset(chunk, 0, SECONDARY_PICO_OTA_CHUNK_SIZE);
        if (m_ota_offset < raw_fw_size)
        {
            uint32_t copy_len = std::min<uint32_t>(SECONDARY_PICO_OTA_CHUNK_SIZE, raw_fw_size - m_ota_offset);
            memcpy(chunk, app_start + m_ota_offset, copy_len);
        }
        else if (m_ota_offset == raw_fw_size)
        {
            memcpy(chunk + SECONDARY_PICO_OTA_CHUNK_SIZE - sizeof(m_ota_sha256),
                   m_ota_sha256, sizeof(m_ota_sha256));
        }
        m_ota_chunk_buf[0] = SLAVE_CMD_OTA_CHUNK;
        memcpy(&m_ota_chunk_buf[1], &m_ota_offset, 4);
        start_transfer(Transfer::OtaChunk, m_ota_chunk_buf, sizeof(m_ota_chunk_buf), nullptr, 0);
        break;
    }
    case OtaStage::Finish:
        m_ota_cmd_buf[0] = SLAVE_CMD_OTA_FINISH;
        memcpy(&m_ota_cmd_buf[1], &m_ota_total_size, 4);
        start_transfer(Transfer::OtaFinish, m_ota_cmd_buf, sizeof(m_ota_cmd_buf), nullptr, 0);
        break;
    }
}

void SecondaryPicoDevice::update(bool full_poll, bool send_events)
{
    if (m_prune_inputs)
    {
        prune_inputs();
    }

    if (full_poll)
    {
        // The config isn't sent again, register_input and prune_inputs already queue it when the
        // inputs change. Sending it resets what the secondary pico reports, so whatever is held would
        // read as released until it reported again, and a held input picking a profile would flicker.
        // Connecting is only reported when it changes, which is usually right after boot while the tool
        // isn't open to hear it, so the tool is told again whenever it asks for everything
        if (m_ota_in_progress)
        {
            send_ota_event(m_connected, true, m_last_ota_percent, false);
        }
        else
        {
            send_status_event();
        }
        send_sub_device_status();
    }

    if (m_transfer_pending)
    {
        if (!m_transfer_done)
            return;
        complete_transfer();
    }

    // The configurator owns the bus until it finishes its OTA
    if (m_host_ota)
        return;

    uint32_t now = millis();
    // Back off after a failure rather than hammering a slave that isn't answering
    if (m_last_failed && (now - m_last_poll) < 2)
        return;

    if (m_ota_in_progress)
    {
        if ((int32_t)(now - m_ota_next) < 0)
            return;
        ota_step();
        return;
    }

    // A console is waiting on this, so it goes before anything else
    if (auth_step(now) || xb1_step(now))
        return;

    // As is a game on its portal
    if (m_version_checked && portal_step(now))
        return;

    if (m_version_checked && m_config_dirty)
    {
        send_config();
        return;
    }

    if (m_version_checked && usb_step(now))
        return;

    if ((now - m_last_poll) < 2) // Poll for streamed events every 2ms
    {
        // LEDs go between polls, so ones changing every frame (a breathing effect) don't hold up the inputs
        if (m_version_checked && m_leds_dirty)
            send_leds();
        return;
    }
    // A poll reads the whole events buffer, which takes longer than the gap above, so polls run back to
    // back and LEDs that keep changing (a blink) would never get one. They're sent every so often anyway
    if (m_version_checked && m_leds_dirty && now - m_leds_sent_at >= 8)
    {
        send_leds();
        return;
    }
    m_last_poll = now;

    if (!m_version_checked)
    {
        m_version_cmd_buf[0] = SLAVE_CMD_GET_VERSION;
        memset(m_version_rx_buf, 0, sizeof(m_version_rx_buf));
        start_transfer(Transfer::Version, m_version_cmd_buf, 1, m_version_rx_buf, SECONDARY_PICO_VERSION_SIZE);
        return;
    }

    tx_buf[0] = SLAVE_CMD_GET_EVENTS;
    start_transfer(Transfer::Events, tx_buf, 1, rx_buf, sizeof(rx_buf));
}

bool SecondaryPicoDevice::send_ota_begin(uint32_t total_size)
{
    // Waits for anything in flight first, as that may be using the same buffers
    wait_idle();
    m_ota_in_progress = false;
    m_host_ota = true;
    m_ota_cmd_buf[0] = SLAVE_CMD_OTA_BEGIN;
    memcpy(&m_ota_cmd_buf[1], &total_size, 4);
    bool const ok = host_transfer(m_ota_cmd_buf, sizeof(m_ota_cmd_buf));
    m_ota_next = millis() + ota_erase_ms;
    return ok;
}

bool SecondaryPicoDevice::send_ota_chunk(uint32_t offset, const uint8_t *data, uint16_t length)
{
    if (length > SECONDARY_PICO_OTA_CHUNK_SIZE)
        return false;
    wait_idle();
    // Gives it time to write the last chunk, as for an automatic update (see transfer_succeeded)
    while ((int32_t)(millis() - m_ota_next) < 0)
        tight_loop_contents();
    m_ota_chunk_buf[0] = SLAVE_CMD_OTA_CHUNK;
    memcpy(&m_ota_chunk_buf[1], &offset, 4);
    memcpy(&m_ota_chunk_buf[5], data, length);
    bool const ok = host_transfer(m_ota_chunk_buf, 5 + length);
    m_ota_next = millis() + (offset % 4096 == 0 ? ota_erase_ms : ota_program_ms);
    return ok;
}

bool SecondaryPicoDevice::send_ota_finish(uint32_t total_size)
{
    wait_idle();
    while ((int32_t)(millis() - m_ota_next) < 0)
        tight_loop_contents();
    m_ota_cmd_buf[0] = SLAVE_CMD_OTA_FINISH;
    memcpy(&m_ota_cmd_buf[1], &total_size, 4);
    bool ok = host_transfer(m_ota_cmd_buf, sizeof(m_ota_cmd_buf));
    m_host_ota = false;
    m_version_checked = false;
    m_rebooting = true;
    return ok;
}

bool SecondaryPicoDevice::read_digital_pin(uint32_t input_id)
{
    auto it = m_digital_inputs.find(input_id);
    if (it != m_digital_inputs.end())
        return it->second;
    return false;
}

uint16_t SecondaryPicoDevice::read_analog_pin(uint32_t input_id)
{
    auto it = m_analog_inputs.find(input_id);
    if (it != m_analog_inputs.end())
        return it->second;
    return 0;
}

bool SecondaryPicoDevice::using_pin(uint8_t pin)
{
    return pin == m_device.i2c.sda || pin == m_device.i2c.scl;
}

void SecondaryPicoDevice::set_auth_modes(uint32_t modes, uint16_t ps4_vid, uint16_t ps4_pid)
{
    bool const ps4 = modes & (1u << ModePs4);
    if (ps4 && !m_ps4_auth_source)
    {
        m_ps4_auth_source = std::make_shared<PeripheralAuthSource>(this, ModePs4);
        m_ps4_auth_source->trace_kind = 2;
        auth_broker.register_auth_source(ModePs4, m_ps4_auth_source);
    }
    if (m_ps4_auth_source)
    {
        m_ps4_auth_source->vid = ps4_vid;
        m_ps4_auth_source->pid = ps4_pid;
    }
    else if (!ps4 && m_ps4_auth_source)
    {
        // Fails whatever was waiting on it, which aborts the request in flight here
        auth_broker.unregister_auth_source(ModePs4, m_ps4_auth_source.get());
        m_ps4_auth_source->fail_all();
        m_ps4_auth_source.reset();
    }
    // An Xbox One controller there signs for the console here, as if it was on this pico's USB host
    bool const xb1 = modes & (1u << ModeXboxOne);
    // Which controller there it is isn't known here, so it ranks as an idle one
    if (xb1 && !m_xb1_registered)
    {
        auth_broker.add_signer(
            ModeXboxOne, this,
            [this](XGIPProtocol *packet) {
                uint16_t const len = std::min<uint16_t>(packet->getDataLength(), SECONDARY_PICO_XB1_MAX);
                memcpy(m_xb1_tx_hdr, &packet->getHeader(), sizeof(m_xb1_tx_hdr));
                memcpy(m_xb1_tx_data, packet->getData(), len);
                m_xb1_tx_len = len;
                m_xb1_tx_off = 0;
                m_xb1_tx_pending = true;
                m_xb1_active = millis();
            },
            [](const void *) { return AuthBroker::SIGNER_IDLE; });
        m_xb1_registered = true;
    }
    else if (!xb1 && m_xb1_registered)
    {
        auth_broker.remove_signer(ModeXboxOne, this);
        m_xb1_registered = false;
        m_xb1_tx_pending = false;
        // Its ids start again when it comes back
        m_xb1_done = 0;
        m_xb1_rx_id = 0;
        m_xb1_rx_off = 0;
    }
}


bool SecondaryPicoDevice::xb1_step(uint32_t now)
{
    if (!m_xb1_registered || !m_connected)
        return false;
    if (m_xb1_tx_pending)
    {
        uint16_t const piece = std::min<uint16_t>(m_xb1_tx_len - m_xb1_tx_off, SECONDARY_PICO_XB1_PIECE);
        m_xb1_tx[0] = SLAVE_CMD_XB1_AUTH_TO;
        memcpy(m_xb1_tx + 1, m_xb1_tx_hdr, 4);
        memcpy(m_xb1_tx + 5, &m_xb1_tx_len, 2);
        memcpy(m_xb1_tx + 7, &m_xb1_tx_off, 2);
        memcpy(m_xb1_tx + SECONDARY_PICO_XB1_TO_HEADER, m_xb1_tx_data + m_xb1_tx_off, piece);
        return start_transfer(Transfer::Xb1To, m_xb1_tx, SECONDARY_PICO_XB1_TO_HEADER + piece, nullptr, 0);
    }
    // The controller only answers the console, so it's only asked while the console is talking to it
    if (now - m_xb1_active > 5000 || now - m_xb1_last_poll < 2)
        return false;
    m_xb1_last_poll = now;
    m_xb1_cmd[0] = SLAVE_CMD_XB1_AUTH_FROM;
    m_xb1_cmd[1] = m_xb1_done;
    memcpy(m_xb1_cmd + 2, &m_xb1_rx_off, 2);
    memset(m_xb1_rx, 0, sizeof(m_xb1_rx));
    return start_transfer(Transfer::Xb1From, m_xb1_cmd, sizeof(m_xb1_cmd), m_xb1_rx, sizeof(m_xb1_rx));
}

void SecondaryPicoDevice::xb1_received()
{
    uint8_t const id = m_xb1_rx[0];
    if (!id || id == m_xb1_done)
        return;
    if (id != m_xb1_rx_id)
    {
        // A new message, which is only taken from its start
        m_xb1_rx_id = id;
        bool const from_start = m_xb1_rx_off == 0;
        m_xb1_rx_off = 0;
        if (!from_start)
            return;
    }
    uint16_t total;
    memcpy(&total, m_xb1_rx + 5, 2);
    total = std::min<uint16_t>(total, SECONDARY_PICO_XB1_MAX);
    uint16_t const piece = std::min<uint16_t>(total - m_xb1_rx_off, SECONDARY_PICO_XB1_PIECE);
    memcpy(m_xb1_rx_data + m_xb1_rx_off, m_xb1_rx + SECONDARY_PICO_XB1_FROM_HEADER, piece);
    m_xb1_rx_off += piece;
    m_xb1_active = millis();
    if (m_xb1_rx_off < total)
        return;
    GipHeader_t header;
    memcpy(&header, m_xb1_rx + 1, sizeof(header));
    // What came back from the secondary, for the emulated controller to send on. It copies it straight away
    XGIPProtocol &packet = gip_scratch_packet();
    packet.reset();
    packet.setHeader(header);
    packet.setData(m_xb1_rx_data, total);
    m_xb1_done = id;
    m_xb1_rx_off = 0;
    auth_broker.forward_auth_response(ModeXboxOne, &packet);
}

void SecondaryPicoDevice::start_auth(uint8_t mode, AuthRequest &request)
{
    if (m_auth_request || !m_connected || !m_version_checked)
    {
        request.state = AuthRequest::State::Failed;
        return;
    }
    m_auth_request = &request;
    m_auth_mode = mode;
    m_auth_tag++;
    m_auth_sent = false;
    m_auth_started = millis();
}

void SecondaryPicoDevice::abort_auth(AuthRequest &request)
{
    if (m_auth_request == &request)
    {
        m_auth_request = nullptr;
    }
}

void SecondaryPicoDevice::finish_auth(bool ok)
{
    if (!m_auth_request)
        return;
    m_auth_request->state = ok ? AuthRequest::State::Done : AuthRequest::State::Failed;
    m_auth_request = nullptr;
}

bool SecondaryPicoDevice::auth_step(uint32_t now)
{
    if (!m_auth_request)
        return false;
    if (!m_connected || now - m_auth_started > auth_timeout_ms)
    {
        finish_auth(false);
        return false;
    }
    if (!m_auth_sent)
    {
        AuthRequest &request = *m_auth_request;
        bool const set = request.op == AuthRequest::Op::Set;
        uint8_t const len = static_cast<uint8_t>(std::min<uint16_t>(request.len, AuthRequest::MAX_LEN));
        m_auth_tx[0] = SLAVE_CMD_AUTH_REQUEST;
        m_auth_tx[1] = m_auth_tag;
        m_auth_tx[2] = m_auth_mode;
        m_auth_tx[3] = set ? 1 : 0;
        m_auth_tx[4] = request.report_id;
        m_auth_tx[5] = len;
        size_t tx_len = SECONDARY_PICO_AUTH_REQUEST_HEADER;
        if (set)
        {
            memcpy(m_auth_tx + tx_len, request.data, len);
            tx_len += len;
        }
        return start_transfer(Transfer::AuthRequest, m_auth_tx, tx_len, nullptr, 0);
    }
    // Asked every ms until it's done
    if (now == m_auth_last_poll)
        return false;
    m_auth_last_poll = now;
    m_auth_cmd[0] = SLAVE_CMD_AUTH_RESULT;
    memset(m_auth_rx, 0, sizeof(m_auth_rx));
    return start_transfer(Transfer::AuthResult, m_auth_cmd, 1, m_auth_rx, sizeof(m_auth_rx));
}

void SecondaryPicoDevice::auth_result_received()
{
    if (!m_auth_request || m_auth_rx[0] != m_auth_tag)
        return;
    uint8_t const state = m_auth_rx[1];
    if (state == SECONDARY_PICO_AUTH_OK)
    {
        if (m_auth_request->op == AuthRequest::Op::Get)
        {
            uint8_t const len = std::min<uint8_t>(m_auth_rx[2], AuthRequest::MAX_LEN);
            memcpy(m_auth_request->data, m_auth_rx + SECONDARY_PICO_AUTH_RESULT_HEADER, len);
            m_auth_request->len = len;
        }
        finish_auth(true);
    }
    else if (state == SECONDARY_PICO_AUTH_FAILED)
    {
        finish_auth(false);
    }
}

RemoteUsbInterface::RemoteUsbInterface(SecondaryPicoDevice *owner, const uint8_t *entry)
    : UsbHostInterface(0x80 | entry[0], entry[1], owner->m_id), m_owner(owner), m_flags(entry[3])
{
    m_subtype = static_cast<SubType>(entry[2]);
    memcpy(&m_vid, entry + 4, 2);
    memcpy(&m_pid, entry + 6, 2);
    memcpy(&m_hardware_id, entry + 8, 8);
    if (m_subtype == Skylanders)
        m_portal = std::make_unique<ToyPortalLink>();
    still_connected = true;
}

bool RemoteUsbInterface::same_as(const uint8_t *entry) const
{
    uint16_t vid, pid;
    memcpy(&vid, entry + 4, 2);
    memcpy(&pid, entry + 6, 2);
    return entry[0] == remote_dev_addr() && entry[1] == m_interface && entry[2] == m_subtype && entry[3] == m_flags &&
           vid == m_vid && pid == m_pid;
}

std::optional<uint64_t> RemoteUsbInterface::hardware_id() const
{
    if (!(m_flags & SECONDARY_PICO_USB_HARDWARE_ID))
        return std::nullopt;
    return m_hardware_id;
}

void RemoteUsbInterface::set_rumble(uint8_t left, uint8_t right)
{
    if (left == m_rumble_left && right == m_rumble_right)
        return;
    m_rumble_left = left;
    m_rumble_right = right;
    m_owner->remote_output_changed();
}

void RemoteUsbInterface::set_player_led(uint8_t player)
{
    if (player == m_player)
        return;
    m_player = player;
    m_owner->remote_output_changed();
}

bool RemoteUsbInterface::settling() const
{
    // Long enough for the secondary to see the subscription and its value to come back in an event
    return m_subscribed_at && millis() - m_subscribed_at < 100;
}

void SecondaryPicoDevice::rescan(bool first)
{
    for (auto &device : m_usb_devices)
        DeviceManager::instance().add_assignable_device(device);
}

void SecondaryPicoDevice::remote_power_off(uint8_t dev_addr, uint8_t interface)
{
    uint16_t const entry = static_cast<uint16_t>(dev_addr << 8 | interface);
    // A held button repeating it, or the tool, shouldn't queue it twice
    if (std::find(m_usb_power_off.begin(), m_usb_power_off.end(), entry) == m_usb_power_off.end() &&
        m_usb_power_off.size() < SECONDARY_PICO_USB_MAX)
        m_usb_power_off.push_back(entry);
}

void SecondaryPicoDevice::use_led_output(uint8_t pin, bool analog, uint16_t level)
{
    for (auto &led : m_led_pins)
    {
        if (led.pin == pin)
        {
            led.users++;
            return;
        }
    }
    if (m_led_pins.size() >= SECONDARY_PICO_LED_MAX)
        return;
    m_led_pins.push_back({pin, analog, 1, level});
    m_leds_dirty = true;
}

void SecondaryPicoDevice::release_led_output(uint8_t pin)
{
    for (auto it = m_led_pins.begin(); it != m_led_pins.end(); ++it)
    {
        if (it->pin == pin)
        {
            if (!--it->users)
            {
                m_led_pins.erase(it);
                m_leds_dirty = true;
            }
            return;
        }
    }
}

void SecondaryPicoDevice::set_led_output(uint8_t pin, uint16_t level)
{
    for (auto &led : m_led_pins)
    {
        if (led.pin == pin)
        {
            if (led.level != level)
            {
                led.level = level;
                m_leds_dirty = true;
            }
            return;
        }
    }
}

void SecondaryPicoDevice::send_leds()
{
    // Cleared before it is sent so a change during the transfer sends them again
    m_leds_dirty = false;
    m_leds_sent_at = millis();
    m_led_tx[0] = SLAVE_CMD_LED_OUTPUT;
    m_led_tx[1] = m_led_pins.size();
    uint8_t *out = m_led_tx + 2;
    for (const auto &led : m_led_pins)
    {
        out[0] = led.pin;
        out[1] = led.analog;
        memcpy(out + 2, &led.level, 2);
        out += SECONDARY_PICO_LED_ENTRY;
    }
    if (!start_transfer(Transfer::LedOutput, m_led_tx, out - m_led_tx, nullptr, 0))
        m_leds_dirty = true;
}

void SecondaryPicoDevice::usb_subs_reset()
{
    for (size_t i = 0; i < m_usb_subs.size(); i++)
    {
        m_digital_inputs.erase(SECONDARY_PICO_USB_ID_BASE + i);
        m_analog_inputs.erase(SECONDARY_PICO_USB_ID_BASE + i);
    }
    m_usb_subs.clear();
    m_usb_subs_sent = 0;
    m_usb_subs_clear = true;
}

uint16_t SecondaryPicoDevice::remote_value(RemoteUsbInterface &device, uint8_t kind, const proto_Output &output)
{
    UsbSub const sub = {device.remote_dev_addr(), device.interface(),
                        static_cast<uint8_t>((kind << 6) | (output.which_mapping & 0x3F)),
                        static_cast<uint16_t>(output.mapping.keycode)};
    size_t i = 0;
    while (i < m_usb_subs.size() &&
           !(m_usb_subs[i].dev_addr == sub.dev_addr && m_usb_subs[i].interface == sub.interface &&
             m_usb_subs[i].kind_tag == sub.kind_tag && m_usb_subs[i].value == sub.value))
        i++;
    if (i == m_usb_subs.size())
    {
        // Full of ones that are probably no longer read (input detection reads every output of a kind), so
        // start again, and whatever is still read asks again
        if (i == SECONDARY_PICO_USB_SUBS_MAX)
        {
            usb_subs_reset();
            i = 0;
        }
        m_usb_subs.push_back(sub);
        device.m_subscribed_at = millis() | 1;
        return 0;
    }
    uint32_t const id = SECONDARY_PICO_USB_ID_BASE + i;
    if (kind == 1)
    {
        auto it = m_analog_inputs.find(id);
        return it != m_analog_inputs.end() ? it->second : 0;
    }
    auto it = m_digital_inputs.find(id);
    return it != m_digital_inputs.end() && it->second;
}

bool SecondaryPicoDevice::usb_step(uint32_t now)
{
    if (m_usb_reload_at && (int32_t)(now - m_usb_reload_at) >= 0)
    {
        m_usb_reload_at = 0;
        ConfigManager::instance().mark_mode_change_time(now);
        reload();
    }
    if (m_usb_list_due || now - m_usb_list_at > 1000)
    {
        m_usb_list_due = false;
        m_usb_list_at = now;
        memset(rx_buf, 0, SECONDARY_PICO_USB_LIST_SIZE);
        return start_transfer(Transfer::UsbList, m_usb_cmd, 1, rx_buf, SECONDARY_PICO_USB_LIST_SIZE);
    }
    if (m_usb_subs_clear || m_usb_subs_sent < m_usb_subs.size())
    {
        size_t const first = m_usb_subs_clear ? 0 : m_usb_subs_sent;
        size_t const count = m_usb_subs_clear ? 0 : std::min<size_t>(m_usb_subs.size() - first, SECONDARY_PICO_USB_SUBS_PER_WRITE);
        m_usb_tx[0] = SLAVE_CMD_USB_SUBSCRIBE;
        m_usb_tx[1] = first;
        m_usb_tx[2] = count;
        uint8_t *out = m_usb_tx + 3;
        for (size_t i = first; i < first + count; i++, out += SECONDARY_PICO_USB_SUB_ENTRY)
        {
            const UsbSub &sub = m_usb_subs[i];
            out[0] = sub.dev_addr;
            out[1] = sub.interface;
            out[2] = sub.kind_tag;
            memcpy(out + 3, &sub.value, 2);
        }
        return start_transfer(Transfer::UsbSubscribe, m_usb_tx, out - m_usb_tx, nullptr, 0);
    }
    if (!m_usb_power_off.empty())
    {
        m_usb_tx[0] = SLAVE_CMD_USB_POWER_OFF;
        m_usb_tx[1] = m_usb_power_off.front() >> 8;
        m_usb_tx[2] = m_usb_power_off.front() & 0xFF;
        return start_transfer(Transfer::UsbPowerOff, m_usb_tx, 3, nullptr, 0);
    }
    if (m_usb_out_dirty)
    {
        m_usb_out_dirty = false;
        // One a transfer, the others go on the next ones
        for (auto &device : m_usb_devices)
        {
            m_usb_tx[0] = SLAVE_CMD_USB_OUTPUT;
            m_usb_tx[1] = device->remote_dev_addr();
            m_usb_tx[2] = device->interface();
            m_usb_tx[3] = device->m_rumble_left;
            m_usb_tx[4] = device->m_rumble_right;
            m_usb_tx[5] = device->m_player;
            if (!start_transfer(Transfer::UsbOutput, m_usb_tx, 6, nullptr, 0))
            {
                m_usb_out_dirty = true;
                return false;
            }
            wait_idle();
        }
        return false;
    }
    return false;
}

bool SecondaryPicoDevice::portal_step(uint32_t now)
{
    bool any = false;
    for (auto &device : m_usb_devices)
    {
        auto *portal = device->toy_portal();
        if (!portal)
            continue;
        any = true;
        if (const auto *message = m_portal_tx_pending ? nullptr : portal->to_portal.front())
        {
            m_portal_tx[0] = SLAVE_CMD_PORTAL_TO;
            m_portal_tx[1] = device->remote_dev_addr();
            m_portal_tx[2] = device->interface();
            memcpy(m_portal_tx + SECONDARY_PICO_PORTAL_HEADER, message->data, sizeof(message->data));
            portal->to_portal.pop();
            m_portal_tx_pending = true;
        }
        else if (!m_portal_tx_pending && portal->audio.read_g721(m_portal_tx + SECONDARY_PICO_PORTAL_HEADER, SKYLANDERS_MESSAGE_SIZE))
        {
            m_portal_tx[0] = SLAVE_CMD_PORTAL_AUDIO;
            m_portal_tx[1] = device->remote_dev_addr();
            m_portal_tx[2] = device->interface();
            m_portal_tx_pending = true;
        }
    }
    if (!any)
    {
        m_portal_tx_pending = false;
        return false;
    }
    if (m_portal_tx_pending)
        return start_transfer(Transfer::PortalTo, m_portal_tx, sizeof(m_portal_tx), nullptr, 0);
    // Portals say something every 20 to 30ms, and answer within about as long
    if (now - m_portal_last_poll < 4)
        return false;
    m_portal_last_poll = now;
    m_portal_cmd[0] = SLAVE_CMD_PORTAL_FROM;
    m_portal_cmd[1] = m_portal_done;
    memset(m_portal_rx, 0, sizeof(m_portal_rx));
    return start_transfer(Transfer::PortalFrom, m_portal_cmd, sizeof(m_portal_cmd), m_portal_rx, sizeof(m_portal_rx));
}

void SecondaryPicoDevice::portal_received()
{
    if (!m_portal_rx[0] || m_portal_rx[0] == m_portal_done)
        return;
    m_portal_done = m_portal_rx[0];
    for (auto &device : m_usb_devices)
    {
        auto *portal = device->toy_portal();
        if (portal && device->remote_dev_addr() == m_portal_rx[1] && device->interface() == m_portal_rx[2])
        {
            portal->receive(skylanders_message(m_portal_rx + SECONDARY_PICO_PORTAL_HEADER, SKYLANDERS_MESSAGE_SIZE));
        }
    }
}

void SecondaryPicoDevice::usb_list_received()
{
    uint8_t const count = std::min<uint8_t>(rx_buf[0], SECONDARY_PICO_USB_MAX);
    std::vector<std::shared_ptr<RemoteUsbInterface>> devices;
    bool changed = count != m_usb_devices.size();
    for (uint8_t i = 0; i < count; i++)
    {
        const uint8_t *entry = rx_buf + 1 + i * SECONDARY_PICO_USB_ENTRY;
        std::shared_ptr<RemoteUsbInterface> device;
        for (auto &existing : m_usb_devices)
        {
            if (existing->same_as(entry))
            {
                device = existing;
                break;
            }
        }
        if (!device)
        {
            device = std::make_shared<RemoteUsbInterface>(this, entry);
            changed = true;
        }
        devices.push_back(device);
    }
    if (!changed)
        return;
    for (auto &device : m_usb_devices)
    {
        if (std::find(devices.begin(), devices.end(), device) == devices.end())
            device->disconnect();
    }
    m_usb_devices = std::move(devices);
    m_usb_out_dirty = true;
    // As this pico's own USB host does, once things have settled
    m_usb_reload_at = millis() + 200;
}
