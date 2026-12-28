#include <gtest/gtest.h>
#include "devices/bt/hci_watchdog.hpp"

namespace
{
using Action = HciWatchdog::Action;

// Updates every 10ms over [from, to), returning the first action asked for and when
Action run(HciWatchdog &watchdog, bool working, bool pending, uint32_t from, uint32_t to, uint32_t *at = nullptr)
{
    for (uint32_t now = from; now != to; now += 10)
    {
        Action action = watchdog.update(working, pending, now);
        if (action != Action::None)
        {
            if (at)
                *at = now;
            return action;
        }
    }
    return Action::None;
}
} // namespace

TEST(HciWatchdog, IgnoresCommandsThatAreAnswered)
{
    HciWatchdog watchdog;
    for (uint32_t now = 0; now < 60000; now += 1000)
    {
        EXPECT_EQ(run(watchdog, true, true, now, now + 990), Action::None);
        EXPECT_EQ(watchdog.update(true, false, now + 990), Action::None);
    }
}

TEST(HciWatchdog, RestartsOnceWhenACommandIsNeverAnswered)
{
    HciWatchdog watchdog;
    uint32_t at = 0;
    EXPECT_EQ(run(watchdog, true, true, 1000, 10000, &at), Action::Restart);
    EXPECT_EQ(at, 1000 + HciWatchdog::ANSWER_MS);
    // powering off and starting up, then fine
    EXPECT_EQ(run(watchdog, false, true, at + 10, at + 2010), Action::None);
    EXPECT_EQ(run(watchdog, true, false, at + 2010, at + 60010), Action::None);
    EXPECT_EQ(run(watchdog, false, false, at + 60010, at + 120010), Action::None);
}

TEST(HciWatchdog, KeepsAskingForARebootWhenTheRestartFails)
{
    HciWatchdog watchdog;
    uint32_t at = 0;
    ASSERT_EQ(run(watchdog, true, true, 1000, 10000, &at), Action::Restart);
    uint32_t reboot_at = 0;
    EXPECT_EQ(run(watchdog, false, true, at + 10, at + 20010, &reboot_at), Action::Reboot);
    EXPECT_EQ(reboot_at, at + HciWatchdog::RESTART_MS);
    EXPECT_EQ(watchdog.update(false, true, reboot_at + 10), Action::Reboot);
    // came back while the reboot was held off
    EXPECT_EQ(watchdog.update(true, false, reboot_at + 20), Action::None);
    EXPECT_EQ(watchdog.update(false, false, reboot_at + 30), Action::None);
}

TEST(HciWatchdog, NeverRebootsWhenHciHasNotHung)
{
    // eg waiting for a USB adapter, or a CYW43 that didn't start after a reboot: no reboot loop
    HciWatchdog watchdog;
    EXPECT_EQ(run(watchdog, false, true, 0, 60000), Action::None);
}

TEST(HciWatchdog, StartsOverAfterWeWereStopped)
{
    HciWatchdog watchdog;
    EXPECT_EQ(watchdog.update(true, true, 1000), Action::None);
    EXPECT_EQ(watchdog.update(true, true, 9000), Action::None);
    uint32_t at = 0;
    EXPECT_EQ(run(watchdog, true, true, 9010, 20000, &at), Action::Restart);
    EXPECT_EQ(at, 9000 + HciWatchdog::ANSWER_MS);
}

TEST(HciWatchdog, TurningBluetoothOffForgetsTheHang)
{
    HciWatchdog watchdog;
    ASSERT_EQ(run(watchdog, true, true, 1000, 10000), Action::Restart);
    watchdog.reset();
    EXPECT_EQ(run(watchdog, false, true, 3010, 60010), Action::None);
}

TEST(HciWatchdog, SurvivesTheClockWrapping)
{
    HciWatchdog watchdog;
    const uint32_t start = 0u - 1000;
    uint32_t at = 0;
    EXPECT_EQ(run(watchdog, true, true, start, start + 5000, &at), Action::Restart);
    EXPECT_EQ(at, start + HciWatchdog::ANSWER_MS);
}
