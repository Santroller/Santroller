#pragma once
// Fake config/config.hpp: bt_tlv_storage.cpp only needs update_aux_tlv, which saves the aux block, and
// config_loader.cpp the global profile's scan (faked in fakes.cpp)
#include <pb_decode.h>
bool scan_global_profile(pb_istream_t *stream, const pb_field_t *field, void **arg);
void clear_global_profile();
void load_global_standby();
// Reloads the config; the loader only asks for it while the hub output runs, which it never does here
void reload();
namespace fake_config
{
inline int update_aux_tlv_calls = 0;
}
inline void update_aux_tlv()
{
    fake_config::update_aux_tlv_calls++;
}
