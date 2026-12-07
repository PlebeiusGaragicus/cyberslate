/*
 * bsa_ble.h -- (rossini-bitchat's, 2026-11-14; derived by a subagent from the Oasis's decompiled libbsa, btd and
 * libbthal, checked on the Oasis with probes: scan, connect, discover, notify, MTU 517) our own declarations for the Broadcom BSA client API as compiled
 * into the Kindle Oasis 3's /usr/lib/libbsa.so.1 (firmware 5.18.2.1.1,
 * 32-bit ARM EABI hard-float, glibc 2.20), for use via dlopen/dlsym.
 *
 * Layouts were derived from the Oasis binaries themselves:
 *   libbsa.so.1.0 (Ghidra decompile + llvm-objdump; Ghidra addr = file VA + 0x10000),
 *   libbthal.so.1.0 (Amazon's BSA wrapper used by btd; disassembled),
 *   bsa_server (stripped; disassembled, functions found via their log strings).
 * The public BSA SDK headers (newer) were used only for names and meanings.
 * Each struct has a comment citing the evidence; "VERIFIED" = seen in the Oasis
 * code, "UNVERIFIED" = best guess (reason given).
 *
 * PART 1 (this section): management connection + BLE scan.  PART 2: GATT client.
 *
 * ---------------------------------------------------------------------------
 * SCAN: call order and events
 * ---------------------------------------------------------------------------
 *  1. BSA_MgtOpenInit(&o); strcpy(o.uipc_path, "/var/local/zbluetooth/");
 *     o.callback = my_mgt_cb (MUST be non-NULL: BSA_MgtOpen returns 104 if NULL);
 *     BSA_MgtOpen(&o) -> 0 ok, 107 can't open UIPC (server socket), 115 already open.
 *     (bsa_server runs with -u /var/local/zbluetooth/; the socket inside it is
 *     bt-daemon-socket.  libbthal (Amazon's wrapper) has the string
 *     "/var/local/zbluetooth/" and copies its path argument into uipc_path with
 *     strncpy(...,99); that this string is the one it passes was not traced.)
 *     MgtOpen starts libbsa's threads: a GKI "callback task" (all callbacks run on
 *     it) plus the UIPC rx thread.  The thread that called MgtOpen becomes GKI task 1.
 *  2. BLE enable = BLE OWNERSHIP (VERIFIED in bsa_server, see PART 2 header):
 *     the server's BLE module belongs to ONE BSA client, the one whose
 *     BSA_BleEnable succeeded.  BleEnable returns 0 (you own it now), 203 (another
 *     client, i.e. btd, owns it) or 208 (Bluetooth itself is off).  Scanning
 *     (BSA_DiscStart) is handled by the server's separate discovery module
 *     (bsa_sv_disc_*), and Amazon's BLE scan (libbthal) does not call BleEnable
 *     first, so a scan very likely does not need it (the disc handler itself was
 *     not read for an owner test: UNVERIFIED).  The GATT client
 *     does: every BSA_BleCl* request from a non-owner is answered 205.
 *     Only call BSA_BleDisable if YOUR BleEnable returned 0 (it releases ownership;
 *     a non-owner gets 205).  Closing the management connection while owner also
 *     releases it (server: bsa_sv_ble_client_disconnected, 0x17f254).
 *  3. BSA_DiscStartInit(&d); d.duration = 4 (x1.28 s); d.mode = BSA_BLE_GENERAL_INQUIRY
 *     (0x10); d.cback = my_disc_cb (required: NULL -> 104); BSA_DiscStart(&d).
 *     This is exactly what Amazon's BluetoothHalDiscStartBleRegular does
 *     (duration 4, mode 0x10, nb_devices from a global; their other scans pass 0).
 *  4. my_disc_cb(BSA_DISC_NEW_EVT, p) for each device: p->disc_new (tBSA_DISC_REMOTE_DEV)
 *     with bd_addr, rssi, ble_addr_type, device_type and the raw advertising data in
 *     eir_data[240] (AD structures: len, type, data...; a 0 length byte ends it).
 *     There is no separate length field: walk the AD structures.
 *     my_disc_cb(BSA_DISC_CMPL_EVT, p) at the end; libbsa clears its stored
 *     callback pointer BEFORE calling it, so start a new scan for more.
 *  5. BSA_DiscAbortInit(&a); BSA_DiscAbort(&a) to stop early.
 *  6. BSA_MgtCloseInit(&c); BSA_MgtClose(&c) -> closes our UIPC channel only.
 *     (Never BSA_MgtKillServer: it kills bsa_server for everyone.)
 *
 * Gotchas (scan):
 *  - "General" LE discovery (0x10) reports only advertisers whose Flags AD says
 *    LE General/Limited Discoverable (BTM rule; standard BTM behaviour, not
 *    checked in this binary).  iOS foreground advertising sets these flags.
 *  - The adv event type (ADV_IND / SCAN_RSP ...) is NOT passed to the app: the server
 *    copies inq_result_type, ble_addr_type, device_type but skips ble_evt_type.
 *    Whether scan-response data is merged into eir_data is UNVERIFIED.
 *  - BTA de-duplicates by address within one discovery: expect one NEW_EVT per
 *    device per scan with update = BSA_DISC_UPDATE_END (the Init default).
 *    update = BSA_DISC_UPDATE_ANY may give repeat reports (UNVERIFIED).
 *  - Discovery is one server-wide procedure: if btd is scanning (Bluetooth settings
 *    open), DiscStart may fail busy.  libbsa keeps ONE disc callback per process.
 *  - Callbacks run on libbsa's own callback thread.  Every BSA_Xxx call is
 *    synchronous (sends a request, waits for the server's status, timeout ~600 GKI
 *    ticks); it may be called from any thread (libbsa registers up to 5 GKI task
 *    slots, ids 0..4, else returns 114).  Calling BSA functions from inside a
 *    callback looks safe in the code (replies are routed by the UIPC rx thread, not
 *    the callback task) but is UNVERIFIED at run time: prefer handing work to your
 *    own thread.
 *  - BSA status codes seen in libbsa: 0 ok, 100 bad rsp size, 104 bad param,
 *    105 not connected (no MgtOpen), 107 UIPC open, 108 UIPC send,
 *    109 bad msg/timeout, 114 internal/task error, 115 already connected.
 */
#ifndef BSA_BLE_H
#define BSA_BLE_H

#include <stddef.h>
#include <stdint.h>

/* the layouts are 32-bit ARM EABI's (the Oasis 3): asserted there only, so the Mac's self-test build still compiles */
#if defined(__arm__) && !defined(__aarch64__)
#define BSA_ASSERT(c, m) _Static_assert(c, m)
#else
#define BSA_ASSERT(c, m)
#endif

typedef uint8_t  BSA_BD_ADDR[6];   /* MSB first, as printed (BD_ADDR) */
typedef int      tBSA_STATUS;      /* enums are int-sized on ARM EABI-linux (not -fshort-enums) */

/* ======================================================================
 * Management
 * ====================================================================== */

/* Callback events (BSA_MGT_*).  VERIFIED: libbsa bsa_mgt_disc_hdlr (0x24e94) calls
 * callback(0, &reason) when the server connection drops; bsa_mgt_event_hdlr
 * (0x25fd8) calls callback(1, payload) for server message 1001 (0x3e9). */
enum { BSA_MGT_DISCONNECT_EVT = 0, BSA_MGT_STATUS_EVT = 1 };

