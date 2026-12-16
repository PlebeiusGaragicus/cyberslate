/*
 * btstack_config.h — BlueKitchen BTstack configuration for cyberslate-btd (CyberSlate's standalone Bluetooth daemon).
 *
 * Dual-mode Classic + BLE, multi-headset A2DP Source + AVRCP + HFP AG (wideband mSBC via /dev/rossini_sco) + HID Host
 * + Bitchat BLE peripheral/central, single static musl binary on ARMv7 Linux and host build on macOS.
 */
#ifndef BTSTACK_CONFIG_H
#define BTSTACK_CONFIG_H

#define HAVE_ASSERT
#define HAVE_MALLOC
#define HAVE_POSIX_FILE_IO
#define HAVE_POSIX_TIME

/* Profiles & core features */
#define ENABLE_CLASSIC
#define ENABLE_BLE
#define ENABLE_LE_CENTRAL
#define ENABLE_LE_PERIPHERAL
#define ENABLE_LE_DATA_LENGTH_EXTENSION
#define ENABLE_LE_SECURE_CONNECTIONS
#define ENABLE_LE_PRIVACY_ADDRESS_RESOLUTION
#define ENABLE_HFP_WIDE_BAND_SPEECH
#define ENABLE_HFP_AT_MESSAGES
#define ENABLE_L2CAP_ENHANCED_RETRANSMISSION_MODE
#define ENABLE_MICRO_ECC_FOR_LE_SECURE_CONNECTIONS
#define ENABLE_SOFTWARE_AES128

/* Every SSP pairing waits for cyberslate-btd's own yes or no (HCI_EVENT_IO_CAPABILITY_REQUEST, pair_allowed) */
#define ENABLE_EXPLICIT_IO_CAPABILITIES_REPLY

/* Logging: errors always, info when enabled */
#define ENABLE_LOG_ERROR
#define ENABLE_LOG_INFO
#define ENABLE_PRINTF_HEXDUMP

/* Buffers & storage (MT6631 ACL 6x1021 B, 3-DH5 max L2CAP MTU) */
#define HCI_ACL_PAYLOAD_SIZE         (1691 + 4)
#define HCI_INCOMING_PRE_BUFFER_SIZE 14

#define NVM_NUM_DEVICE_DB_ENTRIES    16
#define NVM_NUM_LINK_KEYS            16

#endif
