/*
 * btd_int.h — Internal state and cross-module interfaces for cyberslate-btd.
 *
 * Modules under src/daemons/:
 *   cyberslate_btd.c — lifecycle, HCI/GAP pairing security, state persistence, slot/connect queue, control CLI
 *   btd_audio.c      — per-slot A2DP SBC streaming, mixing, volume pip / click overlay, direct PCM UNIX server
 *   btd_profiles.c   — A2DP, AVRCP, HFP AG / SCO / call volume / AT+CHUP / VRA, Apple battery, HID/uhid, BLE GATT
 *   btd_stpbt.c      — HCI H4 transport (/dev/stpbt or host UNIX socket) + MT6631 quirks
 */
#ifndef BTD_INT_H
#define BTD_INT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "btstack_config.h"
#include "btstack_event.h"
#include "btstack_run_loop.h"
#include "btstack_util.h"
#include "gap.h"
#include "hci.h"
#include "ble/gatt_client.h"
#include "classic/a2dp_source.h"
#include "classic/avdtp_source.h"
#include "classic/avrcp.h"
#include "classic/avrcp_controller.h"
#include "classic/avrcp_target.h"
#include "classic/btstack_sbc.h"
#include "classic/btstack_sbc_bluedroid.h"
#include "classic/hfp_ag.h"
#include "classic/hid_host.h"

#define MAX_SLOTS          2
#define MAX_PAIRED         16
#define MAX_FOUND          24
#define MAX_CTL_CLIENTS    16
#define MAX_PCM_CLIENTS    16

/* Direct PCM socket protocol (backward-compatible with cyberslate-play + dual-headset route) */
#define PCM_IN_RATE        48000
enum {
	PCM_CMD_PCM   = 1,
	PCM_CMD_FLUSH = 2,
	PCM_CMD_PAUSE = 3,
	PCM_CMD_DRAIN = 4,
	PCM_CMD_CLICK = 5,
	PCM_CMD_ROUTE = 6,   /* 4-byte uint32_t mask: 0=default, 1=slot1, 2=slot2, 3=both */
};
typedef struct { uint32_t cmd, len; } pcm_hdr_t;

/* Per-slot stereo PCM ring buffer: 16384 stereo frames (~341 ms at 48 kHz) */
#define RING_FRAMES        16384
#define RING_MASK          (RING_FRAMES - 1)
#define SBC_STORAGE_SIZE   1030
#define AUDIO_TICK_MS      10
#define IDLE_SUSPEND_MS    3500
#define CLICK_MAX_FRAMES   16384u

