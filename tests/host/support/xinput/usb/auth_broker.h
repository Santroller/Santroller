#pragma once
#include "config.pb.h"
struct FakeAuthBroker
{
    void set_auth_completed(ConsoleMode, bool) {}
};
inline FakeAuthBroker auth_broker;
