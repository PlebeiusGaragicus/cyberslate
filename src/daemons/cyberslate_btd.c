/*
 * cyberslate_btd.c — CyberSlate's standalone pure-Linux Bluetooth & Dual-Headset Audio daemon.
 *
 * Replaces Amazon's btmanagerd, acsbtfd, audiomgrd, broadcastd, and lipc Bluetooth paths with a single static
 * BlueKitchen BTstack daemon speaking standard HCI H4 directly over MT6631's /dev/stpbt:
 *   - Dual concurrent A2DP Source + AVRCP (Headset #1 and Headset #2 simultaneously!)
 *   - Independent per-headset PCM routing over /var/run/cyberslate/a2dp.pcm (to=both | 1 | 2)
 *   - Dual HFP AG control links (battery %, charging, voice button per slot) + shared single eSCO mic (/dev/rossini_sco)
 *   - Classic discovery, SSP pairing (confirmed for headsets, 6-digit passkey event for keyboards), TLV link keys (0600)
 *   - Pairing only with the address a `pair` / `connect` command named, for two minutes; incoming links only from
 *     that address or a paired device (the radio answers pages whenever it is on: pair_allowed, incoming_filter)
 *   - HID Host (paired Bluetooth keyboards -> /dev/uhid on Linux)
 *   - Radio-mode policy enforcement (config/radio.conf: No emissions blocks BT; Boondocking allows BT)
 *   - Line-oriented UNIX control/event socket (/var/run/cyberslate/btd.sock) + --cmd one-shot CLI
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/uhid.h>
#endif

#include "btstack_config.h"
#include "btstack_event.h"
#include "btstack_memory.h"
#include "btstack_run_loop.h"
#include "btstack_run_loop_posix.h"
#include "btstack_tlv.h"
#include "btstack_tlv_posix.h"
#include "btstack_util.h"
#include "gap.h"
#include "hci.h"
#include "l2cap.h"
#include "ble/gatt_client.h"
#include "ble/le_device_db_tlv.h"
#include "ble/sm.h"
#include "classic/a2dp_source.h"
#include "classic/avdtp_source.h"
#include "classic/avdtp_util.h"
#include "classic/avrcp.h"
#include "classic/avrcp_controller.h"
#include "classic/avrcp_target.h"
#include "classic/btstack_link_key_db_tlv.h"
#include "classic/btstack_sbc.h"
#include "classic/btstack_sbc_bluedroid.h"
#include "classic/hfp_ag.h"
#include "classic/hid_host.h"
#include "classic/rfcomm.h"
#include "classic/sdp_server.h"

#include "btd_stpbt.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DEFAULT_SOCK       "/var/run/cyberslate/btd.sock"
#define DEFAULT_PCM_SOCK   "/var/run/cyberslate/a2dp.pcm"
#define DEFAULT_DB         "/var/local/cyberslate/btstack.tlv"
#define DEFAULT_STATE      "/var/local/cyberslate/bt-devices.conf"
#define DEFAULT_DEV        "/dev/stpbt"
#define DEFAULT_RADIO_CONF "/mnt/us/cyberslate/config/radio.conf"
#define DEFAULT_LOG        "/mnt/us/cyberslate/logs/btd.txt"
#define COMPAT_HFP_STATE   "/tmp/cyberslate/hfp.state"

#define MAX_SLOTS          2
#define MAX_PAIRED         16
#define MAX_FOUND          24
#define MAX_CTL_CLIENTS    16
#define MAX_PCM_CLIENTS    16

/* Direct PCM socket protocol (backward-compatible with cyberslate_play.c + dual-headset route) */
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

	/* SBC encoder state (independent per headset!) */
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
	uint32_t r_head;             /* read frame index */
	uint32_t r_tail;             /* write frame index */
	double   rs_pos;             /* fractional 48k frame offset when outputting 44.1k */
	int16_t  rs_prev[2];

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
#define CLICK_MAX_FRAMES 16384u
	int16_t  click_buf[CLICK_MAX_FRAMES * 2];
	uint32_t click_pad_left;
	uint32_t click_pos;
	uint32_t click_len;
	double   click_rs_pos;
	int16_t  click_rs_prev[2];

	/* AVRCP */
	uint16_t avrcp_cid;
	int      avrcp_connected;
	int      vol;                /* 0..127, -1 unknown */

	/* HFP AG */
	hci_con_handle_t hfp_acl;
	hci_con_handle_t sco_handle;
	int      hfp_connected;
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
	int      drain_pending;
	int      have_hdr;
	pcm_hdr_t hdr;
	uint8_t  hdr_buf[sizeof(pcm_hdr_t)];
	size_t   hdr_got;
	uint8_t  payload[65536];
	size_t   pay_got;
	btstack_data_source_t ds;
} PcmClient;

/* ---- Global state ----------------------------------------------------------------------------------------------- */
static const char *cfg_sock       = DEFAULT_SOCK;
static const char *cfg_pcm_sock   = DEFAULT_PCM_SOCK;
static const char *cfg_db         = DEFAULT_DB;
static const char *cfg_state      = DEFAULT_STATE;
static const char *cfg_dev        = DEFAULT_DEV;
static const char *cfg_radio_conf    = DEFAULT_RADIO_CONF;
static const char *cfg_log           = DEFAULT_LOG;
static const char *cfg_bluedroid     = "/var/local/zbluetooth/bt_config.conf";
static int         cfg_init_off      = 0;
static int         cfg_unix_hci   = 0;

static volatile sig_atomic_t g_quit = 0;
static int g_radio_want = 1;     /* desired radio state (0/1) */
static int g_hci_state  = 0;     /* 0=OFF, 1=STARTING, 2=WORKING */
static int g_default_route = 3;  /* 1=slot1, 2=slot2, 3=both */
static int g_scanning = 0;
static int g_sco_slot = 0;       /* 0=none, 1=slot1, 2=slot2 */
static int g_sco_want_slot = 0;
static int g_sco_opening_slot = 0;
static uint32_t g_sco_opening_ms = 0;
static int g_sco_cancel_pending = 0;
static int g_sco_want_wide = 1;
static int g_sco_want_call = 0;
static int g_sco_call_active = 0;
static int g_sco_closing = 0;
static int g_bt_inited = 0;
static int g_last_apple_slot = 0;
static bd_addr_t g_pin_addr;
static int g_pin_code = -1;

/* Who may pair: only the address the user asked to pair or connect (`pair` / `connect`), for PAIR_WINDOW_MS.
 * The slate answers pages while the radio is on, so anything in range can try; a new link key is made for nobody else,
 * and an incoming link is taken only from that address or from a device already in the paired list. */
#define PAIR_WINDOW_MS 120000u
static bd_addr_t g_pair_addr;
static uint32_t  g_pair_until;   /* run-loop ms; 0: no pairing asked for */

static bd_addr_t g_pinned[MAX_SLOTS];
static int       g_has_pin[MAX_SLOTS];
static Slot      g_slots[MAX_SLOTS];
typedef struct {
	int       active;
	int       in_flight;
	int       want_slot;
	int       retries;
	bd_addr_t addr;
	uint32_t  not_before_ms;
	uint32_t  started_ms;
} ConnReq;
static ConnReq   g_conn_q[MAX_SLOTS];
static bd_addr_t g_resume_addr[MAX_SLOTS];
static int       g_resume_valid[MAX_SLOTS];
static PairedDev g_paired[MAX_PAIRED];
static int       g_npaired = 0;
static FoundDev  g_found[MAX_FOUND];
static int       g_nfound = 0;

static int g_ctl_srv = -1;
static btstack_data_source_t g_ctl_srv_ds;
static CtlClient g_ctl[MAX_CTL_CLIENTS];

static int g_pcm_srv = -1;
static btstack_data_source_t g_pcm_srv_ds;
static PcmClient g_pcm[MAX_PCM_CLIENTS];

static btstack_timer_source_t g_audio_timer;
static btstack_timer_source_t g_housekeep_timer;
static btstack_packet_callback_registration_t g_hci_cb;
static btstack_tlv_posix_t g_tlv_ctx;
static const btstack_tlv_t *g_tlv_impl;

/* SDP service buffers */
static uint8_t sdp_a2dp_buf[180];
static uint8_t sdp_avrcp_tgt_buf[220];
static uint8_t sdp_avrcp_ctl_buf[220];
static uint8_t sdp_hfp_buf[220];
static uint8_t hid_desc_buf[512];

/* HID keyboard state */
static uint16_t g_hid_cid = 0;
static bd_addr_t g_hid_addr;
#ifdef __linux__
static int g_uhid_fd = -1;
#endif

/* BLE GATT Client bridge (used by cyberslate-bitchat) */
enum { BLE_IDLE = 0, BLE_CONNECTING, BLE_SVC_DISC, BLE_CHR_DISC, BLE_CCCD, BLE_READY };
static struct {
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
} g_ble;

static uint8_t sbc_caps[] = {
	/* 44.1kHz | 48kHz, Mono | Dual | Stereo | JointStereo */
	(AVDTP_SBC_44100 << 4) | (AVDTP_SBC_48000 << 4) | AVDTP_SBC_JOINT_STEREO | AVDTP_SBC_STEREO | AVDTP_SBC_DUAL_CHANNEL | AVDTP_SBC_MONO,
	/* Blocks 4/8/12/16, Subbands 4/8, Loudness/SNR */
	(AVDTP_SBC_BLOCK_LENGTH_16 << 4) | (AVDTP_SBC_BLOCK_LENGTH_12 << 4) | (AVDTP_SBC_BLOCK_LENGTH_8 << 4) | (AVDTP_SBC_BLOCK_LENGTH_4 << 4)
	| (AVDTP_SBC_SUBBANDS_8 << 2) | (AVDTP_SBC_SUBBANDS_4 << 2) | AVDTP_SBC_ALLOCATION_METHOD_LOUDNESS | AVDTP_SBC_ALLOCATION_METHOD_SNR,
	2,  /* min bitpool */
	53  /* max bitpool */
};

/* ---- Logging & Helpers ------------------------------------------------------------------------------------------ */
static void btd_log(const char *fmt, ...) {
	char ts[32], msg[512];
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	strftime(ts, sizeof(ts), "%F %T", &tm);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);

	FILE *f = (cfg_log && cfg_log[0] && strcmp(cfg_log, "-") != 0) ? fopen(cfg_log, "a") : NULL;
	if (f) {
		fprintf(f, "%s btd: %s\n", ts, msg);
		fclose(f);
	} else {
		fprintf(stderr, "%s btd: %s\n", ts, msg);
	}
}

static int addr_zero(const bd_addr_t a) {
	return !(a[0] | a[1] | a[2] | a[3] | a[4] | a[5]);
}

static int addr_eq(const bd_addr_t a, const bd_addr_t b) {
	return memcmp(a, b, 6) == 0;
}

static void addr_fmt(const bd_addr_t a, char *out, size_t n) {
	snprintf(out, n, "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
}

static int addr_parse(const char *s, bd_addr_t out) {
	unsigned b[6];
	if (!s || sscanf(s, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) return 0;
	for (int i = 0; i < 6; i++) {
		if (b[i] > 0xFF) return 0;
		out[i] = (uint8_t)b[i];
	}
	return 1;
}

static void sanitize_name(char *s) {
	for (; *s; s++) {
		if (*s == '\n' || *s == '\r' || *s == '\t') *s = ' ';
	}
}

static int is_cod_keyboard(uint32_t cod) {
	return ((cod >> 8) & 0x1F) == 0x05;
}

static int radio_blocked_by_mode(char *why, size_t wn) {
	if (!cfg_radio_conf || !cfg_radio_conf[0]) return 0;
	FILE *f = fopen(cfg_radio_conf, "r");
	if (!f) return 0;
	char line[128];
	int blocked = 0;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strcmp(line, "mode=none")) {
			blocked = 1;
			if (why && wn) snprintf(why, wn, "No emissions");
			break;
		}
	}
	fclose(f);
	return blocked;
}

static void send_all(int fd, const char *s) {
	size_t n = strlen(s), off = 0;
	while (off < n) {
		ssize_t w = write(fd, s + off, n - off);
		if (w > 0) off += (size_t)w;
		else if (w < 0 && errno == EINTR) continue;
		else break;
	}
}

static void broadcast(const char *fmt, ...) {
	char line[2048];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof(line) - 2, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
	line[n++] = '\n';
	line[n] = 0;
	for (int i = 0; i < MAX_CTL_CLIENTS; i++) {
		if (g_ctl[i].fd >= 0 && g_ctl[i].subscribed) {
			send_all(g_ctl[i].fd, line);
		}
	}
}

static int any_ctl_subscribed(void) {
	for (int i = 0; i < MAX_CTL_CLIENTS; i++) {
		if (g_ctl[i].fd >= 0 && g_ctl[i].subscribed) return 1;
	}
	return 0;
}

static void ble_hex_encode(const uint8_t *in, size_t n, char *out, size_t cap) {
	static const char hx[] = "0123456789abcdef";
	size_t k = 0;
	for (size_t i = 0; i < n && k + 2 < cap; i++) {
		out[k++] = hx[in[i] >> 4];
		out[k++] = hx[in[i] & 0x0F];
	}
	out[k] = 0;
}

static int ble_hex_decode(const char *s, uint8_t *out, size_t max_n) {
	size_t n = 0;
	while (*s) {
		int hi = (*s >= '0' && *s <= '9') ? *s - '0'
		       : (*s >= 'a' && *s <= 'f') ? *s - 'a' + 10
		       : (*s >= 'A' && *s <= 'F') ? *s - 'A' + 10 : -1;
		if (hi < 0 || !s[1]) return -1;
		int lo = (s[1] >= '0' && s[1] <= '9') ? s[1] - '0'
		       : (s[1] >= 'a' && s[1] <= 'f') ? s[1] - 'a' + 10
		       : (s[1] >= 'A' && s[1] <= 'F') ? s[1] - 'A' + 10 : -1;
		if (lo < 0 || n >= max_n) return -1;
		out[n++] = (uint8_t)((hi << 4) | lo);
		s += 2;
	}
	return (int)n;
}

static void ble_reset(int emit_closed) {
	if (g_ble.notif_registered) {
		gatt_client_stop_listening_for_characteristic_value_updates(&g_ble.notif);
		g_ble.notif_registered = 0;
	}
	int was_up = (g_ble.state != BLE_IDLE);
	g_ble.state = BLE_IDLE;
	g_ble.con_handle = HCI_CON_HANDLE_INVALID;
	g_ble.have_svc = g_ble.have_chr = 0;
	g_ble.write_in_flight = 0;
	g_ble.write_len = 0;
	g_ble.mtu = 23;
	if (emit_closed && was_up) broadcast("event ble closed");
}

static void ble_gatt_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET) return;
	uint8_t ev = hci_event_packet_get_type(packet);

	switch (ev) {
	case GATT_EVENT_SERVICE_QUERY_RESULT:
		if (g_ble.state == BLE_SVC_DISC && gatt_event_service_query_result_get_handle(packet) == g_ble.con_handle) {
			gatt_event_service_query_result_get_service(packet, &g_ble.svc);
			g_ble.have_svc = 1;
		}
		break;
	case GATT_EVENT_CHARACTERISTIC_QUERY_RESULT:
		if (g_ble.state == BLE_CHR_DISC && gatt_event_characteristic_query_result_get_handle(packet) == g_ble.con_handle) {
			gatt_event_characteristic_query_result_get_characteristic(packet, &g_ble.chr);
			g_ble.have_chr = 1;
		}
		break;
	case GATT_EVENT_MTU:
		if (gatt_event_mtu_get_handle(packet) == g_ble.con_handle) {
			g_ble.mtu = gatt_event_mtu_get_MTU(packet);
		}
		break;
	case GATT_EVENT_QUERY_COMPLETE: {
		if (gatt_event_query_complete_get_handle(packet) != g_ble.con_handle) break;
		uint8_t st = gatt_event_query_complete_get_att_status(packet);
		if (g_ble.state == BLE_SVC_DISC) {
			if (st == ATT_ERROR_SUCCESS && g_ble.have_svc) {
				uint16_t m = 0;
				if (gatt_client_get_mtu(g_ble.con_handle, &m) == ERROR_CODE_SUCCESS && m > 0) g_ble.mtu = m;
				g_ble.state = BLE_CHR_DISC;
				g_ble.have_chr = 0;
				uint8_t r = gatt_client_discover_characteristics_for_service_by_uuid128(
					ble_gatt_handler, g_ble.con_handle, &g_ble.svc, g_ble.chr_uuid);
				if (r != ERROR_CODE_SUCCESS) {
					broadcast("event ble failed %u", (unsigned)r);
					gap_disconnect(g_ble.con_handle);
				}
			} else {
				broadcast("event ble nosvc");
				gap_disconnect(g_ble.con_handle);
			}
		} else if (g_ble.state == BLE_CHR_DISC) {
			if (st == ATT_ERROR_SUCCESS && g_ble.have_chr) {
				gatt_client_listen_for_characteristic_value_updates(
					&g_ble.notif, ble_gatt_handler, g_ble.con_handle, &g_ble.chr);
				g_ble.notif_registered = 1;
				g_ble.state = BLE_CCCD;
				uint8_t r = gatt_client_write_client_characteristic_configuration(
					ble_gatt_handler, g_ble.con_handle, &g_ble.chr,
					GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION);
				if (r != ERROR_CODE_SUCCESS) {
					broadcast("event ble failed %u", (unsigned)r);
					gap_disconnect(g_ble.con_handle);
				}
			} else {
				broadcast("event ble nosvc");
				gap_disconnect(g_ble.con_handle);
			}
		} else if (g_ble.state == BLE_CCCD) {
			if (st == ATT_ERROR_SUCCESS) {
				uint16_t m = 0;
				if (gatt_client_get_mtu(g_ble.con_handle, &m) == ERROR_CODE_SUCCESS && m > 0) g_ble.mtu = m;
				g_ble.state = BLE_READY;
				btd_log("BLE GATT linked (mtu=%u)", (unsigned)g_ble.mtu);
				broadcast("event ble linked %u", (unsigned)g_ble.mtu);
			} else {
				broadcast("event ble failed %u", (unsigned)st);
				gap_disconnect(g_ble.con_handle);
			}
		} else if (g_ble.state == BLE_READY) {
			g_ble.write_in_flight = 0;
		}
		break;
	}
	case GATT_EVENT_NOTIFICATION: {
		if (g_ble.state != BLE_READY || gatt_event_notification_get_handle(packet) != g_ble.con_handle) break;
		uint16_t vlen = gatt_event_notification_get_value_length(packet);
		const uint8_t *val = gatt_event_notification_get_value(packet);
		if (vlen > 600) vlen = 600;
		char hex[1204];
		ble_hex_encode(val, vlen, hex, sizeof(hex));
		broadcast("event ble notify %s", hex);
		break;
	}
	default:
		break;
	}
}

static int gain15_to_vol127(int gain) {
	if (gain <= 0) return 0;
	if (gain >= 15) return 127;
	return (gain * 127 + 7) / 15;
}

static int vol127_to_gain15(int vol) {
	if (vol <= 0) return 0;
	if (vol >= 127) return 15;
	return (vol * 15 + 63) / 127;
}

static int slot_reported_vol(const Slot *s) {
	if (g_sco_slot == s->slot_id && s->call_vol >= 0)
		return gain15_to_vol127(s->call_vol);
	return s->vol;
}

/* ---- Compatibility /tmp/cyberslate/hfp.state writer (for legacy headset.c callers during transition) ----------- */
static void write_compat_hfp_state(void) {
	if (cfg_unix_hci) return;   /* skip /var/tmp writes in Mac host tests */
	const Slot *s = g_slots[0].active && (g_slots[0].a2dp_sig_open || g_slots[0].hfp_connected)
			? &g_slots[0]
			: (g_slots[1].active && (g_slots[1].a2dp_sig_open || g_slots[1].hfp_connected) ? &g_slots[1] : NULL);
	char tmp[128];
	snprintf(tmp, sizeof(tmp), "%s.tmp", COMPAT_HFP_STATE);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	if (s) {
		fprintf(f, "volume=%d\nbattery=%d\nbattery_charging=%d\ncalls=%d\nkind=%d\nanc=-1\n",
			slot_reported_vol(s), s->batt, s->batt_chg, s->hfp_connected ? 1 : 0, 6);
	} else {
		fprintf(f, "volume=-1\nbattery=-1\nbattery_charging=0\ncalls=0\nkind=0\nanc=-1\n");
	}
	fclose(f);
	rename(tmp, COMPAT_HFP_STATE);
}

/* ---- Persistent paired devices & pinned slots (/var/local/cyberslate/bt-devices.conf) ------------------------------ */
static PairedDev *find_paired(const bd_addr_t addr) {
	for (int i = 0; i < g_npaired; i++) {
		if (addr_eq(g_paired[i].addr, addr)) return &g_paired[i];
	}
	return NULL;
}