/* VERIFIED: payload of DISCONNECT is a 16-bit value, libbsa passes 0x72 (114). */
typedef struct { uint16_t reason; } tBSA_MGT_DISCONNECT_MSG;
/* VERIFIED byte 0: libbsa reads *(char*)payload; when 0 (Bluetooth disabled) it
 * closes all its UIPC data channels.  Rest of the struct unknown. */
typedef struct { uint8_t enable; } tBSA_MGT_STATUS_MSG;
typedef union {
	tBSA_MGT_DISCONNECT_MSG disconnect;
	tBSA_MGT_STATUS_MSG status;
} tBSA_MGT_MSG;
/* libbthal declares it as returning unsigned char; libbsa ignores the return value. */
typedef void (tBSA_MGT_CBACK)(int event, tBSA_MGT_MSG *p_data);

/* tBSA_MGT_OPEN -- VERIFIED.
 * BSA_MgtOpenInit (libbsa 0x24204) memsets 0x68 bytes.  BSA_MgtOpen (0x24358)
 * rejects callback (+0x64) == NULL with 104, stores it, passes the struct to
 * UIPC_Init.  libbthal BluetoothHalMgtOpen (0x13308): strncpy(+0, path, 99),
 * +0x63 = 0, +0x64 = callback. */
typedef struct {
	char uipc_path[100];          /* +0x00 directory holding bt-daemon-socket, with trailing '/' */
	tBSA_MGT_CBACK *callback;     /* +0x64 */
} tBSA_MGT_OPEN;
BSA_ASSERT(sizeof(tBSA_MGT_OPEN) == 0x68, "tBSA_MGT_OPEN");
BSA_ASSERT(offsetof(tBSA_MGT_OPEN, callback) == 0x64, "MGT_OPEN.callback");

/* tBSA_MGT_CLOSE -- VERIFIED size: BSA_MgtCloseInit (0x24a5c) zeroes 4 bytes;
 * BSA_MgtClose only checks the pointer and closes UIPC channel 3. */
typedef struct { int dummy; } tBSA_MGT_CLOSE;
BSA_ASSERT(sizeof(tBSA_MGT_CLOSE) == 4, "tBSA_MGT_CLOSE");

/* ======================================================================
 * BLE enable (module switch on the server)
 * ====================================================================== */

/* tBSA_BLE_ENABLE / tBSA_BLE_DISABLE -- VERIFIED size 4: the Init functions
 * (0x35174, 0x35430) zero 4 bytes.  BSA_BleEnable (0x352d4) sends message 0x6a4
 * with 4 bytes of an uninitialised stack local, NOT the caller's struct (content
 * is ignored); BSA_BleDisable sends the struct, msg 0x6a5. */
typedef struct { int dummy; } tBSA_BLE_ENABLE;
typedef struct { int dummy; } tBSA_BLE_DISABLE;
BSA_ASSERT(sizeof(tBSA_BLE_ENABLE) == 4, "tBSA_BLE_ENABLE");

/* ======================================================================
 * Discovery (BLE scan)
 * ====================================================================== */

/* tBSA_DISC_EVT -- VERIFIED: libbsa bsa_disc_event_hdlr (0x27e40) maps server
 * messages 0xcb..0xce to callback(0..3, payload): 0xcb -> 0, 0xcc -> 1 (clears the
 * stored callback first), 0xcd -> 2, 0xce -> 3 (the ReadRemoteName callback).
 * Names from the SDK; libbthal's generic callback treats 0 as "new device" and
 * reads the device fields below from it. */
enum {
	BSA_DISC_NEW_EVT = 0,          /* a device was found: p->disc_new */
	BSA_DISC_CMPL_EVT = 1,         /* discovery finished (payload unused) */
	BSA_DISC_DEV_INFO_EVT = 2,
	BSA_DISC_REMOTE_NAME_EVT = 3,
};

/* Inquiry modes (tBSA_DM_INQ_MODE, UINT8).
 * VERIFIED in use: DiscStartInit sets 1; libbthal's BLE scan sets 0x10.
 * 0x20 and the 0x11 combination are standard BTM values, UNVERIFIED here. */
#define BSA_DM_GENERAL_INQUIRY   0x01   /* BR/EDR */
#define BSA_DM_LIMITED_INQUIRY   0x02
#define BSA_BLE_GENERAL_INQUIRY  0x10   /* LE general discovery */
#define BSA_BLE_LIMITED_INQUIRY  0x20

#define BSA_DISC_UPDATE_END   0   /* Init default */
#define BSA_DISC_UPDATE_ANY   1
#define BSA_DISC_UPDATE_NAME  2

/* ble_addr_type / device_type values (BTM standard values; UNVERIFIED here) */
#define BSA_BLE_ADDR_PUBLIC      0x00
#define BSA_BLE_ADDR_RANDOM      0x01
#define BSA_BT_DEVICE_TYPE_BREDR 0x01
#define BSA_BT_DEVICE_TYPE_BLE   0x02
#define BSA_BT_DEVICE_TYPE_DUMO  0x03

#define BSA_EIR_DATA_LENGTH 240

/* tBSA_DISC_REMOTE_DEV (payload of BSA_DISC_NEW_EVT) -- VERIFIED, 0x20c bytes.
 * bsa_server's discovery callback (around 0x146210) fills a 0x210-byte table entry
 * {in_use @0, device @4}: bdcpy(dev+0), class -> dev+6..8, (INT8)rssi -> dev+0x104 as
 * a 32-bit int, BTA inq_res+0xfd -> dev+0x206, +0xfe -> dev+0x207, +0x100 -> dev+0x208
 * (it skips +0xff, which by the SDK order is ble_evt_type), memcpy(dev+0x116, eir, 240)
 * (logged "copy EIR data(size:240)").  libbthal BluetoothHalGenericDiscCback
 * (0x1a8c0) reads bd_addr +0, class +6, name +9 (249 bytes), rssi +0x104,
 * services +0x108, u16 +0x110/+0x112/+0x114, and parses EIR at +0x116 if byte
 * +0x116 != 0.  Field names for +0x206..+0x208 follow the SDK order (the server
 * copies them in that order); the vid/pid sub-fields at +0x10c..+0x10f are from the
 * SDK (UNVERIFIED but unused). */
typedef struct {
	uint8_t  valid;                /* +0x00 (+0x10c in dev) */
	uint16_t vendor_id_source;     /* +0x02 */
	uint16_t vendor;               /* +0x04 */
	uint16_t product;              /* +0x06 */
	uint16_t version;              /* +0x08 */
} tBSA_DISC_VID_PID;
BSA_ASSERT(sizeof(tBSA_DISC_VID_PID) == 10, "tBSA_DISC_VID_PID");

typedef struct {
	BSA_BD_ADDR bd_addr;           /* +0x000 */
	uint8_t  class_of_device[3];   /* +0x006 */
	char     name[249];            /* +0x009 BD_NAME (from EIR/remote name; often empty for LE) */
	int32_t  rssi;                 /* +0x104 dBm (signed) */
	uint32_t services;             /* +0x108 tBSA_SERVICE_MASK */
	tBSA_DISC_VID_PID eir_vid_pid[1]; /* +0x10c */
	uint8_t  eir_data[BSA_EIR_DATA_LENGTH]; /* +0x116 raw AD structures (LE adv data) */
	uint8_t  inq_result_type;      /* +0x206 BTM inquiry result type (1 BR, 2 BLE, 3 dual: BTM values) */
	uint8_t  ble_addr_type;        /* +0x207 0 public, 1 random */
	uint8_t  device_type;          /* +0x208 1 BR/EDR, 2 BLE, 3 dual */
} tBSA_DISC_REMOTE_DEV;
BSA_ASSERT(sizeof(tBSA_DISC_REMOTE_DEV) == 0x20c, "tBSA_DISC_REMOTE_DEV");
BSA_ASSERT(offsetof(tBSA_DISC_REMOTE_DEV, rssi) == 0x104, "rssi");
BSA_ASSERT(offsetof(tBSA_DISC_REMOTE_DEV, services) == 0x108, "services");
BSA_ASSERT(offsetof(tBSA_DISC_REMOTE_DEV, eir_data) == 0x116, "eir_data");
BSA_ASSERT(offsetof(tBSA_DISC_REMOTE_DEV, inq_result_type) == 0x206, "inq_result_type");
BSA_ASSERT(offsetof(tBSA_DISC_REMOTE_DEV, ble_addr_type) == 0x207, "ble_addr_type");
BSA_ASSERT(offsetof(tBSA_DISC_REMOTE_DEV, device_type) == 0x208, "device_type");