typedef struct {
	int      slot_id;            /* 1 or 2 */
	int      active;             /* assigned / connecting / connected */
	bd_addr_t addr;
	char     name[64];
	uint32_t cod;

	/* A2DP Source */
	avdtp_stream_endpoint_t *sep;
	uint8_t  local_seid;
	uint8_t  remote_seid;
	uint8_t  sbc_cfg_buf[4];
	uint16_t a2dp_cid;
	int      a2dp_sig_open;
	int      a2dp_stream_open;
	int      a2dp_streaming;
	int      a2dp_starting;
	int      a2dp_pausing;
	int      a2dp_paused_for_sco;
	uint32_t a2dp_starting_ms;
	uint32_t a2dp_pausing_ms;
	uint32_t a2dp_start_retry_ms;
	int      a2dp_start_fails;
	uint32_t hfp_only_at_ms;     /* HFP SLC established without A2DP yet (auto-open A2DP fallback) */
	int      hfp_a2dp_nudged;

	/* SBC encoder state (independent per headset) */
	const btstack_sbc_encoder_t    *sbc_enc;
	btstack_sbc_encoder_bluedroid_t sbc_state;
	int      sbc_configured;
	int      sbc_freq;
	int      sbc_channels;
	int      sbc_blocks;
	int      sbc_subbands;
	btstack_sbc_channel_mode_t      sbc_ch_mode;
	btstack_sbc_allocation_method_t sbc_alloc;
	int      sbc_bitpool;
	uint16_t max_media_payload;
	uint8_t  sbc_storage[SBC_STORAGE_SIZE];
	int      sbc_storage_count;
	int      sbc_ready_to_send;
	uint32_t rtp_timestamp;
	uint32_t last_tick_ms;
	uint32_t samples_ready;
	uint32_t acc_missed;
	uint32_t last_audio_ms;
	uint32_t last_pcm_ms;        /* last real PCM audio pushed (excludes software volume pip) */
	uint32_t sbc_req_ms;
	uint32_t pkts_sent;
	uint32_t can_send_reqs;
	uint32_t can_send_cbs;
	uint32_t send_errs;
	uint32_t pcm_frames_in;
	uint32_t a2dp_sig_at_ms;     /* incoming A2DP signaling timestamp (fallback stream open) */
	int      a2dp_stream_nudged;

	/* 48 kHz stereo PCM ring buffer (plus optional 48k -> 44.1k phase accumulator) */
	int16_t  ring[RING_FRAMES * 2];
	uint32_t r_head;
	uint32_t r_tail;
	double   rs_pos;
	int16_t  rs_prev[2][2];

	/* Built-in test tone generator (for CLI `tone` verification) */
	double   tone_phase;
	double   tone_hz;
	uint32_t tone_frames_left;

	/* Soft volume-change feedback pip (warm pop, played only when idle) */
	uint32_t pip_pad_left;
	uint32_t pip_total;
	uint32_t pip_pos;
	double   pip_hz;

	/* Low-latency UI feedback click overlay (play/pause/skip): mixed ahead of ring, survives pause/flush */
	int16_t  click_buf[CLICK_MAX_FRAMES * 2];
	uint32_t click_pad_left;
	uint32_t click_pos;
	uint32_t click_len;
	double   click_rs_pos;
	int16_t  click_rs_prev[2];

	/* AVRCP */
	uint16_t avrcp_cid;
	int      avrcp_connected;
	int      avrcp_playing;      /* -1 unknown, 0 paused, 1 playing */
	int      vol;                /* 0..127, -1 unknown */

	/* HFP AG */
	hci_con_handle_t hfp_acl;
	hci_con_handle_t sco_handle;
	int      hfp_connected;
	int      hfp_connecting;     /* 1 while AG-initiated HFP SLC handshake is in flight */
	int      hfp_retries;        /* backoff attempts when initial SDP/RFCOMM collides with A2DP/AVRCP */
	uint32_t hfp_retry_at_ms;    /* scheduled time (0 = none) for staggered / retry HFP SLC connect */
	int      hfp_codec;          /* 1=CVSD, 2=mSBC */
	int      call_vol;           /* 0..15, -1 unknown (HFP speaker gain +VGS) */
	int      vra_active;         /* 1 while HFP voice recognition (AT+BVRA=1) is open on this slot */
	int      vra_closing;        /* 1 while AG-initiated SCO/VR close is awaiting VRA_DEACTIVATED */
	int      batt;               /* 0..100, -1 unknown */
	int      batt_chg;           /* 0 or 1 */
} Slot;

typedef struct {
	bd_addr_t addr;
	char     name[64];
	uint32_t cod;
	int      hid;
	int      paired;
} PairedDev;

typedef struct {
	bd_addr_t addr;
	char     name[64];
	uint32_t cod;
	int      rssi;
	int      name_req;
} FoundDev;

typedef struct {
	int      fd;
	int      subscribed;
	int      holds_mic;          /* 0=none, 1/2=auto-releases SCO on disconnect */
	char     buf[2048];
	size_t   len;
	btstack_data_source_t ds;
} CtlClient;

typedef struct {
	int      fd;
	uint32_t route;              /* 0=default, 1=slot1, 2=slot2, 3=both */
	int      paused;
	int      sent_pcm;
	int      drain_pending;
	int      have_hdr;
	pcm_hdr_t hdr;
	uint8_t  hdr_buf[sizeof(pcm_hdr_t)];
	size_t   hdr_got;
	uint8_t  payload[65536];
	size_t   pay_got;
	btstack_data_source_t ds;
} PcmClient;

typedef struct {
	int       active;
	int       in_flight;
	int       want_slot;
	int       retries;
	bd_addr_t addr;
	uint32_t  not_before_ms;
	uint32_t  started_ms;
} ConnReq;

enum { BLE_IDLE = 0, BLE_CONNECTING, BLE_SVC_DISC, BLE_CHR_DISC, BLE_CCCD, BLE_READY };
typedef struct {
	int      scanning;
	int      state;
	hci_con_handle_t con_handle;
	bd_addr_t addr;
	uint8_t  addr_type;
	uint8_t  svc_uuid[16];
	uint8_t  chr_uuid[16];
	gatt_client_service_t svc;
	int      have_svc;
	gatt_client_characteristic_t chr;
	int      have_chr;
	gatt_client_notification_t notif;
	int      notif_registered;
	uint16_t mtu;
	uint8_t  write_buf[600];
	uint16_t write_len;
	int      write_in_flight;
} BleClient;