static void pair_window_open(const bd_addr_t addr) {
	memcpy(g_pair_addr, addr, 6);
	g_pair_until = btstack_run_loop_get_time_ms() + PAIR_WINDOW_MS;
	if (!g_pair_until) g_pair_until = 1;
}

static int pair_allowed(const bd_addr_t addr) {
	if (!g_pair_until) return 0;
	if ((int32_t)(g_pair_until - btstack_run_loop_get_time_ms()) <= 0) { g_pair_until = 0; return 0; }
	return addr_eq(g_pair_addr, addr);
}

/* (gap_register_classic_connection_filter) 1: take the incoming link */
static int incoming_filter(bd_addr_t addr, hci_link_type_t link_type) {
	(void)link_type;
	if (find_paired(addr) || pair_allowed(addr)) return 1;
	char astr[20];
	addr_fmt(addr, astr, sizeof(astr));
	btd_log("incoming link from %s refused: not paired, no pairing asked for", astr);
	return 0;
}

static PairedDev *upsert_paired(const bd_addr_t addr, const char *name, uint32_t cod, int hid) {
	PairedDev *p = find_paired(addr);
	if (!p) {
		if (g_npaired >= MAX_PAIRED) return NULL;
		p = &g_paired[g_npaired++];
		memset(p, 0, sizeof(*p));
		memcpy(p->addr, addr, 6);
		p->paired = 1;
	}
	if (name && name[0]) {
		snprintf(p->name, sizeof(p->name), "%s", name);
		sanitize_name(p->name);
	}
	if (cod) p->cod = cod;
	if (hid || is_cod_keyboard(p->cod)) p->hid = 1;
	return p;
}

static void state_save(void) {
	if (!cfg_state || !cfg_state[0]) return;
	char dir[256];
	snprintf(dir, sizeof(dir), "%s", cfg_state);
	char *sl = strrchr(dir, '/');
	if (sl) { *sl = 0; mkdir(dir, 0755); }

	char tmp[300];
	snprintf(tmp, sizeof(tmp), "%s.tmp", cfg_state);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	chmod(tmp, 0600);
	fprintf(f, "route=%s\n", g_default_route == 1 ? "1" : g_default_route == 2 ? "2" : "both");
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_has_pin[i] && !addr_zero(g_pinned[i])) {
			char a[20];
			addr_fmt(g_pinned[i], a, sizeof(a));
			fprintf(f, "pin%d=%s\n", i + 1, a);
		}
	}
	for (int i = 0; i < g_npaired; i++) {
		char a[20];
		addr_fmt(g_paired[i].addr, a, sizeof(a));
		fprintf(f, "dev=%s|%06x|%d|%s\n", a, (unsigned)g_paired[i].cod, g_paired[i].hid, g_paired[i].name);
	}
	fclose(f);
	rename(tmp, cfg_state);
}

static void state_load(void) {
	if (!cfg_state || !cfg_state[0]) return;
	FILE *f = fopen(cfg_state, "r");
	if (!f) return;
	char line[256];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "route=", 6)) {
			const char *v = line + 6;
			g_default_route = !strcmp(v, "1") ? 1 : !strcmp(v, "2") ? 2 : 3;
		} else if (!strncmp(line, "pin1=", 5)) {
			if (addr_parse(line + 5, g_pinned[0])) g_has_pin[0] = 1;
		} else if (!strncmp(line, "pin2=", 5)) {
			if (addr_parse(line + 5, g_pinned[1])) g_has_pin[1] = 1;
		} else if (!strncmp(line, "dev=", 4)) {
			char *p = line + 4;
			char *c1 = strchr(p, '|');
			char *c2 = c1 ? strchr(c1 + 1, '|') : NULL;
			char *c3 = c2 ? strchr(c2 + 1, '|') : NULL;
			if (c1 && c2 && c3) {
				*c1 = *c2 = *c3 = 0;
				bd_addr_t a;
				if (addr_parse(p, a)) {
					uint32_t cod = (uint32_t)strtoul(c1 + 1, NULL, 16);
					int hid = atoi(c2 + 1);
					upsert_paired(a, c3 + 1, cod, hid);
				}
			}
		}
	}
	fclose(f);
}

/* ---- Slot Lookup & Assignment (Dual Headsets #1 and #2) --------------------------------------------------------- */
static Slot *slot_by_addr(const bd_addr_t addr) {
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && addr_eq(g_slots[i].addr, addr)) return &g_slots[i];
	}
	return NULL;
}

static Slot *slot_by_a2dp_cid(uint16_t cid) {
	if (!cid) return NULL;
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && g_slots[i].a2dp_cid == cid) return &g_slots[i];
	}
	return NULL;
}

static Slot *slot_by_avrcp_cid(uint16_t cid) {
	if (!cid) return NULL;
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && g_slots[i].avrcp_cid == cid) return &g_slots[i];
	}
	return NULL;
}

static Slot *slot_by_hfp_acl(hci_con_handle_t h) {
	if (h == HCI_CON_HANDLE_INVALID || h == 0) return NULL;
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && g_slots[i].hfp_acl == h) return &g_slots[i];
	}
	return NULL;
}

static void slot_clear_audio(Slot *s) {
	s->r_head = s->r_tail = 0;
	s->rs_pos = 0.0;
	s->rs_prev[0] = s->rs_prev[1] = 0;
	s->sbc_storage_count = 0;
	s->sbc_ready_to_send = 0;
	s->samples_ready = 0;
	s->acc_missed = 0;
	s->last_tick_ms = 0;
}

static void slot_reset(Slot *s) {
	avdtp_stream_endpoint_t *sep = s->sep;
	uint8_t seid = s->local_seid;
	int id = s->slot_id;
	memset(s, 0, sizeof(*s));
	s->slot_id = id;
	s->sep = sep;
	s->local_seid = seid;
	s->vol = -1;
	s->call_vol = -1;
	s->batt = -1;
	s->hfp_acl = HCI_CON_HANDLE_INVALID;
	s->sco_handle = HCI_CON_HANDLE_INVALID;
}

static int slot_connected(const Slot *s) {
	return s->active && (s->a2dp_sig_open || s->hfp_connected);
}

static int connected_count(void) {
	int n = 0;
	for (int i = 0; i < MAX_SLOTS; i++) if (slot_connected(&g_slots[i])) n++;
	return n;
}

static const char *overall_state_str(void) {
	if (g_hci_state == 0) return "OFF";
	if (g_hci_state == 1) return "STARTING";
	if (g_hci_state == 3) return "STOPPING";
	return connected_count() > 0 ? "CONNECTED" : "ON";
}

static int overall_btstate(void) {
	if (g_hci_state != 2) return 0;
	return connected_count() > 0 ? 2 : 1;
}

static void emit_state_event(void) {
	broadcast("event state %s nconn=%d", overall_state_str(), connected_count());
	write_compat_hfp_state();
}

static void emit_slot_event(const Slot *s) {
	char a[20] = "-";
	if (s->active && !addr_zero(s->addr)) addr_fmt(s->addr, a, sizeof(a));
	broadcast("event slot %d %s conn=%d a2dp=%d hfp=%d vol=%d batt=%d chg=%d %s",
		  s->slot_id, a, slot_connected(s), s->a2dp_stream_open, s->hfp_connected,
		  slot_reported_vol(s), s->batt, s->batt_chg, s->name[0] ? s->name : "-");
	write_compat_hfp_state();
}

static void slot_set_call_gain(Slot *s, int gain, const char *why) {
	if (!s || !s->hfp_connected || s->hfp_acl == HCI_CON_HANDLE_INVALID) return;
	if (gain < 0) gain = 0;
	if (gain > 15) gain = 15;
	s->call_vol = gain;
	btd_log("slot %d: set HFP speaker gain %d/15 (%s)", s->slot_id, gain, why);
	hfp_ag_set_speaker_gain(s->hfp_acl, gain);
	if (g_sco_slot == s->slot_id) {
		broadcast("event headset %d vol %d", s->slot_id, gain15_to_vol127(gain));
		emit_slot_event(s);
	}
}

/* Assign an address to a slot (preferring requested slot, else pinned slot, else first free slot) */
static Slot *slot_assign(const bd_addr_t addr, int want_slot) {
	Slot *existing = slot_by_addr(addr);
	if (existing) return existing;

	int idx = -1;
	if (want_slot == 1 || want_slot == 2) {
		idx = want_slot - 1;
	} else {
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (g_has_pin[i] && addr_eq(g_pinned[i], addr)) { idx = i; break; }
		}
		if (idx < 0) {
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (!g_slots[i].active) { idx = i; break; }
			}
		}
		if (idx < 0) idx = 1;   /* replace secondary slot if both full */
	}
	Slot *s = &g_slots[idx];
	if (s->active && !addr_eq(s->addr, addr)) {
		if (s->a2dp_cid) a2dp_source_disconnect(s->a2dp_cid);
		if (s->avrcp_cid) avrcp_disconnect(s->avrcp_cid);
		if (s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID)
			hfp_ag_release_service_level_connection(s->hfp_acl);
		slot_reset(s);
	}
	s->active = 1;
	memcpy(s->addr, addr, 6);
	PairedDev *p = find_paired(addr);
	if (p) {
		snprintf(s->name, sizeof(s->name), "%s", p->name);
		s->cod = p->cod;
	} else {
		for (int i = 0; i < g_nfound; i++) {
			if (addr_eq(g_found[i].addr, addr)) {
				snprintf(s->name, sizeof(s->name), "%s", g_found[i].name);
				s->cod = g_found[i].cod;
				break;
			}
		}
	}
	return s;
}

/* Serialized outgoing A2DP connect queue: BTstack's a2dp_config_process is a singleton during SEP discovery,
 * so overlapping outgoing a2dp_source_establish_stream() calls must be serialized one at a time. */
static void conn_queue_clear(void) {
	memset(g_conn_q, 0, sizeof(g_conn_q));
}

static void conn_queue_drop_addr(const bd_addr_t addr) {
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_conn_q[i].active && addr_eq(g_conn_q[i].addr, addr))
			memset(&g_conn_q[i], 0, sizeof(g_conn_q[i]));
		if (g_resume_valid[i] && addr_eq(g_resume_addr[i], addr)) {
			g_resume_valid[i] = 0;
			memset(g_resume_addr[i], 0, 6);
		}
	}
}

static int conn_queue_add(const bd_addr_t addr, int want_slot, uint32_t delay_ms) {
	uint32_t now = btstack_run_loop_get_time_ms();
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_conn_q[i].active && addr_eq(g_conn_q[i].addr, addr)) {
			if (want_slot) g_conn_q[i].want_slot = want_slot;
			return i;
		}
	}
	int free_idx = -1;
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (!g_conn_q[i].active) { free_idx = i; break; }
	}
	if (free_idx < 0) free_idx = MAX_SLOTS - 1;
	memset(&g_conn_q[free_idx], 0, sizeof(g_conn_q[free_idx]));
	g_conn_q[free_idx].active = 1;
	g_conn_q[free_idx].want_slot = want_slot;
	memcpy(g_conn_q[free_idx].addr, addr, 6);
	g_conn_q[free_idx].not_before_ms = now + delay_ms;
	return free_idx;
}

static void conn_queue_pump(uint32_t now_ms) {
	if (g_hci_state != 2 || g_quit || radio_blocked_by_mode(NULL, 0)) return;
	/* Check if an outgoing connect is currently in flight */
	for (int i = 0; i < MAX_SLOTS; i++) {
		ConnReq *q = &g_conn_q[i];
		if (!q->active || !q->in_flight) continue;
		Slot *s = slot_by_addr(q->addr);
		if (s && s->a2dp_stream_open) {
			memset(q, 0, sizeof(*q));
			continue;
		}
		if (!s || (now_ms - q->started_ms) >= 8000u) {
			char astr[20];
			addr_fmt(q->addr, astr, sizeof(astr));
			if (s && !s->a2dp_stream_open) btd_log("connect queue: %s timed out", astr);
			memset(q, 0, sizeof(*q));
			continue;
		}
		return;   /* still in flight: wait before starting the next headset */
	}
	/* Also wait if an incoming A2DP signaling setup is midway before stream open */
	for (int i = 0; i < MAX_SLOTS; i++) {
		Slot *s = &g_slots[i];
		if (s->active && s->a2dp_sig_open && !s->a2dp_stream_open &&
		    s->a2dp_sig_at_ms && (now_ms - s->a2dp_sig_at_ms) < 4000u)
			return;
	}
	/* Launch the next eligible queued connect */
	for (int i = 0; i < MAX_SLOTS; i++) {
		ConnReq *q = &g_conn_q[i];
		if (!q->active || q->in_flight) continue;
		if ((int32_t)(now_ms - q->not_before_ms) < 0) continue;
		Slot *ex = slot_by_addr(q->addr);
		if (ex && ex->a2dp_stream_open) {
			memset(q, 0, sizeof(*q));
			continue;
		}
		if (ex && ex->a2dp_sig_open) {
			/* Incoming connection already in progress for this device */
			q->in_flight = 1;
			q->started_ms = now_ms;
			return;
		}
		char astr[20];
		addr_fmt(q->addr, astr, sizeof(astr));
		Slot *s = slot_assign(q->addr, q->want_slot);
		uint16_t cid = 0;
		uint8_t st = a2dp_source_establish_stream(q->addr, &cid);
		if (st == ERROR_CODE_SUCCESS) {
			s->a2dp_cid = cid;
			q->in_flight = 1;
			q->started_ms = now_ms;
			btd_log("slot %d: connecting %s (a2dp_cid=0x%04x)", s->slot_id, astr, cid);
			return;
		}
		if (st == ERROR_CODE_COMMAND_DISALLOWED && q->retries < 3) {
			q->retries++;
			q->not_before_ms = now_ms + 1200u;
			btd_log("slot %d: connect %s busy (0x%02x), retrying (%d/3)", s->slot_id, astr, st, q->retries);
			return;
		}
		btd_log("slot %d: a2dp_source_establish_stream(%s) -> 0x%02x", s->slot_id, astr, st);
		memset(q, 0, sizeof(*q));
	}
}

/* ---- Ring Buffer & Dual-Headset Audio Mixing / SBC Streaming ---------------------------------------------------- */
static uint32_t ring_avail(const Slot *s) {
	return s->r_tail - s->r_head;
}

static uint32_t ring_free(const Slot *s) {
	return RING_FRAMES - ring_avail(s);
}

static int slot_has_audio(const Slot *s) {
	return ring_avail(s) > 0 || s->tone_frames_left > 0 || s->pip_pad_left > 0 || s->pip_pos < s->pip_total ||
	       s->click_pad_left > 0 || s->click_pos < s->click_len;
}

static void slot_ensure_streaming(Slot *s, uint32_t now_ms);

static void slot_queue_vol_pip(Slot *s, int vol, uint32_t now_ms) {
	if (!s || !s->active || !s->a2dp_stream_open) return;
	if (g_sco_slot || g_sco_want_slot || g_sco_opening_slot) return;
	if (ring_avail(s) > 0 || s->tone_frames_left > 0) return;
	if (s->last_pcm_ms && now_ms - s->last_pcm_ms < 500u) return;
	uint32_t rate = s->sbc_freq ? (uint32_t)s->sbc_freq : 48000u;
	/* Pad long enough for a waking Bluetooth headset DAC to unmute after AVDTP_START (short when already streaming) */
	uint32_t pad_ms = s->a2dp_streaming ? 60u : 450u;
	s->pip_pad_left = (rate * pad_ms) / 1000u;
	s->pip_total = (rate * 110u) / 1000u;
	s->pip_pos = 0;
	s->pip_hz = 440.0 + (260.0 * (double)(vol < 0 ? 0 : vol > 127 ? 127 : vol)) / 127.0;
	s->last_audio_ms = now_ms;
	btd_log("slot %d: vol pip vol=%d hz=%.0f (streaming=%d pad=%ums)", s->slot_id, vol, s->pip_hz, s->a2dp_streaming, pad_ms);
	slot_ensure_streaming(s, now_ms);
}

static void maybe_open_sco(void);

static void slot_ensure_streaming(Slot *s, uint32_t now_ms) {
	if (!s || !s->active || g_sco_slot || g_sco_want_slot || (g_sco_opening_slot && !g_sco_cancel_pending)) return;
	if (!s->a2dp_stream_open) {
		if (s->hfp_connected && !s->a2dp_sig_open && !s->a2dp_cid &&
		    (!s->hfp_only_at_ms || now_ms - s->hfp_only_at_ms >= 3000u)) {
			s->hfp_only_at_ms = now_ms;
			uint16_t cid = 0;
			uint8_t st = a2dp_source_establish_stream(s->addr, &cid);
			if (st == ERROR_CODE_SUCCESS) s->a2dp_cid = cid;
			btd_log("slot %d: HFP-only audio wake -> a2dp_source_establish_stream -> 0x%02x (cid=0x%04x)",
				s->slot_id, st, cid);
		}
		return;
	}
	if (!s->a2dp_cid || !s->local_seid) return;
	if (s->a2dp_pausing) {
		if (now_ms - s->a2dp_pausing_ms < 2000u) return;
		s->a2dp_pausing = 0;
		s->a2dp_streaming = 0;
		btd_log("slot %d: A2DP suspend timed out, clearing state", s->slot_id);
	}
	if (s->a2dp_streaming) return;
	if (s->a2dp_start_retry_ms && (int32_t)(now_ms - s->a2dp_start_retry_ms) < 0) return;
	if (s->a2dp_starting) {
		if (now_ms - s->a2dp_starting_ms < 2000u) return;
		s->a2dp_starting = 0;
		s->a2dp_start_fails++;
		btd_log("slot %d: A2DP start timed out (try %d)", s->slot_id, s->a2dp_start_fails);
		if (s->a2dp_start_fails >= 2) {
			s->a2dp_start_fails = 0;
			s->a2dp_start_retry_ms = 0;
			s->hfp_only_at_ms = now_ms;
			s->hfp_a2dp_nudged = 0;
			uint16_t cid = s->a2dp_cid;
			btd_log("slot %d: re-establishing wedged A2DP stream", s->slot_id);
			s->a2dp_stream_open = 0;
			a2dp_source_disconnect(cid);
			return;
		}
	}
	s->a2dp_starting = 1;
	s->a2dp_starting_ms = now_ms;
	s->a2dp_start_retry_ms = 0;
	uint8_t st = a2dp_source_start_stream(s->a2dp_cid, s->local_seid);
	if (st != ERROR_CODE_SUCCESS) {
		s->a2dp_starting = 0;
		s->a2dp_start_fails++;
		s->a2dp_start_retry_ms = now_ms + 500u;
		btd_log("slot %d: a2dp_source_start_stream -> 0x%02x (try %d)", s->slot_id, st, s->a2dp_start_fails);
		if (s->a2dp_start_fails >= 3) {
			s->a2dp_start_fails = 0;
			s->a2dp_start_retry_ms = 0;
			s->hfp_only_at_ms = now_ms;
			s->hfp_a2dp_nudged = 0;
			uint16_t cid = s->a2dp_cid;
			btd_log("slot %d: re-establishing A2DP stream after repeated start errors", s->slot_id);
			s->a2dp_stream_open = 0;
			a2dp_source_disconnect(cid);
		}
	}
}

static void slot_push_pcm(Slot *s, const int16_t *lr, uint32_t nframes) {
	if (!s || !s->active || nframes == 0) return;
	uint32_t now_ms = btstack_run_loop_get_time_ms();
	if (!s->a2dp_stream_open) {
		slot_ensure_streaming(s, now_ms);
		return;
	}
	uint32_t sp = ring_free(s);
	if (nframes > sp) {
		/* Drop oldest frames slightly rather than stalling forever */
		uint32_t drop = nframes - sp;
		s->r_head += drop;
	}
	for (uint32_t i = 0; i < nframes; i++) {
		uint32_t pos = (s->r_tail & RING_MASK) * 2;
		s->ring[pos]     = lr[i * 2];
		s->ring[pos + 1] = lr[i * 2 + 1];
		s->r_tail++;
	}
	s->pcm_frames_in += nframes;
	s->pip_pad_left = 0;
	s->pip_total = s->pip_pos = 0;
	s->last_pcm_ms = now_ms;
	s->last_audio_ms = now_ms;
	slot_ensure_streaming(s, now_ms);
}

