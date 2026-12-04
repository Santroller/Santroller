#pragma once
// Fake pio_usb_multi_device.h: core1's loop polls the USB hub output, which these tests never start
inline void pio_usb_mdev_poll() {}