/* Shared daemon state (defined in cyberslate_btd.c) */
extern const char *cfg_pcm_sock;
extern int         g_default_route;
extern int         g_sco_slot;
extern int         g_sco_want_slot;
extern int         g_sco_opening_slot;
extern uint32_t    g_sco_opening_ms;
extern int         g_sco_cancel_pending;
extern int         g_sco_want_wide;
extern int         g_sco_want_call;
extern int         g_sco_call_mode;    /* 0=none, 1=BTstack call SM (single-HFP), 2=per-ACL +CIEV:2,1 (dual-HFP) */
extern int         g_sco_call_slot;    /* 1 or 2 when g_sco_call_mode != 0 */
extern int         g_sco_closing;
extern uint32_t    g_sco_keep_until;   /* non-zero monotonic ms deadline while SCO is kept for a hand-over */
extern int         g_last_apple_slot;
extern Slot        g_slots[MAX_SLOTS];
extern ConnReq     g_conn_q[MAX_SLOTS];
extern uint16_t    g_hid_cid;
extern bd_addr_t   g_hid_addr;
extern BleClient   g_ble;

/* Core helpers (cyberslate_btd.c) */
void btd_log(const char *fmt, ...);
void btd_broadcast(const char *fmt, ...);
int  btd_addr_zero(const bd_addr_t a);
int  btd_addr_eq(const bd_addr_t a, const bd_addr_t b);
void btd_addr_fmt(const bd_addr_t a, char *out, size_t n);
void btd_ensure_parent_dir(const char *path);
int  btd_pair_allowed(const bd_addr_t addr);
PairedDev *btd_find_paired(const bd_addr_t addr);
PairedDev *btd_upsert_paired(const bd_addr_t addr, const char *name, uint32_t cod, int hid);
void btd_state_save(void);
void btd_conn_queue_pump(uint32_t now_ms);

Slot *btd_slot_by_addr(const bd_addr_t addr);
Slot *btd_slot_by_a2dp_cid(uint16_t cid);
Slot *btd_slot_by_avrcp_cid(uint16_t cid);
Slot *btd_slot_by_hfp_acl(hci_con_handle_t h);
Slot *btd_slot_assign(const bd_addr_t addr, int want_slot);
void  btd_slot_clear_audio(Slot *s);
void  btd_slot_reset(Slot *s);
int   btd_slot_connected(const Slot *s);
void  btd_emit_state_event(void);
void  btd_emit_slot_event(const Slot *s);

/* Audio / PCM server (btd_audio.c) */
uint32_t btd_ring_avail(const Slot *s);
int      btd_slot_has_audio(const Slot *s);
void     btd_slot_set_avrcp_playing(Slot *s, int playing);
void     btd_slot_queue_vol_pip(Slot *s, int vol, uint32_t now_ms);
void     btd_slot_ensure_streaming(Slot *s, uint32_t now_ms);
void     btd_slot_send_media_packet(Slot *s);
void     btd_audio_timer_cb(btstack_timer_source_t *ts);
int      btd_pcm_server_init(void);
void     btd_pcm_server_shutdown(void);
int      btd_pcm_active_count(void);

/* Profiles / HFP / SCO / AVRCP / HID / BLE (btd_profiles.c) */
int  btd_gain15_to_vol127(int gain);
int  btd_vol127_to_gain15(int vol);
int  btd_slot_reported_vol(const Slot *s);
void btd_slot_set_call_gain(Slot *s, int gain, const char *why);
void btd_slot_set_volume(Slot *s, int vol, int quiet, uint32_t now_ms);
void btd_sco_reset_state(void);
void btd_sco_call_begin(Slot *s);
void btd_sco_call_end(void);
void btd_resume_a2dp_after_sco(void);
void btd_maybe_open_sco(void);
void btd_mic_close_internal(const char *why);
void btd_mic_close_keep(uint32_t now_ms);
void btd_mic_keep_tick(uint32_t now_ms);
void btd_mic_open_parse(const char *args, int *sid, int *want_wide, int *want_hold, int *want_call);
int  btd_swap_slot_id(int id);
bool btd_hfp_call_sm_handler(hfp_ag_call_event_t event);

void btd_a2dp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size);
void btd_avrcp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size);
void btd_avrcp_target_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size);
void btd_avrcp_controller_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size);
void btd_hfp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size);
void btd_hid_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size);
void btd_uhid_destroy(void);

void btd_ble_hex_encode(const uint8_t *in, size_t n, char *out, size_t cap);
int  btd_ble_hex_decode(const char *s, uint8_t *out, size_t max_n);
void btd_ble_reset(int emit_closed);
void btd_ble_gatt_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size);

#endif