static void slot_push_click(Slot *s, const int16_t *lr, uint32_t nframes) {
	if (!s || !s->active || nframes == 0) return;
	uint32_t now_ms = btstack_run_loop_get_time_ms();
	if (!s->a2dp_stream_open) {
		slot_ensure_streaming(s, now_ms);
		return;
	}
	if (nframes > CLICK_MAX_FRAMES) nframes = CLICK_MAX_FRAMES;
	memcpy(s->click_buf, lr, nframes * 2u * sizeof(int16_t));
	s->click_pos = 0;
	s->click_len = nframes;
	s->click_rs_pos = 0.0;
	s->click_rs_prev[0] = s->click_rs_prev[1] = 0;
	uint32_t rate = s->sbc_freq ? (uint32_t)s->sbc_freq : 48000u;
	/* Instant when A2DP is already streaming; brief pad on cold wake so headset DAC unmutes before play click */
	s->click_pad_left = s->a2dp_streaming ? 0u : (rate * 250u) / 1000u;
	s->last_audio_ms = now_ms;
	slot_ensure_streaming(s, now_ms);
}

static inline int16_t clamp_i16(int32_t v) {
	return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
}

static int slot_mix_click(Slot *s, int16_t *out, uint32_t nframes) {
	if (s->click_pad_left == 0 && s->click_pos >= s->click_len) return 0;
	uint32_t i = 0;
	while (i < nframes && s->click_pad_left > 0) {
		s->click_pad_left--;
		i++;
	}
	if (i >= nframes || s->click_pos >= s->click_len) return 1;
	if (s->sbc_freq == PCM_IN_RATE || s->sbc_freq == 0) {
		uint32_t rem = s->click_len - s->click_pos;
		uint32_t take = (nframes - i) < rem ? (nframes - i) : rem;
		for (uint32_t k = 0; k < take; k++) {
			uint32_t dst = (i + k) * 2u;
			uint32_t src = (s->click_pos + k) * 2u;
			out[dst]     = clamp_i16((int32_t)out[dst] + s->click_buf[src]);
			out[dst + 1] = clamp_i16((int32_t)out[dst + 1] + s->click_buf[src + 1]);
		}
		s->click_pos += take;
		return 1;
	}
	double ratio = (double)PCM_IN_RATE / (double)s->sbc_freq;
	for (; i < nframes && s->click_pos < s->click_len; i++) {
		while (s->click_rs_pos >= 1.0 && s->click_pos < s->click_len) {
			s->click_rs_prev[0] = s->click_buf[s->click_pos * 2u];
			s->click_rs_prev[1] = s->click_buf[s->click_pos * 2u + 1u];
			s->click_pos++;
			s->click_rs_pos -= 1.0;
		}
		if (s->click_pos >= s->click_len) break;
		int16_t n0 = s->click_buf[s->click_pos * 2u];
		int16_t n1 = s->click_buf[s->click_pos * 2u + 1u];
		double f = s->click_rs_pos;
		int32_t c0 = (int32_t)((1.0 - f) * s->click_rs_prev[0] + f * n0);
		int32_t c1 = (int32_t)((1.0 - f) * s->click_rs_prev[1] + f * n1);
		out[i * 2u]      = clamp_i16((int32_t)out[i * 2u] + c0);
		out[i * 2u + 1u] = clamp_i16((int32_t)out[i * 2u + 1u] + c1);
		s->click_rs_pos += ratio;
	}
	return 1;
}

/* Pull `nframes` stereo samples at `s->sbc_freq` (48000 direct, or 44100 via linear resampling from 48000) */
static int slot_pull_audio(Slot *s, int16_t *out, uint32_t nframes) {
	/* Built-in sine test tone takes priority when active */
	if (s->tone_frames_left > 0) {
		double step = 2.0 * M_PI * s->tone_hz / (double)(s->sbc_freq ? s->sbc_freq : 48000);
		for (uint32_t i = 0; i < nframes; i++) {
			int16_t v = 0;
			if (s->tone_frames_left > 0) {
				v = (int16_t)(sin(s->tone_phase) * 9000.0);
				s->tone_phase += step;
				if (s->tone_phase >= 2.0 * M_PI) s->tone_phase -= 2.0 * M_PI;
				s->tone_frames_left--;
			}
			out[i * 2] = out[i * 2 + 1] = v;
		}
		s->last_audio_ms = btstack_run_loop_get_time_ms();
		return 1;
	}

	int had = 0;
	uint32_t avail = ring_avail(s);
	if (avail == 0) {
		if (s->pip_pad_left > 0 || s->pip_pos < s->pip_total) {
			double rate = (double)(s->sbc_freq ? s->sbc_freq : 48000);
			for (uint32_t i = 0; i < nframes; i++) {
				int16_t v = 0;
				if (s->pip_pad_left > 0) {
					s->pip_pad_left--;
				} else if (s->pip_pos < s->pip_total) {
					double u = (double)s->pip_pos / (double)s->pip_total;
					double env = u < 0.09 ? 0.5 * (1.0 - cos(M_PI * u / 0.09))
						   : u < 0.41 ? 1.0
						   : 0.5 * (1.0 + cos(M_PI * (u - 0.41) / 0.59));
					double ph = 2.0 * M_PI * s->pip_hz * (double)s->pip_pos / rate;
					v = (int16_t)(8500.0 * env * (0.85 * sin(ph) + 0.15 * sin(2.0 * ph)));
					s->pip_pos++;
				}
				out[i * 2] = out[i * 2 + 1] = v;
			}
			s->last_audio_ms = btstack_run_loop_get_time_ms();
			had = 1;
		} else {
			memset(out, 0, nframes * 2 * sizeof(int16_t));
		}
	} else {
		s->pip_pad_left = 0;
		s->pip_total = s->pip_pos = 0;
		had = 1;

		if (s->sbc_freq == PCM_IN_RATE || s->sbc_freq == 0) {
			uint32_t take = avail < nframes ? avail : nframes;
			for (uint32_t i = 0; i < take; i++) {
				uint32_t pos = (s->r_head & RING_MASK) * 2;
				out[i * 2]     = s->ring[pos];
				out[i * 2 + 1] = s->ring[pos + 1];
				s->r_head++;
			}
			if (take < nframes) memset(out + take * 2, 0, (nframes - take) * 2 * sizeof(int16_t));
		} else {
			/* Linear resample from 48 kHz -> s->sbc_freq (e.g. 44.1 kHz) */
			double ratio = (double)PCM_IN_RATE / (double)s->sbc_freq;
			for (uint32_t i = 0; i < nframes; i++) {
				while (s->rs_pos >= 1.0 && ring_avail(s) > 0) {
					uint32_t pos = (s->r_head & RING_MASK) * 2;
					s->rs_prev[0] = s->ring[pos];
					s->rs_prev[1] = s->ring[pos + 1];
					s->r_head++;
					s->rs_pos -= 1.0;
				}
				int16_t n0 = s->rs_prev[0], n1 = s->rs_prev[1];
				if (ring_avail(s) > 0) {
					uint32_t pos = (s->r_head & RING_MASK) * 2;
					n0 = s->ring[pos];
					n1 = s->ring[pos + 1];
				}
				double f = s->rs_pos;
				out[i * 2]     = (int16_t)((1.0 - f) * s->rs_prev[0] + f * n0);
				out[i * 2 + 1] = (int16_t)((1.0 - f) * s->rs_prev[1] + f * n1);
				s->rs_pos += ratio;
			}
		}
	}

	if (slot_mix_click(s, out, nframes)) {
		s->last_audio_ms = btstack_run_loop_get_time_ms();
		had = 1;
	}
	return had;
}

static void slot_encode_and_schedule(Slot *s, uint32_t now_ms) {
	if (!s->active) return;
	if (!s->a2dp_streaming) {
		if (slot_has_audio(s))
			slot_ensure_streaming(s, now_ms);
		return;
	}
	if (s->a2dp_pausing) {
		if (now_ms - s->a2dp_pausing_ms > 2000u) {
			s->a2dp_pausing = 0;
			s->a2dp_streaming = 0;
			btd_log("slot %d: A2DP suspend timed out", s->slot_id);
			if (g_sco_want_slot) maybe_open_sco();
		}
		return;
	}
	if (!s->sbc_configured || !s->sbc_enc) return;

	/* Auto-suspend A2DP cleanly after silence BEFORE encoding more silence frames */
	if (!slot_has_audio(s) && s->last_audio_ms &&
	    now_ms - s->last_audio_ms > IDLE_SUSPEND_MS && !s->sbc_ready_to_send) {
		s->sbc_storage_count = 0;
		s->a2dp_pausing = 1;
		s->a2dp_pausing_ms = now_ms;
		uint8_t st = a2dp_source_pause_stream(s->a2dp_cid, s->local_seid);
		if (st != ERROR_CODE_SUCCESS) s->a2dp_pausing = 0;
		return;
	}

	uint32_t dt = s->last_tick_ms ? (now_ms - s->last_tick_ms) : AUDIO_TICK_MS;
	if (dt > 100) dt = 100;
	s->last_tick_ms = now_ms;

	uint32_t freq = (uint32_t)(s->sbc_freq ? s->sbc_freq : 48000);
	uint32_t nsamp = (dt * freq) / 1000u;
	s->acc_missed += (dt * freq) % 1000u;
	while (s->acc_missed >= 1000u) { nsamp++; s->acc_missed -= 1000u; }
	s->samples_ready += nsamp;

	if (s->sbc_ready_to_send) {
		if (s->sbc_req_ms && now_ms - s->sbc_req_ms > 250u) {
			s->sbc_req_ms = now_ms;
			s->can_send_reqs++;
			a2dp_source_stream_endpoint_request_can_send_now(s->a2dp_cid, s->local_seid);
		}
		return;
	}

	unsigned int spf = s->sbc_enc->num_audio_frames(&s->sbc_state);
	if (spf == 0 || spf > 256) return;
	uint16_t flen = s->sbc_enc->sbc_buffer_length(&s->sbc_state);
	uint16_t est  = flen > 0 ? flen : 256;

	int had_audio = 0;
	while (s->samples_ready >= spf && (int)(s->max_media_payload - s->sbc_storage_count) >= (int)est) {
		int16_t pcm[256 * 2];
		if (slot_pull_audio(s, pcm, spf)) had_audio = 1;
		s->sbc_enc->encode_signed_16(&s->sbc_state, pcm, &s->sbc_storage[1 + s->sbc_storage_count]);
		flen = s->sbc_enc->sbc_buffer_length(&s->sbc_state);
		if (flen == 0) break;
		est = flen;
		s->sbc_storage_count += flen;
		s->samples_ready -= spf;
	}
	if (had_audio) s->last_audio_ms = now_ms;

	if (flen > 0 && s->sbc_storage_count > 0 && (s->sbc_storage_count + flen) > s->max_media_payload) {
		s->sbc_ready_to_send = 1;
		s->sbc_req_ms = now_ms;
		s->can_send_reqs++;
		a2dp_source_stream_endpoint_request_can_send_now(s->a2dp_cid, s->local_seid);
	}
}

static void slot_send_media_packet(Slot *s) {
	if (!s) return;
	s->can_send_cbs++;
	if (!s->sbc_enc || s->sbc_storage_count <= 0) {
		s->sbc_ready_to_send = 0;
		return;
	}
	uint16_t flen = s->sbc_enc->sbc_buffer_length(&s->sbc_state);
	unsigned int spf = s->sbc_enc->num_audio_frames(&s->sbc_state);
	if (flen == 0) { s->sbc_storage_count = 0; s->sbc_ready_to_send = 0; return; }
	uint8_t nframes = (uint8_t)(s->sbc_storage_count / flen);
	s->sbc_storage[0] = nframes;
	uint8_t rc = a2dp_source_stream_send_media_payload_rtp(s->a2dp_cid, s->local_seid, 0,
							       s->rtp_timestamp, s->sbc_storage, (uint32_t)(s->sbc_storage_count + 1));
	if (rc == ERROR_CODE_SUCCESS) {
		s->pkts_sent++;
	} else {
		s->send_errs++;
		if (s->send_errs <= 5)
			btd_log("slot %d: send_media_payload_rtp failed rc=0x%02x (cid=0x%04x seid=%u len=%u)",
				s->slot_id, rc, s->a2dp_cid, s->local_seid, (unsigned)(s->sbc_storage_count + 1));
	}
	s->rtp_timestamp += (uint32_t)nframes * (uint32_t)spf;
	s->sbc_storage_count = 0;
	s->sbc_ready_to_send = 0;
}

static void pcm_update_backpressure(void);

static void audio_timer_cb(btstack_timer_source_t *ts) {
	uint32_t now = btstack_run_loop_get_time_ms();
	for (int i = 0; i < MAX_SLOTS; i++) {
		slot_encode_and_schedule(&g_slots[i], now);
	}
	pcm_update_backpressure();
	btstack_run_loop_set_timer(ts, AUDIO_TICK_MS);
	btstack_run_loop_add_timer(ts);
}

/* ---- Direct PCM Socket Server (/var/run/cyberslate/a2dp.pcm) ------------------------------------------------------- */
static void pcm_close_client(PcmClient *c) {
	if (c->fd < 0) return;
	btstack_run_loop_disable_data_source_callbacks(&c->ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_remove_data_source(&c->ds);
	close(c->fd);
	c->fd = -1;
}

static uint32_t effective_route(const PcmClient *c) {
	uint32_t r = c->route ? c->route : (uint32_t)g_default_route;
	return r & 3u;
}

static int route_has_space(uint32_t mask) {
	for (int i = 0; i < MAX_SLOTS; i++) {
		if ((mask & (1u << i)) && g_slots[i].active && g_slots[i].a2dp_stream_open) {
			if (ring_avail(&g_slots[i]) > (RING_FRAMES * 3) / 4) return 0;
		}
	}
	return 1;
}

static int route_is_drained(uint32_t mask) {
	for (int i = 0; i < MAX_SLOTS; i++) {
		if ((mask & (1u << i)) && g_slots[i].active && g_slots[i].a2dp_stream_open && ring_avail(&g_slots[i]) > 0)
			return 0;
	}
	return 1;
}

static void pcm_update_backpressure(void) {
	for (int i = 0; i < MAX_PCM_CLIENTS; i++) {
		PcmClient *c = &g_pcm[i];
		if (c->fd < 0) continue;
		/* Reap clients that closed their end while READ callback was paused for backpressure */
		struct pollfd pfd = {c->fd, POLLIN, 0};
		if (poll(&pfd, 1, 0) > 0) {
			if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
				pcm_close_client(c);
				continue;
			}
			if (pfd.revents & POLLIN) {
				char peek;
				ssize_t pr = recv(c->fd, &peek, 1, MSG_PEEK | MSG_DONTWAIT);
				if (pr == 0 || (pr < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
					pcm_close_client(c);
					continue;
				}
			}
		}
		uint32_t mask = effective_route(c);
		if (c->drain_pending && route_is_drained(mask)) {
			uint8_t ack = 1;
			if (write(c->fd, &ack, 1) < 0) {}
			c->drain_pending = 0;
		}
		if (route_has_space(mask))
			btstack_run_loop_enable_data_source_callbacks(&c->ds, DATA_SOURCE_CALLBACK_READ);
		else
			btstack_run_loop_disable_data_source_callbacks(&c->ds, DATA_SOURCE_CALLBACK_READ);
	}
}

static void pcm_dispatch(PcmClient *c) {
	uint32_t mask = effective_route(c);
	switch (c->hdr.cmd) {
	case PCM_CMD_PCM: {
		uint32_t nframes = c->hdr.len / 4u;
		const int16_t *lr = (const int16_t *)c->payload;
		c->paused = 0;
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (mask & (1u << i)) slot_push_pcm(&g_slots[i], lr, nframes);
		}
		break;
	}
	case PCM_CMD_CLICK: {
		uint32_t nframes = c->hdr.len / 4u;
		const int16_t *lr = (const int16_t *)c->payload;
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (mask & (1u << i)) slot_push_click(&g_slots[i], lr, nframes);
		}
		break;
	}
	case PCM_CMD_FLUSH:
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (mask & (1u << i)) slot_clear_audio(&g_slots[i]);
		}
		break;
	case PCM_CMD_PAUSE:
		c->paused = 1;
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (mask & (1u << i)) {
				slot_clear_audio(&g_slots[i]);
				g_slots[i].last_pcm_ms = 0;
			}
		}
		break;
	case PCM_CMD_DRAIN:
		if (route_is_drained(mask)) {
			uint8_t ack = 1;
			if (write(c->fd, &ack, 1) < 0) {}
		} else {
			c->drain_pending = 1;
		}
		break;
	case PCM_CMD_ROUTE:
		if (c->hdr.len >= 4) {
			uint32_t r = 0;
			memcpy(&r, c->payload, 4);
			c->route = r & 3u;
		} else if (c->hdr.len == 1) {
			c->route = c->payload[0] & 3u;
		}
		break;
	default:
		break;
	}
}

static void pcm_client_cb(btstack_data_source_t *ds, btstack_data_source_callback_type_t cb_type) {
	if (cb_type != DATA_SOURCE_CALLBACK_READ) return;
	PcmClient *c = NULL;
	for (int i = 0; i < MAX_PCM_CLIENTS; i++) {
		if (&g_pcm[i].ds == ds) { c = &g_pcm[i]; break; }
	}
	if (!c || c->fd < 0) return;

	for (int iter = 0; iter < 16; iter++) {
		if (!c->have_hdr) {
			ssize_t n = read(c->fd, c->hdr_buf + c->hdr_got, sizeof(pcm_hdr_t) - c->hdr_got);
			if (n == 0) { pcm_close_client(c); return; }
			if (n < 0) {
				if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
				pcm_close_client(c);
				return;
			}
			c->hdr_got += (size_t)n;
			if (c->hdr_got < sizeof(pcm_hdr_t)) break;
			memcpy(&c->hdr, c->hdr_buf, sizeof(pcm_hdr_t));
			c->have_hdr = 1;
			c->hdr_got = 0;
			c->pay_got = 0;
			if (c->hdr.len > sizeof(c->payload)) { pcm_close_client(c); return; }
			if (c->hdr.len == 0) {
				pcm_dispatch(c);
				c->have_hdr = 0;
			}
		} else {
			ssize_t n = read(c->fd, c->payload + c->pay_got, c->hdr.len - c->pay_got);
			if (n == 0) { pcm_close_client(c); return; }
			if (n < 0) {
				if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
				pcm_close_client(c);
				return;
			}
			c->pay_got += (size_t)n;
			if (c->pay_got < c->hdr.len) break;
			pcm_dispatch(c);
			c->have_hdr = 0;
			c->pay_got = 0;
			if (!route_has_space(effective_route(c))) {
				btstack_run_loop_disable_data_source_callbacks(&c->ds, DATA_SOURCE_CALLBACK_READ);
				break;
			}
		}
	}
}

static void pcm_accept_cb(btstack_data_source_t *ds, btstack_data_source_callback_type_t cb_type) {
	(void)ds;
	if (cb_type != DATA_SOURCE_CALLBACK_READ || g_pcm_srv < 0) return;
	int fd = accept(g_pcm_srv, NULL, NULL);
	if (fd < 0) return;
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	fcntl(fd, F_SETFD, FD_CLOEXEC);

	for (int i = 0; i < MAX_PCM_CLIENTS; i++) {
		if (g_pcm[i].fd < 0) {
			memset(&g_pcm[i], 0, sizeof(g_pcm[i]));
			g_pcm[i].fd = fd;
			btstack_run_loop_set_data_source_fd(&g_pcm[i].ds, fd);
			btstack_run_loop_set_data_source_handler(&g_pcm[i].ds, pcm_client_cb);
			btstack_run_loop_enable_data_source_callbacks(&g_pcm[i].ds, DATA_SOURCE_CALLBACK_READ);
			btstack_run_loop_add_data_source(&g_pcm[i].ds);
			return;
		}
	}
	close(fd);
}

static void ensure_parent_dir(const char *path) {
	char d[256];
	snprintf(d, sizeof(d), "%s", path);
	char *s = strrchr(d, '/');
	if (s && s != d) { *s = 0; mkdir(d, 0755); }
}

static int pcm_server_init(void) {
	if (!cfg_pcm_sock || !cfg_pcm_sock[0] || !strcmp(cfg_pcm_sock, "none")) return 0;
	ensure_parent_dir(cfg_pcm_sock);
	if (mkdir("/tmp/cyberslate", 0777) == 0) chmod("/tmp/cyberslate", 01777);
	unlink(cfg_pcm_sock);
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0) return -1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", cfg_pcm_sock);
	if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(s, 8) < 0) {
		close(s);
		return -1;
	}
	chmod(cfg_pcm_sock, 0660);
	int fl = fcntl(s, F_GETFL, 0);
	if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
	fcntl(s, F_SETFD, FD_CLOEXEC);
	g_pcm_srv = s;
	btstack_run_loop_set_data_source_fd(&g_pcm_srv_ds, s);
	btstack_run_loop_set_data_source_handler(&g_pcm_srv_ds, pcm_accept_cb);
	btstack_run_loop_enable_data_source_callbacks(&g_pcm_srv_ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_add_data_source(&g_pcm_srv_ds);
	return 0;
}

