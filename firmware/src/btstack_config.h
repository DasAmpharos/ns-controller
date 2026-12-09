// BTstack configuration for the Bluetooth-host build (-DNS_BT_HOST=ON): a Classic HID host on the CYW43. Written
// from the BTstack manual ("Configuration") and the defines the Pico port's CYW43 transport insists on.
// BLE, SCO, audio profiles: all off.
#pragma once

#ifndef ENABLE_CLASSIC  // pico_btstack_classic defines it on the command line
#define ENABLE_CLASSIC
#endif
#define ENABLE_LOG_ERROR
#define ENABLE_PRINTF_HEXDUMP

// Pico port / CYW43 transport (btstack_hci_transport_cyw43.c refuses to build without these)
#define HCI_OUTGOING_PRE_BUFFER_SIZE 4
#define HCI_ACL_CHUNK_SIZE_ALIGNMENT 4
#define HCI_ACL_PAYLOAD_SIZE 1021

#define HAVE_EMBEDDED_TIME_MS
#define HAVE_ASSERT

// One HID device at a time, plus headroom for a second ACL link while one is connecting or dropping.
#define MAX_NR_HCI_CONNECTIONS 2
#define MAX_NR_L2CAP_CHANNELS 6  // HID control + interrupt, SDP client, and spare
#define MAX_NR_L2CAP_SERVICES 3
#define MAX_NR_HID_HOST_CONNECTIONS 1
#define MAX_NR_SERVICE_RECORD_ITEMS 1
#define MAX_NR_WHITELIST_ENTRIES 1

// Bonding database (TLV in flash, see pico_btstack_flash_bank)
#define NVM_NUM_LINK_KEYS 4
#define NVM_NUM_DEVICE_DB_ENTRIES 4

#define HCI_RESET_RESEND_TIMEOUT_MS 1000
