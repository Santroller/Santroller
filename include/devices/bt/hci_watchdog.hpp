#pragma once
#include <stdint.h>

// Notices when the bluetooth controller stops answering. Every HCI command is answered within milliseconds, and
// BTstack sends nothing more until it is, so one left unanswered means nothing works until HCI is restarted:
// scans find nothing, and controllers can't connect or be disconnected.
class HciWatchdog
{
public:
    enum class Action
    {
        None,
        // Power HCI off and on again. Returned once per hang
        Restart,
        // HCI didn't come back, so only a reboot (which power cycles a CYW43) is left. Returned until it does,
        // so it can be held off
        Reboot,
    };
    static constexpr uint32_t ANSWER_MS = 2000;
    // BTstack takes up to a second to give up on powering off, then has to start up again
    static constexpr uint32_t RESTART_MS = 8000;
    // We were stopped ourselves (a flash write, a debugger), so an answer may be waiting to be read
    static constexpr uint32_t STALL_MS = 500;

    // working: HCI is up and running. command_pending: a command hasn't been answered yet
    Action update(bool working, bool command_pending, uint32_t now)
    {
        const bool stalled = m_updated && now - m_last_update >= STALL_MS;
        m_updated = true;
        m_last_update = now;
        if (stalled)
        {
            m_since = now;
        }
        if (working)
        {
            m_restarting = false;
            if (!command_pending)
            {
                m_waiting = false;
                return Action::None;
            }
            if (!m_waiting)
            {
                m_waiting = true;
                m_since = now;
            }
            if (now - m_since < ANSWER_MS)
            {
                return Action::None;
            }
            m_waiting = false;
            m_restarting = true;
            m_since = now;
            return Action::Restart;
        }
        m_waiting = false;
        return m_restarting && now - m_since >= RESTART_MS ? Action::Reboot : Action::None;
    }

    // Bluetooth was turned off on purpose
    void reset() { *this = HciWatchdog(); }

private:
    bool m_updated = false;
    bool m_waiting = false;
    bool m_restarting = false;
    uint32_t m_last_update = 0;
    uint32_t m_since = 0;
};
