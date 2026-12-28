#ifndef _PICO_BTSTACK_BTSTACK_CONFIG_H
#define _PICO_BTSTACK_BTSTACK_CONFIG_H

// Copy & paste from, with some custom changes:
// https://github.com/raspberrypi/pico-examples/blob/master/pico_w/bt/config/btstack_config.h

// Uncomment to log every HCI packet, for debugging bluetooth startup and pairing
// #define BT_HCI_DUMP

// BTstack features that can be enabled
// BTstack's log_info / log_error only come out through the HCI dump, so without it they'd just take up flash
#ifdef BT_HCI_DUMP
#define ENABLE_LOG_INFO
#define ENABLE_LOG_ERROR
#define ENABLE_PRINTF_HEXDUMP
#endif
// #define ENABLE_SCO_OVER_HCI

#ifdef ENABLE_BLE
#define ENABLE_GATT_CLIENT_PAIRING
// #define ENABLE_L2CAP_LE_CREDIT_BASED_FLOW_CONTROL_MODE
#define ENABLE_LE_CENTRAL
#define ENABLE_LE_DATA_LENGTH_EXTENSION
#define ENABLE_LE_PERIPHERAL
#define ENABLE_LE_PRIVACY_ADDRESS_RESOLUTION
// With address resolution the controller reports a bonded peer by its identity address. Pairing has to
// use the address actually used over the air (e.g. an Android phone's private address), which only the
// enhanced connection complete event carries. Without it re-pairing a bonded phone fails the DHKey check.
#define ENABLE_LE_ENHANCED_CONNECTION_COMPLETE_EVENT
#define ENABLE_LE_SECURE_CONNECTIONS
// lets the config service answer ATT requests from the main loop
#define ENABLE_ATT_DELAYED_RESPONSE
#else
#error "BP32: ENABLE_BLE should be defined"
#endif

#ifdef ENABLE_CLASSIC
// #define ENABLE_L2CAP_ENHANCED_RETRANSMISSION_MODE
// #define ENABLE_GOEP_L2CAP
#else
#error "BP32: ENABLE_CLASSIC should be defined"
#endif

// Cross transport key derivation is deliberately off. Controllers are read over the transport they
// pair on, and as a BLE gamepad a derived classic key makes hosts try classic connections we don't
// serve (Android fails authentication and drops the LE link, BlueZ tries BR/EDR when reconnecting)

// BTstack configuration. buffers, sizes, ...
#define HCI_OUTGOING_PRE_BUFFER_SIZE 4
#define HCI_ACL_PAYLOAD_SIZE (1691 + 4)
#define HCI_ACL_CHUNK_SIZE_ALIGNMENT 4
#define MAX_NR_AVDTP_CONNECTIONS 0
#define MAX_NR_AVDTP_STREAM_ENDPOINTS 0
#define MAX_NR_AVRCP_CONNECTIONS 0
#define MAX_NR_BNEP_CHANNELS 0
#define MAX_NR_BNEP_SERVICES 0
#define MAX_NR_BTSTACK_LINK_KEY_DB_MEMORY_ENTRIES 2
#define MAX_NR_GATT_CLIENTS 4
#define MAX_NR_HCI_CONNECTIONS 4
#define MAX_NR_HID_HOST_CONNECTIONS 4
#define MAX_NR_HIDS_HOSTS 4
#define MAX_NR_HIDS_CLIENTS 4
#define MAX_NR_HFP_CONNECTIONS 0
#define MAX_NR_L2CAP_CHANNELS 6
#define MAX_NR_L2CAP_SERVICES 5
#define MAX_NR_RFCOMM_CHANNELS 0
#define MAX_NR_RFCOMM_MULTIPLEXERS 0
#define MAX_NR_RFCOMM_SERVICES 0
#define MAX_NR_SERVICE_RECORD_ITEMS 4
#define MAX_NR_SM_LOOKUP_ENTRIES 3
#define MAX_NR_WHITELIST_ENTRIES 16
#define MAX_NR_LE_DEVICE_DB_ENTRIES 16

// Limit number of ACL/SCO Buffer to use by stack to avoid cyw43 shared bus overrun
#define MAX_NR_CONTROLLER_ACL_BUFFERS 3
#define MAX_NR_CONTROLLER_SCO_PACKETS 0

// Enable and configure HCI Controller to Host Flow Control to avoid cyw43 shared bus overrun
#define ENABLE_HCI_CONTROLLER_TO_HOST_FLOW_CONTROL
#define HCI_HOST_ACL_PACKET_LEN 1024
#define HCI_HOST_ACL_PACKET_NUM 3
#define HCI_HOST_SCO_PACKET_LEN 120
#define HCI_HOST_SCO_PACKET_NUM 0

// Link Key DB and LE Device DB using TLV on top of Flash Sector interface
#define NVM_NUM_DEVICE_DB_ENTRIES 16
#define NVM_NUM_LINK_KEYS 16

// We don't give btstack a malloc, so use a fixed-size ATT DB.
#define MAX_ATT_DB_SIZE 512

// BTstack HAL configuration
#define HAVE_EMBEDDED_TIME_MS

// map btstack_assert onto Pico SDK assert()
#define HAVE_ASSERT

// Some USB dongles take longer to respond to HCI reset (e.g. BCM20702A).
#define HCI_RESET_RESEND_TIMEOUT_MS 1000

// mbedTLS is already linked in for the Xbox wireless adapter, so BTstack shares its AES (btstack_aes.c) rather than
// bringing in its own, which costs ~7.7KB of flash
#ifdef HAVE_MBEDTLS
#define HAVE_AES128
#else
#define ENABLE_SOFTWARE_AES128
#endif
#define ENABLE_MICRO_ECC_FOR_LE_SECURE_CONNECTIONS

// #define HAVE_BTSTACK_STDIN

// To get the audio demos working even with HCI dump at 115200, this truncates long ACL packets
// #define HCI_DUMP_STDOUT_MAX_SIZE_ACL 100

// Uncomment to use a USB bluetooth adapter on the host port even on a Pico W, for testing adapters
// #define BT_FORCE_USB_DONGLE

#endif // _PICO_BTSTACK_BTSTACK_CONFIG_H