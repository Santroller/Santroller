#pragma once
#include <stdint.h>

// Whether any Xbox 360 wireless receiver slot has a controller linked to it. Bluetooth uses this to keep
// background scanning off while one is, as our radio shares 2.4GHz with the 360's link.
// Kept free of TinyUSB types so the bluetooth code can include it.
bool xinput_wireless_controller_linked();
// The player quadrants linked controllers are showing, a bit per player (bit 0 is player 1), which an Xbox
// 360 RF module's ring lights like the console does
uint8_t xinput_wireless_player_quadrants();
// Goes up each time a wireless receiver shows up on USB host (its slot count going from none to some). An
// Xbox 360 RF module inits again then: its MCU ignores serial commands until it's up, which can be well after
// the Pico boots.
uint32_t xinput_wireless_receiver_generation();
// Goes up each time a controller links to a wireless receiver slot, including one relinking as the same player.
// Ends an Xbox 360 RF module's sync early.
uint32_t xinput_wireless_link_events();
