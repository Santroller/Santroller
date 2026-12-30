#pragma once
#include <stdint.h>
#include "protocols/ps2.hpp"
#include "protocols/ps3.hpp"

// A PS2 guitar has dpad left held to identify itself, so its real dpad is a value on the right stick's X
// axis. Indexed by the psDpad bits
static constexpr uint8_t ps2_guitar_dpad_bindings[] = {0x80, 0x23, 0xaa, 0x20, 0x58, 0x1c, 0x4b, 0x1a,
                                                       0xec, 0x23, 0xa1, 0x20, 0x55, 0x1b, 0x49, 0x1a};

// A PS2 guitar the way a PS3 passes a controller on to a PS2 game: a DualShock 3 with the guitar's buttons,
// held buttons fully pressed. Leaves what a PS2 guitar doesn't have (the PS button, motion, status) alone
static inline void ps2_guitar_to_ds3(const PS2GuitarHeroGuitar_Data_t &guitar, PS3Gamepad_Data_t &report)
{
    const auto pressure = [](bool pressed) -> uint8_t { return pressed ? 0xFF : 0; };
    report.back = guitar.back;
    report.start = guitar.start;
    report.leftThumbClick = guitar.leftThumbClick;
    report.rightThumbClick = guitar.rightThumbClick;
    report.dpadUp = guitar.dpadUp;
    report.dpadDown = guitar.dpadDown;
    report.dpadLeft = true;
    report.l2 = guitar.tilt;
    report.r2 = guitar.green;
    report.leftShoulder = guitar.leftShoulder;
    report.rightShoulder = guitar.rightShoulder;
    report.y = guitar.yellow;
    report.b = guitar.red;
    report.a = guitar.blue;
    report.x = guitar.orange;
    report.pressureDpadUp = pressure(report.dpadUp);
    report.pressureDpadDown = pressure(report.dpadDown);
    report.pressureDpadLeft = pressure(report.dpadLeft);
    report.leftTrigger = pressure(report.l2);
    report.rightTrigger = pressure(report.r2);
    report.pressureL1 = pressure(report.leftShoulder);
    report.pressureR1 = pressure(report.rightShoulder);
    report.pressureTriangle = pressure(report.y);
    report.pressureCircle = pressure(report.b);
    report.pressureCross = pressure(report.a);
    report.pressureSquare = pressure(report.x);
    report.leftStickY = guitar.whammy;
    report.rightStickX = ps2_guitar_dpad_bindings[guitar.dpad & 0x0F];
}
