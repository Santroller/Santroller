#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "protocols/xbox_gip.h"

// Forward declarations
typedef struct XGIPProtocol XGIPProtocol;
typedef struct gip_device_t gip_device_t;

// Device type mapping structure
typedef struct {
    uint8_t subtype;
    const char *name;
    const char *display_name;
} gip_device_type_mapping_t;

/**
 * Shared default callback implementations
 */

// Default ACK callback - clears ACK wait state
void gip_default_ack_callback(void *context);

// Default auth callback - sends auth complete
void gip_default_auth_callback(void *context, const uint8_t *data, uint16_t len);

// Default arrival callback - requests device descriptor
void gip_default_arrival_callback(void *context, void (*queue_packet)(void *, const uint8_t *, uint16_t));

/**
 * Process a received GIP packet
 * 
 * @param xgip XGIPProtocol instance (already parsed)
 * @param device GIP device
 * @return true if packet was handled, false otherwise
 */
bool gip_process_packet(XGIPProtocol *xgip, gip_device_t *device);

/**
 * Detect device subtype from device descriptor data
 * 
 * @param data Device descriptor data (after BinaryMetadataHeader)
 * @param len Length of data
 * @param mappings Array of device type mappings
 * @param mapping_count Number of mappings
 * @return Detected subtype, or 0xFF if unknown
 */
uint8_t gip_detect_device_subtype(
    const uint8_t *data,
    uint16_t len,
    const gip_device_type_mapping_t *mappings,
    size_t mapping_count
);

/**
 * Same as gip_detect_device_subtype, but returns the matched mapping entry
 *
 * @return Matched mapping, or NULL if unknown
 */
const gip_device_type_mapping_t *gip_detect_device_type(
    const uint8_t *data,
    uint16_t len,
    const gip_device_type_mapping_t *mappings,
    size_t mapping_count
);

/**
 * Locate the IConsoleFunctionMap extension in the 0x20 input report from device metadata
 *
 * @param data Device descriptor data (including BinaryMetadataHeader)
 * @param len Length of data
 * @return Byte offset of the console function map in the input report, or 0 if unsupported
 */
uint16_t gip_parse_console_function_offset(const uint8_t *data, uint16_t len);

/**
 * Send power-on sequence to device
 * 
 * @param device GIP device
 */
void gip_send_power_on_sequence(gip_device_t *device);

/**
 * Request device descriptor
 * 
 * @param device GIP device
 */
void gip_request_device_descriptor(gip_device_t *device);

/**
 * Send authentication complete packet
 * 
 * @param device GIP device
 */
void gip_send_auth_complete(gip_device_t *device);

/**
 * Send GHL magic keep-alive poke packet
 * 
 * @param device GIP device
 */
void gip_send_ghl_poke(gip_device_t *device);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
// C++ linkage even where this header is included inside an extern "C" block
extern "C++" {
class XGIPProtocol;
// A packet to build a one-off message in, and hand straight to something that copies it (a report queue,
// the console's outgoing packet). Shared by everything that only needs one for the length of a call, so
// there's one 1.1KB packet rather than one each, and allocated on first use, so boards that never talk
// GIP don't pay for it. Main loop only, and never hold on to it across a call that might build another
XGIPProtocol &gip_scratch_packet();
}
#endif