typedef union {
	tBSA_DISC_REMOTE_DEV disc_new;     /* BSA_DISC_NEW_EVT */
	uint8_t raw[0x20c];                /* other events: not decoded here */
} tBSA_DISC_MSG;
/* VERIFIED: libbsa calls cback(event, msg+8) with the payload pointer untouched
 * (bsa_mgt_async_rx_hdlr -> bsa_disc_event_hdlr tail-calls with r1 = payload).
 * The payload buffer is freed after the callback returns: copy what you need. */
typedef void (tBSA_DISC_CBACK)(int event, tBSA_DISC_MSG *p_data);

/* tBSA_DISC_START -- size and the fields marked V are VERIFIED.
 * BSA_DiscStartInit (0x273f4): memset 0x20, +0 = 8, +0x18 = 1, +0xc = 0.
 * BSA_DiscStart (0x27560): returns 104 if +4 (cback) == NULL, saves +4 and +8 in
 * globals, sends the whole 0x20 bytes as message 200.
 * libbthal BLE scan (0x1ad80): +0 = 4, +4 = its callback, +8 = nb_devices global,
 * +0x18 = 0x10.  libbthal DiscStartUpdate (0x1b794): +0 = 8, +8 = 0, +0x1c = update.
 * Fields without V: SDK names at offsets consistent with the size (UNVERIFIED). */
typedef struct {
	int32_t  duration;             /* +0x00 V  x 1.28 s (Init: 8) */
	tBSA_DISC_CBACK *cback;        /* +0x04 V  required */
	int32_t  nb_devices;           /* +0x08 V  Amazon passes 0 */
	uint8_t  filter_type;          /* +0x0c V  0 = no filter (Init) */
	uint8_t  filter_cond[6];       /* +0x0d    BD_ADDR or CoD+mask */
	uint8_t  _pad13;               /* +0x13 */
	uint32_t services;             /* +0x14    service mask to look for */
	uint8_t  mode;                 /* +0x18 V  BSA_BLE_GENERAL_INQUIRY for LE */
	uint8_t  device_info;          /* +0x19 */
	uint8_t  brcm_filter;          /* +0x1a */
	uint8_t  skip_name_request;    /* +0x1b    1 = no remote-name requests */
	uint8_t  update;               /* +0x1c V  BSA_DISC_UPDATE_* */
	int8_t   inq_tx_power;         /* +0x1d */
	uint8_t  _pad1e[2];
} tBSA_DISC_START;
BSA_ASSERT(sizeof(tBSA_DISC_START) == 0x20, "tBSA_DISC_START");
BSA_ASSERT(offsetof(tBSA_DISC_START, nb_devices) == 8, "nb_devices");
BSA_ASSERT(offsetof(tBSA_DISC_START, mode) == 0x18, "mode");
BSA_ASSERT(offsetof(tBSA_DISC_START, update) == 0x1c, "update");

/* tBSA_DISC_ABORT -- VERIFIED size 4 (Init 0x277e4 zeroes 4; Abort sends 4 bytes, msg 0xc9). */
typedef struct { int dummy; } tBSA_DISC_ABORT;
BSA_ASSERT(sizeof(tBSA_DISC_ABORT) == 4, "tBSA_DISC_ABORT");

/* Function pointer types for dlsym (all return tBSA_STATUS, 0 = success). */
typedef tBSA_STATUS (*pfn_BSA_MgtOpenInit)(tBSA_MGT_OPEN *);
typedef tBSA_STATUS (*pfn_BSA_MgtOpen)(tBSA_MGT_OPEN *);
typedef tBSA_STATUS (*pfn_BSA_MgtCloseInit)(tBSA_MGT_CLOSE *);
typedef tBSA_STATUS (*pfn_BSA_MgtClose)(tBSA_MGT_CLOSE *);
typedef tBSA_STATUS (*pfn_BSA_BleEnableInit)(tBSA_BLE_ENABLE *);
typedef tBSA_STATUS (*pfn_BSA_BleEnable)(tBSA_BLE_ENABLE *);
typedef tBSA_STATUS (*pfn_BSA_DiscStartInit)(tBSA_DISC_START *);
typedef tBSA_STATUS (*pfn_BSA_DiscStart)(tBSA_DISC_START *);
typedef tBSA_STATUS (*pfn_BSA_DiscAbortInit)(tBSA_DISC_ABORT *);
typedef tBSA_STATUS (*pfn_BSA_DiscAbort)(tBSA_DISC_ABORT *);

