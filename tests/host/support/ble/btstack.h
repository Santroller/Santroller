#pragma once
// Fake BTstack: only writing to a characteristic, which the test looks at
#include <stdint.h>
#define ERROR_CODE_SUCCESS 0
typedef void (*btstack_packet_handler_t)(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);
int gatt_client_is_ready(uint16_t con_handle);
uint8_t gatt_client_write_value_of_characteristic(btstack_packet_handler_t callback, uint16_t con_handle,
                                                  uint16_t value_handle, uint16_t value_length, uint8_t *value);
