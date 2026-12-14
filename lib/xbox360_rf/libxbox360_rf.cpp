#include "libxbox360_rf.hpp"
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "xbox360_rf.pio.h"

// Commands are 10 bits, MSB first
#define RF_FAT_LED_INIT 0x084
#define RF_SLIM_START 0x012
#define RF_BOOT_ANIM 0x085
#define RF_SYNC 0x004
// Hands the ring back to the module after LED commands took it over (RFBoardPico's CMD_LED_CLEAR_OVERRIDE)
#define RF_LED_CLEAR_OVERRIDE 0x090
// The quadrant LEDs, ORed with a bit per quadrant (bit 0 top left, 1 top right, 2 bottom left, 3 bottom right)
#define RF_LED_GREEN 0x0A0
#define RF_LED_RED 0x0B0
// On the slim module RF_LED_RED's bits pick power LED modes instead, as it has no red quadrants. This one
// lights it red.
#define RF_SLIM_POWER_RED 0x08
#define RF_COMMAND_BITS 10
// The slim module needs this long after each falling edge before the data changes
#define RF_SLIM_HOLD_US 1000
// The module needs time to come up after power on before it accepts commands
#define RF_POWER_ON_DELAY_MS 1000

Xbox360Rf::Xbox360Rf(uint8_t data_pin, uint8_t clock_pin, bool slim) : m_data_pin(data_pin), m_clock_pin(clock_pin), m_slim(slim)
{
}

bool Xbox360Rf::begin(bool init)
{
    uint base = m_data_pin < m_clock_pin ? m_data_pin : m_clock_pin;
    uint count = (m_data_pin < m_clock_pin ? m_clock_pin - m_data_pin : m_data_pin - m_clock_pin) + 1;
    if (!pio_claim_free_sm_and_add_program_for_gpio_range(&xbox360_rf_program, &m_pio, &m_sm, &m_offset, base, count, true))
    {
        printf("xbox360 rf: no free PIO state machine\r\n");
        m_pio = nullptr;
        return false;
    }
    xbox360_rf_program_init(m_pio, m_sm, m_offset, m_data_pin, m_clock_pin, m_slim ? RF_SLIM_HOLD_US : 0);
    m_head = 0;
    m_count = 0;
    m_sending = false;
    m_timed_out = false;
    m_initialised = false;
    m_animating = false;
    m_syncing = false;
    // init clears the LEDs
    m_sent_green = 0;
    m_sent_red = 0;
    m_next_at = to_ms_since_boot(get_absolute_time()) + RF_POWER_ON_DELAY_MS;
    if (init)
    {
        send_init();
    }
    return true;
}

void Xbox360Rf::end()
{
    if (!m_pio)
    {
        return;
    }
    pio_sm_set_enabled(m_pio, m_sm, false);
    pio_remove_program_and_unclaim_sm(&xbox360_rf_program, m_pio, m_sm, m_offset);
    gpio_init(m_data_pin);
    gpio_init(m_clock_pin);
    m_pio = nullptr;
}

void Xbox360Rf::send_init()
{
    m_leds_touched = false;
    // init clears the LEDs, so they're sent again after it
    m_sent_green = 0;
    m_sent_red = 0;
    m_initialised = false;
    // Some slim boards (X821257, a 360 S board) only light the ring after the original module's LED init, while
    // still needing slim timing and the slim sync, so slim modules get both inits
    queue(RF_FAT_LED_INIT, RF_COMMAND_BITS);
    if (m_slim)
    {
        queue(RF_SLIM_START, RF_COMMAND_BITS);
    }
    // Only these two: RFBoardPico also sends its orientation command (0x010) here, which broke
    // controller pairing
    queue(RF_BOOT_ANIM, RF_COMMAND_BITS);
}

void Xbox360Rf::send_sync()
{
    for (uint8_t i = 0; i < m_count; i++)
    {
        if (m_queue[(m_head + i) % QUEUE_SIZE].bits == RF_SYNC)
        {
            return;
        }
    }
    // Once it has had an LED command the module leaves the ring to us and no longer spins it while syncing
    // (X821257 still bound, but showed nothing). Hand the ring back so it shows its own spin, and hold our
    // LEDs off until a controller links or the sync is over.
    if (m_leds_touched)
    {
        queue(RF_LED_CLEAR_OVERRIDE, RF_COMMAND_BITS);
        m_leds_touched = false;
        m_sent_green = 0;
        m_sent_red = 0;
    }
    m_syncing = true;
    m_sync_until = to_ms_since_boot(get_absolute_time()) + SYNC_MS;
    m_sync_green = m_green;
    if (m_slim)
    {
        // Radio on again right before binding: X821257 seems to drop the one sent during init (sent while it's
        // powering up the front panel / animating), and only binds once it has taken it
        queue(RF_SLIM_START, RF_COMMAND_BITS);
    }
    queue(RF_SYNC, RF_COMMAND_BITS);
}

void Xbox360Rf::end_sync()
{
    m_syncing = false;
}

void Xbox360Rf::set_leds(uint8_t green, uint8_t red)
{
    m_green = green & 0x0F;
    if (m_slim)
    {
        // only red's first bit means anything here, and it's the power LED
        m_red = red & 1 ? RF_SLIM_POWER_RED : 0;
    }
    else
    {
        m_red = red & 0x0F;
    }
}

void Xbox360Rf::queue(uint16_t bits, uint8_t count)
{
    if (m_count == QUEUE_SIZE)
    {
        return;
    }
    m_queue[(m_head + m_count) % QUEUE_SIZE] = {bits, count};
    m_count++;
}