/* ======================================================================
 * PART 2: GATT client
 * ======================================================================
 *
 * Call order (each BSA_Xxx is synchronous and returns a status; results that need
 * the radio come later as events on the BLE callback):
 *   MgtOpen (PART 1)
 *   BSA_BleEnable                 -> must return 0 (see "ownership" below)
 *   BSA_BleClAppRegister          {uuid = any 128-bit app UUID, p_cback}
 *                                 -> 0, and client_if is written back into the struct
 *                                 (the server's REG_EVT reply is consumed by libbsa;
 *                                 there is no app event for it)
 *   (scan, PART 1, so BTM knows the peer's address type)
 *   BSA_BleClConnect              {client_if, bd_addr, is_direct = 1}
 *        event BSA_BLE_CL_OPEN_EVT (1): status, conn_id, client_if, bd_addr
 *   BSA_BleClCfgMtu               {conn_id, mtu (e.g. 185 or 517)}
 *        event BSA_BLE_CL_CFG_MTU_EVT (12): status, conn_id, mtu
 *   BSA_BleClSearch               {conn_id, uuid (len 0 = all services)}
 *        events BSA_BLE_CL_SEARCH_RES_EVT (7) per service: conn_id, srvc_id
 *        event  BSA_BLE_CL_SEARCH_CMPL_EVT (6): status, conn_id
 *   BSA_BleClGetFirstChar         {conn_id, srvc_id (from SEARCH_RES), char_uuid_cond}
 *                                 -> synchronous: char_result + property filled in
 *   (BSA_BleClGetNextChar to iterate; BSA_BleClGetFirstCharDescr to find the CCCD)
 *   BSA_BleClNotifRegister        {client_if, notification_id = char_result, bd_addr}
 *                                 (local BTA registration only, no radio traffic)
 *   BSA_BleClWrite to the CCCD    {conn_id, char_id, descr = 1,
 *                                  descr_id = {char_id, {uuid16 0x2902, inst 0}},
 *                                  write_type = WRITE (2), len 2, value 01 00}
 *        event BSA_BLE_CL_WRITE_EVT (3): conn_id, status, ids
 *   BSA_BleClWrite to the char    {conn_id, char_id, write_type = 1 (no rsp) or 2,
 *                                  len <= 255, value}
 *        event BSA_BLE_CL_WRITE_EVT (3)  (for write-no-rsp too: standard BTA
 *        behaviour, UNVERIFIED here)
 *   incoming data: BSA_BLE_CL_NOTIF_EVT (8): conn_id, bda, char_id, len, value[],
 *        is_notify (0 = indication: answer with BSA_BleClIndConf {conn_id, char_id})
 *   BSA_BleClNotifDeregister (same struct as register), BSA_BleClClose {conn_id}
 *        event BSA_BLE_CL_CLOSE_EVT (5) (also when the peer drops the link)
 *   BSA_BleClAppDeregister {client_if}  -> event BSA_BLE_CL_DEREGISTER_EVT (0)
 *   BSA_BleDisable (only if our BleEnable returned 0), MgtClose.
 *
 * Ownership (VERIFIED, bsa_server): global at 0x203a78 = {u8 enabled; s16 owner}.
 *   BleEnable: Bluetooth off -> 208; owner != -1 -> 203; else owner = caller, 0.
 *   BleDisable: no owner -> 1601; caller != owner -> 205.
 *   AppRegister/Search/Write/Read/NotifReg/NotifDereg/Close/AppDereg/CfgMtu...:
 *   BLE off -> 1601 (0x641), caller != owner -> 205.  All BLE events are sent only
 *   to the owner.  btd registers GATT apps on demand (libbthal's register functions
 *   call BleEnable first), so whether btd holds it at a given moment can only be
 *   learnt at run time: BleEnable == 203 means btd has it, and our GATT client
 *   cannot work until btd lets go.  While WE own it, btd's own BLE use fails.
 *
 * Other gotchas:
 *  - libbsa keeps ONE BLE client callback per process (BSA_BleClAppRegister stores
 *    p_cback in a global, overwritten by the next registration).
 *  - BSA_BleClConnect has no address-type field: the stack takes it from what the
 *    scan saw (standard BTM behaviour; UNVERIFIED here).  Scan first, then connect
 *    promptly (iPhones rotate their random address).
 *  - UUIDs: tBT_UUID {len 2/4/16; uu}; 128-bit UUIDs are stored LSB first (byte 0 =
 *    last byte of the printed form), the Broadcom/BTA convention (UNVERIFIED here,
 *    test by comparing a SEARCH_RES uuid with a known service).
 *  - BSA_BleClSearch applies the uuid filter only when the 16-bit word at uuid.uu
 *    is non-zero (server: ldrh [req+8]); otherwise it searches all services.
 *    GetFirstChar uses the cond UUID only if cond.len != 0 (server: ldrh [req+0x20]).
 *  - Write payload max 255 bytes per call (value[255]); notifications carry up to
 *    600 bytes (value[600]).
 *  - Event payload buffers are freed after the callback returns: copy.
 *  - Server status codes seen: 0 ok, 200 bad conn_id (close), 203 BLE owned by
 *    another client, 205 not the BLE owner, 208 Bluetooth off, 209 null request
 *    (write), 1600 (0x640) NotifRegister refused by BTA, 1601 (0x641) BLE disabled.
 */

/* ---------------- GATT id types (BTA) ----------------
 * VERIFIED by sizes/offsets: libbsa's GetFirstChar/GetNextChar/GetFirstCharDescr/
 * GetNextCharDescr copy blocks of exactly 0x14 (tBT_UUID), 0x1c (SRVC_ID),
 * 0x34 (CHAR_ID) and 0x4c (CHAR_DESCR_ID) bytes (BSA_BleClGetFirstChar 0x364a4:
 * request {u16 @0, 0x30 bytes @4} = 0x34, reply 0x34 bytes + 1 byte property).
 * bsa_server's NOTIF builder copies 0x34 bytes (char_id) and 0x18 bytes (descr id),
 * its WRITE/READ builders 0x1c (srvc_id) + 0x18 + 0x18. */
#define BSA_LEN_UUID_16   2
#define BSA_LEN_UUID_32   4
#define BSA_LEN_UUID_128 16

typedef struct {
	uint16_t len;                 /* +0 2, 4 or 16; 0 = none */
	union {
		uint16_t uuid16;
		uint32_t uuid32;
		uint8_t  uuid128[16]; /* LSB first (see gotchas) */
	} uu;                         /* +4 */
} tBT_UUID;
BSA_ASSERT(sizeof(tBT_UUID) == 0x14, "tBT_UUID");
BSA_ASSERT(offsetof(tBT_UUID, uu) == 4, "tBT_UUID.uu");

typedef struct {
	tBT_UUID uuid;                /* +0x00 */
	uint8_t  inst_id;             /* +0x14 */
} tBTA_GATT_ID;
BSA_ASSERT(sizeof(tBTA_GATT_ID) == 0x18, "tBTA_GATT_ID");

typedef struct {
	tBTA_GATT_ID id;              /* +0x00 */
	uint8_t  is_primary;          /* +0x18 */
} tBTA_GATT_SRVC_ID;
BSA_ASSERT(sizeof(tBTA_GATT_SRVC_ID) == 0x1c, "tBTA_GATT_SRVC_ID");

typedef struct {
	tBTA_GATT_SRVC_ID srvc_id;    /* +0x00 */
	tBTA_GATT_ID char_id;         /* +0x1c */
} tBTA_GATTC_CHAR_ID;
BSA_ASSERT(sizeof(tBTA_GATTC_CHAR_ID) == 0x34, "tBTA_GATTC_CHAR_ID");

typedef struct {
	tBTA_GATTC_CHAR_ID char_id;   /* +0x00 */
	tBTA_GATT_ID descr_id;        /* +0x34 */
} tBTA_GATTC_CHAR_DESCR_ID;
BSA_ASSERT(sizeof(tBTA_GATTC_CHAR_DESCR_ID) == 0x4c, "tBTA_GATTC_CHAR_DESCR_ID");

/* characteristic properties (GATT spec values) */
#define BSA_GATT_CHAR_PROP_BIT_READ      0x02
#define BSA_GATT_CHAR_PROP_BIT_WRITE_NR  0x04
#define BSA_GATT_CHAR_PROP_BIT_WRITE     0x08
#define BSA_GATT_CHAR_PROP_BIT_NOTIFY    0x10
#define BSA_GATT_CHAR_PROP_BIT_INDICATE  0x20

/* write_type (tBTA_GATTC_WRITE_TYPE): GATT_WRITE_NO_RSP 1, GATT_WRITE 2 (BTA standard
 * values; the server passes the byte straight to BTA_GATTC_WriteCharValue, so the
 * values are BTA's: UNVERIFIED in this binary). */
#define BSA_BLE_WRITE_TYPE_NO_RSP 1
#define BSA_BLE_WRITE_TYPE_WRITE  2

#define BSA_GATT_UUID_CHAR_CLIENT_CONFIG 0x2902

/* ---------------- BLE client callback ----------------
 * Event codes as libbsa delivers them -- VERIFIED, and they DIFFER from the public
 * SDK enum after 3.  libbsa bsa_ble_event_hdlr (0x3b32c) maps server message ids to
 * codes: 0x6c5->0 0x6c6->1 0x6c8->2 0x6c9->3 0x6ca->4 0x6c7->5 0x6cc->6 0x6cb->7
 * 0x6cd->8 0x6ce->9 0x6cf->10 0x6d0->11 0x6d1->12 (0x6d2.. go to the GATT *server*
 * callback).  bsa_server (bsa_sv_bta_ble_cl_evt_hdlr, 0x17f314) sends: DEREG 0x6c5,
 * OPEN 0x6c6, READ 0x6c8, WRITE 0x6c9, EXEC 0x6ca, CLOSE 0x6c7, SEARCH_CMPL 0x6cc,
 * SEARCH_RES 0x6cb, NOTIF 0x6cd, CONGEST 0x6ce, CFG_MTU 0x6d1, and the two cache
 * events 0x6cf / 0x6d0 (names from the server's log strings; the cache names are
 * from the SDK).  The payload pointer is passed through untouched (r1). */