/* ---- Linux /dev/uhid Keyboard Bridge ---------------------------------------------------------------------------- */
static void uhid_destroy(void) {
#ifdef __linux__
	if (g_uhid_fd >= 0) {
		struct uhid_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.type = UHID_DESTROY;
		if (write(g_uhid_fd, &ev, sizeof(ev)) < 0) {}
		close(g_uhid_fd);
		g_uhid_fd = -1;
	}
#endif
}

static void uhid_create_from_desc(const char *name, const uint8_t *desc, uint16_t desc_len) {
#ifdef __linux__
	uhid_destroy();
	if (!desc || desc_len == 0 || desc_len > HID_MAX_DESCRIPTOR_SIZE) return;
	int fd = open("/dev/uhid", O_RDWR | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		btd_log("uhid: cannot open /dev/uhid: %s", strerror(errno));
		return;
	}
	struct uhid_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = UHID_CREATE2;
	snprintf((char *)ev.u.create2.name, sizeof(ev.u.create2.name), "%s", name && name[0] ? name : "CyberSlate BT Keyboard");
	ev.u.create2.bus = BUS_BLUETOOTH;
	ev.u.create2.rd_size = desc_len;
	memcpy(ev.u.create2.rd_data, desc, desc_len);
	if (write(fd, &ev, sizeof(ev)) < 0) {
		btd_log("uhid: create failed: %s", strerror(errno));
		close(fd);
		return;
	}
	g_uhid_fd = fd;
	btd_log("uhid: created virtual HID keyboard (%u B descriptor)", (unsigned)desc_len);
#else
	(void)name; (void)desc; (void)desc_len;
#endif
}

static void uhid_send_report(const uint8_t *report, uint16_t len) {
#ifdef __linux__
	if (g_uhid_fd < 0 || !report || len == 0 || len > UHID_DATA_MAX) return;
	struct uhid_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = UHID_INPUT2;
	ev.u.input2.size = len;
	memcpy(ev.u.input2.data, report, len);
	if (write(g_uhid_fd, &ev, sizeof(ev)) < 0) {}
#else
	(void)report; (void)len;
#endif
}

/* ---- HFP AT Battery Parsing (AT+IPHONEACCEV) -------------------------------------------------------------------- */
static void parse_apple_battery(Slot *s, const char *at) {
	if (!s || !at) return;
	const char *p = strstr(at, "IPHONEACCEV=");
	if (!p) return;
	p += 12;
	int count = (int)strtol(p, (char **)&p, 10);
	int changed = 0;
	for (int i = 0; i < count && i < 8 && *p == ','; i++) {
		p++;
		int key = (int)strtol(p, (char **)&p, 10);
		if (*p != ',') break;
		p++;
		int val = (int)strtol(p, (char **)&p, 10);
		if (key == 1 && val >= 0 && val <= 9) {
			int pct = (val + 1) * 10;
			if (pct != s->batt) { s->batt = pct; changed = 1; }
		} else if (key == 2 && (val == 0 || val == 1)) {
			if (val != s->batt_chg) { s->batt_chg = val; changed = 1; }
		}
	}
	if (changed) {
		btd_log("slot %d: battery %d%%%s", s->slot_id, s->batt, s->batt_chg ? " charging" : "");
		broadcast("event headset %d batt %d %d", s->slot_id, s->batt, s->batt_chg);
		emit_slot_event(s);
	}
}

/* ---- BTstack Packet Handlers ------------------------------------------------------------------------------------ */
static void resume_a2dp_after_sco(void) {
	uint32_t now_ms = btstack_run_loop_get_time_ms();
	for (int i = 0; i < MAX_SLOTS; i++) {
		g_slots[i].a2dp_paused_for_sco = 0;
		if (g_slots[i].active && g_slots[i].a2dp_stream_open &&
		    slot_has_audio(&g_slots[i])) {
			slot_ensure_streaming(&g_slots[i], now_ms);
		}
	}
}

static void maybe_open_sco(void) {
	if (!g_sco_want_slot || g_sco_slot) return;
	Slot *s = &g_slots[g_sco_want_slot - 1];
	if (!s->active || !s->hfp_connected || s->hfp_acl == HCI_CON_HANDLE_INVALID) {
		g_sco_want_slot = 0;
		g_sco_opening_slot = 0;
		g_sco_cancel_pending = 0;
		broadcast("event sco err not_connected");
		resume_a2dp_after_sco();
		return;
	}
	/* Pause active A2DP streams cleanly before opening SCO */
	int waiting = 0;
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (!g_slots[i].active) continue;
		if (g_slots[i].a2dp_pausing) {
			waiting = 1;
		} else if (g_slots[i].a2dp_streaming && g_slots[i].a2dp_cid) {
			g_slots[i].a2dp_paused_for_sco = 1;
			g_slots[i].a2dp_pausing = 1;
			g_slots[i].a2dp_pausing_ms = btstack_run_loop_get_time_ms();
			a2dp_source_pause_stream(g_slots[i].a2dp_cid, g_slots[i].local_seid);
			waiting = 1;
		}
	}
	if (waiting) return;   /* wait for A2DP_SUBEVENT_STREAM_SUSPENDED */
	if (g_sco_opening_slot == s->slot_id) return;
	uint8_t st = hfp_ag_establish_audio_connection(s->hfp_acl);
	btd_log("slot %d: hfp_ag_establish_audio_connection(acl=0x%04x) -> 0x%02x", s->slot_id, s->hfp_acl, st);
	if (st == ERROR_CODE_SUCCESS || st == ERROR_CODE_COMMAND_DISALLOWED) {
		g_sco_opening_slot = s->slot_id;
		g_sco_opening_ms = btstack_run_loop_get_time_ms();
	} else {
		g_sco_want_slot = 0;
		g_sco_opening_slot = 0;
		g_sco_cancel_pending = 0;
		broadcast("event sco err status=0x%02x", st);
		resume_a2dp_after_sco();
	}
}

static bool btd_hfp_call_sm_handler(hfp_ag_call_event_t event) {
	if (event == HFP_AG_TERMINATE_CALL_BY_HF && g_sco_slot && g_sco_call_active) {
		int sid = g_sco_slot;
		btd_log("slot %d: headset call button (AT+CHUP)", sid);
		broadcast("event media %d play", sid);
		return false;   /* keep SCO + call=1 up; app decides pause/resume, stop playback, PTT, or end call */
	}
	return true;
}

static void sco_call_begin(Slot *s) {
	if (!s || g_sco_call_active || !s->hfp_connected) return;
	int nhfp = (g_slots[0].hfp_connected ? 1 : 0) + (g_slots[1].hfp_connected ? 1 : 0);
	if (nhfp != 1) return;   /* hfp_ag call_sm targets the active HFP link; keep single-headset safe */
	hfp_ag_outgoing_call_initiated();
	hfp_ag_outgoing_call_established();
	g_sco_call_active = 1;
	btd_log("slot %d: HFP call active (+CIEV call=1)", s->slot_id);
}

static void mic_close_internal(const char *why) {
	int had_opening = g_sco_opening_slot;
	g_sco_want_slot = 0;
	g_sco_want_call = 0;
	if (g_sco_slot && g_slots[g_sco_slot - 1].hfp_acl != HCI_CON_HANDLE_INVALID) {
		Slot *s = &g_slots[g_sco_slot - 1];
		hci_con_handle_t acl = s->hfp_acl;
		g_sco_cancel_pending = 0;
		g_sco_closing = 1;
		btd_log("slot %d: releasing SCO (%s)", g_sco_slot, why);
		if (g_sco_call_active) {
			g_sco_call_active = 0;
			hfp_ag_terminate_call();
		}
		if (s->vra_active) s->vra_closing = 1;
		hfp_ag_release_audio_connection(acl);
		hfp_ag_deactivate_voice_recognition(acl);
	} else if (had_opening) {
		g_sco_cancel_pending = 1;
		btd_log("slot %d: SCO close while opening (%s); will release on establish", had_opening, why);
		resume_a2dp_after_sco();
	} else {
		g_sco_cancel_pending = 0;
		if (g_sco_call_active) {
			g_sco_call_active = 0;
			hfp_ag_terminate_call();
		}
		resume_a2dp_after_sco();
	}
}

static void hci_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET) return;
	bd_addr_t addr;
	char astr[20];

	switch (hci_event_packet_get_type(packet)) {
	case BTSTACK_EVENT_STATE: {
		HCI_STATE st = btstack_event_state_get_state(packet);
		if (st == HCI_STATE_WORKING) {
			g_hci_state = 2;
			gap_local_bd_addr(addr);
			addr_fmt(addr, astr, sizeof(astr));
			btd_log("HCI WORKING (bd_addr=%s)", astr);
			gap_connectable_control(1);
			gap_discoverable_control(0);
			emit_state_event();
			/* Auto-reconnect headsets that were connected before sleep / radio off (serialized) */
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (g_resume_valid[i] && !addr_zero(g_resume_addr[i])) {
					char ra[20];
					addr_fmt(g_resume_addr[i], ra, sizeof(ra));
					btd_log("auto-reconnect queued: slot %d %s", i + 1, ra);
					conn_queue_add(g_resume_addr[i], i + 1, 400u);
					g_resume_valid[i] = 0;
				}
			}
			conn_queue_pump(btstack_run_loop_get_time_ms());
		} else if (st == HCI_STATE_OFF) {
			g_hci_state = 0;
			g_scanning = 0;
			g_ble.scanning = 0;
			ble_reset(1);
			g_sco_slot = g_sco_want_slot = g_sco_opening_slot = g_sco_cancel_pending = g_sco_closing = 0;
			for (int i = 0; i < MAX_CTL_CLIENTS; i++) g_ctl[i].holds_mic = 0;
			g_pin_code = -1;
			for (int i = 0; i < MAX_SLOTS; i++) slot_reset(&g_slots[i]);
			uhid_destroy();
			btd_log("HCI OFF");
			emit_state_event();
			if (g_radio_want && !g_quit && !radio_blocked_by_mode(NULL, 0)) {
				g_hci_state = 1;
				btd_log("radio on (deferred)");
				emit_state_event();
				hci_power_control(HCI_POWER_ON);
			}
		}
		break;
	}
	case HCI_EVENT_IO_CAPABILITY_REQUEST:   /* (the start of every SSP pairing, ours or theirs) */
		hci_event_io_capability_request_get_bd_addr(packet, addr);
		if (pair_allowed(addr)) {
			gap_ssp_io_capabilities_response(addr);
		} else {
			addr_fmt(addr, astr, sizeof(astr));
			btd_log("pairing with %s refused: no pairing asked for", astr);
			gap_ssp_io_capabilities_negative(addr);
		}
		break;
	case HCI_EVENT_PIN_CODE_REQUEST:
		hci_event_pin_code_request_get_bd_addr(packet, addr);
		if (pair_allowed(addr)) {
			gap_pin_code_response(addr, "0000");
		} else {
			addr_fmt(addr, astr, sizeof(astr));
			btd_log("PIN pairing with %s refused: no pairing asked for", astr);
			gap_pin_code_negative(addr);
		}
		break;
	case HCI_EVENT_USER_CONFIRMATION_REQUEST:
		hci_event_user_confirmation_request_get_bd_addr(packet, addr);
		addr_fmt(addr, astr, sizeof(astr));
		if (pair_allowed(addr)) {
			btd_log("SSP confirm for %s (%06u)", astr, (unsigned)hci_event_user_confirmation_request_get_numeric_value(packet));
			gap_ssp_confirmation_response(addr);
		} else {
			btd_log("SSP confirm for %s refused: no pairing asked for", astr);
			gap_ssp_confirmation_negative(addr);
		}
		break;
	case HCI_EVENT_USER_PASSKEY_NOTIFICATION: {
		hci_event_user_passkey_notification_get_bd_addr(packet, addr);
		uint32_t passkey = hci_event_user_passkey_notification_get_numeric_value(packet);
		memcpy(g_pin_addr, addr, 6);
		g_pin_code = (int)passkey;
		addr_fmt(addr, astr, sizeof(astr));
		btd_log("SSP passkey for %s: %06u", astr, (unsigned)passkey);
		broadcast("event pin %s %06u", astr, (unsigned)passkey);
		break;
	}
	case HCI_EVENT_LINK_KEY_NOTIFICATION: {
		hci_event_link_key_request_get_bd_addr(packet, addr);
		if (g_pin_code >= 0 && addr_eq(g_pin_addr, addr)) g_pin_code = -1;
		if (pair_allowed(addr)) g_pair_until = 0;   /* (bonded: the window has done its work) */
		addr_fmt(addr, astr, sizeof(astr));
		const char *nm = "";
		uint32_t cod = 0;
		for (int i = 0; i < g_nfound; i++) {
			if (addr_eq(g_found[i].addr, addr)) { nm = g_found[i].name; cod = g_found[i].cod; break; }
		}
		upsert_paired(addr, nm, cod, is_cod_keyboard(cod));
		state_save();
		btd_log("bonded with %s (%s)", astr, nm[0] ? nm : "-");
		broadcast("event paired %s %s", astr, nm[0] ? nm : "-");
		break;
	}
	case GAP_EVENT_INQUIRY_RESULT: {
		gap_event_inquiry_result_get_bd_addr(packet, addr);
		uint32_t cod = gap_event_inquiry_result_get_class_of_device(packet);
		int rssi = gap_event_inquiry_result_get_rssi_available(packet) ? (int8_t)gap_event_inquiry_result_get_rssi(packet) : -127;
		char nm[64] = "";
		if (gap_event_inquiry_result_get_name_available(packet)) {
			int nl = gap_event_inquiry_result_get_name_len(packet);
			if (nl > (int)sizeof(nm) - 1) nl = (int)sizeof(nm) - 1;
			memcpy(nm, gap_event_inquiry_result_get_name(packet), (size_t)nl);
			nm[nl] = 0;
			sanitize_name(nm);
		}
		FoundDev *f = NULL;
		for (int i = 0; i < g_nfound; i++) {
			if (addr_eq(g_found[i].addr, addr)) { f = &g_found[i]; break; }
		}
		if (!f && g_nfound < MAX_FOUND) {
			f = &g_found[g_nfound++];
			memset(f, 0, sizeof(*f));
			memcpy(f->addr, addr, 6);
		}
		if (f) {
			f->cod = cod;
			f->rssi = rssi;
			if (nm[0]) snprintf(f->name, sizeof(f->name), "%s", nm);
			if (!f->name[0] && !f->name_req) {
				f->name_req = 1;
				uint8_t psrm = gap_event_inquiry_result_get_page_scan_repetition_mode(packet);
				uint16_t clk = gap_event_inquiry_result_get_clock_offset(packet);
				gap_remote_name_request(addr, psrm, clk | 0x8000);
			}
			addr_fmt(addr, astr, sizeof(astr));
			broadcast("event found %s %d %06x %s", astr, f->rssi, (unsigned)f->cod, f->name[0] ? f->name : "-");
		}
		break;
	}
	case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE: {
		if (packet[2] == 0) {
			reverse_bd_addr(&packet[3], addr);
			char nm[64];
			snprintf(nm, sizeof(nm), "%.63s", (const char *)&packet[9]);
			sanitize_name(nm);
			for (int i = 0; i < g_nfound; i++) {
				if (addr_eq(g_found[i].addr, addr)) {
					snprintf(g_found[i].name, sizeof(g_found[i].name), "%s", nm);
					addr_fmt(addr, astr, sizeof(astr));
					broadcast("event found %s %d %06x %s", astr, g_found[i].rssi, (unsigned)g_found[i].cod, nm);
					break;
				}
			}
			PairedDev *p = find_paired(addr);
			if (p && !p->name[0]) { snprintf(p->name, sizeof(p->name), "%s", nm); state_save(); }
			Slot *s = slot_by_addr(addr);
			if (s && !s->name[0]) { snprintf(s->name, sizeof(s->name), "%s", nm); emit_slot_event(s); }
		}
		break;
	}
	case GAP_EVENT_INQUIRY_COMPLETE:
		g_scanning = 0;
		broadcast("event scan done %d", g_nfound);
		break;
	case GAP_EVENT_ADVERTISING_REPORT: {
		if (!g_ble.scanning || !any_ctl_subscribed()) break;
		uint8_t dlen = gap_event_advertising_report_get_data_length(packet);
		if (dlen == 0) break;
		uint8_t atype = gap_event_advertising_report_get_address_type(packet);
		int8_t rssi = gap_event_advertising_report_get_rssi(packet);
		gap_event_advertising_report_get_address(packet, addr);
		addr_fmt(addr, astr, sizeof(astr));
		char hex[512];
		ble_hex_encode(gap_event_advertising_report_get_data(packet), dlen, hex, sizeof(hex));
		broadcast("event ble adv %s %u %d %s", astr, (unsigned)atype, (int)rssi, hex);
		break;
	}
	case HCI_EVENT_META_GAP: {
		if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE &&
		    g_ble.state == BLE_CONNECTING) {
			uint8_t st = gap_subevent_le_connection_complete_get_status(packet);
			if (st != ERROR_CODE_SUCCESS) {
				btd_log("BLE connect failed (status=0x%02x)", st);
				ble_reset(0);
				broadcast("event ble failed %u", (unsigned)st);
				break;
			}
			g_ble.con_handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
			g_ble.state = BLE_SVC_DISC;
			g_ble.mtu = 23;
			g_ble.have_svc = g_ble.have_chr = 0;
			uint8_t r = gatt_client_discover_primary_services_by_uuid128(
				ble_gatt_handler, g_ble.con_handle, g_ble.svc_uuid);
			if (r != ERROR_CODE_SUCCESS) {
				btd_log("BLE service discovery start failed (0x%02x)", r);
				broadcast("event ble failed %u", (unsigned)r);
				gap_disconnect(g_ble.con_handle);
			}
		}
		break;
	}
	case HCI_EVENT_DISCONNECTION_COMPLETE: {
		hci_con_handle_t ch = hci_event_disconnection_complete_get_connection_handle(packet);
		uint8_t reason = hci_event_disconnection_complete_get_reason(packet);
		btd_log("HCI disconnect handle=0x%04x reason=0x%02x", (unsigned)ch, (unsigned)reason);
		if (g_ble.con_handle != HCI_CON_HANDLE_INVALID && ch == g_ble.con_handle) {
			btd_log("BLE disconnected (handle=0x%04x)", (unsigned)ch);
			ble_reset(1);
		}
		break;
	}
	case HCI_EVENT_CONNECTION_COMPLETE: {
		hci_event_connection_complete_get_bd_addr(packet, addr);
		addr_fmt(addr, astr, sizeof(astr));
		btd_log("HCI conn complete %s handle=0x%04x type=%u status=0x%02x",
			astr, (unsigned)hci_event_connection_complete_get_connection_handle(packet),
			(unsigned)hci_event_connection_complete_get_link_type(packet),
			(unsigned)hci_event_connection_complete_get_status(packet));
		break;
	}
	case HCI_EVENT_LINK_KEY_REQUEST: {
		hci_event_link_key_request_get_bd_addr(packet, addr);
		addr_fmt(addr, astr, sizeof(astr));
		link_key_t lk;
		link_key_type_t lkt = INVALID_LINK_KEY;
		int have = gap_get_link_key_for_bd_addr(addr, lk, &lkt);
		memset(lk, 0, sizeof(lk));
		btd_log("HCI link_key_req %s have=%d type=%d", astr, have, (int)lkt);
		break;
	}
	case HCI_EVENT_AUTHENTICATION_COMPLETE:
		btd_log("HCI auth complete handle=0x%04x status=0x%02x",
			(unsigned)hci_event_authentication_complete_get_connection_handle(packet),
			(unsigned)hci_event_authentication_complete_get_status(packet));
		break;
	case HCI_EVENT_ENCRYPTION_CHANGE:
		btd_log("HCI enc change handle=0x%04x status=0x%02x enabled=%u",
			(unsigned)hci_event_encryption_change_get_connection_handle(packet),
			(unsigned)hci_event_encryption_change_get_status(packet),
			(unsigned)hci_event_encryption_change_get_encryption_enabled(packet));
		break;
	case GAP_EVENT_SECURITY_LEVEL:
		btd_log("GAP security handle=0x%04x level=%u status=0x%02x",
			(unsigned)gap_event_security_level_get_handle(packet),
			(unsigned)gap_event_security_level_get_security_level(packet),
			(unsigned)gap_event_security_level_get_status(packet));
		break;
	default:
		break;
	}
}

