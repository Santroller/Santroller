#pragma once
#include "enums.pb.h"
// Fake: the USB hub output never runs here, so the loader keeps its usual config interface rules
class PioUsbHub
{
public:
    static PioUsbHub &instance()
    {
        static PioUsbHub hub;
        return hub;
    }
    bool running() const { return false; }
    static bool carries_mode(ConsoleMode) { return false; }
};