enum {
	BSA_BLE_CL_DEREGISTER_EVT  = 0,
	BSA_BLE_CL_OPEN_EVT        = 1,
	BSA_BLE_CL_READ_EVT        = 2,
	BSA_BLE_CL_WRITE_EVT       = 3,
	BSA_BLE_CL_EXEC_WRITE_EVT  = 4,   /* name ours: server's BTA_GATTC_EXEC_EVT */
	BSA_BLE_CL_CLOSE_EVT       = 5,
	BSA_BLE_CL_SEARCH_CMPL_EVT = 6,
	BSA_BLE_CL_SEARCH_RES_EVT  = 7,
	BSA_BLE_CL_NOTIF_EVT       = 8,
	BSA_BLE_CL_CONGEST_EVT     = 9,
	BSA_BLE_CL_CACHE_SAVE_EVT  = 10,  /* 300-byte payload, not decoded */
	BSA_BLE_CL_CACHE_LOAD_EVT  = 11,  /* 10-byte payload, not decoded */
	BSA_BLE_CL_CFG_MTU_EVT     = 12,
};

/* All event payloads below: VERIFIED in bsa_server's builders (0x17f4c4..0x180118):
 * each builds a local struct and sends (msg id, struct, size). */

/* DEREGISTER (0x6c5, 4 bytes): +0 status (u16 from BTA's u8), +2 client_if. */
typedef struct { uint16_t status; uint8_t client_if; uint8_t _pad; } tBSA_BLE_CL_DEREGISTER_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_DEREGISTER_MSG) == 4, "DEREGISTER_MSG");

/* OPEN (0x6c6, 12 bytes): +0 status, +2 conn_id, +4 client_if, +5 bd_addr (bdcpy). */
typedef struct {
	uint16_t status;              /* +0 0 = connected */
	uint16_t conn_id;             /* +2 */
	uint8_t  client_if;           /* +4 */
	BSA_BD_ADDR bd_addr;          /* +5 */
	uint8_t  _pad;
} tBSA_BLE_CL_OPEN_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_OPEN_MSG) == 12, "OPEN_MSG");
BSA_ASSERT(offsetof(tBSA_BLE_CL_OPEN_MSG, bd_addr) == 5, "OPEN_MSG.bd_addr");

/* CLOSE (0x6c7, 14 bytes): +0 status, +2 conn_id, +4 client_if, +5 remote_bda,
 * +12 reason (u16 from BTA +12). */
typedef struct {
	uint16_t status;              /* +0 */
	uint16_t conn_id;             /* +2 */
	uint8_t  client_if;           /* +4 */
	BSA_BD_ADDR remote_bda;       /* +5 */
	uint8_t  _pad;
	uint16_t reason;              /* +12 HCI disconnect reason */
} tBSA_BLE_CL_CLOSE_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_CLOSE_MSG) == 14, "CLOSE_MSG");
BSA_ASSERT(offsetof(tBSA_BLE_CL_CLOSE_MSG, reason) == 12, "CLOSE_MSG.reason");

/* SEARCH_RES (0x6cb, 32 bytes): +0 conn_id, +4 service (0x1c bytes from BTA +4). */
typedef struct {
	uint16_t conn_id;             /* +0 */
	uint16_t _pad;
	tBTA_GATT_SRVC_ID service_uuid; /* +4 pass this to GetFirstChar */
} tBSA_BLE_CL_SEARCH_RES_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_SEARCH_RES_MSG) == 0x20, "SEARCH_RES_MSG");

/* SEARCH_CMPL (0x6cc, 4 bytes): +0 status (u16 from BTA u8), +2 conn_id. */
typedef struct { uint16_t status; uint16_t conn_id; } tBSA_BLE_CL_SEARCH_CMPL_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_SEARCH_CMPL_MSG) == 4, "SEARCH_CMPL_MSG");

/* READ (0x6c8, 684 bytes): server bsa_sv_ble_cl_cback (0x17ec3c) flattens BTA's read
 * result (value pointer at BTA +0x50) into status +0, conn_id +2, srvc_id +4,
 * char_id +0x20, descr_type +0x38, len +0x50 (clamped to 600, logs "data truncated"),
 * value +0x52; the builder copies the value only when status == 0. */
typedef struct {
	uint16_t status;              /* +0x00 */
	uint16_t conn_id;             /* +0x02 */
	tBTA_GATT_SRVC_ID srvc_id;    /* +0x04 */
	tBTA_GATT_ID char_id;         /* +0x20 */
	tBTA_GATT_ID descr_type;      /* +0x38 */
	uint16_t len;                 /* +0x50 */
	uint8_t  value[600];          /* +0x52 */
	uint8_t  _pad[2];
} tBSA_BLE_CL_READ_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_READ_MSG) == 684, "READ_MSG");
BSA_ASSERT(offsetof(tBSA_BLE_CL_READ_MSG, value) == 0x52, "READ_MSG.value");

/* WRITE (0x6c9, 80 bytes): +0 conn_id (BTA +2), +2 status (BTA +0, the byte the server
 * logs as "write char complete. status"), +4 srvc_id, +0x20 char_id, +0x38 descr_type. */
typedef struct {
	uint16_t conn_id;             /* +0x00 */
	uint16_t status;              /* +0x02 */
	tBTA_GATT_SRVC_ID srvc_id;    /* +0x04 */
	tBTA_GATT_ID char_id;         /* +0x20 */
	tBTA_GATT_ID descr_type;      /* +0x38 */
} tBSA_BLE_CL_WRITE_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_WRITE_MSG) == 80, "WRITE_MSG");

/* NOTIF (0x6cd, 688 bytes): +0 conn_id (BTA +0), +2 bda (bdcpy BTA +2), +8 char_id
 * (0x34 bytes), +0x3c descr_type (0x18), +0x54 len, +0x56 value (copied if len != 0,
 * __memcpy_chk dest size 602), +0x2ae is_notify. */
typedef struct {
	uint16_t conn_id;             /* +0x000 */
	BSA_BD_ADDR bda;              /* +0x002 */
	tBTA_GATTC_CHAR_ID char_id;   /* +0x008 which characteristic */
	tBTA_GATT_ID descr_type;      /* +0x03c */
	uint16_t len;                 /* +0x054 */
	uint8_t  value[600];          /* +0x056 */
	uint8_t  is_notify;           /* +0x2ae 1 notification, 0 indication */
	uint8_t  _pad;
} tBSA_BLE_CL_NOTIF_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_NOTIF_MSG) == 688, "NOTIF_MSG");
BSA_ASSERT(offsetof(tBSA_BLE_CL_NOTIF_MSG, char_id) == 8, "NOTIF_MSG.char_id");
BSA_ASSERT(offsetof(tBSA_BLE_CL_NOTIF_MSG, len) == 0x54, "NOTIF_MSG.len");
BSA_ASSERT(offsetof(tBSA_BLE_CL_NOTIF_MSG, value) == 0x56, "NOTIF_MSG.value");
BSA_ASSERT(offsetof(tBSA_BLE_CL_NOTIF_MSG, is_notify) == 0x2ae, "NOTIF_MSG.is_notify");

