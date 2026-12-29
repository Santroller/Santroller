#pragma once
#include <stdint.h>
#include <string.h>
typedef struct
{
    uint8_t id[8];
} pico_unique_board_id_t;
inline void pico_get_unique_board_id(pico_unique_board_id_t *id) { memset(id, 1, sizeof(*id)); }
inline void pico_get_unique_board_id_string(char *out, unsigned len) { memset(out, 0, len); }