static void a2dp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_A2DP_META) return;

	bd_addr_t addr;
	char astr[20];
	uint8_t sub = hci_event_a2dp_meta_get_subevent_code(packet);

	switch (sub) {
	case A2DP_SUBEVENT_SIGNALING_CONNECTION_ESTABLISHED: {
		a2dp_subevent_signaling_connection_established_get_bd_addr(packet, addr);
		uint16_t cid = a2dp_subevent_signaling_connection_established_get_a2dp_cid(packet);
		uint8_t st   = a2dp_subevent_signaling_connection_established_get_status(packet);
		addr_fmt(addr, astr, sizeof(astr));
		Slot *s = slot_by_addr(addr);
		if (st != ERROR_CODE_SUCCESS) {
			btd_log("A2DP signaling failed for %s (status=0x%02x)", astr, st);
			if (s && !s->hfp_connected) { slot_reset(s); emit_slot_event(s); emit_state_event(); }
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (g_conn_q[i].active && g_conn_q[i].in_flight && addr_eq(g_conn_q[i].addr, addr))
					memset(&g_conn_q[i], 0, sizeof(g_conn_q[i]));
			}
			conn_queue_pump(btstack_run_loop_get_time_ms());
			break;
		}
		if (!s && !find_paired(addr) && !pair_allowed(addr)) {
			btd_log("A2DP from %s dropped: not paired, no pairing asked for", astr);
			a2dp_source_disconnect(cid);
			break;
		}
		if (!s) s = slot_assign(addr, 0);
		s->a2dp_cid = cid;
		s->a2dp_sig_open = 1;
		s->a2dp_sig_at_ms = btstack_run_loop_get_time_ms();
		s->a2dp_stream_nudged = 0;
		upsert_paired(addr, s->name, s->cod, 0);
		state_save();
		btd_log("slot %d: A2DP signaling established (%s, cid=0x%04x)", s->slot_id, astr, cid);
		emit_slot_event(s);
		emit_state_event();
		/* Also bring up AVRCP and HFP SLC on this slot */
		if (!s->avrcp_connected && !s->avrcp_cid) avrcp_connect(addr, &s->avrcp_cid);
		if (!s->hfp_connected) hfp_ag_establish_service_level_connection(addr);
		break;
	}
	case A2DP_SUBEVENT_SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION: {
		uint16_t cid = a2dp_subevent_signaling_media_codec_sbc_configuration_get_a2dp_cid(packet);
		Slot *s = slot_by_a2dp_cid(cid);
		if (!s) break;
		s->local_seid  = a2dp_subevent_signaling_media_codec_sbc_configuration_get_local_seid(packet);
		s->remote_seid = a2dp_subevent_signaling_media_codec_sbc_configuration_get_remote_seid(packet);
		s->sbc_channels = a2dp_subevent_signaling_media_codec_sbc_configuration_get_num_channels(packet);
		s->sbc_freq     = a2dp_subevent_signaling_media_codec_sbc_configuration_get_sampling_frequency(packet);
		s->sbc_blocks   = a2dp_subevent_signaling_media_codec_sbc_configuration_get_block_length(packet);
		s->sbc_subbands = a2dp_subevent_signaling_media_codec_sbc_configuration_get_subbands(packet);
		s->sbc_bitpool  = a2dp_subevent_signaling_media_codec_sbc_configuration_get_max_bitpool_value(packet);
		if (s->sbc_bitpool > 53) s->sbc_bitpool = 53;
		if (s->sbc_bitpool < 18) s->sbc_bitpool = 32;
		uint8_t alloc = a2dp_subevent_signaling_media_codec_sbc_configuration_get_allocation_method(packet);
		s->sbc_alloc = (btstack_sbc_allocation_method_t)(alloc > 0 ? alloc - 1 : 0);
		avdtp_channel_mode_t cm = (avdtp_channel_mode_t)a2dp_subevent_signaling_media_codec_sbc_configuration_get_channel_mode(packet);
		s->sbc_ch_mode = cm == AVDTP_CHANNEL_MODE_MONO ? SBC_CHANNEL_MODE_MONO
			       : cm == AVDTP_CHANNEL_MODE_DUAL_CHANNEL ? SBC_CHANNEL_MODE_DUAL_CHANNEL
			       : cm == AVDTP_CHANNEL_MODE_STEREO ? SBC_CHANNEL_MODE_STEREO
			       : SBC_CHANNEL_MODE_JOINT_STEREO;
		s->sbc_enc = btstack_sbc_encoder_bluedroid_init_instance(&s->sbc_state);
		s->sbc_enc->configure(&s->sbc_state, SBC_MODE_STANDARD,
				      s->sbc_blocks, s->sbc_subbands, s->sbc_alloc,
				      s->sbc_freq, s->sbc_bitpool, s->sbc_ch_mode);
		s->sbc_configured = 1;
		btd_log("slot %d: SBC configured freq=%d ch=%d bp=%d seid=%u/%u",
		     s->slot_id, s->sbc_freq, s->sbc_channels, s->sbc_bitpool, s->local_seid, s->remote_seid);
		break;
	}
	case A2DP_SUBEVENT_STREAM_ESTABLISHED: {
		uint16_t cid = a2dp_subevent_stream_established_get_a2dp_cid(packet);
		uint8_t  st  = a2dp_subevent_stream_established_get_status(packet);
		Slot *s = slot_by_a2dp_cid(cid);
		if (!s) break;
		if (st != ERROR_CODE_SUCCESS) {
			btd_log("slot %d: A2DP stream open failed (0x%02x)", s->slot_id, st);
			break;
		}
		s->local_seid = a2dp_subevent_stream_established_get_local_seid(packet);
		s->a2dp_stream_open = 1;
		int mps = a2dp_max_media_payload_size(s->a2dp_cid, s->local_seid);
		if (mps <= 1 || mps > SBC_STORAGE_SIZE) mps = SBC_STORAGE_SIZE;
		/* Keep media payload comfortably inside MT6631's 1021 B ACL packet limit, reserving 1 B for SBC header */
		if (mps > 895) mps = 895;
		s->max_media_payload = (uint16_t)(mps - 1);
		btd_log("slot %d: A2DP stream established (cid=0x%04x seid=%u max_payload=%u)",
		     s->slot_id, cid, s->local_seid, s->max_media_payload);
		emit_slot_event(s);
		if (slot_has_audio(s))
			slot_ensure_streaming(s, btstack_run_loop_get_time_ms());
		conn_queue_pump(btstack_run_loop_get_time_ms());
		break;
	}
	case A2DP_SUBEVENT_STREAM_STARTED: {
		uint16_t cid = a2dp_subevent_stream_started_get_a2dp_cid(packet);
		Slot *s = slot_by_a2dp_cid(cid);
		if (!s) break;
		s->a2dp_streaming = 1;
		s->a2dp_starting = 0;
		s->a2dp_pausing = 0;
		s->a2dp_start_fails = 0;
		s->a2dp_start_retry_ms = 0;
		s->sbc_storage_count = 0;
		s->sbc_ready_to_send = 0;
		s->samples_ready = 0;
		s->acc_missed = 0;
		s->last_tick_ms = btstack_run_loop_get_time_ms();
		s->last_audio_ms = s->last_tick_ms;
		if (s->avrcp_connected && s->avrcp_cid)
			avrcp_target_set_playback_status(s->avrcp_cid, AVRCP_PLAYBACK_STATUS_PLAYING);
		btd_log("slot %d: A2DP stream started", s->slot_id);
		break;
	}
	case A2DP_SUBEVENT_STREAMING_CAN_SEND_MEDIA_PACKET_NOW: {
		uint16_t cid = a2dp_subevent_streaming_can_send_media_packet_now_get_a2dp_cid(packet);
		Slot *s = slot_by_a2dp_cid(cid);
		if (s) slot_send_media_packet(s);
		break;
	}
	case A2DP_SUBEVENT_STREAM_SUSPENDED:
	case A2DP_SUBEVENT_STREAM_STOPPED: {
		uint16_t cid = (sub == A2DP_SUBEVENT_STREAM_SUSPENDED)
			       ? a2dp_subevent_stream_suspended_get_a2dp_cid(packet)
			       : a2dp_subevent_stream_stopped_get_a2dp_cid(packet);
		Slot *s = slot_by_a2dp_cid(cid);
		if (!s) break;
		s->a2dp_streaming = 0;
		s->a2dp_starting = 0;
		s->a2dp_pausing = 0;
		s->sbc_ready_to_send = 0;
		s->sbc_storage_count = 0;
		if (s->avrcp_connected && s->avrcp_cid)
			avrcp_target_set_playback_status(s->avrcp_cid, AVRCP_PLAYBACK_STATUS_PAUSED);
		btd_log("slot %d: A2DP stream %s", s->slot_id, sub == A2DP_SUBEVENT_STREAM_SUSPENDED ? "suspended" : "stopped");
		if (g_sco_want_slot) maybe_open_sco();
		else if (slot_has_audio(s))
			slot_ensure_streaming(s, btstack_run_loop_get_time_ms());
		break;
	}
	case A2DP_SUBEVENT_COMMAND_REJECTED: {
		uint16_t cid = a2dp_subevent_command_rejected_get_a2dp_cid(packet);
		uint8_t sig  = a2dp_subevent_command_rejected_get_signal_identifier(packet);
		Slot *s = slot_by_a2dp_cid(cid);
		if (!s) break;
		btd_log("slot %d: A2DP command rejected (sig=0x%02x)", s->slot_id, sig);
		if (s->a2dp_starting) { s->a2dp_starting = 0; s->a2dp_start_fails++; }
		if (s->a2dp_pausing) {
			s->a2dp_pausing = 0;
			s->a2dp_streaming = 0;
			if (g_sco_want_slot) maybe_open_sco();
		}
		break;
	}
	case A2DP_SUBEVENT_STREAM_RELEASED:
	case A2DP_SUBEVENT_SIGNALING_CONNECTION_RELEASED: {
		uint16_t cid = (sub == A2DP_SUBEVENT_STREAM_RELEASED)
			       ? a2dp_subevent_stream_released_get_a2dp_cid(packet)
			       : a2dp_subevent_signaling_connection_released_get_a2dp_cid(packet);
		Slot *s = slot_by_a2dp_cid(cid);
		if (!s) break;
		int was_pausing = s->a2dp_pausing;
		s->a2dp_streaming = 0;
		s->a2dp_starting = 0;
		s->a2dp_pausing = 0;
		s->a2dp_stream_open = 0;
		if (sub == A2DP_SUBEVENT_SIGNALING_CONNECTION_RELEASED) {
			s->a2dp_sig_open = 0;
			s->a2dp_cid = 0;
			btd_log("slot %d: A2DP disconnected", s->slot_id);
			if (!s->hfp_connected) slot_reset(s);
			emit_slot_event(s);
			emit_state_event();
		}
		if (was_pausing && g_sco_want_slot) maybe_open_sco();
		break;
	}
	default:
		break;
	}
}

static void avrcp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
	bd_addr_t addr;
	switch (hci_event_avrcp_meta_get_subevent_code(packet)) {
	case AVRCP_SUBEVENT_CONNECTION_ESTABLISHED: {
		uint8_t st = avrcp_subevent_connection_established_get_status(packet);
		uint16_t cid = avrcp_subevent_connection_established_get_avrcp_cid(packet);
		avrcp_subevent_connection_established_get_bd_addr(packet, addr);
		Slot *s = slot_by_addr(addr);
		if (st != ERROR_CODE_SUCCESS) { if (s) s->avrcp_cid = 0; break; }
		if (!s) s = slot_assign(addr, 0);
		s->avrcp_cid = cid;
		s->avrcp_connected = 1;
		avrcp_target_support_event(cid, AVRCP_NOTIFICATION_EVENT_PLAYBACK_STATUS_CHANGED);
		avrcp_controller_enable_notification(cid, AVRCP_NOTIFICATION_EVENT_VOLUME_CHANGED);
		btd_log("slot %d: AVRCP connected (cid=0x%04x)", s->slot_id, cid);
		break;
	}
	case AVRCP_SUBEVENT_CONNECTION_RELEASED: {
		uint16_t cid = avrcp_subevent_connection_released_get_avrcp_cid(packet);
		Slot *s = slot_by_avrcp_cid(cid);
		if (s) { s->avrcp_connected = 0; s->avrcp_cid = 0; }
		break;
	}
	default:
		break;
	}
}

static void avrcp_target_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
	if (hci_event_avrcp_meta_get_subevent_code(packet) != AVRCP_SUBEVENT_OPERATION) return;
	if (!avrcp_subevent_operation_get_button_pressed(packet)) return;   /* act on press only */
	uint16_t cid = avrcp_subevent_operation_get_avrcp_cid(packet);
	Slot *s = slot_by_avrcp_cid(cid);
	int sid = s ? s->slot_id : 1;
	avrcp_operation_id_t op = (avrcp_operation_id_t)avrcp_subevent_operation_get_operation_id(packet);
	if (op == AVRCP_OPERATION_ID_VOLUME_UP || op == AVRCP_OPERATION_ID_VOLUME_DOWN) {
		int dir = (op == AVRCP_OPERATION_ID_VOLUME_UP) ? 1 : -1;
		btd_log("slot %d: AVRCP volume button %s (sco=%d call_vol=%d av_vol=%d)",
			sid, dir > 0 ? "up" : "down", g_sco_slot, s ? s->call_vol : -1, s ? s->vol : -1);
		if (s && g_sco_slot == s->slot_id && s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID) {
			int cur = s->call_vol >= 0 ? s->call_vol : (s->vol >= 0 ? vol127_to_gain15(s->vol) : 10);
			slot_set_call_gain(s, cur + dir, "avrcp-btn");
		} else if (s && s->avrcp_connected && s->avrcp_cid) {
			int cur = s->vol >= 0 ? s->vol : 64;
			int nv = cur + dir * 8;
			if (nv < 0) nv = 0;
			if (nv > 127) nv = 127;
			s->vol = nv;
			avrcp_controller_set_absolute_volume(s->avrcp_cid, (uint8_t)nv);
			broadcast("event headset %d vol %d", s->slot_id, nv);
			emit_slot_event(s);
		}
		return;
	}
	const char *cmd = op == AVRCP_OPERATION_ID_PLAY ? "play"
			: op == AVRCP_OPERATION_ID_PAUSE ? "pause"
			: op == AVRCP_OPERATION_ID_STOP ? "stop"
			: op == AVRCP_OPERATION_ID_FORWARD ? "next"
			: op == AVRCP_OPERATION_ID_BACKWARD ? "prev" : NULL;
	if (cmd) {
		btd_log("slot %d: media button %s", sid, cmd);
		broadcast("event media %d %s", sid, cmd);
	} else {
		btd_log("slot %d: AVRCP button op=0x%02x (sco=%d)", sid, (unsigned)op, g_sco_slot);
	}
}

static void avrcp_controller_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
	uint8_t sub = hci_event_avrcp_meta_get_subevent_code(packet);
	if (sub == AVRCP_SUBEVENT_NOTIFICATION_VOLUME_CHANGED) {
		uint16_t cid = avrcp_subevent_notification_volume_changed_get_avrcp_cid(packet);
		int vol = avrcp_subevent_notification_volume_changed_get_absolute_volume(packet);
		Slot *s = slot_by_avrcp_cid(cid);
		if (s && vol >= 0 && vol <= 127) {
			s->vol = vol;
			btd_log("slot %d: AVRCP volume %d/127 (sco=%d)", s->slot_id, vol, g_sco_slot);
			if (g_sco_slot == s->slot_id && s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID) {
				int gain = vol127_to_gain15(vol);
				if (gain != s->call_vol)
					slot_set_call_gain(s, gain, "avrcp-sync");
			} else {
				broadcast("event headset %d vol %d", s->slot_id, vol);
				emit_slot_event(s);
			}
		}
	}
}