/* CONGEST (0x6ce, 4 bytes): +0 conn_id, +2 congested. */
typedef struct { uint16_t conn_id; uint8_t congested; uint8_t _pad; } tBSA_BLE_CL_CONGEST_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_CONGEST_MSG) == 4, "CONGEST_MSG");

/* CFG_MTU (0x6d1, 6 bytes): +0 status, +2 conn_id, +4 mtu (log "status:0x%x, conn_id:%d, mtu:%d"). */
typedef struct { uint16_t status; uint16_t conn_id; uint16_t mtu; } tBSA_BLE_CL_CFG_MTU_MSG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_CFG_MTU_MSG) == 6, "CFG_MTU_MSG");

/* EXEC_WRITE (0x6ca, 4 bytes): +0 u16 from BTA byte +0, +2 u16 from BTA +2.  Which is
 * status and which conn_id is UNVERIFIED (not needed for plain writes). */
typedef struct { uint16_t a; uint16_t b; } tBSA_BLE_CL_EXEC_WRITE_MSG;

typedef union {
	tBSA_BLE_CL_DEREGISTER_MSG  cli_deregister;
	tBSA_BLE_CL_OPEN_MSG        cli_open;
	tBSA_BLE_CL_READ_MSG        cli_read;
	tBSA_BLE_CL_WRITE_MSG       cli_write;
	tBSA_BLE_CL_EXEC_WRITE_MSG  cli_exec_write;
	tBSA_BLE_CL_CLOSE_MSG       cli_close;
	tBSA_BLE_CL_SEARCH_CMPL_MSG cli_search_cmpl;
	tBSA_BLE_CL_SEARCH_RES_MSG  cli_search_res;
	tBSA_BLE_CL_NOTIF_MSG       cli_notif;
	tBSA_BLE_CL_CONGEST_MSG     cli_congest;
	tBSA_BLE_CL_CFG_MTU_MSG     cli_cfg_mtu;
} tBSA_BLE_MSG;
typedef void (tBSA_BLE_CBACK)(int event, tBSA_BLE_MSG *p_data);

/* ---------------- request structs ---------------- */

/* tBSA_BLE_CL_REGISTER -- VERIFIED.  Init (0x356dc) memsets 0x1c.  BSA_BleClAppRegister
 * (0x35830) needs p_cback (+0x18) != NULL, stores it globally, sends 0x1c bytes (msg
 * 0x6aa), reply {u16 status, u8 client_if @+2} -> written to +0x14.  libbthal
 * (0x20a40): +0 len = 16, +4..+0x13 the uuid bytes, +0x18 callback, reads +0x14.
 * (No sec_act field: the public SDK's version is 4 bytes longer.) */
typedef struct {
	tBT_UUID uuid;                /* +0x00 app UUID (len 16) */
	uint8_t  client_if;           /* +0x14 out */
	uint8_t  _pad[3];
	tBSA_BLE_CBACK *p_cback;      /* +0x18 */
} tBSA_BLE_CL_REGISTER;
BSA_ASSERT(sizeof(tBSA_BLE_CL_REGISTER) == 0x1c, "CL_REGISTER");
BSA_ASSERT(offsetof(tBSA_BLE_CL_REGISTER, client_if) == 0x14, "CL_REGISTER.client_if");
BSA_ASSERT(offsetof(tBSA_BLE_CL_REGISTER, p_cback) == 0x18, "CL_REGISTER.p_cback");

/* tBSA_BLE_CL_DEREGISTER -- VERIFIED: Init (0x37fa4) zeroes 1 byte, msg 0x6ab sends 1. */
typedef struct { uint8_t client_if; } tBSA_BLE_CL_DEREGISTER;
BSA_ASSERT(sizeof(tBSA_BLE_CL_DEREGISTER) == 1, "CL_DEREGISTER");

/* tBSA_BLE_CL_OPEN -- VERIFIED.  Init (0x35b58) zeroes 8 bytes; Connect sends 8 (msg
 * 0x6ac).  bsa_server's open handler logs client_if = [+0], is_direct = [+7] and the
 * address from [+1..+6], then copies the 8 bytes to its BTA-side worker. */
typedef struct {
	uint8_t  client_if;           /* +0 */
	BSA_BD_ADDR bd_addr;          /* +1 */
	uint8_t  is_direct;           /* +7 1 = direct connection, 0 = background */
} tBSA_BLE_CL_OPEN;
BSA_ASSERT(sizeof(tBSA_BLE_CL_OPEN) == 8, "CL_OPEN");

/* tBSA_BLE_CL_CLOSE -- VERIFIED: Init zeroes 2 bytes, msg 0x6ad sends 2; the server
 * uses the u16 as conn_id (unknown conn_id -> 200). */
typedef struct { uint16_t conn_id; } tBSA_BLE_CL_CLOSE;
BSA_ASSERT(sizeof(tBSA_BLE_CL_CLOSE) == 2, "CL_CLOSE");

/* tBSA_BLE_CL_SEARCH -- VERIFIED.  Init (0x360b0) memsets 0x18, msg 0x6b0 sends 0x18.
 * Server (0x1836f0): conn_id = u16 [+0]; uuid filter = (+4) if u16 [+8] != 0 else NULL. */
typedef struct {
	uint16_t conn_id;             /* +0 */
	uint16_t _pad;
	tBT_UUID uuid;                /* +4 service filter; len 0 = all */
} tBSA_BLE_CL_SEARCH;
BSA_ASSERT(sizeof(tBSA_BLE_CL_SEARCH) == 0x18, "CL_SEARCH");

/* tBSA_BLE_CL_GET_FIRST_CHAR -- VERIFIED.  Init (0x36350) memsets 0x6c.
 * BSA_BleClGetFirstChar (0x364a4) sends {u16 @0, 0x30 bytes from +4} = 0x34 bytes
 * (msg 0x6b1); on reply status 0 copies 0x34 bytes to +0x34 and 1 byte to +0x68.
 * Server (0x1839b8): BTA_GATTC_GetFirstChar(conn_id [+0], &srvc_id [+4],
 * cond = [+0x20] if its len != 0 else NULL, &result, &property). */
typedef struct {
	uint16_t conn_id;                 /* +0x00 */
	uint16_t _pad;
	tBTA_GATT_SRVC_ID srvc_id;        /* +0x04 */
	tBT_UUID char_uuid_cond;          /* +0x20 */
	tBTA_GATTC_CHAR_ID char_result;   /* +0x34 out */
	uint8_t  property;                /* +0x68 out BSA_GATT_CHAR_PROP_BIT_* */
	uint8_t  _pad2[3];
} tBSA_BLE_CL_GET_FIRST_CHAR;
BSA_ASSERT(sizeof(tBSA_BLE_CL_GET_FIRST_CHAR) == 0x6c, "GET_FIRST_CHAR");
BSA_ASSERT(offsetof(tBSA_BLE_CL_GET_FIRST_CHAR, char_result) == 0x34, "GFC.char_result");
BSA_ASSERT(offsetof(tBSA_BLE_CL_GET_FIRST_CHAR, property) == 0x68, "GFC.property");

/* tBSA_BLE_CL_GET_NEXT_CHAR -- sizes VERIFIED (Init 0x367e0 memsets 0x84; GetNextChar
 * 0x36934 sends u16 @0 + 0x34 bytes from +4 + 0x14 bytes from +0x38 = 0x4c (msg
 * 0x6b2), copies 0x34 reply bytes to +0x4c and 1 byte to +0x80).  Field meaning
 * (start = previous result, cond) from the SDK pattern. */
