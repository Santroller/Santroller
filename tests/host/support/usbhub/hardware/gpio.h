#pragma once
// Fake: the hub only drives its pull-up pin
static inline void gpio_init(unsigned) {}
static inline void gpio_set_dir(unsigned, bool) {}
static inline void gpio_put(unsigned, bool) {}
