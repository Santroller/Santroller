#pragma once

#include <stdint.h>
#include <memory>
#include <vector>
#include "profiles/profile.hpp"
#include "protocols/drawing_tablet.hpp"
#include "device.pb.h"

uint8_t wii_extension_format_for_subtype(SubType subtype, uint8_t detected_format);
uint8_t wii_extension_report_size(SubType subtype, uint8_t format);
void initialize_wii_extension_report(SubType subtype, uint8_t format,
                                     uint8_t *report, uint8_t *size,
                                     uint8_t *buttons_low_offset,
                                     uint8_t *buttons_high_offset);
void finalize_wii_extension_report(SubType subtype, uint8_t *report,
                                   uint8_t buttons_low_offset,
                                   uint8_t buttons_high_offset);

// Builds a drawing tablet's report from what the mappings gathered. last_pen is where its pen was last
void write_wii_tablet_report(const std::vector<std::shared_ptr<Profile>> &profiles, SubType subtype,
                             TabletPen &last_pen, uint8_t *report);

void update_wii_extension_input(const std::vector<std::shared_ptr<Profile>> &profiles,
                                bool full_poll, bool send_events,
                                uint8_t format, uint8_t *report);
