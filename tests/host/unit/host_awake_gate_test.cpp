#include <gtest/gtest.h>
#include "devices/bt/host_awake_gate.hpp"

namespace
{
constexpr uint32_t GRACE = HostAwakeGate::GRACE_MS;

struct Host
{
    bool bus = false;
    bool standby = false;
    bool lit = false;
    uint32_t resets = 0;
};

bool update(HostAwakeGate &gate, const Host &host, uint32_t now)
{
    return gate.update(host.bus, host.standby, host.lit, host.resets, now);
}

const Host ON = {true, false, true, 0};
const Host OFF = {};
const Host STANDBY = {true, true, false, 0};
// In standby, but with no emulated pad left to see it through
const Host NO_PAD = {true, false, false, 0};
} // namespace

TEST(HostAwakeGate, ClosesWhenNoHostTurnsUp)
{
    HostAwakeGate gate;
    EXPECT_TRUE(update(gate, OFF, 100));
    EXPECT_TRUE(update(gate, OFF, 100 + GRACE - 1));
    EXPECT_FALSE(update(gate, OFF, 100 + GRACE));
    EXPECT_TRUE(update(gate, ON, 100 + GRACE + 1));
}

TEST(HostAwakeGate, RidesOutEnumeratingAgain)
{
    HostAwakeGate gate;
    EXPECT_TRUE(update(gate, ON, 10000));
    EXPECT_TRUE(update(gate, OFF, 10010));
    EXPECT_TRUE(update(gate, OFF, 10300));
    EXPECT_TRUE(update(gate, NO_PAD, 11000));
    // and the grace period starts over
    EXPECT_TRUE(update(gate, OFF, 11000 + GRACE - 1));
}

TEST(HostAwakeGate, StaysClosedInStandbyOnceThePadIsGone)
{
    HostAwakeGate gate;
    EXPECT_TRUE(update(gate, ON, 1000));
    EXPECT_FALSE(update(gate, STANDBY, 1000 + GRACE));
    EXPECT_FALSE(update(gate, OFF, 5000));
    EXPECT_FALSE(update(gate, NO_PAD, 5300));
    EXPECT_FALSE(update(gate, NO_PAD, 600000));
}

TEST(HostAwakeGate, HostResettingTheBusEndsStandby)
{
    HostAwakeGate gate;
    update(gate, ON, 1000);
    EXPECT_FALSE(update(gate, STANDBY, 1000 + GRACE));
    Host on = NO_PAD;
    on.resets = 1;
    EXPECT_TRUE(update(gate, on, 9000));
}

TEST(HostAwakeGate, PlayerLedEndsStandby)
{
    HostAwakeGate gate;
    update(gate, ON, 1000);
    EXPECT_FALSE(update(gate, STANDBY, 1000 + GRACE));
    EXPECT_TRUE(update(gate, ON, 9000));
}

TEST(HostAwakeGate, ShortStandbyDoesNotLatch)
{
    HostAwakeGate gate;
    update(gate, ON, 1000);
    EXPECT_TRUE(update(gate, STANDBY, 1500));
    EXPECT_TRUE(update(gate, NO_PAD, 1600));
    EXPECT_TRUE(update(gate, NO_PAD, 1600 + GRACE));
}

TEST(HostAwakeGate, PairingOpensItForAWhile)
{
    HostAwakeGate gate;
    update(gate, OFF, 0);
    EXPECT_FALSE(update(gate, OFF, 10000));
    gate.pairing_started(10000);
    EXPECT_TRUE(update(gate, OFF, 10001));
    EXPECT_TRUE(update(gate, OFF, 10000 + HostAwakeGate::PAIRING_MS - 1));
    EXPECT_FALSE(update(gate, OFF, 10000 + HostAwakeGate::PAIRING_MS));
}

TEST(HostAwakeGate, SurvivesTheClockWrapping)
{
    HostAwakeGate gate;
    EXPECT_TRUE(update(gate, ON, UINT32_MAX - 100));
    EXPECT_TRUE(update(gate, OFF, 100));
    EXPECT_FALSE(update(gate, OFF, GRACE));
}
