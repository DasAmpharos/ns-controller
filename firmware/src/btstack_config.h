// BTstack configuration for bt_host.c: Classic only, one HID host connection (a controller in Switch mode).
// Based on the SDK's rp2040 port config, trimmed to what a HID host needs.
#pragma once

#ifndef ENABLE_CLASSIC
#error "bt_host.c needs pico_btstack_classic"
#endif

#define ENABLE_LOG_ERROR
#define ENABLE_PRINTF_HEXDUMP  // only so the SDK's hci_dump source compiles; nothing calls it (no stdio)

// Buffers. The CYW43 transport needs the 4-byte pre-buffer and 4-byte chunk alignment.
#define HCI_ACL_CHUNK_SIZE_ALIGNMENT 4
#define HCI_ACL_PAYLOAD_SIZE (1691 + 4)
#define HCI_OUTGOING_PRE_BUFFER_SIZE 4

#define MAX_NR_HCI_CONNECTIONS 2  // the controller, plus one being paged or inquired while it reconnects
#define MAX_NR_HID_HOST_CONNECTIONS 1
#define MAX_NR_L2CAP_CHANNELS 4  // HID control + interrupt, SDP client, spare
#define MAX_NR_L2CAP_SERVICES 3
#define MAX_NR_SERVICE_RECORD_ITEMS 1
#define MAX_NR_BTSTACK_LINK_KEY_DB_MEMORY_ENTRIES 2
#define MAX_NR_WHITELIST_ENTRIES 1
#define MAX_NR_LE_DEVICE_DB_ENTRIES 0
#define MAX_NR_RFCOMM_CHANNELS 0
#define MAX_NR_RFCOMM_MULTIPLEXERS 0
#define MAX_NR_RFCOMM_SERVICES 0
#define MAX_NR_AVDTP_CONNECTIONS 0
#define MAX_NR_AVDTP_STREAM_ENDPOINTS 0
#define MAX_NR_AVRCP_CONNECTIONS 0
#define MAX_NR_BNEP_CHANNELS 0
#define MAX_NR_BNEP_SERVICES 0
#define MAX_NR_HFP_CONNECTIONS 0
#define MAX_NR_GATT_CLIENTS 0
#define MAX_NR_HIDS_HOSTS 0
#define MAX_NR_SM_LOOKUP_ENTRIES 0
#define MAX_ATT_DB_SIZE 0

// Link keys live in flash (the SDK's TLV flash bank, the last 8 KB of flash), so paired controllers survive reboots.
#define NVM_NUM_LINK_KEYS 8
#define NVM_NUM_DEVICE_DB_ENTRIES 0

#define HAVE_EMBEDDED_TIME_MS
#define HAVE_ASSERT
#define HCI_RESET_RESEND_TIMEOUT_MS 1000