typedef struct {
	uint16_t conn_id;                 /* +0x00 */
	uint16_t _pad;
	tBTA_GATTC_CHAR_ID start_char_id; /* +0x04 */
	tBT_UUID char_uuid_cond;          /* +0x38 */
	tBTA_GATTC_CHAR_ID char_result;   /* +0x4c out */
	uint8_t  property;                /* +0x80 out */
	uint8_t  _pad2[3];
} tBSA_BLE_CL_GET_NEXT_CHAR;
BSA_ASSERT(sizeof(tBSA_BLE_CL_GET_NEXT_CHAR) == 0x84, "GET_NEXT_CHAR");

/* tBSA_BLE_CL_GET_FIRST_CHAR_DESCR -- sizes VERIFIED (Init 0x36c7c memsets 0x98;
 * 0x36dd0 sends u16 @0 + 0x34 from +4 + 0x14 from +0x38 = 0x4c (msg 0x6b3), copies
 * 0x4c reply bytes to +0x4c).  Meaning of +0x38 (descriptor uuid condition) by
 * analogy with GetFirstChar: UNVERIFIED. */
typedef struct {
	uint16_t conn_id;                       /* +0x00 */
	uint16_t _pad;
	tBTA_GATTC_CHAR_ID char_id;             /* +0x04 */
	tBT_UUID descr_uuid_cond;               /* +0x38 */
	tBTA_GATTC_CHAR_DESCR_ID descr_result;  /* +0x4c out */
} tBSA_BLE_CL_GET_FIRST_CHAR_DESCR;
BSA_ASSERT(sizeof(tBSA_BLE_CL_GET_FIRST_CHAR_DESCR) == 0x98, "GET_FIRST_CHAR_DESCR");

/* tBSA_BLE_CL_GET_NEXT_CHAR_DESCR -- sizes VERIFIED (Init 0x370e0 memsets 0xb0; sends
 * u16 @0 + 0x4c from +4 + 0x14 from +0x50 = 0x64 (msg 0x6b4), result 0x4c to +0x64). */
typedef struct {
	uint16_t conn_id;                       /* +0x00 */
	uint16_t _pad;
	tBTA_GATTC_CHAR_DESCR_ID start_descr_id;/* +0x04 */
	tBT_UUID descr_uuid_cond;               /* +0x50 */
	tBTA_GATTC_CHAR_DESCR_ID descr_result;  /* +0x64 out */
} tBSA_BLE_CL_GET_NEXT_CHAR_DESCR;
BSA_ASSERT(sizeof(tBSA_BLE_CL_GET_NEXT_CHAR_DESCR) == 0xb0, "GET_NEXT_CHAR_DESCR");

/* tBSA_BLE_CL_WRITE -- VERIFIED.  Init (0x377c4) memsets 0x18c; msg 0x6af sends 0x18c.
 * Server copies the 396 bytes and its worker (0x17dfac) does:
 *   [+0x189]==1: BTA_GATTC_PrepareWrite(conn_id, +4, offset 0, len [+0x3a], +0x3c, auth [+0x13b])
 *   [+0x18a]==1: BTA_GATTC_ExecuteWrite(conn_id, [+0x18b])
 *   [+0x188]==1: BTA_GATTC_WriteCharDescr(conn_id, +0x13c, type [+0x38], {len,+0x3c}, auth)
 *   else       : BTA_GATTC_WriteCharValue(conn_id, +4, type [+0x38], len [+0x3a], +0x3c, auth)
 * then replies status 0 at once (the radio result comes as BSA_BLE_CL_WRITE_EVT).
 * The three bytes after `descr` are Oasis-specific (not in the public SDK); keep 0. */
#define BSA_BLE_CL_WRITE_MAX 255
typedef struct {
	uint16_t conn_id;                       /* +0x000 */
	uint16_t _pad;
	tBTA_GATTC_CHAR_ID char_id;             /* +0x004 */
	uint8_t  write_type;                    /* +0x038 BSA_BLE_WRITE_TYPE_* */
	uint8_t  _pad2;
	uint16_t len;                           /* +0x03a <= 255 */
	uint8_t  value[BSA_BLE_CL_WRITE_MAX];   /* +0x03c */
	uint8_t  auth_req;                      /* +0x13b 0 = none */
	tBTA_GATTC_CHAR_DESCR_ID descr_id;      /* +0x13c used when descr = 1 */
	uint8_t  descr;                         /* +0x188 1 = write a descriptor */
	uint8_t  prep_write;                    /* +0x189 1 = prepare write (offset 0) */
	uint8_t  exec_write;                    /* +0x18a 1 = execute write */
	uint8_t  is_execute;                    /* +0x18b arg of execute write */
} tBSA_BLE_CL_WRITE;
BSA_ASSERT(sizeof(tBSA_BLE_CL_WRITE) == 0x18c, "CL_WRITE");
BSA_ASSERT(offsetof(tBSA_BLE_CL_WRITE, write_type) == 0x38, "CL_WRITE.write_type");
BSA_ASSERT(offsetof(tBSA_BLE_CL_WRITE, len) == 0x3a, "CL_WRITE.len");
BSA_ASSERT(offsetof(tBSA_BLE_CL_WRITE, value) == 0x3c, "CL_WRITE.value");
BSA_ASSERT(offsetof(tBSA_BLE_CL_WRITE, auth_req) == 0x13b, "CL_WRITE.auth_req");
BSA_ASSERT(offsetof(tBSA_BLE_CL_WRITE, descr_id) == 0x13c, "CL_WRITE.descr_id");
BSA_ASSERT(offsetof(tBSA_BLE_CL_WRITE, descr) == 0x188, "CL_WRITE.descr");

/* tBSA_BLE_CL_READ -- size VERIFIED (Init 0x3751c memsets 0x88 and sets u16 [+4] = 2,
 * i.e. char_id.srvc_id.id.uuid.len = 16-bit; msg 0x6ae sends 0x88).  Fields after
 * +4: SDK order, consistent with the size: UNVERIFIED (not needed for notify/write). */
typedef struct {
	uint16_t conn_id;                       /* +0x00 */
	uint16_t _pad;
	tBTA_GATTC_CHAR_ID char_id;             /* +0x04 */
	tBTA_GATTC_CHAR_DESCR_ID descr_id;      /* +0x38 */
	uint8_t  auth_req;                      /* +0x84 */
	uint8_t  descr;                         /* +0x85 */
	uint8_t  _pad2[2];
} tBSA_BLE_CL_READ;
BSA_ASSERT(sizeof(tBSA_BLE_CL_READ) == 0x88, "CL_READ");

/* tBSA_BLE_CL_NOTIFREG / NOTIFDEREG -- VERIFIED.  Inits (0x37d04, 0x3823c) memset 0x40;
 * msgs 0x6b5 / 0x6b6 send 0x40.  Server (0x183e84): BTA_GATTC_RegisterForNotifications(
 * client_if [+0], bda +0x38, char_id +4); failure -> status 1600. */
typedef struct {
	uint8_t  client_if;                     /* +0x00 */
	uint8_t  _pad[3];
	tBTA_GATTC_CHAR_ID notification_id;     /* +0x04 */
	BSA_BD_ADDR bd_addr;                    /* +0x38 */
	uint8_t  _pad2[2];
} tBSA_BLE_CL_NOTIFREG;
typedef tBSA_BLE_CL_NOTIFREG tBSA_BLE_CL_NOTIFDEREG;
BSA_ASSERT(sizeof(tBSA_BLE_CL_NOTIFREG) == 0x40, "CL_NOTIFREG");
BSA_ASSERT(offsetof(tBSA_BLE_CL_NOTIFREG, bd_addr) == 0x38, "CL_NOTIFREG.bd_addr");

