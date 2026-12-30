#pragma once
#include "enums.pb.h"

// The modes a PS3 sees a PS3 controller in. ModePs2OnPs3 only changes Guitar Hero guitars, everything
// else is what it would be in ModePs3
static inline bool is_ps3_mode(ConsoleMode mode)
{
    return mode == ModePs3 || mode == ModePs2OnPs3;
}
