#pragma once

#include "common/tusb_common.h"
#include "device/usbd.h"
#include "devices/usb/host/xone_host.h"
#include "device.hpp"
#include "protocols/xbox_one.hpp"
#include "protocols/toy_portal.hpp"

#ifndef CFG_TUD_XONE_EPSIZE
#define CFG_TUD_XONE_EPSIZE 64
#endif

typedef enum
{
    EMU_READY_ANNOUNCE,
    EMU_WAIT,
    EMU_SEND_DESCRIPTOR,
    EMU_SETUP_AUTH,
    EMU_AUTH_DONE,
    EMU_NOT_READY
} XboxOneDriverState;

typedef struct
{
    uint8_t report[CFG_TUD_XONE_RX_BUFSIZE];
    uint16_t len;
} report_queue_t;

class XboxOneGamepadDevice : public UsbDevice
{
public:
    ~XboxOneGamepadDevice();
    XboxOneGamepadDevice();
    void initialize();
    void process(bool full_poll, bool send_events);
    uint8_t interface_count() const override { return portal_audio() ? 2 : 1; }
    size_t compatible_section_descriptor(uint8_t *desc, size_t remaining);
    size_t config_descriptor(uint8_t *desc, size_t remaining);
    size_t device_name(uint8_t idx, char *desc);
    void device_descriptor(tusb_desc_device_t *desc);
    bool interrupt_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    bool control_transfer(uint8_t stage, tusb_control_request_t const *request);
    void process_report_queue(uint32_t now);
    bool send_xbone_usb(uint8_t const *report, uint16_t report_size);
    void queue_xbone_report(void *report, uint16_t report_size);
    void send_report_from_controller(XGIPProtocol *report);
    uint16_t open(tusb_desc_interface_t const *itf_desc, uint16_t max_len);
    void set_ack_wait();
    bool is_legacy_adapter() const { return m_is_legacy_adapter; }
    // Works out what to announce as from the profiles a config has loaded. Returns true when the console
    // has to enumerate the device again to see it
    bool update_identity();
    uint8_t m_epin;
    uint8_t m_epout;

    CFG_TUSB_MEM_ALIGN uint8_t epin_buf[CFG_TUD_XONE_TX_BUFSIZE];
    CFG_TUSB_MEM_ALIGN uint8_t epout_buf[CFG_TUD_XONE_RX_BUFSIZE];

private:
    bool m_is_legacy_adapter = false;
    bool m_identity_set = false;
    SubType m_native_subtype = SubType_Gamepad;
    // Cleared while the identity is kept for want of something to authenticate, and the profile that would
    // report is a different type, so its inputs aren't sent in the wrong format
    bool m_player_matches_identity = true;
    // The profiles that report, leaving out auth holders and, for RB4, non-instruments.
    size_t players(Profile **out, size_t max, bool instruments_only = false) const;
    uint8_t last_report[CFG_TUD_XONE_RX_BUFSIZE] = {};
    uint8_t last_report_counter;
    uint32_t keep_alive_timer;
    uint8_t global_sequence;
    uint8_t security_sequence;
    bool auth_completed = false;
    bool xb1_guide_pressed = false;
    bool xb1_share_pressed = false;
    uint8_t xbone_led_mode;

    bool waiting_ack = false;
    uint32_t waiting_ack_timeout = 0;
    uint32_t timer_wait_for_announce;
    bool xbox_one_powered_on = false;
    // The auth handler last seen, by AuthBroker::handler_generation (it changes when the signer does)
    uint32_t auth_handler_generation = 0;
    // Hosts that never authenticate (eg a PC) would otherwise leave us in EMU_SETUP_AUTH forever
    static constexpr uint32_t AUTH_START_TIMEOUT = 5000;
    uint32_t auth_setup_time = 0;
    bool auth_packet_seen = false;
    uint8_t report_led_mode;
    uint8_t report_led_brightness;
    uint16_t input_report_length = 0;

    XGIPProtocol outgoingXGIP;
    XGIPProtocol incomingXGIP;
    // Reassembles fragmented messages, so packets arriving between fragments can't disturb them
    XGIPProtocol incomingChunkXGIP;
    // Check report queue every 35 milliseconds
    uint32_t m_last_report_queue = 0;

