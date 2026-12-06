// AuthBroker saving the console auth trace: once auth goes quiet, or has run a while without, and after
// that only when how it went changes
#include <gtest/gtest.h>

#include "pico/time.h"
#include "usb/auth_broker.h"
#include "managers/config_manager.hpp"
#include "xgip_protocol.h"

extern AuthTrace last_saved_auth_trace;
extern int auth_trace_saves;

namespace
{
class AuthTraceSaves : public ::testing::Test
{
protected:
    void SetUp() override
    {
        gip_fake_time::now_us = 0;
        auth_broker.unregister_handler(ModeXboxOne);
        auth_broker.trace = AuthTrace();
        auth_broker.reset_trace_saves();
        auth_trace_saves = 0;
        ConfigManager::instance().set_save_auth_trace(true);
        gip_fake_time::advance_ms(1000);
    }
    void TearDown() override
    {
        auth_broker.unregister_handler(ModeXboxOne);
        ConfigManager::instance().set_save_auth_trace(false);
    }
    static void run_for(uint32_t ms)
    {
        for (uint32_t t = 0; t < ms; t += 100)
        {
            gip_fake_time::advance_ms(100);
            auth_broker.task();
        }
    }
    static void console_sends_auth()
    {
        XGIPProtocol packet;
        auth_broker.forward_auth(ModeXboxOne, &packet);
    }
};
} // namespace

TEST_F(AuthTraceSaves, NothingIsSavedWithoutAuth)
{
    run_for(60000);
    EXPECT_EQ(auth_trace_saves, 0);
}

TEST_F(AuthTraceSaves, NothingIsSavedWhenTurnedOff)
{
    ConfigManager::instance().set_save_auth_trace(false);
    console_sends_auth();
    run_for(60000);
    EXPECT_EQ(auth_trace_saves, 0);
    // Still counted, so turning it on saves what already happened
    ConfigManager::instance().set_save_auth_trace(true);
    run_for(200);
    ASSERT_EQ(auth_trace_saves, 1);
    EXPECT_EQ(last_saved_auth_trace.xbox_no_signer, 1);
}

TEST_F(AuthTraceSaves, SavedOnceAuthGoesQuiet)
{
    console_sends_auth();
    run_for(AuthBroker::TRACE_QUIET_MS - 500);
    EXPECT_EQ(auth_trace_saves, 0);
    run_for(1000);
    ASSERT_EQ(auth_trace_saves, 1);
    EXPECT_EQ(last_saved_auth_trace.xbox_no_signer, 1);
    EXPECT_EQ(last_saved_auth_trace.start_ms, 1000u);

    // The same again isn't saved
    console_sends_auth();
    run_for(AuthBroker::TRACE_QUIET_MS + 1000);
    EXPECT_EQ(auth_trace_saves, 1);

    // It going differently is
    auth_broker.set_console_authenticated(ModeXboxOne, true);
    run_for(200);
    ASSERT_EQ(auth_trace_saves, 2);
    EXPECT_TRUE(last_saved_auth_trace.console_authenticated);
    auth_broker.set_console_authenticated(ModeXboxOne, false);
}

TEST_F(AuthTraceSaves, AConsoleThatKeepsRetryingIsSavedAnyway)
{
    for (uint32_t t = 0; t <= AuthBroker::TRACE_FIRST_SAVE_MS; t += 1000)
    {
        console_sends_auth();
        run_for(1000);
    }
    ASSERT_EQ(auth_trace_saves, 1);
    // And again once it gives up, with everything it did
    run_for(AuthBroker::TRACE_QUIET_MS + 1000);
    ASSERT_EQ(auth_trace_saves, 2);
    EXPECT_EQ(last_saved_auth_trace.xbox_no_signer, 31);
}
