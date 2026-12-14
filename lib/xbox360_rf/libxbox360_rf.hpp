#pragma once
#include <stdint.h>
#include "hardware/pio.h"

// Fat (original) and Slim 360 RF modules use the same module-clocked 2 wire bus,
// but the slim module needs a different init command, a hold time after each
// falling edge, and an extra trailing bit on sync.
class Xbox360Rf
{
public:
    Xbox360Rf(uint8_t data_pin, uint8_t clock_pin, bool slim);
    // init: send init after the power on delay, otherwise the caller calls send_init when it's ready
    bool begin(bool init = true);
    void end();
    void send_init();
    void send_sync();
    // A controller linked, so the sync is over: our LEDs go back on
    void end_sync();
    // The ring's quadrant LEDs, a bit per quadrant: bit 0 top left, 1 top right, 2 bottom left, 3 bottom
    // right. Only the latest state is sent, once queued commands are out of the way, and nothing is sent
    // until it first changes, so the module's own animations show until something drives the LEDs. The
    // slim module has no red quadrants, so there red's bit 0 lights the power LED red and the rest are ignored.
    void set_leds(uint8_t green, uint8_t red);
    // Feed queued commands to the state machine, call regularly from the main loop
    void tick();

private:
    struct Command
    {
        uint16_t bits;
        uint8_t count;
    };
    void queue(uint16_t bits, uint8_t count);
    void start(uint16_t bits, uint8_t count, uint32_t now, bool led);
    bool idle();
    void reset_sm();

    // room for the slim init (3 commands) plus a sync (radio on, sync)
    static constexpr uint8_t QUEUE_SIZE = 8;
    // gap between commands, as used by both reference implementations
    static constexpr uint32_t COMMAND_GAP_MS = 50;
    // nothing clocking the bus (module missing / unpowered): give the command up and retry it, or init
    // again if the module hasn't taken its init yet
    static constexpr uint32_t COMMAND_TIMEOUT_MS = 500;
    // how long the boot animation plays, held clear of LED commands. Roughly what a console shows; untimed
    static constexpr uint32_t BOOT_ANIM_MS = 2000;
    // a module that has stopped clocking this long after its init is treated as having lost power
    static constexpr uint32_t REINIT_AFTER_MS = 3000;

    uint8_t m_data_pin;
    uint8_t m_clock_pin;
    bool m_slim;
    PIO m_pio = nullptr;
    uint m_sm = 0;
    uint m_offset = 0;
    Command m_queue[QUEUE_SIZE];
    uint8_t m_head = 0;
    uint8_t m_count = 0;
    bool m_sending = false;
    // a command timed out, reported once until the module clocks again
    bool m_timed_out = false;
    uint32_t m_timed_out_at = 0;
    // the module has clocked its whole init
    bool m_initialised = false;
    // no LED commands before this, see BOOT_ANIM_MS
    uint32_t m_leds_at = 0;
    bool m_animating = false;
    // while a sync looks for a controller the module spins the ring and our LEDs are held, see send_sync.
    // Ends early when a controller links; roughly a 360's sync, untimed
    static constexpr uint32_t SYNC_MS = 20000;
    bool m_syncing = false;
    // an LED command went out since init, after which the module leaves the ring (and its sync spin) to us
    bool m_leds_touched = false;
    uint32_t m_sync_until = 0;
    uint8_t m_sync_green = 0;
    // the command being sent, to retry it if it times out
    Command m_current = {};
    bool m_current_led = false;
    uint32_t m_sent_at = 0;
    uint32_t m_next_at = 0;
    uint32_t m_gap_ms = COMMAND_GAP_MS;
    uint8_t m_green = 0;
    uint8_t m_red = 0;
    uint8_t m_sent_green = 0;
    uint8_t m_sent_red = 0;
};