static void hfp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_HFP_META) return;
	bd_addr_t addr;
	char astr[20];
	uint8_t sub = hci_event_hfp_meta_get_subevent_code(packet);

	switch (sub) {
	case HFP_SUBEVENT_SERVICE_LEVEL_CONNECTION_ESTABLISHED: {
		uint8_t st = hfp_subevent_service_level_connection_established_get_status(packet);
		hci_con_handle_t acl = hfp_subevent_service_level_connection_established_get_acl_handle(packet);
		hfp_subevent_service_level_connection_established_get_bd_addr(packet, addr);
		addr_fmt(addr, astr, sizeof(astr));
		if (st != ERROR_CODE_SUCCESS) {
			btd_log("HFP SLC failed for %s (0x%02x)", astr, st);
			break;
		}
		Slot *s = slot_by_addr(addr);
		if (!s) s = slot_assign(addr, 0);
		s->hfp_acl = acl;
		s->hfp_connected = 1;
		s->hfp_codec = HFP_CODEC_CVSD;
		s->hfp_only_at_ms = btstack_run_loop_get_time_ms();
		s->hfp_a2dp_nudged = 0;
		btd_log("slot %d: HFP SLC established (%s, acl=0x%04x)", s->slot_id, astr, acl);
		emit_slot_event(s);
		emit_state_event();
		break;
	}
	case HFP_SUBEVENT_SERVICE_LEVEL_CONNECTION_RELEASED: {
		hci_con_handle_t acl = hfp_subevent_service_level_connection_released_get_acl_handle(packet);
		Slot *s = slot_by_hfp_acl(acl);
		if (!s) break;
		s->hfp_connected = 0;
		s->vra_active = 0;
		s->vra_closing = 0;
		s->hfp_acl = HCI_CON_HANDLE_INVALID;
		s->sco_handle = HCI_CON_HANDLE_INVALID;
		if (g_sco_slot == s->slot_id) {
			g_sco_slot = 0;
			g_sco_closing = 0;
			g_sco_want_call = 0;
			if (g_sco_call_active) {
				g_sco_call_active = 0;
				hfp_ag_terminate_call();
			}
			broadcast("event sco closed %d", s->slot_id);
		}
		if (g_sco_want_slot == s->slot_id) g_sco_want_slot = 0;
		if (g_sco_opening_slot == s->slot_id) { g_sco_opening_slot = 0; g_sco_cancel_pending = 0; }
		if (!s->a2dp_sig_open) slot_reset(s);
		btd_log("slot %d: HFP SLC released", s->slot_id);
		emit_slot_event(s);
		emit_state_event();
		if (!g_sco_slot && !g_sco_want_slot && !g_sco_opening_slot) resume_a2dp_after_sco();
		break;
	}
	case HFP_SUBEVENT_AUDIO_CONNECTION_ESTABLISHED: {
		uint8_t st = hfp_subevent_audio_connection_established_get_status(packet);
		hci_con_handle_t acl = hfp_subevent_audio_connection_established_get_acl_handle(packet);
		Slot *s = slot_by_hfp_acl(acl);
		g_sco_opening_slot = 0;
		if (!s) {
			g_sco_want_slot = 0;
			g_sco_cancel_pending = 0;
			resume_a2dp_after_sco();
			break;
		}
		if (st != ERROR_CODE_SUCCESS) {
			g_sco_want_slot = 0;
			g_sco_cancel_pending = 0;
			btd_log("slot %d: SCO open failed (0x%02x)", s->slot_id, st);
			broadcast("event sco err status=0x%02x", st);
			resume_a2dp_after_sco();
			break;
		}
		s->sco_handle = hfp_subevent_audio_connection_established_get_sco_handle(packet);
		s->hfp_codec  = hfp_subevent_audio_connection_established_get_negotiated_codec(packet);
		g_sco_slot = s->slot_id;
		g_sco_want_slot = 0;
		if (g_sco_cancel_pending) {
			g_sco_cancel_pending = 0;
			g_sco_closing = 1;
			btd_log("slot %d: SCO established after cancel (handle=0x%04x); releasing immediately",
				s->slot_id, s->sco_handle);
			if (s->vra_active) s->vra_closing = 1;
			hfp_ag_release_audio_connection(s->hfp_acl);
			hfp_ag_deactivate_voice_recognition(s->hfp_acl);
			break;
		}
		btd_log("slot %d: SCO established (handle=0x%04x codec=%d)", s->slot_id, s->sco_handle, s->hfp_codec);
		if (g_sco_want_call) sco_call_begin(s);
		broadcast("event sco open %d %d", s->slot_id, s->hfp_codec);
		emit_slot_event(s);
		break;
	}
	case HFP_SUBEVENT_AUDIO_CONNECTION_RELEASED: {
		hci_con_handle_t acl = hfp_subevent_audio_connection_released_get_acl_handle(packet);
		Slot *s = slot_by_hfp_acl(acl);
		int sid = s ? s->slot_id : g_sco_slot;
		if (s) s->sco_handle = HCI_CON_HANDLE_INVALID;
		g_sco_slot = 0;
		g_sco_opening_slot = 0;
		g_sco_cancel_pending = 0;
		if (g_sco_closing && s && s->vra_active) s->vra_closing = 1;
		g_sco_closing = 0;
		if (g_sco_call_active) {
			g_sco_call_active = 0;
			hfp_ag_terminate_call();
		}
		if (!g_sco_want_slot) g_sco_want_call = 0;
		btd_log("slot %d: SCO released", sid);
		broadcast("event sco closed %d", sid);
		if (s) emit_slot_event(s);
		if (g_sco_want_slot) {
			maybe_open_sco();
		} else {
			resume_a2dp_after_sco();
		}
		break;
	}
	case HFP_SUBEVENT_CALL_TERMINATED: {
		g_sco_call_active = 0;
		btd_log("HFP call terminated");
		break;
	}
	case HFP_SUBEVENT_SPEAKER_VOLUME: {
		hci_con_handle_t acl = hfp_subevent_speaker_volume_get_acl_handle(packet);
		int gain = hfp_subevent_speaker_volume_get_gain(packet);
		Slot *s = slot_by_hfp_acl(acl);
		if (s && gain >= 0 && gain <= 15) {
			s->call_vol = gain;
			btd_log("slot %d: HFP speaker gain %d/15", s->slot_id, gain);
			if (g_sco_slot == s->slot_id) {
				broadcast("event headset %d vol %d", s->slot_id, gain15_to_vol127(gain));
				emit_slot_event(s);
			}
		}
		break;
	}
	case HFP_SUBEVENT_MICROPHONE_VOLUME: {
		hci_con_handle_t acl = hfp_subevent_microphone_volume_get_acl_handle(packet);
		int gain = hfp_subevent_microphone_volume_get_gain(packet);
		Slot *s = slot_by_hfp_acl(acl);
		if (s) btd_log("slot %d: HFP mic gain %d/15", s->slot_id, gain);
		break;
	}
	case HFP_SUBEVENT_VOICE_RECOGNITION_ACTIVATED: {
		hci_con_handle_t acl = hfp_subevent_voice_recognition_activated_get_acl_handle(packet);
		Slot *s = slot_by_hfp_acl(acl);
		int sid = s ? s->slot_id : 1;
		if (s) { s->vra_active = 1; s->vra_closing = 0; }
		g_sco_closing = 0;
		g_sco_cancel_pending = 0;
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (g_slots[i].active && g_slots[i].a2dp_streaming && g_slots[i].a2dp_cid && !g_slots[i].a2dp_pausing) {
				g_slots[i].a2dp_paused_for_sco = 1;
				g_slots[i].a2dp_pausing = 1;
				g_slots[i].a2dp_pausing_ms = btstack_run_loop_get_time_ms();
				a2dp_source_pause_stream(g_slots[i].a2dp_cid, g_slots[i].local_seid);
			}
		}
		btd_log("slot %d: headset voice button", sid);
		broadcast("event button %d voice", sid);
		break;
	}
	case HFP_SUBEVENT_VOICE_RECOGNITION_DEACTIVATED: {
		hci_con_handle_t acl = hfp_subevent_voice_recognition_deactivated_get_acl_handle(packet);
		Slot *s = slot_by_hfp_acl(acl);
		int sid = s ? s->slot_id : 1;
		int ignore = g_sco_closing || (s && s->vra_closing);
		if (s) { s->vra_active = 0; s->vra_closing = 0; }
		if (!ignore) {
			btd_log("slot %d: headset voice button (stop)", sid);
			broadcast("event button %d voice", sid);
		}
		g_sco_closing = 0;
		break;
	}
	case HFP_SUBEVENT_HF_INDICATOR: {
		hci_con_handle_t acl = hfp_subevent_hf_indicator_get_acl_handle(packet);
		Slot *s = slot_by_hfp_acl(acl);
		if (s && hfp_subevent_hf_indicator_get_uuid(packet) == HFP_HF_INDICATOR_UUID_BATTERY_LEVEL) {
			int pct = hfp_subevent_hf_indicator_get_value(packet);
			if (pct >= 0 && pct <= 100 && pct != s->batt) {
				s->batt = pct;
				broadcast("event headset %d batt %d %d", s->slot_id, s->batt, s->batt_chg);
				emit_slot_event(s);
			}
		}
		break;
	}
	case HFP_SUBEVENT_APPLE_ACCESSORY_INFORMATION: {
		hci_con_handle_t acl = hfp_subevent_apple_accessory_information_get_acl_handle(packet);
		Slot *s = slot_by_hfp_acl(acl);
		if (s) g_last_apple_slot = s->slot_id;
		break;
	}
	case HFP_SUBEVENT_APPLE_BATTERY_LEVEL: {
		/* BTstack 1.8.3 emits a 4-byte packet [meta, 2, subevent, level]; newer versions include 2-byte acl_handle */
		Slot *s = NULL;
		int val = -1;
		if (size >= 6) {
			s = slot_by_hfp_acl(little_endian_read_16(packet, 3));
			val = packet[5];
		} else if (size >= 4) {
			val = packet[3];
			if (g_last_apple_slot == 1 || g_last_apple_slot == 2) s = &g_slots[g_last_apple_slot - 1];
			if (!s || !s->hfp_connected) s = g_slots[0].hfp_connected ? &g_slots[0] : g_slots[1].hfp_connected ? &g_slots[1] : NULL;
		}
		if (s && val >= 0 && val <= 9) {
			int pct = (val + 1) * 10;
			if (pct != s->batt) {
				s->batt = pct;
				btd_log("slot %d: apple battery %d%%", s->slot_id, s->batt);
				broadcast("event headset %d batt %d %d", s->slot_id, s->batt, s->batt_chg);
				emit_slot_event(s);
			}
		}
		break;
	}
	case HFP_SUBEVENT_APPLE_DOCKED_STATE: {
		Slot *s = NULL;
		int chg = -1;
		if (size >= 6) {
			s = slot_by_hfp_acl(little_endian_read_16(packet, 3));
			chg = packet[5];
		} else if (size >= 4) {
			chg = packet[3];
			if (g_last_apple_slot == 1 || g_last_apple_slot == 2) s = &g_slots[g_last_apple_slot - 1];
			if (!s || !s->hfp_connected) s = g_slots[0].hfp_connected ? &g_slots[0] : g_slots[1].hfp_connected ? &g_slots[1] : NULL;
		}
		if (s && (chg == 0 || chg == 1) && chg != s->batt_chg) {
			s->batt_chg = chg;
			broadcast("event headset %d batt %d %d", s->slot_id, s->batt, s->batt_chg);
			emit_slot_event(s);
		}
		break;
	}
	case HFP_SUBEVENT_AT_MESSAGE_RECEIVED: {
		hci_con_handle_t acl = hfp_subevent_at_message_received_get_acl_handle(packet);
		const char *cmd = hfp_subevent_at_message_received_get_command(packet);
		Slot *s = slot_by_hfp_acl(acl);
		if (s && cmd) parse_apple_battery(s, cmd);
		break;
	}
	default:
		break;
	}
}

static void hid_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_HID_META) return;
	bd_addr_t addr;
	char astr[20];
	switch (hci_event_hid_meta_get_subevent_code(packet)) {
	case HID_SUBEVENT_INCOMING_CONNECTION: {
		uint16_t cid = hid_subevent_incoming_connection_get_hid_cid(packet);
		hid_subevent_incoming_connection_get_address(packet, addr);
		PairedDev *kb = find_paired(addr);
		if ((kb && kb->hid) || pair_allowed(addr)) {
			hid_host_accept_connection(cid, HID_PROTOCOL_MODE_REPORT);
		} else {   /* (what it sends is typed into the slate: only a keyboard the user paired) */
			addr_fmt(addr, astr, sizeof(astr));
			btd_log("HID from %s declined: not a paired keyboard", astr);
			hid_host_decline_connection(cid);
		}
		break;
	}
	case HID_SUBEVENT_CONNECTION_OPENED: {
		uint8_t st = hid_subevent_connection_opened_get_status(packet);
		uint16_t cid = hid_subevent_connection_opened_get_hid_cid(packet);
		hid_subevent_connection_opened_get_bd_addr(packet, addr);
		addr_fmt(addr, astr, sizeof(astr));
		if (st != ERROR_CODE_SUCCESS) {
			btd_log("HID connection failed for %s (0x%02x)", astr, st);
			break;
		}
		g_hid_cid = cid;
		memcpy(g_hid_addr, addr, 6);
		PairedDev *p = upsert_paired(addr, NULL, 0x002540, 1);
		state_save();
		btd_log("HID connected: %s (cid=0x%04x)", astr, cid);
		broadcast("event hid %s connected", astr);
		(void)p;
		break;
	}
	case HID_SUBEVENT_DESCRIPTOR_AVAILABLE: {
		uint8_t st = hid_subevent_descriptor_available_get_status(packet);
		uint16_t cid = hid_subevent_descriptor_available_get_hid_cid(packet);
		if (st == ERROR_CODE_SUCCESS) {
			const uint8_t *desc = hid_descriptor_storage_get_descriptor_data(cid);
			uint16_t dlen = hid_descriptor_storage_get_descriptor_len(cid);
			PairedDev *p = find_paired(g_hid_addr);
			uhid_create_from_desc(p ? p->name : NULL, desc, dlen);
		}
		break;
	}
	case HID_SUBEVENT_REPORT: {
		const uint8_t *rep = hid_subevent_report_get_report(packet);
		uint16_t rlen = hid_subevent_report_get_report_len(packet);
		uhid_send_report(rep, rlen);
		break;
	}
	case HID_SUBEVENT_CONNECTION_CLOSED: {
		uint16_t cid = hid_subevent_connection_closed_get_hid_cid(packet);
		if (cid == g_hid_cid) {
			addr_fmt(g_hid_addr, astr, sizeof(astr));
			g_hid_cid = 0;
			uhid_destroy();
			btd_log("HID disconnected: %s", astr);
			broadcast("event hid %s disconnected", astr);
		}
		break;
	}
	default:
		break;
	}
}

static int parse_hex16(const char *s, uint8_t out[16]) {
	int n = 0;
	while (*s && n < 32) {
		int c = (unsigned char)*s++;
		int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10
		      : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
		if (v < 0) continue;
		if ((n & 1) == 0) out[n >> 1] = (uint8_t)(v << 4);
		else out[n >> 1] |= (uint8_t)v;
		n++;
	}
	return n == 32;
}

/* One-time non-destructive migration of Classic paired devices & link keys from Bluedroid's bt_config.conf.
 * Only imports addresses not yet present in btstack.tlv; never logs key material. */
static void import_bluedroid_conf(const char *path) {
	if (!path || !path[0]) return;
	FILE *f = fopen(path, "r");
	if (!f) return;
	char line[512];
	int in_dev = 0, have_key = 0, key_type = 4, is_hid = 0;
	uint32_t cod = 0;
	bd_addr_t cur_addr;
	uint8_t cur_key[16];
	char cur_name[64] = "";
	int imported = 0;

	for (;;) {
		int eof = !fgets(line, sizeof(line), f);
		if (eof || line[0] == '[') {
			if (in_dev && have_key) {
				link_key_t existing;
				link_key_type_t etype;
				if (!gap_get_link_key_for_bd_addr(cur_addr, existing, &etype)) {
					gap_store_link_key_for_bd_addr(cur_addr, cur_key, (link_key_type_t)key_type);
					imported++;
				}
				if (!find_paired(cur_addr)) {
					upsert_paired(cur_addr, cur_name, cod, is_hid || is_cod_keyboard(cod));
				}
			}
			if (eof) break;
			in_dev = have_key = is_hid = 0;
			key_type = 4;
			cod = 0;
			cur_name[0] = 0;
			char *rb = strchr(line + 1, ']');
			if (rb) {
				*rb = 0;
				if (addr_parse(line + 1, cur_addr)) in_dev = 1;
			}
			continue;
		}
		if (!in_dev) continue;
		size_t n = strlen(line);
		while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
		if (!strncmp(line, "Name = ", 7)) {
			snprintf(cur_name, sizeof(cur_name), "%s", line + 7);
		} else if (!strncmp(line, "DevClass = ", 11)) {
			cod = (uint32_t)strtoul(line + 11, NULL, 10);
		} else if (!strncmp(line, "LinkKey = ", 10)) {
			if (parse_hex16(line + 10, cur_key)) {
				/* Bluedroid's STREAM_TO_ARRAY16 stores Classic LinkKey reversed relative to HCI wire order;
				 * BTstack's link_key_db and HCI_Link_Key_Request_Reply ('P') use HCI wire order verbatim. */
				for (int j = 0; j < 8; j++) {
					uint8_t tmp = cur_key[j];
					cur_key[j] = cur_key[15 - j];
					cur_key[15 - j] = tmp;
				}
				have_key = 1;
			}
		} else if (!strncmp(line, "LinkKeyType = ", 14)) {
			key_type = atoi(line + 14);
		} else if ((!strncmp(line, "Service", 7) && strstr(line, "00001124-")) || !strncmp(line, "HidAttrMask", 11)) {
			is_hid = 1;
		}
	}
	fclose(f);
	if (imported > 0) {
		state_save();
		btd_log("imported %d paired device(s) from Bluedroid config", imported);
	}
}

/* ---- BTstack One-Time Stack Init -------------------------------------------------------------------------------- */
static void bt_stack_init_once(void) {
	if (g_bt_inited) return;
	g_bt_inited = 1;

	static btd_stpbt_config_t scfg;
	scfg.dev_path     = cfg_dev;
	scfg.mac_path     = "/proc/idme/bt_mac_addr";
	scfg.mfg_path     = "/proc/idme/bt_mfg";
	scfg.is_unix_sock = cfg_unix_hci;
	hci_init(btd_stpbt_transport_instance(), &scfg);
	if (!cfg_unix_hci) hci_set_chipset(btd_mt6631_chipset_instance());

	/* Persistent TLV link keys (0600) */
	if (cfg_db && cfg_db[0]) {
		char dir[256];
		snprintf(dir, sizeof(dir), "%s", cfg_db);
		char *sl = strrchr(dir, '/');
		if (sl) { *sl = 0; mkdir(dir, 0755); }
		g_tlv_impl = btstack_tlv_posix_init_instance(&g_tlv_ctx, cfg_db);
		chmod(cfg_db, 0600);
		btstack_tlv_set_instance(g_tlv_impl, &g_tlv_ctx);
		le_device_db_tlv_configure(g_tlv_impl, &g_tlv_ctx);
		hci_set_link_key_db(btstack_link_key_db_tlv_get_instance(g_tlv_impl, &g_tlv_ctx));
		import_bluedroid_conf(cfg_bluedroid);
	}

	hci_set_master_slave_policy(0);
	hci_set_inquiry_mode(INQUIRY_MODE_RSSI_AND_EIR);
	gap_set_local_name("CyberSlate");
	gap_set_class_of_device(0x5A020C);
	gap_ssp_set_io_capability(SSP_IO_CAPABILITY_DISPLAY_YES_NO);
	gap_ssp_set_auto_accept(false);   /* (hci_handler answers each request: pair_allowed) */
	gap_register_classic_connection_filter(incoming_filter);

	l2cap_init();
	sm_init();
	gatt_client_init();
	g_ble.con_handle = HCI_CON_HANDLE_INVALID;
	g_ble.mtu = 23;
	rfcomm_init();
	sdp_init();

	/* A2DP Source with TWO independent SBC endpoints (Headset #1 and Headset #2!) */
	a2dp_source_init();
	a2dp_source_register_packet_handler(a2dp_handler);
	for (int i = 0; i < MAX_SLOTS; i++) {
		g_slots[i].slot_id = i + 1;
		slot_reset(&g_slots[i]);
		avdtp_stream_endpoint_t *sep = a2dp_source_create_stream_endpoint(
			AVDTP_AUDIO, AVDTP_CODEC_SBC, sbc_caps, sizeof(sbc_caps),
			g_slots[i].sbc_cfg_buf, sizeof(g_slots[i].sbc_cfg_buf));
		if (sep) {
			avdtp_set_preferred_sampling_frequency(sep, PCM_IN_RATE);
			g_slots[i].sep = sep;
			g_slots[i].local_seid = avdtp_local_seid(sep);
			avdtp_source_register_delay_reporting_category(g_slots[i].local_seid);
		}
	}
	memset(sdp_a2dp_buf, 0, sizeof(sdp_a2dp_buf));
	a2dp_source_create_sdp_record(sdp_a2dp_buf, sdp_create_service_record_handle(),
				      AVDTP_SOURCE_FEATURE_MASK_PLAYER, "CyberSlate Audio", "CyberSlate");
	sdp_register_service(sdp_a2dp_buf);

	/* AVRCP Target + Controller */
	avrcp_init();
	avrcp_register_packet_handler(avrcp_handler);
	avrcp_target_init();
	avrcp_target_register_packet_handler(avrcp_target_handler);
	avrcp_controller_init();
	avrcp_controller_register_packet_handler(avrcp_controller_handler);

	memset(sdp_avrcp_tgt_buf, 0, sizeof(sdp_avrcp_tgt_buf));
	avrcp_target_create_sdp_record(sdp_avrcp_tgt_buf, sdp_create_service_record_handle(),
				       (1 << AVRCP_TARGET_SUPPORTED_FEATURE_CATEGORY_PLAYER_OR_RECORDER), "CyberSlate AVRCP Target", "CyberSlate");
	sdp_register_service(sdp_avrcp_tgt_buf);
	memset(sdp_avrcp_ctl_buf, 0, sizeof(sdp_avrcp_ctl_buf));
	avrcp_controller_create_sdp_record(sdp_avrcp_ctl_buf, sdp_create_service_record_handle(),
					   (1 << AVRCP_CONTROLLER_SUPPORTED_FEATURE_CATEGORY_MONITOR_OR_AMPLIFIER), "CyberSlate AVRCP Controller", "CyberSlate");
	sdp_register_service(sdp_avrcp_ctl_buf);

	/* HFP Audio Gateway (CVSD + mSBC wideband via /dev/rossini_sco, Apple battery AT+XAPL) */
	static const uint8_t hfp_codecs[] = {HFP_CODEC_CVSD, HFP_CODEC_MSBC};
	static const hfp_ag_indicator_t ag_inds[] = {
		{1, "service", 0, 1, 1, 0, 0, 0},
		{2, "call", 0, 1, 0, 1, 0, 0},
		{3, "callsetup", 0, 3, 0, 1, 0, 0},
		{4, "callheld", 0, 2, 0, 1, 0, 0},
		{5, "signal", 0, 5, 5, 0, 0, 0},
		{6, "roam", 0, 1, 0, 0, 0, 0},
		{7, "battchg", 0, 5, 5, 0, 0, 0},
	};
	static const hfp_generic_status_indicator_t hf_inds[] = {
		{1, 1}, {2, 1}   /* Enhanced Safety + Battery Level */
	};
	static const char *call_hold_svcs[] = {"1", "1x", "2", "2x", "3"};
	uint16_t hfp_feats = (1 << HFP_AGSF_ESCO_S4) | (1 << HFP_AGSF_HF_INDICATORS) | (1 << HFP_AGSF_CODEC_NEGOTIATION)
			   | (1 << HFP_AGSF_EXTENDED_ERROR_RESULT_CODES) | (1 << HFP_AGSF_VOICE_RECOGNITION_FUNCTION)
			   | (1 << HFP_AGSF_EC_NR_FUNCTION);
	hfp_ag_init(1);
	hfp_ag_init_supported_features(hfp_feats);
	hfp_ag_init_codecs(sizeof(hfp_codecs), hfp_codecs);
	hfp_ag_init_ag_indicators((int)(sizeof(ag_inds) / sizeof(ag_inds[0])), ag_inds);
	hfp_ag_init_hf_indicators((int)(sizeof(hf_inds) / sizeof(hf_inds[0])), hf_inds);
	hfp_ag_init_call_hold_services((int)(sizeof(call_hold_svcs) / sizeof(call_hold_svcs[0])), call_hold_svcs);
	hfp_ag_init_apple_identification("CyberSlate", 0x06);   /* supports battery + docked/charging reporting */
	hfp_ag_register_packet_handler(hfp_handler);
	hfp_ag_register_custom_call_sm_handler(btd_hfp_call_sm_handler);

	memset(sdp_hfp_buf, 0, sizeof(sdp_hfp_buf));
	hfp_ag_create_sdp_record_with_codecs(sdp_hfp_buf, sdp_create_service_record_handle(), 1,
					     "CyberSlate Hands-Free", 0, hfp_feats, sizeof(hfp_codecs), hfp_codecs);
	sdp_register_service(sdp_hfp_buf);

	/* HID Host (Bluetooth keyboards -> /dev/uhid) */
	hid_host_init(hid_desc_buf, sizeof(hid_desc_buf));
	hid_host_register_packet_handler(hid_handler);

	/* Global HCI event handler */
	g_hci_cb.callback = hci_handler;
	hci_add_event_handler(&g_hci_cb);
}

