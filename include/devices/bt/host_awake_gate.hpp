#pragma once
#include <stdint.h>

// Decides whether controllers may connect over bluetooth when they're only wanted while the USB host is on
// (BluetoothDevice.onlyWhileHostAwake).
//
// A 360 in standby is only told apart by it turning off the player LED of a pad we emulate, and dropping the
// controllers can take that pad away with it. So once standby has closed the gate it stays closed until the
// host shows it's on, by lighting a player LED or resetting the bus, rather than when standby is no longer seen.
class HostAwakeGate
{
public:
    // Rides out us enumerating again (a controller connecting can cause it) and a host that is slow to do so
    static constexpr uint32_t GRACE_MS = 3000;
    // Longer than a scan for new controllers, so one can be paired while the host is off
    static constexpr uint32_t PAIRING_MS = 30000;

    // bus_active: a host is there and sending frames. standby: it's a 360 in standby. player_lit: it has a
    // player LED on. host_resets: how many times the host has started the bus again by itself.
    // Returns whether controllers may connect.
    bool update(bool bus_active, bool standby, bool player_lit, uint32_t host_resets, uint32_t now)
    {
        if (!m_started)
        {
            m_started = true;
            m_awake_at = now;
            m_host_resets = host_resets;
        }
        if (player_lit || host_resets != m_host_resets)
        {
            m_standby_latched = false;
        }
        m_host_resets = host_resets;

        if (bus_active && !standby && !m_standby_latched)
        {
            m_awake_at = now;
            m_open = true;
        }
        else if (now - m_awake_at >= GRACE_MS)
        {
            m_open = false;
            m_standby_latched |= standby;
        }
        if (m_pairing && now - m_pairing_at >= PAIRING_MS)
        {
            m_pairing = false;
        }
        return m_open || m_pairing;
    }

    // Someone asked to pair a controller, so let it in for a while whatever the host is doing. It also gets
    // controllers back in if a host turned on without us noticing
    void pairing_started(uint32_t now)
    {
        m_pairing = true;
        m_pairing_at = now;
        m_standby_latched = false;
    }

private:
    bool m_started = false;
    bool m_open = true;
    bool m_standby_latched = false;
    bool m_pairing = false;
    uint32_t m_awake_at = 0;
    uint32_t m_pairing_at = 0;
    uint32_t m_host_resets = 0;
};
