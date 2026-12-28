#pragma once
#include <stdint.h>
int btstack_classic_main(bool enable_hid_host);
void btstack_classic_set_accept_incoming(bool accept);
void btc_start_scan(uint32_t lap = 0x9E8B33);
void btc_stop_scan(void);
void btc_tick();
// true while any classic HID connection is open
bool btc_has_connected_device();
// Searching for classic controllers to pair
bool btc_inquiry_active();
void btc_disconnect(uint16_t hid_cid);
// Whether controllers may connect to us by themselves
void btc_set_reconnect_allowed(bool allowed);