/* ---- Control Commands ------------------------------------------------------------------------------------------- */
static void radio_power_on(void) {
	bt_stack_init_once();
	g_radio_want = 1;
	if (g_hci_state == 0) {
		g_hci_state = 1;
		btd_log("radio on");
		emit_state_event();
		hci_power_control(HCI_POWER_ON);
	}
}

static void radio_power_off(void) {
	/* Remember connected audio headsets so waking from sleep (radio off -> on) reconnects them seamlessly */
	if (g_hci_state == 2) {
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (slot_connected(&g_slots[i]) && !addr_zero(g_slots[i].addr)) {
				memcpy(g_resume_addr[i], g_slots[i].addr, 6);
				g_resume_valid[i] = 1;
			} else if (g_conn_q[i].active && !addr_zero(g_conn_q[i].addr)) {
				memcpy(g_resume_addr[i], g_conn_q[i].addr, 6);
				g_resume_valid[i] = 1;
			} else {
				g_resume_valid[i] = 0;
				memset(g_resume_addr[i], 0, 6);
			}
		}
	}
	conn_queue_clear();
	g_radio_want = 0;
	g_scanning = 0;
	if (g_ble.scanning) { gap_stop_scan(); g_ble.scanning = 0; }
	if (g_ble.state == BLE_CONNECTING) gap_connect_cancel();
	else if (g_ble.con_handle != HCI_CON_HANDLE_INVALID) gap_disconnect(g_ble.con_handle);
	ble_reset(1);
	g_sco_slot = g_sco_want_slot = g_sco_opening_slot = g_sco_cancel_pending = g_sco_closing = 0;
	for (int i = 0; i < MAX_CTL_CLIENTS; i++) g_ctl[i].holds_mic = 0;
	if (g_hci_state == 1 || g_hci_state == 2) {
		g_hci_state = 3;
		btd_log("radio off");
		emit_state_event();
		hci_power_control(HCI_POWER_OFF);
	} else {
		emit_state_event();
	}
}

static void handle_dump(int fd) {
	char line[256];
	snprintf(line, sizeof(line), "R %d\nS %d\nD %s\nM %d %d\n",
		 g_radio_want && g_hci_state > 0 ? 1 : 0,
		 overall_btstate(),
		 g_default_route == 1 ? "1" : g_default_route == 2 ? "2" : "both",
		 g_sco_slot,
		 g_sco_slot ? g_slots[g_sco_slot - 1].hfp_codec : 0);
	send_all(fd, line);

	for (int i = 0; i < MAX_SLOTS; i++) {
		const Slot *s = &g_slots[i];
		char a[20] = "-", pin[20] = "-";
		if (s->active && !addr_zero(s->addr)) addr_fmt(s->addr, a, sizeof(a));
		if (g_has_pin[i] && !addr_zero(g_pinned[i])) addr_fmt(g_pinned[i], pin, sizeof(pin));
		snprintf(line, sizeof(line), "L %d %s %d %d %d %d %d %d %s %s\n",
			 s->slot_id, a, slot_connected(s), s->a2dp_stream_open, s->hfp_connected,
			 slot_reported_vol(s), s->batt, s->batt_chg, pin, s->name[0] ? s->name : "-");
		send_all(fd, line);
	}
	for (int i = 0; i < g_npaired; i++) {
		char a[20];
		addr_fmt(g_paired[i].addr, a, sizeof(a));
		Slot *s = slot_by_addr(g_paired[i].addr);
		int conn = (s && slot_connected(s)) || (g_hid_cid && addr_eq(g_hid_addr, g_paired[i].addr));
		int sid = s ? s->slot_id : 0;
		snprintf(line, sizeof(line), "P %s %d %d %06x %d %s\n",
			 a, conn, sid, (unsigned)g_paired[i].cod, g_paired[i].hid,
			 g_paired[i].name[0] ? g_paired[i].name : "-");
		send_all(fd, line);
	}
	for (int i = 0; i < g_nfound; i++) {
		char a[20];
		addr_fmt(g_found[i].addr, a, sizeof(a));
		snprintf(line, sizeof(line), "F %s %d %06x %s\n",
			 a, g_found[i].rssi, (unsigned)g_found[i].cod,
			 g_found[i].name[0] ? g_found[i].name : "-");
		send_all(fd, line);
	}
	if (g_pin_code >= 0) {
		char pa[20];
		addr_fmt(g_pin_addr, pa, sizeof(pa));
		snprintf(line, sizeof(line), "K %s %06d\n", pa, g_pin_code);
		send_all(fd, line);
	}
	send_all(fd, "END\n");
}

static void handle_cmd(CtlClient *c, char *line) {
	while (*line == ' ' || *line == '\t') line++;
	if (!*line) return;

	char rep[512];
	char why[64] = "";

	if (!strcmp(line, "ping")) {
		send_all(c->fd, "ok pong\n");
	} else if (!strcmp(line, "subscribe")) {
		c->subscribed = 1;
		send_all(c->fd, "ok subscribed\n");
		snprintf(rep, sizeof(rep), "event state %s nconn=%d\n", overall_state_str(), connected_count());
		send_all(c->fd, rep);
	} else if (!strcmp(line, "unsubscribe")) {
		c->subscribed = 0;
		send_all(c->fd, "ok unsubscribed\n");
	} else if (!strcmp(line, "debug")) {
		int npcm = 0;
		for (int i = 0; i < MAX_PCM_CLIENTS; i++) if (g_pcm[i].fd >= 0) npcm++;
		snprintf(rep, sizeof(rep),
			 "ok pcm=%d s1[act=%d open=%d str=%d stg=%d psg=%d ring=%u rdy=%d sc=%d mps=%u in=%u req=%u cb=%u sent=%u err=%u] "
			 "s2[act=%d open=%d str=%d stg=%d psg=%d ring=%u rdy=%d sc=%d mps=%u in=%u req=%u cb=%u sent=%u err=%u]\n",
			 npcm,
			 g_slots[0].active, g_slots[0].a2dp_stream_open, g_slots[0].a2dp_streaming, g_slots[0].a2dp_starting, g_slots[0].a2dp_pausing,
			 ring_avail(&g_slots[0]), g_slots[0].sbc_ready_to_send, g_slots[0].sbc_storage_count, g_slots[0].max_media_payload,
			 g_slots[0].pcm_frames_in, g_slots[0].can_send_reqs, g_slots[0].can_send_cbs, g_slots[0].pkts_sent, g_slots[0].send_errs,
			 g_slots[1].active, g_slots[1].a2dp_stream_open, g_slots[1].a2dp_streaming, g_slots[1].a2dp_starting, g_slots[1].a2dp_pausing,
			 ring_avail(&g_slots[1]), g_slots[1].sbc_ready_to_send, g_slots[1].sbc_storage_count, g_slots[1].max_media_payload,
			 g_slots[1].pcm_frames_in, g_slots[1].can_send_reqs, g_slots[1].can_send_cbs, g_slots[1].pkts_sent, g_slots[1].send_errs);
		send_all(c->fd, rep);
	} else if (!strcmp(line, "status")) {
		char s1[20] = "-", s2[20] = "-";
		if (g_slots[0].active && !addr_zero(g_slots[0].addr)) addr_fmt(g_slots[0].addr, s1, sizeof(s1));
		if (g_slots[1].active && !addr_zero(g_slots[1].addr)) addr_fmt(g_slots[1].addr, s2, sizeof(s2));
		snprintf(rep, sizeof(rep), "ok radio=%d state=%s route=%s sco=%d codec=%d nconn=%d slot1=%s slot2=%s\n",
			 g_radio_want && g_hci_state > 0 ? 1 : 0, overall_state_str(),
			 g_default_route == 1 ? "1" : g_default_route == 2 ? "2" : "both",
			 g_sco_slot, g_sco_slot ? g_slots[g_sco_slot - 1].hfp_codec : 0,
			 connected_count(), s1, s2);
		send_all(c->fd, rep);
	} else if (!strcmp(line, "dump")) {
		handle_dump(c->fd);
	} else if (!strcmp(line, "on")) {
		if (radio_blocked_by_mode(why, sizeof(why))) {
			snprintf(rep, sizeof(rep), "err held by %s\n", why);
			send_all(c->fd, rep);
			return;
		}
		radio_power_on();
		send_all(c->fd, "ok on\n");
	} else if (!strcmp(line, "off")) {
		radio_power_off();
		send_all(c->fd, "ok off\n");
	} else if (!strncmp(line, "scan", 4) && (line[4] == 0 || line[4] == ' ')) {
		if (radio_blocked_by_mode(why, sizeof(why))) {
			snprintf(rep, sizeof(rep), "err held by %s\n", why);
			send_all(c->fd, rep);
			return;
		}
		if (g_hci_state != 2) { send_all(c->fd, "err radio not ready\n"); return; }
		int secs = line[4] == ' ' ? atoi(line + 5) : 12;
		if (secs < 4) secs = 4;
		if (secs > 30) secs = 30;
		g_nfound = 0;
		g_scanning = 1;
		gap_inquiry_start((uint8_t)((secs * 100 + 127) / 128));
		send_all(c->fd, "ok scanning\n");
	} else if (!strcmp(line, "scan-stop")) {
		if (g_scanning) { g_scanning = 0; gap_inquiry_stop(); }
		send_all(c->fd, "ok stopped\n");
	} else if (!strncmp(line, "connect ", 8) || !strncmp(line, "pair ", 5)) {
		if (radio_blocked_by_mode(why, sizeof(why))) {
			snprintf(rep, sizeof(rep), "err held by %s\n", why);
			send_all(c->fd, rep);
			return;
		}
		if (g_hci_state != 2) { send_all(c->fd, "err radio not ready\n"); return; }
		const char *arg = line[0] == 'p' ? line + 5 : line + 8;
		char astr[32] = "";
		int want_slot = 0;
		sscanf(arg, "%31s %d", astr, &want_slot);
		bd_addr_t addr;
		if (!addr_parse(astr, addr)) { send_all(c->fd, "err bad address\n"); return; }
		if (g_scanning) { g_scanning = 0; gap_inquiry_stop(); }
		pair_window_open(addr);

		/* Route HID keyboards to hid_host_connect, audio headsets to A2DP+HFP slot */
		PairedDev *p = find_paired(addr);
		uint32_t cod = p ? p->cod : 0;
		if (!cod) {
			for (int i = 0; i < g_nfound; i++) if (addr_eq(g_found[i].addr, addr)) { cod = g_found[i].cod; break; }
		}
		if ((p && p->hid) || is_cod_keyboard(cod)) {
			uint16_t hcid = 0;
			uint8_t st = hid_host_connect(addr, HID_PROTOCOL_MODE_REPORT, &hcid);
			btd_log("HID connect %s -> 0x%02x", astr, st);
			snprintf(rep, sizeof(rep), st == ERROR_CODE_SUCCESS ? "ok connecting hid\n" : "err status=0x%02x\n", st);
			send_all(c->fd, rep);
			return;
		}
		Slot *ex = slot_by_addr(addr);
		if (ex && ex->a2dp_stream_open) {
			snprintf(rep, sizeof(rep), "ok connected slot=%d\n", ex->slot_id);
			send_all(c->fd, rep);
			return;
		}
		int qidx = conn_queue_add(addr, want_slot, 0);
		conn_queue_pump(btstack_run_loop_get_time_ms());
		Slot *s = slot_by_addr(addr);
		int sid = s ? s->slot_id : (want_slot == 1 || want_slot == 2 ? want_slot : qidx + 1);
		snprintf(rep, sizeof(rep), "ok connecting slot=%d\n", sid);
		send_all(c->fd, rep);
	} else if (!strncmp(line, "disconnect ", 11)) {
		const char *arg = line + 11;
		if (!strcmp(arg, "all")) {
			conn_queue_clear();
			memset(g_resume_valid, 0, sizeof(g_resume_valid));
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (g_slots[i].a2dp_cid) a2dp_source_disconnect(g_slots[i].a2dp_cid);
				if (g_slots[i].avrcp_cid) avrcp_disconnect(g_slots[i].avrcp_cid);
				if (g_slots[i].hfp_connected && g_slots[i].hfp_acl != HCI_CON_HANDLE_INVALID)
					hfp_ag_release_service_level_connection(g_slots[i].hfp_acl);
				slot_reset(&g_slots[i]);
				emit_slot_event(&g_slots[i]);
			}
			if (g_hid_cid) { hid_host_disconnect(g_hid_cid); g_hid_cid = 0; uhid_destroy(); }
			emit_state_event();
			send_all(c->fd, "ok disconnected\n");
			return;
		}
		Slot *s = NULL;
		bd_addr_t addr;
		if (!strcmp(arg, "1")) s = &g_slots[0];
		else if (!strcmp(arg, "2")) s = &g_slots[1];
		else if (addr_parse(arg, addr)) {
			if (g_hid_cid && addr_eq(g_hid_addr, addr)) {
				hid_host_disconnect(g_hid_cid);
				g_hid_cid = 0;
				uhid_destroy();
				send_all(c->fd, "ok disconnected hid\n");
				return;
			}
			s = slot_by_addr(addr);
		}
		if (!s || !s->active) { send_all(c->fd, "ok not connected\n"); return; }
		conn_queue_drop_addr(s->addr);
		if (s->a2dp_cid) a2dp_source_disconnect(s->a2dp_cid);
		if (s->avrcp_cid) avrcp_disconnect(s->avrcp_cid);
		if (s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID)
			hfp_ag_release_service_level_connection(s->hfp_acl);
		slot_reset(s);
		emit_slot_event(s);
		emit_state_event();
		send_all(c->fd, "ok disconnected\n");
	} else if (!strncmp(line, "forget ", 7)) {
		bd_addr_t addr;
		if (!addr_parse(line + 7, addr)) { send_all(c->fd, "err bad address\n"); return; }
		conn_queue_drop_addr(addr);
		Slot *s = slot_by_addr(addr);
		if (s) {
			if (s->a2dp_cid) a2dp_source_disconnect(s->a2dp_cid);
			if (s->avrcp_cid) avrcp_disconnect(s->avrcp_cid);
			if (s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID)
				hfp_ag_release_service_level_connection(s->hfp_acl);
			slot_reset(s);
			emit_slot_event(s);
		}
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (g_has_pin[i] && addr_eq(g_pinned[i], addr)) {
				g_has_pin[i] = 0;
				memset(g_pinned[i], 0, 6);
			}
		}
		for (int i = 0; i < g_npaired; i++) {
			if (addr_eq(g_paired[i].addr, addr)) {
				memmove(&g_paired[i], &g_paired[i + 1], (size_t)(g_npaired - i - 1) * sizeof(PairedDev));
				g_npaired--;
				break;
			}
		}
		gap_drop_link_key_for_bd_addr(addr);
		state_save();
		emit_state_event();
		send_all(c->fd, "ok forgotten\n");
	} else if (!strncmp(line, "pin ", 4)) {
		int sid = 0;
		char astr[32] = "";
		if (sscanf(line + 4, "%d %31s", &sid, astr) != 2 || (sid != 1 && sid != 2)) {
			send_all(c->fd, "err usage: pin <1|2> <ADDR|none>\n");
			return;
		}
		if (!strcmp(astr, "none")) {
			g_has_pin[sid - 1] = 0;
			memset(g_pinned[sid - 1], 0, 6);
		} else {
			bd_addr_t addr;
			if (!addr_parse(astr, addr)) { send_all(c->fd, "err bad address\n"); return; }
			/* Clear from other slot if pinned there */
			int other = 2 - sid;
			if (g_has_pin[other] && addr_eq(g_pinned[other], addr)) {
				g_has_pin[other] = 0;
				memset(g_pinned[other], 0, 6);
			}
			memcpy(g_pinned[sid - 1], addr, 6);
			g_has_pin[sid - 1] = 1;
		}
		state_save();
		emit_slot_event(&g_slots[0]);
		emit_slot_event(&g_slots[1]);
		send_all(c->fd, "ok pinned\n");
	} else if (!strcmp(line, "swap")) {
		Slot tmp = g_slots[0];
		g_slots[0] = g_slots[1];
		g_slots[1] = tmp;
		g_slots[0].slot_id = 1;
		g_slots[1].slot_id = 2;
		bd_addr_t ptmp; memcpy(ptmp, g_pinned[0], 6);
		int htmp = g_has_pin[0];
		memcpy(g_pinned[0], g_pinned[1], 6); g_has_pin[0] = g_has_pin[1];
		memcpy(g_pinned[1], ptmp, 6);        g_has_pin[1] = htmp;
		if (g_sco_slot == 1) g_sco_slot = 2;
		else if (g_sco_slot == 2) g_sco_slot = 1;
		state_save();
		emit_slot_event(&g_slots[0]);
		emit_slot_event(&g_slots[1]);
		send_all(c->fd, "ok swapped\n");
	} else if (!strncmp(line, "route ", 6)) {
		const char *v = line + 6;
		if (!strcmp(v, "both")) g_default_route = 3;
		else if (!strcmp(v, "1")) g_default_route = 1;
		else if (!strcmp(v, "2")) g_default_route = 2;
		else { send_all(c->fd, "err usage: route <both|1|2>\n"); return; }
		state_save();
		broadcast("event route %s", v);
		send_all(c->fd, "ok route\n");
	} else if (!strncmp(line, "volume ", 7)) {
		char target[16] = "", opt[16] = "";
		int vol = -1;
		if (sscanf(line + 7, "%15s %d %15s", target, &vol, opt) < 2 || vol < 0 || vol > 127) {
			send_all(c->fd, "err usage: volume <1|2|all> <0..127> [quiet]\n");
			return;
		}
		int quiet = !strcmp(opt, "quiet");
		int mask = !strcmp(target, "1") ? 1 : !strcmp(target, "2") ? 2 : !strcmp(target, "all") ? 3 : 0;
		if (!mask) { send_all(c->fd, "err bad slot\n"); return; }
		uint32_t now_ms = btstack_run_loop_get_time_ms();
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (!(mask & (1 << i))) continue;
			if (g_sco_slot == g_slots[i].slot_id && g_slots[i].hfp_connected &&
			    g_slots[i].hfp_acl != HCI_CON_HANDLE_INVALID) {
				slot_set_call_gain(&g_slots[i], vol127_to_gain15(vol), "cmd");
			} else if (g_slots[i].avrcp_connected && g_slots[i].avrcp_cid) {
				g_slots[i].vol = vol;
				avrcp_controller_set_absolute_volume(g_slots[i].avrcp_cid, (uint8_t)vol);
				emit_slot_event(&g_slots[i]);
				if (!quiet) slot_queue_vol_pip(&g_slots[i], vol, now_ms);
			}
		}
		send_all(c->fd, "ok volume\n");
	} else if (!strncmp(line, "callvol ", 8)) {
		char target[16] = "";
		int gain = -1;
		if (sscanf(line + 8, "%15s %d", target, &gain) != 2 || gain < 0 || gain > 15) {
			send_all(c->fd, "err usage: callvol <1|2|all> <0..15>\n");
			return;
		}
		int mask = !strcmp(target, "1") ? 1 : !strcmp(target, "2") ? 2 : !strcmp(target, "all") ? 3 : 0;
		if (!mask) { send_all(c->fd, "err bad slot\n"); return; }
		for (int i = 0; i < MAX_SLOTS; i++) {
			if ((mask & (1 << i)) && g_slots[i].hfp_connected && g_slots[i].hfp_acl != HCI_CON_HANDLE_INVALID)
				slot_set_call_gain(&g_slots[i], gain, "callvol");
		}
		send_all(c->fd, "ok callvol\n");
	} else if (!strncmp(line, "mic ", 4)) {
		if (!strncmp(line + 4, "open", 4)) {
			int sid = 0;
			char mode[16] = "wide", hold[16] = "", extra[16] = "";
			sscanf(line + 8, "%d %15s %15s %15s", &sid, mode, hold, extra);
			int want_hold = !strcmp(mode, "hold") || !strcmp(hold, "hold") || !strcmp(extra, "hold");
			int want_call = !strcmp(mode, "call") || !strcmp(hold, "call") || !strcmp(extra, "call");
			if (!strcmp(mode, "hold") || !strcmp(mode, "call")) snprintf(mode, sizeof(mode), "wide");
			if (sid != 1 && sid != 2) {
				sid = g_slots[0].hfp_connected ? 1 : g_slots[1].hfp_connected ? 2 : 1;
			}
			g_sco_want_wide = strcmp(mode, "narrow") != 0;
			g_sco_want_call = want_call;
			g_sco_closing = 0;
			g_sco_cancel_pending = 0;
			if (want_hold) c->holds_mic = sid;
			if (g_sco_slot == sid) {
				if (want_call) sco_call_begin(&g_slots[sid - 1]);
				int codec = g_slots[sid - 1].hfp_codec ? g_slots[sid - 1].hfp_codec : 2;
				snprintf(rep, sizeof(rep), "ok sco open\nevent sco open %d %d\n", sid, codec);
				send_all(c->fd, rep);
				return;
			}
			g_sco_want_slot = sid;
			if (g_sco_slot && g_slots[g_sco_slot - 1].hfp_acl != HCI_CON_HANDLE_INVALID) {
				/* Release current slot's SCO first; handler will open g_sco_want_slot on release */
				g_sco_closing = 1;
				hfp_ag_release_audio_connection(g_slots[g_sco_slot - 1].hfp_acl);
			} else {
				maybe_open_sco();
			}
			snprintf(rep, sizeof(rep), "ok opening sco slot=%d\n", sid);
			send_all(c->fd, rep);
		} else if (!strcmp(line + 4, "close")) {
			for (int i = 0; i < MAX_CTL_CLIENTS; i++) g_ctl[i].holds_mic = 0;
			mic_close_internal("cmd");
			send_all(c->fd, "ok closing sco\n");
		} else {
			send_all(c->fd, "err usage: mic open [1|2] [wide|narrow] [hold] | mic close\n");
		}
	} else if (!strncmp(line, "tone", 4)) {
		char target[16] = "both";
		double hz = 440.0;
		int ms = 600;
		if (line[4] == ' ') sscanf(line + 5, "%15s %lf %d", target, &hz, &ms);
		if (hz < 100.0) hz = 100.0;
		if (hz > 4000.0) hz = 4000.0;
		if (ms < 50) ms = 50;
		if (ms > 10000) ms = 10000;
		int mask = !strcmp(target, "1") ? 1 : !strcmp(target, "2") ? 2 : 3;
		int started = 0;
		for (int i = 0; i < MAX_SLOTS; i++) {
			Slot *s = &g_slots[i];
			if (!(mask & (1 << i)) || !s->active || !s->a2dp_stream_open) continue;
			s->tone_hz = hz;
			s->tone_frames_left = (uint32_t)(((uint64_t)ms * (uint64_t)(s->sbc_freq ? s->sbc_freq : 48000)) / 1000u);
			s->last_audio_ms = btstack_run_loop_get_time_ms();
			slot_ensure_streaming(s, s->last_audio_ms);
			started++;
		}
		snprintf(rep, sizeof(rep), "ok tone targets=%d hz=%.0f ms=%d\n", started, hz, ms);
		send_all(c->fd, rep);
	} else if (!strncmp(line, "ble ", 4)) {
		const char *sub = line + 4;
		if (!strcmp(sub, "scan")) {
			if (radio_blocked_by_mode(why, sizeof(why))) {
				snprintf(rep, sizeof(rep), "err held by %s\n", why);
				send_all(c->fd, rep);
				return;
			}
			if (g_hci_state != 2) { send_all(c->fd, "err radio not ready\n"); return; }
			gap_set_scan_params(1, 0x0030, 0x0030, 0);
			gap_start_scan();
			g_ble.scanning = 1;
			send_all(c->fd, "ok ble scanning\n");
		} else if (!strcmp(sub, "scan-stop")) {
			if (g_ble.scanning) { gap_stop_scan(); g_ble.scanning = 0; }
			send_all(c->fd, "ok ble scan-stopped\n");
		} else if (!strncmp(sub, "connect ", 8)) {
			if (radio_blocked_by_mode(why, sizeof(why))) {
				snprintf(rep, sizeof(rep), "err held by %s\n", why);
				send_all(c->fd, rep);
				return;
			}
			if (g_hci_state != 2) { send_all(c->fd, "err radio not ready\n"); return; }
			char astr[32] = "", svcs[40] = "", chrs[40] = "";
			unsigned atype = 1;
			if (sscanf(sub + 8, "%31s %u %39s %39s", astr, &atype, svcs, chrs) != 4 ||
			    !addr_parse(astr, g_ble.addr) ||
			    ble_hex_decode(svcs, g_ble.svc_uuid, 16) != 16 ||
			    ble_hex_decode(chrs, g_ble.chr_uuid, 16) != 16) {
				send_all(c->fd, "err usage: ble connect <ADDR> <TYPE> <SVC32> <CHR32>\n");
				return;
			}
			if (g_ble.scanning) { gap_stop_scan(); g_ble.scanning = 0; }
			if (g_ble.state == BLE_CONNECTING) gap_connect_cancel();
			else if (g_ble.con_handle != HCI_CON_HANDLE_INVALID) gap_disconnect(g_ble.con_handle);
			ble_reset(0);
			g_ble.addr_type = (uint8_t)(atype & 3u);
			g_ble.state = BLE_CONNECTING;
			uint8_t st = gap_connect(g_ble.addr, (bd_addr_type_t)g_ble.addr_type);
			if (st != ERROR_CODE_SUCCESS) {
				ble_reset(0);
				snprintf(rep, sizeof(rep), "err status=0x%02x\n", st);
				send_all(c->fd, rep);
				return;
			}
			send_all(c->fd, "ok ble connecting\n");
		} else if (!strncmp(sub, "write ", 6)) {
			if (g_ble.state != BLE_READY || g_ble.con_handle == HCI_CON_HANDLE_INVALID) {
				send_all(c->fd, "err ble not linked\n");
				return;
			}
			uint8_t tmp[600];
			int dlen = ble_hex_decode(sub + 6, tmp, sizeof(tmp));
			if (dlen <= 0) { send_all(c->fd, "err bad hex\n"); return; }
			uint16_t max_wo = g_ble.mtu > 3 ? (uint16_t)(g_ble.mtu - 3) : 20u;
			uint8_t st = ERROR_CODE_UNSPECIFIED_ERROR;
			if ((uint16_t)dlen <= max_wo) {
				st = gatt_client_write_value_of_characteristic_without_response(
					g_ble.con_handle, g_ble.chr.value_handle, (uint16_t)dlen, tmp);
			}
			if (st != ERROR_CODE_SUCCESS) {
				if (g_ble.write_in_flight) { send_all(c->fd, "err ble busy\n"); return; }
				memcpy(g_ble.write_buf, tmp, (size_t)dlen);
				g_ble.write_len = (uint16_t)dlen;
				g_ble.write_in_flight = 1;
				if ((uint16_t)dlen <= max_wo) {
					st = gatt_client_write_value_of_characteristic(
						ble_gatt_handler, g_ble.con_handle, g_ble.chr.value_handle, g_ble.write_len, g_ble.write_buf);
				} else {
					st = gatt_client_write_long_value_of_characteristic(
						ble_gatt_handler, g_ble.con_handle, g_ble.chr.value_handle, g_ble.write_len, g_ble.write_buf);
				}
				if (st != ERROR_CODE_SUCCESS) g_ble.write_in_flight = 0;
			}
			if (st != ERROR_CODE_SUCCESS) snprintf(rep, sizeof(rep), "err status=0x%02x\n", st);
			else snprintf(rep, sizeof(rep), "ok ble wrote\n");
			send_all(c->fd, rep);
		} else if (!strcmp(sub, "disconnect")) {
			if (g_ble.scanning) { gap_stop_scan(); g_ble.scanning = 0; }
			if (g_ble.state == BLE_CONNECTING) gap_connect_cancel();
			else if (g_ble.con_handle != HCI_CON_HANDLE_INVALID) gap_disconnect(g_ble.con_handle);
			ble_reset(1);
			send_all(c->fd, "ok ble disconnected\n");
		} else {
			send_all(c->fd, "err usage: ble scan|scan-stop|connect|write|disconnect\n");
		}
	} else {
		send_all(c->fd, "err unknown command\n");
	}
}

