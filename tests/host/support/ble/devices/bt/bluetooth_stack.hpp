#pragma once
// Fake lock, which counts so a test can tell that it was held
struct BtStackLock
{
    BtStackLock() { depth++; }
    ~BtStackLock() { depth--; }
    static inline int depth = 0;
};
