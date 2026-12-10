#pragma once
#include <pb_decode.h>
#include <pb_encode.h>
#include <stdint.h>
#include <stdio.h>
#include <map>
#include <unordered_map>
#include <set>
#include <vector>
#include <memory>
#include "mappings/mapping.hpp"
#include "devices/base.hpp"

#include "config.pb.h"
#include "enums.pb.h"
#include "pico/stdlib.h"
#include "FlashPROM.h"
#include "CRC32.h"
#include "emulation/usb/device.hpp"
#include "devices/usb/host/host.hpp"
class Profile;
bool load_empty();
// Build a profile that isn't currently active so the config tool can poll it
std::shared_ptr<Profile> load_preview_profile(uint32_t profile_id);
// Config.profiles decode callback that finds the global profile (ProfileOpts.globalProfile), which is
// then added to each profile loaded until clear_global_profile. It points into the config image.
bool scan_global_profile(pb_istream_t *stream, const pb_field_t *field, void **arg);
void clear_global_profile();
// When no profile is active, lights the global profile's LEDs as standby lighting
void load_global_standby();
bool load();
// RP2350 builds before 3526 were laid out for 4MB of flash, with the config at its end. Bring a config
// from there into this layout's area, once. Call after EEPROM.start() and before load()
void adopt_config_from_old_layout();
uint32_t copy_config(uint8_t *buffer, uint32_t start, bool cached, uint32_t max_size);
// streamed_upload: tell the configurator to stream firmware uploads (see bt_config_service.cpp)
// in_use_by_other_tool: another configurator has the device open, see HIDConfigDevice::in_use_elsewhere
uint32_t copy_config_info(uint8_t *buffer, bool cached, bool streamed_upload, uint32_t chunk_size, bool in_use_by_other_tool = false);
bool write_config_info(const uint8_t *buffer, uint16_t bufsize);
bool write_config(const uint8_t *buffer, uint16_t bufsize, uint32_t start);
// Commit the cached config to flash, once any upload in progress has finished
void save_config();
// Give up on a config write the tool never finished
void abort_config_write();
void update();
void reload();
void update_aux_cycle(uint32_t id, uint32_t state);
void update_aux_toggle(uint32_t id, bool state);
void update_aux_arcade_side(uint8_t side);
// Removes a bluetooth pairing and the keys stored for it, and saves that
void remove_aux_bluetooth_pairing(int32_t id);
void update_aux_bluetooth_pairing(uint32_t id, const uint8_t mac[6], const char *name, bool ble,
                                  SubType subtype = SubType_Gamepad,
                                  BtControllerType controller_type = BtControllerType_BtControllerTypeGeneric,
                                  uint16_t vid = 0, uint16_t pid = 0,
                                  const uint8_t *link_key = nullptr);
void update_aux_tlv();
// Write any aux change that had to wait for an upload or reload to finish
void flush_pending_aux();