bool Xbox360Rf::idle()
{
    // back at the first pull with nothing left to send
    return pio_sm_is_tx_fifo_empty(m_pio, m_sm) && pio_sm_get_pc(m_pio, m_sm) == m_offset;
}

void Xbox360Rf::reset_sm()
{
    pio_sm_set_enabled(m_pio, m_sm, false);
    pio_sm_clear_fifos(m_pio, m_sm);
    pio_sm_restart(m_pio, m_sm);
    pio_sm_exec(m_pio, m_sm, pio_encode_set(pio_pins, 1));
    pio_sm_exec(m_pio, m_sm, pio_encode_set(pio_pindirs, 0));
    // restore the hold time stashed in ISR
    pio_sm_put(m_pio, m_sm, m_slim ? RF_SLIM_HOLD_US : 0);
    pio_sm_exec(m_pio, m_sm, pio_encode_pull(false, true));
    pio_sm_exec(m_pio, m_sm, pio_encode_mov(pio_isr, pio_osr));
    pio_sm_exec(m_pio, m_sm, pio_encode_jmp(m_offset));
    pio_sm_set_enabled(m_pio, m_sm, true);
}

void Xbox360Rf::tick()
{
    if (!m_pio)
    {
        return;
    }
    uint32_t now = to_ms_since_boot(get_absolute_time());
    if (m_sending)
    {
        if (idle())
        {
            m_sending = false;
            if (m_timed_out)
            {
                printf("xbox360 rf: module clocking again\r\n");
                m_timed_out = false;
            }
            if (!m_current_led)
            {
                // which init / sync commands the module clocked in, and when
                printf("xbox360 rf: sent %03x @%lu\r\n", m_current.bits, (unsigned long)now);
                if (m_current.bits == RF_BOOT_ANIM)
                {
                    m_initialised = true;
                    // an LED command cuts the animation short, eg a controller that linked before init
                    m_leds_at = now + BOOT_ANIM_MS;
                    m_animating = true;
                }
            }
            m_next_at = now + m_gap_ms;
        }
        else if (now - m_sent_at > COMMAND_TIMEOUT_MS)
        {
            if (!m_timed_out)
            {
                printf("xbox360 rf: module not clocking, retrying\r\n");
                m_timed_out = true;
                m_timed_out_at = now;
            }
            reset_sm();
            m_sending = false;
            m_next_at = now + COMMAND_GAP_MS;
            if (m_initialised && now - m_timed_out_at > REINIT_AFTER_MS)
            {
                // silent this long, it most likely lost power and needs init again
                m_initialised = false;
            }
            if (!m_initialised)
            {
                // Still powering up (or back from losing power): a module that missed its init ignores sync and
                // leaves the ring dark, so start over with init rather than dropping it
                m_head = 0;
                m_count = 0;
                send_init();
            }
            else if (m_current_led)
            {
                // send the LED state again. Not init: that replays the boot animation and can drop linked pads
                m_sent_green = 0xFF;
                m_sent_red = 0xFF;
            }
            else if (m_count < QUEUE_SIZE)
            {
                // put the command back in front of the queue
                m_head = (m_head + QUEUE_SIZE - 1) % QUEUE_SIZE;
                m_queue[m_head] = m_current;
                m_count++;
            }
        }
        return;
    }
    if ((int32_t)(now - m_next_at) < 0)
    {
        return;
    }
    if (m_animating && (int32_t)(now - m_leds_at) >= 0)
    {
        m_animating = false;
    }
    // a controller linking (or leaving) ends the sync's hold on the LEDs
    if (m_syncing && ((int32_t)(now - m_sync_until) >= 0 || m_green != m_sync_green))
    {
        m_syncing = false;
    }
    if (m_count)
    {
        Command cmd = m_queue[m_head];
        m_head = (m_head + 1) % QUEUE_SIZE;
        m_count--;
        start(cmd.bits, cmd.count, now, false);
    }
    else if (!m_initialised || m_animating || m_syncing)
    {
        // not inited yet (LED commands before init are lost), the boot animation is still playing, or the
        // module is showing its own sync spin
    }
    else if (m_green != m_sent_green)
    {
        m_sent_green = m_green;
        start(RF_LED_GREEN | m_green, RF_COMMAND_BITS, now, true);
    }
    else if (m_red != m_sent_red)
    {
        m_sent_red = m_red;
        start(RF_LED_RED | m_red, RF_COMMAND_BITS, now, true);
    }
}

void Xbox360Rf::start(uint16_t cmd_bits, uint8_t cmd_count, uint32_t now, bool led)
{
    uint32_t bits = cmd_bits;
    uint8_t count = cmd_count;
    m_current = {cmd_bits, cmd_count};
    m_current_led = led;
    if (led)
    {
        m_leds_touched = true;
    }
    // LED commands are framed like every other command (10 bits, then the usual gap). They used to get an
    // extra clock holding the last bit and a 1ms gap, as RFBoardPico chains them, but after one of those
    // X821257 stopped taking sync
    m_gap_ms = COMMAND_GAP_MS;
    if (m_slim && cmd_bits == RF_SYNC)
    {
        // the slim module needs data held high for one more clock after sync
        bits = (bits << 1) | 1;
        count++;
    }
    pio_sm_put(m_pio, m_sm, count - 1);
    pio_sm_put(m_pio, m_sm, bits << (32 - count));
    m_sending = true;
    m_sent_at = now;
}
