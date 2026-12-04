#pragma once
// Fake hardware/sync.h: the core handshakes in FlashPROM.cpp only need ordering on the Pico
#include <atomic>

inline void __dmb()
{
    std::atomic_thread_fence(std::memory_order_seq_cst);
}