/* ---- Control UNIX Socket Server (/var/run/cyberslate/btd.sock) ----------------------------------------------------- */
static void ctl_close_client(CtlClient *c) {
	if (c->fd < 0) return;
	int held = c->holds_mic;
	btstack_run_loop_disable_data_source_callbacks(&c->ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_remove_data_source(&c->ds);
	close(c->fd);
	c->fd = -1;
	c->subscribed = 0;
	c->holds_mic = 0;
	c->len = 0;
	if (held) {
		int other = 0;
		for (int i = 0; i < MAX_CTL_CLIENTS; i++) {
			if (g_ctl[i].fd >= 0 && g_ctl[i].holds_mic) { other = 1; break; }
		}
		if (!other) mic_close_internal("client disconnected");
	}
}

static void ctl_client_cb(btstack_data_source_t *ds, btstack_data_source_callback_type_t cb_type) {
	if (cb_type != DATA_SOURCE_CALLBACK_READ) return;
	CtlClient *c = NULL;
	for (int i = 0; i < MAX_CTL_CLIENTS; i++) {
		if (&g_ctl[i].ds == ds) { c = &g_ctl[i]; break; }
	}
	if (!c || c->fd < 0) return;

	ssize_t n = read(c->fd, c->buf + c->len, sizeof(c->buf) - 1 - c->len);
	if (n <= 0) {
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
		ctl_close_client(c);
		return;
	}
	c->len += (size_t)n;
	c->buf[c->len] = 0;

	char *nl;
	while ((nl = strchr(c->buf, '\n')) != NULL) {
		*nl = 0;
		if (nl > c->buf && nl[-1] == '\r') nl[-1] = 0;
		handle_cmd(c, c->buf);
		size_t rem = c->len - (size_t)(nl - c->buf + 1);
		memmove(c->buf, nl + 1, rem);
		c->len = rem;
		c->buf[c->len] = 0;
	}
	if (c->len >= sizeof(c->buf) - 1) c->len = 0;
}

static void ctl_accept_cb(btstack_data_source_t *ds, btstack_data_source_callback_type_t cb_type) {
	(void)ds;
	if (cb_type != DATA_SOURCE_CALLBACK_READ || g_ctl_srv < 0) return;
	int fd = accept(g_ctl_srv, NULL, NULL);
	if (fd < 0) return;
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	fcntl(fd, F_SETFD, FD_CLOEXEC);

	for (int i = 0; i < MAX_CTL_CLIENTS; i++) {
		if (g_ctl[i].fd < 0) {
			memset(&g_ctl[i], 0, sizeof(g_ctl[i]));
			g_ctl[i].fd = fd;
			btstack_run_loop_set_data_source_fd(&g_ctl[i].ds, fd);
			btstack_run_loop_set_data_source_handler(&g_ctl[i].ds, ctl_client_cb);
			btstack_run_loop_enable_data_source_callbacks(&g_ctl[i].ds, DATA_SOURCE_CALLBACK_READ);
			btstack_run_loop_add_data_source(&g_ctl[i].ds);
			return;
		}
	}
	close(fd);
}

static int ctl_server_init(void) {
	ensure_parent_dir(cfg_sock);
	unlink(cfg_sock);
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0) return -1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", cfg_sock);
	if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(s, 16) < 0) {
		close(s);
		return -1;
	}
	chmod(cfg_sock, 0660);
	int fl = fcntl(s, F_GETFL, 0);
	if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
	fcntl(s, F_SETFD, FD_CLOEXEC);
	g_ctl_srv = s;
	btstack_run_loop_set_data_source_fd(&g_ctl_srv_ds, s);
	btstack_run_loop_set_data_source_handler(&g_ctl_srv_ds, ctl_accept_cb);
	btstack_run_loop_enable_data_source_callbacks(&g_ctl_srv_ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_add_data_source(&g_ctl_srv_ds);
	return 0;
}

static void housekeep_cb(btstack_timer_source_t *ts) {
	if (g_quit) {
		if (g_hci_state != 0) {
			hci_power_control(HCI_POWER_OFF);
			g_hci_state = 0;
		}
		btstack_run_loop_trigger_exit();
		return;
	}
	/* Enforce No Emissions live if config/radio.conf changed while running */
	if (g_radio_want && radio_blocked_by_mode(NULL, 0)) {
		btd_log("radio mode changed to No emissions: turning Bluetooth off");
		radio_power_off();
	}
	/* If a headset initiated incoming A2DP signaling and waited on the Source to open the media stream, nudge it once */
	uint32_t now_ms = btstack_run_loop_get_time_ms();
	conn_queue_pump(now_ms);
	/* Unwedge stale A2DP suspend or SCO open handshake */
	for (int i = 0; i < MAX_SLOTS; i++) {
		Slot *s = &g_slots[i];
		if (s->active && s->a2dp_pausing && now_ms - s->a2dp_pausing_ms > 2000u) {
			s->a2dp_pausing = 0;
			s->a2dp_streaming = 0;
			btd_log("slot %d: A2DP suspend timed out (housekeep)", s->slot_id);
			if (g_sco_want_slot) maybe_open_sco();
			else if (s->a2dp_stream_open && slot_has_audio(s))
				slot_ensure_streaming(s, now_ms);
		}
	}
	if (g_sco_opening_slot && !g_sco_slot && now_ms - g_sco_opening_ms >= 8000u) {
		btd_log("slot %d: SCO establish timed out", g_sco_opening_slot);
		g_sco_opening_slot = 0;
		g_sco_want_slot = 0;
		g_sco_cancel_pending = 0;
		broadcast("event sco err timeout");
		resume_a2dp_after_sco();
	}
	for (int i = 0; i < MAX_SLOTS; i++) {
		Slot *s = &g_slots[i];
		if (s->active && s->a2dp_sig_open && !s->a2dp_stream_open && !s->a2dp_stream_nudged &&
		    s->a2dp_sig_at_ms && now_ms - s->a2dp_sig_at_ms >= 1500) {
			s->a2dp_stream_nudged = 1;
			uint16_t cid = s->a2dp_cid;
			uint8_t st = a2dp_source_establish_stream(s->addr, &cid);
			btd_log("slot %d: incoming A2DP stream open nudge -> 0x%02x", s->slot_id, st);
		}
		/* If a headset reconnected HFP-only (e.g. after sleep or idle), open A2DP automatically */
		if (s->active && s->hfp_connected && !s->a2dp_sig_open && !s->a2dp_stream_open &&
		    !s->a2dp_cid && !s->hfp_a2dp_nudged && s->hfp_only_at_ms && now_ms - s->hfp_only_at_ms >= 2500) {
			s->hfp_a2dp_nudged = 1;
			uint16_t cid = 0;
			uint8_t st = a2dp_source_establish_stream(s->addr, &cid);
			if (st == ERROR_CODE_SUCCESS) s->a2dp_cid = cid;
			btd_log("slot %d: HFP-only auto-open A2DP -> 0x%02x (cid=0x%04x)", s->slot_id, st, cid);
		}
	}
	btstack_run_loop_set_timer(ts, 250);
	btstack_run_loop_add_timer(ts);
}

static void on_sig(int s) { (void)s; g_quit = 1; }

/* ---- One-Shot --cmd CLI Client ---------------------------------------------------------------------------------- */
static int run_cmd_client(const char *sock_path, int argc, char **argv) {
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0) return 1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock_path);
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		fprintf(stderr, "cyberslate-btd: connect %s: %s\n", sock_path, strerror(errno));
		close(s);
		return 1;
	}
	char cmd[512] = "";
	size_t off = 0;
	for (int i = 0; i < argc; i++) {
		if (i) off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " ");
		off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, "%s", argv[i]);
	}
	snprintf(cmd + off, sizeof(cmd) - off, "\n");
	send_all(s, cmd);

	int multi = argc > 0 && !strcmp(argv[0], "dump");
	int sub   = argc > 0 && !strcmp(argv[0], "subscribe");
	char buf[1024];
	size_t len = 0;
	struct timeval tv = {.tv_sec = sub ? 0 : 5, .tv_usec = 0};
	if (!sub) setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	for (;;) {
		ssize_t n = read(s, buf + len, sizeof(buf) - 1 - len);
		if (n <= 0) break;
		len += (size_t)n;
		buf[len] = 0;
		char *nl;
		while ((nl = strchr(buf, '\n')) != NULL) {
			*nl = 0;
			puts(buf);
			fflush(stdout);
			int done = (!sub && !multi) || (multi && !strcmp(buf, "END"));
			size_t rem = len - (size_t)(nl - buf + 1);
			memmove(buf, nl + 1, rem);
			len = rem;
			buf[len] = 0;
			if (done) { close(s); return 0; }
		}
	}
	close(s);
	return 0;
}

int main(int argc, char **argv) {
	const char *env_hci = getenv("CYBERSLATE_BTD_HCI_SOCK");
	if (env_hci && env_hci[0]) {
		cfg_dev = env_hci;
		cfg_unix_hci = 1;
	}
	const char *env_sock = getenv("CYBERSLATE_BTD_SOCK");
	if (env_sock && env_sock[0]) cfg_sock = env_sock;

	int cmd_idx = -1;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--sock") && i + 1 < argc) cfg_sock = argv[++i];
		else if (!strcmp(argv[i], "--pcm") && i + 1 < argc) cfg_pcm_sock = argv[++i];
		else if (!strcmp(argv[i], "--db") && i + 1 < argc) cfg_db = argv[++i];
		else if (!strcmp(argv[i], "--state") && i + 1 < argc) cfg_state = argv[++i];
		else if (!strcmp(argv[i], "--dev") && i + 1 < argc) cfg_dev = argv[++i];
		else if (!strcmp(argv[i], "--unix-hci")) cfg_unix_hci = 1;
		else if (!strcmp(argv[i], "--radio-conf") && i + 1 < argc) cfg_radio_conf = argv[++i];
		else if (!strcmp(argv[i], "--bluedroid-conf") && i + 1 < argc) cfg_bluedroid = argv[++i];
		else if (!strcmp(argv[i], "--log") && i + 1 < argc) cfg_log = argv[++i];
		else if (!strcmp(argv[i], "--off")) cfg_init_off = 1;
		else if (!strcmp(argv[i], "--cmd")) { cmd_idx = i + 1; break; }
		else {
			fprintf(stderr, "usage: cyberslate-btd [--sock PATH] [--pcm PATH] [--db PATH] [--state PATH] [--dev PATH] [--off] | --cmd CMD...\n");
			return 2;
		}
	}
	if (cmd_idx >= 0) {
		if (cmd_idx >= argc) { fprintf(stderr, "cyberslate-btd: --cmd needs a command\n"); return 2; }
		return run_cmd_client(cfg_sock, argc - cmd_idx, argv + cmd_idx);
	}

	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);

	for (int i = 0; i < MAX_CTL_CLIENTS; i++) g_ctl[i].fd = -1;
	for (int i = 0; i < MAX_PCM_CLIENTS; i++) g_pcm[i].fd = -1;
	for (int i = 0; i < MAX_SLOTS; i++) { g_slots[i].slot_id = i + 1; slot_reset(&g_slots[i]); }

	btstack_memory_init();
	btstack_run_loop_init(btstack_run_loop_posix_get_instance());

	state_load();
	if (ctl_server_init() < 0) {
		btd_log("fatal: cannot bind %s: %s", cfg_sock, strerror(errno));
		return 1;
	}
	if (pcm_server_init() < 0) {
		btd_log("warn: cannot bind pcm socket %s: %s", cfg_pcm_sock, strerror(errno));
	}

	btstack_run_loop_set_timer_handler(&g_audio_timer, audio_timer_cb);
	btstack_run_loop_set_timer(&g_audio_timer, AUDIO_TICK_MS);
	btstack_run_loop_add_timer(&g_audio_timer);

	btstack_run_loop_set_timer_handler(&g_housekeep_timer, housekeep_cb);
	btstack_run_loop_set_timer(&g_housekeep_timer, 250);
	btstack_run_loop_add_timer(&g_housekeep_timer);

	char why[64] = "";
	int blocked = radio_blocked_by_mode(why, sizeof(why));
	btd_log("started (sock=%s pcm=%s dev=%s init_off=%d held=%s)",
	     cfg_sock, cfg_pcm_sock, cfg_dev, cfg_init_off, blocked ? why : "none");

	if (!cfg_init_off && !blocked) {
		radio_power_on();
	} else {
		g_radio_want = 0;
		emit_state_event();
	}

	btstack_run_loop_execute();

	btd_log("stopping");
	uhid_destroy();
	for (int i = 0; i < MAX_CTL_CLIENTS; i++) ctl_close_client(&g_ctl[i]);
	for (int i = 0; i < MAX_PCM_CLIENTS; i++) pcm_close_client(&g_pcm[i]);
	if (g_ctl_srv >= 0) close(g_ctl_srv);
	if (g_pcm_srv >= 0) close(g_pcm_srv);
	unlink(cfg_sock);
	if (cfg_pcm_sock && strcmp(cfg_pcm_sock, "none") != 0) unlink(cfg_pcm_sock);
	btd_log("stopped");
	return 0;
}