/* tBSA_BLE_CL_INDCONF -- size VERIFIED (Init 0x37a64 memsets 0x38; msg 0x6b8 sends 0x38);
 * {conn_id, char_id} from the SDK, consistent with the size. */
typedef struct {
	uint16_t conn_id;                       /* +0x00 */
	uint16_t _pad;
	tBTA_GATTC_CHAR_ID char_id;             /* +0x04 */
} tBSA_BLE_CL_INDCONF;
BSA_ASSERT(sizeof(tBSA_BLE_CL_INDCONF) == 0x38, "CL_INDCONF");

/* tBSA_BLE_CL_CFG_MTU -- VERIFIED: Init (0x3877c) zeroes 4; msg 0x6ba sends 4; server
 * (0x1834fc) calls BTA_GATTC_ConfigureMTU(u16 [+0], u16 [+2]). */
typedef struct { uint16_t conn_id; uint16_t mtu; } tBSA_BLE_CL_CFG_MTU;
BSA_ASSERT(sizeof(tBSA_BLE_CL_CFG_MTU) == 4, "CL_CFG_MTU");

/* ---------------- function pointer types for dlsym ---------------- */
/* tBSA_BLE_CL_CACHE_LOAD -- the answer to BSA_BLE_CL_CACHE_LOAD_EVT (11), which comes with every OPEN: until it is
 * given, the server does nothing more on that link (no search, no MTU; the iPhone hung up after ~12 s, reason 19:
 * seen on the Oasis 2026-11-14). VERIFIED size: BSA_BleClCacheLoadInit memsets 0x128; BSA_BleClCacheLoad sends 0x128
 * bytes (msg 0x6b7). Fields from the SDK's order (16 bytes, then 10 attributes of 0x1c): "nothing saved" = more 0,
 * num_attr 0, conn_id, bd_addr; accepted (0) on the Oasis, the server then discovers by itself. The event's payload
 * seen: u16 conn_id, u16 status, bd_addr[6] (10 bytes). */
typedef struct {
	uint16_t more, num_attr, attr_index, conn_id;   /* +0x00 */
	BSA_BD_ADDR bd_addr;                             /* +0x08 */
	uint8_t  _pad[2];
	uint8_t  attr[0x118];                            /* +0x10 10 x tBTA_GATTC_NV_ATTR (0x1c), unused */
} tBSA_BLE_CL_CACHE_LOAD;
BSA_ASSERT(sizeof(tBSA_BLE_CL_CACHE_LOAD) == 0x128, "CL_CACHE_LOAD");
typedef struct { uint16_t conn_id, status; BSA_BD_ADDR bd_addr; } tBSA_BLE_CL_CACHE_LOAD_MSG;
typedef tBSA_STATUS (*pfn_BSA_BleClCacheLoadInit)(tBSA_BLE_CL_CACHE_LOAD *);
typedef tBSA_STATUS (*pfn_BSA_BleClCacheLoad)(tBSA_BLE_CL_CACHE_LOAD *);
typedef tBSA_STATUS (*pfn_BSA_BleDisableInit)(tBSA_BLE_DISABLE *);
typedef tBSA_STATUS (*pfn_BSA_BleDisable)(tBSA_BLE_DISABLE *);
typedef tBSA_STATUS (*pfn_BSA_BleClAppRegisterInit)(tBSA_BLE_CL_REGISTER *);
typedef tBSA_STATUS (*pfn_BSA_BleClAppRegister)(tBSA_BLE_CL_REGISTER *);
typedef tBSA_STATUS (*pfn_BSA_BleClAppDeregisterInit)(tBSA_BLE_CL_DEREGISTER *);
typedef tBSA_STATUS (*pfn_BSA_BleClAppDeregister)(tBSA_BLE_CL_DEREGISTER *);
typedef tBSA_STATUS (*pfn_BSA_BleClConnectInit)(tBSA_BLE_CL_OPEN *);
typedef tBSA_STATUS (*pfn_BSA_BleClConnect)(tBSA_BLE_CL_OPEN *);
typedef tBSA_STATUS (*pfn_BSA_BleClCloseInit)(tBSA_BLE_CL_CLOSE *);
typedef tBSA_STATUS (*pfn_BSA_BleClClose)(tBSA_BLE_CL_CLOSE *);
typedef tBSA_STATUS (*pfn_BSA_BleClSearchInit)(tBSA_BLE_CL_SEARCH *);
typedef tBSA_STATUS (*pfn_BSA_BleClSearch)(tBSA_BLE_CL_SEARCH *);
typedef tBSA_STATUS (*pfn_BSA_BleClGetFirstCharInit)(tBSA_BLE_CL_GET_FIRST_CHAR *);
typedef tBSA_STATUS (*pfn_BSA_BleClGetFirstChar)(tBSA_BLE_CL_GET_FIRST_CHAR *);
typedef tBSA_STATUS (*pfn_BSA_BleClGetNextCharInit)(tBSA_BLE_CL_GET_NEXT_CHAR *);
typedef tBSA_STATUS (*pfn_BSA_BleClGetNextChar)(tBSA_BLE_CL_GET_NEXT_CHAR *);
typedef tBSA_STATUS (*pfn_BSA_BleClGetFirstCharDescrInit)(tBSA_BLE_CL_GET_FIRST_CHAR_DESCR *);
typedef tBSA_STATUS (*pfn_BSA_BleClGetFirstCharDescr)(tBSA_BLE_CL_GET_FIRST_CHAR_DESCR *);
typedef tBSA_STATUS (*pfn_BSA_BleClGetNextCharDescrInit)(tBSA_BLE_CL_GET_NEXT_CHAR_DESCR *);
typedef tBSA_STATUS (*pfn_BSA_BleClGetNextCharDescr)(tBSA_BLE_CL_GET_NEXT_CHAR_DESCR *);
typedef tBSA_STATUS (*pfn_BSA_BleClWriteInit)(tBSA_BLE_CL_WRITE *);
typedef tBSA_STATUS (*pfn_BSA_BleClWrite)(tBSA_BLE_CL_WRITE *);
typedef tBSA_STATUS (*pfn_BSA_BleClReadInit)(tBSA_BLE_CL_READ *);
typedef tBSA_STATUS (*pfn_BSA_BleClRead)(tBSA_BLE_CL_READ *);
typedef tBSA_STATUS (*pfn_BSA_BleClNotifRegisterInit)(tBSA_BLE_CL_NOTIFREG *);
typedef tBSA_STATUS (*pfn_BSA_BleClNotifRegister)(tBSA_BLE_CL_NOTIFREG *);
typedef tBSA_STATUS (*pfn_BSA_BleClNotifDeregisterInit)(tBSA_BLE_CL_NOTIFDEREG *);
typedef tBSA_STATUS (*pfn_BSA_BleClNotifDeregister)(tBSA_BLE_CL_NOTIFDEREG *);
typedef tBSA_STATUS (*pfn_BSA_BleClIndConfInit)(tBSA_BLE_CL_INDCONF *);
typedef tBSA_STATUS (*pfn_BSA_BleClIndConf)(tBSA_BLE_CL_INDCONF *);
typedef tBSA_STATUS (*pfn_BSA_BleClCfgMtuInit)(tBSA_BLE_CL_CFG_MTU *);
typedef tBSA_STATUS (*pfn_BSA_BleClCfgMtu)(tBSA_BLE_CL_CFG_MTU *);

#endif /* BSA_BLE_H */
