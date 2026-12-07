/*
 * ace_ble.h — the few types of Amazon's libace_bt.so (the client of btmanagerd) that rossini-bitchat uses for BLE:
 * our own declarations, as rossini_bt.c and rossini_play.c declare theirs (2026-11-08). The layouts are what
 * btmanagerd and libace_bt.so read on the Kindle Basic 2024 (5.19.6, decompiled) and match the ACE SDK in Espressif's
 * ACS package 1.15.0, which lab/probes/bitchat-probe.c was built against (offsets compared field by field, 2026-11-08).
 * All 32-bit ARM; the asserts below keep them honest there. Calls are dlsym'ed by name (rossini_bitchat.c).
 */
#ifndef ACE_BLE_H
#define ACE_BLE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int AceStatus;   /* 0 = ok */
typedef struct AceSession *AceSession;
typedef struct AceConn *AceConn;
typedef struct AceScan *AceScan;

typedef struct { uint8_t a[6]; } __attribute__((packed)) AceAddr;   /* as printed, most significant first */
typedef struct { uint8_t uu[16]; int type; } __attribute__((packed)) AceUuid;   /* type 0: 16-bit (uu[0..1] big-endian), 2: 128-bit (little-endian) */

typedef struct { AceUuid uuid; uint8_t prop; uint16_t perm; uint16_t handle; } AceGattRecord;
typedef struct { uint16_t size, offset; uint8_t *data; } AceBlob;
typedef struct { AceGattRecord rec; AceBlob blob; bool is_set, is_notify; uint8_t auth_retry, write_type; } AceGattDesc;
typedef struct {   /* a characteristic and its value: 0x5c bytes, passed by value to some calls and callbacks */
	union { uint8_t u8; uint16_t u16; uint32_t u32; AceBlob blob; };
	uint8_t format;   /* 0xFF: a blob */
	AceGattRecord rec;
	AceGattDesc desc;
	uint8_t auth_retry, read_auth_retry, write_type;
	struct { void *first, **last; } descs;
	uint8_t ndescs;
} AceCharValue;
typedef struct AceCharRec { struct AceCharRec *next; AceCharValue value; bool descriptor_added; } AceCharRec;
typedef struct {
	int type;
	AceUuid uuid;
	uint16_t handle, nchars, ndescs, nincluded;
	struct { void *first, **last; } included;
	struct { AceCharRec *first, **last; } chars;
	bool continues;
} AceService;

typedef struct {   /* a scan result */
	AceAddr addr;
	int addr_type;
	int beacon_type;
	uint16_t len;
	uint8_t data[250];   /* the advertisement's AD structures */
	bool tx_power, name;
	int tx_power_type;
	int rssi;
} __attribute__((packed)) AceScanRecord;

typedef struct { size_t size; void *adapter_state, *bond_state, *acl_state; } AceCommonCbs;
typedef struct {
	size_t size;
	AceCommonCbs common;
	void (*registered)(AceStatus);
	void (*conn_state)(int state, int gatt_status, AceConn conn, AceAddr *addr);   /* state 0 connected, 3 disconnected */
	void (*mtu)(AceStatus, AceConn, int mtu);
	void *spare[8];   /* zeroed: the Kindle's libace_bt calls a fifth callback at 0x20, past the SDK's struct */
} AceBleCbs;
typedef struct {
	size_t size;
	void (*registered)(AceStatus);
	void (*discovered)(AceConn, AceStatus);
	void (*read)(AceConn, AceCharValue, AceStatus);
	void (*write)(AceConn, AceCharValue, AceStatus);
	void (*notify)(AceConn, AceCharValue);
	void (*write_desc)(AceConn, AceCharValue, AceStatus);
	void (*read_desc)(AceConn, AceCharValue, AceStatus);
	void (*gatt_db)(AceConn, AceService *, uint32_t n);   /* the services are freed after it returns: clone them */
	void (*exec_write)(AceConn, AceStatus);
	void *spare[8];
} AceGattcCbs;
typedef struct {
	size_t size;
	void *adv_state;
	void (*scan_state)(AceScan, int state, uint32_t interval, uint32_t window);
	void (*scan_result)(AceScan, AceScanRecord *);
	void (*registered)(AceStatus);
	void *spare[8];
} AceBeaconCbs;

#if defined(__arm__)
_Static_assert(sizeof(AceCharValue) == 0x5c, "a characteristic value is 0x5c bytes over the IPC");
_Static_assert(offsetof(AceCharValue, rec.handle) == 0x22, "the handle btmanagerd writes to");
_Static_assert(offsetof(AceCharValue, descs) == 0x50 && offsetof(AceCharValue, ndescs) == 0x58, "the descriptor list");
_Static_assert(offsetof(AceCharRec, value) == 4 && offsetof(AceService, chars) == 40 && sizeof(AceService) == 52, "the GATT db");
_Static_assert(offsetof(AceScanRecord, len) == 14 && offsetof(AceScanRecord, data) == 16 && offsetof(AceScanRecord, rssi) == 272,
	       "a scan result");
_Static_assert(offsetof(AceBleCbs, mtu) == 0x1c && offsetof(AceGattcCbs, notify) == 0x14 && offsetof(AceGattcCbs, gatt_db) == 0x20 &&
		       offsetof(AceBeaconCbs, scan_result) == 0x0c,
	       "the callback tables");
#endif
#endif