    static constexpr size_t REPORT_QUEUE_CAPACITY = 8;
    report_queue_t report_queue[REPORT_QUEUE_CAPACITY];
    uint8_t report_queue_head = 0;
    uint8_t report_queue_count = 0;

    static constexpr size_t MAX_LEGACY_PLAYERS = 4;
    uint8_t legacy_last_report[MAX_LEGACY_PLAYERS][14] = {};
    bool legacy_report_valid[MAX_LEGACY_PLAYERS] = {};
    uint8_t legacy_report_counter[MAX_LEGACY_PLAYERS] = {};
    bool legacy_connected[MAX_LEGACY_PLAYERS] = {};
    // The profile subtype each slot was announced as, so a slot changing between GH and RB is announced again
    SubType legacy_subtypes[MAX_LEGACY_PLAYERS] = {};
    bool legacy_guide_pressed[MAX_LEGACY_PLAYERS] = {};
    size_t legacy_poll_start_player = 0;
    // RB4 requests device info whenever it gains focus, and the console quiesces devices whenever focus changes.
    // With the gamepad descriptor, the input report uses the legacy adapter layout while it is set and the standard
    // gamepad layout otherwise
    bool legacy_game_active = false;
    // GH7 output selects guitar input until QUIESCE returns the adapter to gamepad navigation.
    bool legacy_ghl_active = false;
    // The descriptor has Windows.Xbox.Input.Gamepad (Config.xboxOneLegacyAdapterGamepadSupport)
    bool legacy_gamepad() const;
    // Input uses the legacy adapter layout, and device info and disconnects are sent
    bool legacy_wla_layout() const { return !legacy_ghl_active && (legacy_game_active || !legacy_gamepad()); }
    // The 0x21 report has nothing to say which player it's from, so there can only be one Guitar Hero Live guitar
    uint8_t legacy_ghl_last_report[sizeof(XboxOneGHLGuitar_Data_t)] = {};
    bool legacy_ghl_report_valid = false;
    bool legacy_ghl_navigation_pending = false;

    void send_legacy_device_info(uint8_t user_index, SubType subtype);
    void send_legacy_disconnection(uint8_t user_index);
    bool send_legacy_ghl_report(uint8_t (&profile_buf)[sizeof(XboxOneRockBandGuitar_Data_t)], uint8_t &counter, bool ghl_navigation);
    void process_legacy_adapter(bool full_poll, bool send_events);
    void process_auth_device_connection(uint32_t now);
    // Toy portals: messages go straight between the game and a portal on the USB host
    bool is_portal() const { return !m_is_legacy_adapter && is_toy_portal(subtype); }
    void send_portal_message();
    uint8_t portal_sequence = 1;
    // The portal's speaker, on an interface of its own with isochronous endpoints. The USB hub output has none of
    // those, so a portal there is the kind without a speaker
    bool portal_audio() const { return m_native_port && is_portal() && subtype == Skylanders; }
    bool portal_audio_xfer(uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
    void set_portal_audio_streaming(bool streaming);
    void queue_audio_control(const uint8_t *data, uint8_t len);
    bool m_native_port = true;
    bool m_audio_streaming = false;
    uint8_t m_audio_control_sequence = 1;
    uint8_t m_audio_epin = 0;
    uint8_t m_audio_epout = 0;
    CFG_TUSB_MEM_ALIGN uint8_t m_audio_buf[SKYLANDERS_GIP_AUDIO_EP_SIZE];
    // Wheels answer the console's capability query, and send their capabilities unasked once a little
    // after an app starts or exits, as some games (Wreckfest) never ask
    void queue_wheel_capabilities();
    static constexpr uint32_t WHEEL_CAPABILITIES_DELAY = 2000;
    uint8_t wheel_capabilities_sequence = 1;
    bool wheel_capabilities_due = false;
    uint32_t wheel_app_event_time = 0;

    XboxOneDriverState xboneDriverState = EMU_NOT_READY;
};