#pragma once
#include <stdint.h>
#include "config.pb.h"
#include <stdio.h>
#include "base.hpp"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "class/midi/midi.h"
#include "protocols/controller_reports.hpp"
#include "protocols/midi_input.hpp"
#include "protocols/midi_output.hpp"
#include <memory>
#include <vector>

struct MidiBufferConfig
{
    uint8_t *rx_ff_buf = nullptr;
    uint16_t rx_ff_bufsize = 0;
    uint8_t *m_ep_in_buf = nullptr;
    uint8_t *tx_ff_buf = nullptr;
    uint16_t tx_ff_bufsize = 0;
    uint8_t *m_ep_out_buf = nullptr;
    uint8_t max_cables = 1;
};

template <uint16_t RX_SIZE = 64, uint16_t TX_SIZE = 0, uint16_t EP_SIZE = 64, uint8_t MAX_CABLES = 1>
struct MidiStaticBuffers
{
    uint8_t rx_ff_buf[RX_SIZE > 0 ? RX_SIZE : 1];
    CFG_TUSB_MEM_ALIGN uint8_t ep_in_buf[EP_SIZE > 0 ? EP_SIZE : 1];
    uint8_t tx_ff_buf[TX_SIZE > 0 ? TX_SIZE : 1];
    CFG_TUSB_MEM_ALIGN uint8_t ep_out_buf[TX_SIZE > 0 ? EP_SIZE : 1];

    MidiBufferConfig config()
    {
        MidiBufferConfig cfg;
        cfg.rx_ff_buf = RX_SIZE > 0 ? rx_ff_buf : nullptr;
        cfg.rx_ff_bufsize = RX_SIZE;
        cfg.m_ep_in_buf = RX_SIZE > 0 ? ep_in_buf : nullptr;
        cfg.tx_ff_buf = TX_SIZE > 0 ? tx_ff_buf : nullptr;
        cfg.tx_ff_bufsize = TX_SIZE;
        cfg.m_ep_out_buf = TX_SIZE > 0 ? ep_out_buf : nullptr;
        cfg.max_cables = MAX_CABLES;
        return cfg;
    }
};

class MidiDevice : public Device
{
    friend class MidiHost;

public:
    MidiDevice(const DeviceReloadState *state, uint16_t id, bool usbBased, const MidiBufferConfig &buffer_config);
    virtual ~MidiDevice();
    void init_buffers(const MidiBufferConfig &buffer_config);
    void process_midi_data(uint8_t *data, uint16_t len);
    virtual void update(bool full_poll, bool send_events);
    void rescan(bool first);
    bool consume_midi_note_event(uint8_t channel, uint8_t note, uint16_t &sequence, uint16_t &velocity);
    bool peek_midi_note_event(uint8_t channel, uint8_t note, uint16_t &sequence, uint16_t &velocity) const;
    uint8_t read_midi_note(uint8_t channel, uint8_t note) const;
    bool is_midi_note_pressed(uint8_t channel, uint8_t note) const;
    uint16_t read_midi_control_change(uint8_t channel, uint8_t cc);
    // 14 bit, 0 - 16383 with MIDI_PITCH_BEND_CENTER at rest
    uint16_t read_midi_pitch_bend(uint8_t channel);
    bool read_pro_guitar_button(proto_ProGuitarMidiButtonType button);
    uint16_t read_pro_guitar_axis(proto_ProGuitarAxisType axis);
    bool has_midi_channel(uint8_t channel) { return m_midi.has_midi_channel(channel); }
    // Everything parsed from what this device received
    const MidiInput &midi_state() const { return m_midi; }
    bool has_any_midi_channel() const
    {
        for (int i = 0; i < 18; i++)
        {
            if (m_midi.has_midi_channel(i))
                return true;
        }
        return false;
    }
    // Every complete message received from now on, for MIDI passthroughs. Only kept once something asks for it
    const MidiMessageRing &raw_messages();
    bool is_assignable() const override { return true; }
    bool is_midi_device() const override { return true; }
    static constexpr DeviceSlotKind SLOT_KIND = DeviceSlotKind::MIDI;
    static bool is_instance(const Device &device) { return device.is_midi_device(); }
    void save_reload_state(DeviceReloadState &state) const override;

protected:
    virtual bool mark_channel_seen(uint8_t channel);
    // For a channel the device always sends on, so its slot exists from the start. Otherwise the reload
    // from first seeing it eats that first message
    void preset_channel_seen(uint8_t channel) { m_midi.set_channel_seen(channel); }
    // Whether data arrives as 4 byte USB MIDI packets rather than a plain MIDI byte stream
    void set_usb_packets(bool usb_packets) { m_midi.set_usb_packets(usb_packets); }
    // For a device that makes up MIDI from something else: whether a passthrough is reading what it sends,
    // and adding a message to that, bypassing the parser
    bool raw_messages_wanted() const { return m_raw != nullptr; }
    void emit_raw(const uint8_t *data, uint8_t size);

private:
    // Endpoint stream
    struct
    {
        tu_edpt_stream_t tx;
        tu_edpt_stream_t rx;
    } ep_stream;

    // Parser and state for everything received
    MidiInput m_midi;
    std::unique_ptr<MidiMessageRing> m_raw;
    bool usbBased;
};
