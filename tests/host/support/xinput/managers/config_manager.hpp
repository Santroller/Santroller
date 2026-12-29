#pragma once
#include "enums.pb.h"
#include "config.pb.h"
struct ConfigManager
{
    static ConfigManager &instance()
    {
        static ConfigManager manager;
        return manager;
    }
    void host_detected(ConsoleMode) {}
};
