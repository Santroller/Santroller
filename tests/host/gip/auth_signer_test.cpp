// AuthBroker's Xbox One signers: whichever devices can sign register, and the broker picks the one the
// console's auth goes to, whatever order they were plugged in
#include <gtest/gtest.h>

#include "pico/time.h"
#include "usb/auth_broker.h"
#include "xgip_protocol.h"

namespace
{
struct FakeSigner
{
    uint8_t priority = AuthBroker::SIGNER_IDLE;
    int packets = 0;

    void add()
    {
        auth_broker.add_signer(
            ModeXboxOne, this, [this](XGIPProtocol *) { packets++; },
            [](const void *owner) { return static_cast<const FakeSigner *>(owner)->priority; });
    }
    void remove() { auth_broker.remove_signer(ModeXboxOne, this); }
    bool active() const { return auth_broker.is_active_signer(ModeXboxOne, this); }
};

class AuthSigners : public ::testing::Test
{
protected:
    void SetUp() override { reset(); }
    void TearDown() override { reset(); }
    static void reset()
    {
        auth_broker.unregister_handler(ModeXboxOne);
        auth_broker.set_auth_completed(ModeXboxOne, false);
        gip_fake_time::now_us = 0;
    }
    // The main loop, long enough for the broker to look at the signers again
    static void run_task(uint32_t ms = 200)
    {
        gip_fake_time::advance_ms(ms);
        auth_broker.task();
    }
    static void console_sends_auth()
    {
        XGIPProtocol packet;
        auth_broker.forward_auth(ModeXboxOne, &packet);
    }
};
} // namespace

TEST_F(AuthSigners, TheFirstSignerHandlesAuth)
{
    FakeSigner pad;
    pad.add();
    EXPECT_TRUE(auth_broker.has_handler(ModeXboxOne));
    EXPECT_TRUE(pad.active());
    console_sends_auth();
    EXPECT_EQ(pad.packets, 1);
}

TEST_F(AuthSigners, AnEqualSignerPluggedInLaterDoesNotTakeOver)
{
    FakeSigner first, second;
    first.add();
    second.add();
    run_task(10000);
    EXPECT_TRUE(first.active());
    EXPECT_FALSE(second.active());
}

TEST_F(AuthSigners, WhenTheSignerLeavesTheNextOneTakesOver)
{
    // The bug this fixes: the guitar signed, the auth pad plugged in after it never registered, and
    // unplugging the guitar left nothing to sign
    FakeSigner guitar, pad;
    guitar.add();
    pad.add();
    uint32_t const generation = auth_broker.handler_generation(ModeXboxOne);
    guitar.remove();
    EXPECT_TRUE(auth_broker.has_handler(ModeXboxOne));
    EXPECT_TRUE(pad.active());
    EXPECT_NE(auth_broker.handler_generation(ModeXboxOne), generation);
    console_sends_auth();
    EXPECT_EQ(pad.packets, 1);
}

TEST_F(AuthSigners, TheLastSignerLeavingLeavesNoHandler)
{
    FakeSigner pad;
    pad.add();
    pad.remove();
    EXPECT_FALSE(auth_broker.has_handler(ModeXboxOne));
    EXPECT_FALSE(auth_broker.forward_auth(ModeXboxOne, nullptr));
}

TEST_F(AuthSigners, AnIdleControllerTakesOverFromOneBeingPlayedOnceTheExchangeIsOver)
{
    FakeSigner guitar;
    guitar.priority = AuthBroker::SIGNER_PLAYING;
    guitar.add();
    console_sends_auth();
    FakeSigner pad;
    pad.add();
    // Mid exchange: swapping would break it
    run_task();
    EXPECT_TRUE(guitar.active());
    auth_broker.set_auth_completed(ModeXboxOne, true);
    run_task();
    EXPECT_TRUE(pad.active());
}

TEST_F(AuthSigners, AStalledExchangeIsGivenUpOnForABetterSigner)
{
    FakeSigner guitar;
    guitar.priority = AuthBroker::SIGNER_PLAYING;
    guitar.add();
    console_sends_auth();
    FakeSigner pad;
    pad.add();
    run_task(AuthBroker::SIGNER_SWAP_IDLE_MS - 500);
    EXPECT_TRUE(guitar.active());
    run_task(1000);
    EXPECT_TRUE(pad.active());
}

TEST_F(AuthSigners, PrioritiesAreLookedAtAgainAsClaimsChange)
{
    FakeSigner first, second;
    first.add();
    second.add();
    run_task();
    EXPECT_TRUE(first.active());
    // A profile started playing on the first one
    first.priority = AuthBroker::SIGNER_PLAYING;
    run_task();
    EXPECT_TRUE(second.active());
}

TEST_F(AuthSigners, TheAuthChipBeatsAnyController)
{
    FakeSigner held, chip;
    held.priority = AuthBroker::SIGNER_HELD;
    held.add();
    chip.priority = AuthBroker::SIGNER_DEDICATED;
    chip.add();
    run_task();
    EXPECT_TRUE(chip.active());
}

TEST_F(AuthSigners, ReaddingTheActiveSignerIsNotANewGeneration)
{
    FakeSigner pad;
    pad.add();
    uint32_t const generation = auth_broker.handler_generation(ModeXboxOne);
    pad.add();
    EXPECT_EQ(auth_broker.handler_generation(ModeXboxOne), generation);
    EXPECT_TRUE(pad.active());
}
