/*
 * cyberslate_btd.c — CyberSlate's standalone pure-Linux Bluetooth & Dual-Headset Audio daemon.
 *
 * Replaces Amazon's btmanagerd, acsbtfd, audiomgrd, broadcastd, and lipc Bluetooth paths with a single static
 * BlueKitchen BTstack daemon speaking standard HCI H4 directly over MT6631's /dev/stpbt:
 *   - Dual concurrent A2DP Source + AVRCP (Headset #1 and Headset #2 simultaneously)
 *   - Independent per-headset PCM routing over /var/run/cyberslate/a2dp.pcm (to=both | 1 | 2)
 *   - Dual HFP AG control links (battery %, charging, voice button per slot) + shared single eSCO mic (/dev/rossini_sco)
 *   - Classic discovery, SSP pairing (confirmed for headsets, 6-digit passkey event for keyboards), TLV link keys (0600)
 *   - Pairing only with the address a `pair` / `connect` command named, for two minutes; incoming links only from
 *     that address or a paired device (the radio answers pages whenever it is on: btd_pair_allowed, incoming_filter)
 *   - HID Host (paired Bluetooth keyboards -> /dev/uhid on Linux)
 *   - Off in a sleep and on again at its wake, by the power daemon's word (power_hear.h), whoever else runs
 *   - Radio-mode policy enforcement (config/radio.conf: No emissions blocks BT; Boondocking allows BT)
 *   - Line-oriented UNIX control/event socket (/var/run/cyberslate/btd.sock) + --cmd one-shot CLI
 *
 * Companion modules: btd_int.h (shared state), btd_audio.c (A2DP SBC / PCM server),
 * btd_profiles.c (A2DP / AVRCP / HFP / HID / BLE handlers), btd_stpbt.c (HCI transport).
 */
#include "btd_int.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "btstack_memory.h"
#include "btstack_run_loop_posix.h"
#include "btstack_tlv.h"
#include "btstack_tlv_posix.h"
#include "l2cap.h"
#include "ble/le_device_db_tlv.h"
#include "ble/sm.h"
#include "classic/avdtp_util.h"
#include "classic/btstack_link_key_db_tlv.h"
#include "classic/rfcomm.h"
#include "classic/sdp_server.h"

#include "btd_stpbt.h"
#include "power_hear.h"

#define DEFAULT_SOCK       "/var/run/cyberslate/btd.sock"
#define DEFAULT_PCM_SOCK   "/var/run/cyberslate/a2dp.pcm"
#define DEFAULT_DB         "/var/local/cyberslate/btstack.tlv"
#define DEFAULT_STATE      "/var/local/cyberslate/bt-devices.conf"
#define DEFAULT_DEV        "/dev/stpbt"
#define DEFAULT_RADIO_CONF "/mnt/onboard/cyberslate/config/radio.conf"
#define DEFAULT_LOG        "/mnt/onboard/cyberslate/logs/btd.txt"

/* ---- Shared daemon state (exported via btd_int.h) --------------------------------------------------------------- */
const char *cfg_pcm_sock   = DEFAULT_PCM_SOCK;
int         g_default_route = 3;  /* 1=slot1, 2=slot2, 3=both */
int         g_sco_slot = 0;       /* 0=none, 1=slot1, 2=slot2 */
int         g_sco_want_slot = 0;
int         g_sco_opening_slot = 0;
uint32_t    g_sco_opening_ms = 0;
int         g_sco_cancel_pending = 0;
int         g_sco_want_wide = 1;
int         g_sco_want_call = 0;
int         g_sco_call_mode = 0;  /* 0=none, 1=BTstack call SM, 2=per-ACL +CIEV:2,1 */
int         g_sco_call_slot = 0;
int         g_sco_closing = 0;
uint32_t    g_sco_keep_until = 0;
int         g_last_apple_slot = 0;
Slot        g_slots[MAX_SLOTS];
ConnReq     g_conn_q[MAX_SLOTS];
uint16_t    g_hid_cid = 0;
bd_addr_t   g_hid_addr;
BleClient   g_ble;

/* ---- Module-local state ----------------------------------------------------------------------------------------- */
static const char *cfg_sock       = DEFAULT_SOCK;
static const char *cfg_db         = DEFAULT_DB;
static const char *cfg_state      = DEFAULT_STATE;
static const char *cfg_dev        = DEFAULT_DEV;
static const char *cfg_radio_conf = DEFAULT_RADIO_CONF;
static const char *cfg_log        = DEFAULT_LOG;
static const char *cfg_bluedroid  = "/var/local/zbluetooth/bt_config.conf";
static int         cfg_init_off   = 0;
static int         cfg_unix_hci   = 0;

static volatile sig_atomic_t g_quit = 0;
static int g_radio_want = 1;     /* desired radio state (0/1) */
static int g_hci_state  = 0;     /* 0=OFF, 1=STARTING, 2=WORKING, 3=STOPPING */
static int g_scanning   = 0;
static int g_bt_inited  = 0;
static bd_addr_t g_pin_addr;
static int g_pin_code   = -1;

/* Who may pair: only the address the user asked to pair or connect (`pair` / `connect`), for PAIR_WINDOW_MS.
 * The slate answers pages while the radio is on, so anything in range can try; a new link key is made for nobody else,
 * and an incoming link is taken only from that address or from a device already in the paired list. */
#define PAIR_WINDOW_MS 120000u
static bd_addr_t g_pair_addr;
static uint32_t  g_pair_until;   /* run-loop ms; 0: no pairing asked for */

static bd_addr_t g_pinned[MAX_SLOTS];
static int       g_has_pin[MAX_SLOTS];
static bd_addr_t g_resume_addr[MAX_SLOTS];
static int       g_resume_valid[MAX_SLOTS];
static PairedDev g_paired[MAX_PAIRED];
static int       g_npaired = 0;
static FoundDev  g_found[MAX_FOUND];
static int       g_nfound = 0;

static int g_ctl_srv = -1;
static btstack_data_source_t g_ctl_srv_ds;
static CtlClient g_ctl[MAX_CTL_CLIENTS];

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
void btd_log(const char *fmt, ...) {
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

int btd_addr_zero(const bd_addr_t a) {
	return !(a[0] | a[1] | a[2] | a[3] | a[4] | a[5]);
}

int btd_addr_eq(const bd_addr_t a, const bd_addr_t b) {
	return memcmp(a, b, 6) == 0;
}

void btd_addr_fmt(const bd_addr_t a, char *out, size_t n) {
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

void btd_ensure_parent_dir(const char *path) {
	char d[256];
	snprintf(d, sizeof(d), "%s", path);
	char *s = strrchr(d, '/');
	if (s && s != d) { *s = 0; mkdir(d, 0755); }
}

static int radio_blocked_by_mode(char *why, size_t wn) {
	if (!cfg_radio_conf || !cfg_radio_conf[0]) return 0;
	FILE *f = fopen(cfg_radio_conf, "r");
	if (!f) return 0;
	char line[128];
	int blocked = 0;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strcmp(line, "mode=none") || !strcmp(line, "mode=no-emissions") || !strcmp(line, "mode=no_emissions")) {
			blocked = 1;
			if (why && wn) snprintf(why, wn, "No emissions");
			break;
		}
	}
	fclose(f);
	return blocked;
}

static uint32_t radio_bt_idle_ms(int *out_min) {
	const char *ov = getenv("CYBERSLATE_BTD_IDLE_S");
	int mins = 15;
	if (cfg_radio_conf && cfg_radio_conf[0]) {
		FILE *f = fopen(cfg_radio_conf, "r");
		if (f) {
			char line[128];
			while (fgets(line, sizeof(line), f)) {
				line[strcspn(line, "\r\n")] = 0;
				if (!strncmp(line, "bt_idle_min=", 12)) {
					int m = atoi(line + 12);
					if (m >= 0) mins = m;
				}
			}
			fclose(f);
		}
	}
	if (out_min) *out_min = mins;
	if (mins <= 0) return 0;
	if (ov && *ov) {
		int s = atoi(ov);
		return s > 0 ? (uint32_t)s * 1000u : 0;
	}
	return (uint32_t)mins * 60000u;
}

static int front_is_bluetooth(void) {   /* the shell's word for what is in front, in the run's folder (its cs_run_dir) */
	char p[200];
	const char *d = getenv("CYBERSLATE_RUN_DIR");
	snprintf(p, sizeof(p), "%s/front", d && *d ? d : "/tmp/cyberslate");
	FILE *f = fopen(p, "r");
	if (!f) return 0;
	char b[32] = "";
	int is_bt = fgets(b, sizeof(b), f) && !strncmp(b, "bluetooth", 9);
	fclose(f);
	return is_bt;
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

void btd_broadcast(const char *fmt, ...) {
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

/* ---- Persistent paired devices & pinned slots (/var/local/cyberslate/bt-devices.conf) --------------------------- */
PairedDev *btd_find_paired(const bd_addr_t addr) {
	for (int i = 0; i < g_npaired; i++) {
		if (btd_addr_eq(g_paired[i].addr, addr)) return &g_paired[i];
	}
	return NULL;
}

static void pair_window_open(const bd_addr_t addr) {
	memcpy(g_pair_addr, addr, 6);
	g_pair_until = btstack_run_loop_get_time_ms() + PAIR_WINDOW_MS;
	if (!g_pair_until) g_pair_until = 1;
}

int btd_pair_allowed(const bd_addr_t addr) {
	if (!g_pair_until) return 0;
	if ((int32_t)(g_pair_until - btstack_run_loop_get_time_ms()) <= 0) { g_pair_until = 0; return 0; }
	return btd_addr_eq(g_pair_addr, addr);
}

/* (gap_register_classic_connection_filter) 1: take the incoming link */
static int incoming_filter(bd_addr_t addr, hci_link_type_t link_type) {
	(void)link_type;
	if (btd_find_paired(addr) || btd_pair_allowed(addr)) return 1;
	char astr[20];
	btd_addr_fmt(addr, astr, sizeof(astr));
	btd_log("incoming link from %s refused: not paired, no pairing asked for", astr);
	return 0;
}

PairedDev *btd_upsert_paired(const bd_addr_t addr, const char *name, uint32_t cod, int hid) {
	PairedDev *p = btd_find_paired(addr);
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

void btd_state_save(void) {
	if (!cfg_state || !cfg_state[0]) return;
	btd_ensure_parent_dir(cfg_state);

	char tmp[300];
	snprintf(tmp, sizeof(tmp), "%s.tmp", cfg_state);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	chmod(tmp, 0600);
	fprintf(f, "route=%s\n", g_default_route == 1 ? "1" : g_default_route == 2 ? "2" : "both");
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_has_pin[i] && !btd_addr_zero(g_pinned[i])) {
			char a[20];
			btd_addr_fmt(g_pinned[i], a, sizeof(a));
			fprintf(f, "pin%d=%s\n", i + 1, a);
		}
	}
	for (int i = 0; i < g_npaired; i++) {
		char a[20];
		btd_addr_fmt(g_paired[i].addr, a, sizeof(a));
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
					btd_upsert_paired(a, c3 + 1, cod, hid);
				}
			}
		}
	}
	fclose(f);
}

/* ---- Slot Lookup & Assignment (Dual Headsets #1 and #2) --------------------------------------------------------- */
Slot *btd_slot_by_addr(const bd_addr_t addr) {
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && btd_addr_eq(g_slots[i].addr, addr)) return &g_slots[i];
	}
	return NULL;
}

Slot *btd_slot_by_a2dp_cid(uint16_t cid) {
	if (!cid) return NULL;
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && g_slots[i].a2dp_cid == cid) return &g_slots[i];
	}
	return NULL;
}

Slot *btd_slot_by_avrcp_cid(uint16_t cid) {
	if (!cid) return NULL;
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && g_slots[i].avrcp_cid == cid) return &g_slots[i];
	}
	return NULL;
}

Slot *btd_slot_by_hfp_acl(hci_con_handle_t h) {
	if (h == HCI_CON_HANDLE_INVALID || h == 0) return NULL;
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && g_slots[i].hfp_acl == h) return &g_slots[i];
	}
	return NULL;
}

void btd_slot_clear_audio(Slot *s) {
	s->r_head = s->r_tail = 0;
	s->rs_pos = 0.0;
	memset(s->rs_prev, 0, sizeof(s->rs_prev));
	s->sbc_storage_count = 0;
	s->sbc_ready_to_send = 0;
	s->samples_ready = 0;
	s->acc_missed = 0;
	s->last_tick_ms = 0;
}

void btd_slot_reset(Slot *s) {
	avdtp_stream_endpoint_t *sep = s->sep;
	uint8_t seid = s->local_seid;
	int id = s->slot_id;
	memset(s, 0, sizeof(*s));
	s->slot_id = id;
	s->sep = sep;
	s->local_seid = seid;
	s->vol = -1;
	s->avrcp_playing = -1;
	s->call_vol = -1;
	s->batt = -1;
	s->hfp_acl = HCI_CON_HANDLE_INVALID;
	s->sco_handle = HCI_CON_HANDLE_INVALID;
}

int btd_slot_connected(const Slot *s) {
	return s->active && (s->a2dp_sig_open || s->hfp_connected);
}

static int connected_count(void) {
	int n = 0;
	for (int i = 0; i < MAX_SLOTS; i++) if (btd_slot_connected(&g_slots[i])) n++;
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

void btd_emit_state_event(void) {
	btd_broadcast("event state %s nconn=%d", overall_state_str(), connected_count());
}

void btd_emit_slot_event(const Slot *s) {
	char a[20] = "-";
	if (s->active && !btd_addr_zero(s->addr)) btd_addr_fmt(s->addr, a, sizeof(a));
	btd_broadcast("event slot %d %s conn=%d a2dp=%d hfp=%d vol=%d batt=%d chg=%d %s",
		      s->slot_id, a, btd_slot_connected(s), s->a2dp_stream_open, s->hfp_connected,
		      btd_slot_reported_vol(s), s->batt, s->batt_chg, s->name[0] ? s->name : "-");
}

static void slot_disconnect_links(Slot *s) {
	if (!s) return;
	if (g_sco_slot == s->slot_id || g_sco_call_slot == s->slot_id) btd_sco_call_end();
	if (g_sco_slot == s->slot_id) { g_sco_slot = 0; g_sco_keep_until = 0; }
	if (g_sco_want_slot == s->slot_id) g_sco_want_slot = 0;
	if (g_sco_opening_slot == s->slot_id) { g_sco_opening_slot = 0; g_sco_cancel_pending = 0; }
	if (s->a2dp_cid) a2dp_source_disconnect(s->a2dp_cid);
	if (s->avrcp_cid) avrcp_disconnect(s->avrcp_cid);
	if (s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID)
		hfp_ag_release_service_level_connection(s->hfp_acl);
	btd_slot_reset(s);
}

/* Assign an address to a slot (preferring requested slot, else pinned slot, else first free slot) */
Slot *btd_slot_assign(const bd_addr_t addr, int want_slot) {
	Slot *existing = btd_slot_by_addr(addr);
	if (existing) return existing;

	int idx = -1;
	if (want_slot == 1 || want_slot == 2) {
		idx = want_slot - 1;
	} else {
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (g_has_pin[i] && btd_addr_eq(g_pinned[i], addr)) { idx = i; break; }
		}
		if (idx < 0) {
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (!g_slots[i].active) { idx = i; break; }
			}
		}
		if (idx < 0) idx = 1;   /* replace secondary slot if both full */
	}
	Slot *s = &g_slots[idx];
	if (s->active && !btd_addr_eq(s->addr, addr)) slot_disconnect_links(s);
	s->active = 1;
	memcpy(s->addr, addr, 6);
	PairedDev *p = btd_find_paired(addr);
	if (p) {
		snprintf(s->name, sizeof(s->name), "%s", p->name);
		s->cod = p->cod;
	} else {
		for (int i = 0; i < g_nfound; i++) {
			if (btd_addr_eq(g_found[i].addr, addr)) {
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
		if (g_conn_q[i].active && btd_addr_eq(g_conn_q[i].addr, addr))
			memset(&g_conn_q[i], 0, sizeof(g_conn_q[i]));
		if (g_resume_valid[i] && btd_addr_eq(g_resume_addr[i], addr)) {
			g_resume_valid[i] = 0;
			memset(g_resume_addr[i], 0, 6);
		}
	}
}

static int conn_queue_add(const bd_addr_t addr, int want_slot, uint32_t delay_ms) {
	uint32_t now = btstack_run_loop_get_time_ms();
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_conn_q[i].active && btd_addr_eq(g_conn_q[i].addr, addr)) {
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

void btd_conn_queue_pump(uint32_t now_ms) {
	if (g_hci_state != 2 || g_quit || radio_blocked_by_mode(NULL, 0)) return;
	for (int i = 0; i < MAX_SLOTS; i++) {
		ConnReq *q = &g_conn_q[i];
		if (!q->active || !q->in_flight) continue;
		Slot *s = btd_slot_by_addr(q->addr);
		if (s && s->a2dp_stream_open) {
			memset(q, 0, sizeof(*q));
			continue;
		}
		if (!s || (now_ms - q->started_ms) >= 8000u) {
			char astr[20];
			btd_addr_fmt(q->addr, astr, sizeof(astr));
			if (s && !s->a2dp_stream_open) btd_log("connect queue: %s timed out", astr);
			memset(q, 0, sizeof(*q));
			continue;
		}
		return;   /* still in flight: wait before starting the next headset */
	}
	for (int i = 0; i < MAX_SLOTS; i++) {
		Slot *s = &g_slots[i];
		if (s->active && s->a2dp_sig_open && !s->a2dp_stream_open &&
		    s->a2dp_sig_at_ms && (now_ms - s->a2dp_sig_at_ms) < 4000u)
			return;
	}
	for (int i = 0; i < MAX_SLOTS; i++) {
		ConnReq *q = &g_conn_q[i];
		if (!q->active || q->in_flight) continue;
		if ((int32_t)(now_ms - q->not_before_ms) < 0) continue;
		Slot *ex = btd_slot_by_addr(q->addr);
		if (ex && ex->a2dp_stream_open) {
			memset(q, 0, sizeof(*q));
			continue;
		}
		if (ex && ex->a2dp_sig_open) {
			q->in_flight = 1;
			q->started_ms = now_ms;
			return;
		}
		char astr[20];
		btd_addr_fmt(q->addr, astr, sizeof(astr));
		Slot *s = btd_slot_assign(q->addr, q->want_slot);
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

/* ---- Global HCI / GAP Handler ----------------------------------------------------------------------------------- */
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
			btd_addr_fmt(addr, astr, sizeof(astr));
			btd_log("HCI WORKING (bd_addr=%s)", astr);
			gap_connectable_control(1);
			gap_discoverable_control(0);
			btd_emit_state_event();
			/* Auto-reconnect headsets that were connected before sleep / radio off (serialized) */
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (g_resume_valid[i] && !btd_addr_zero(g_resume_addr[i])) {
					char ra[20];
					btd_addr_fmt(g_resume_addr[i], ra, sizeof(ra));
					btd_log("auto-reconnect queued: slot %d %s", i + 1, ra);
					conn_queue_add(g_resume_addr[i], i + 1, 400u);
					g_resume_valid[i] = 0;
				}
			}
			btd_conn_queue_pump(btstack_run_loop_get_time_ms());
		} else if (st == HCI_STATE_OFF) {
			g_hci_state = 0;
			g_scanning = 0;
			g_ble.scanning = 0;
			btd_ble_reset(1);
			btd_sco_reset_state();
			for (int i = 0; i < MAX_CTL_CLIENTS; i++) g_ctl[i].holds_mic = 0;
			g_pin_code = -1;
			for (int i = 0; i < MAX_SLOTS; i++) btd_slot_reset(&g_slots[i]);
			btd_uhid_destroy();
			btd_log("HCI OFF");
			btd_emit_state_event();
			if (g_radio_want && !g_quit && !radio_blocked_by_mode(NULL, 0)) {
				g_hci_state = 1;
				btd_log("radio on (deferred)");
				btd_emit_state_event();
				hci_power_control(HCI_POWER_ON);
			}
		}
		break;
	}
	case HCI_EVENT_IO_CAPABILITY_REQUEST:   /* (the start of every SSP pairing, ours or theirs) */
		hci_event_io_capability_request_get_bd_addr(packet, addr);
		if (btd_pair_allowed(addr)) {
			gap_ssp_io_capabilities_response(addr);
		} else {
			btd_addr_fmt(addr, astr, sizeof(astr));
			btd_log("pairing with %s refused: no pairing asked for", astr);
			gap_ssp_io_capabilities_negative(addr);
		}
		break;
	case HCI_EVENT_PIN_CODE_REQUEST:
		hci_event_pin_code_request_get_bd_addr(packet, addr);
		if (btd_pair_allowed(addr)) {
			gap_pin_code_response(addr, "0000");
		} else {
			btd_addr_fmt(addr, astr, sizeof(astr));
			btd_log("PIN pairing with %s refused: no pairing asked for", astr);
			gap_pin_code_negative(addr);
		}
		break;
	case HCI_EVENT_USER_CONFIRMATION_REQUEST:
		hci_event_user_confirmation_request_get_bd_addr(packet, addr);
		btd_addr_fmt(addr, astr, sizeof(astr));
		if (btd_pair_allowed(addr)) {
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
		btd_addr_fmt(addr, astr, sizeof(astr));
		btd_log("SSP passkey for %s: %06u", astr, (unsigned)passkey);
		btd_broadcast("event pin %s %06u", astr, (unsigned)passkey);
		break;
	}
	case HCI_EVENT_LINK_KEY_NOTIFICATION: {
		hci_event_link_key_request_get_bd_addr(packet, addr);
		if (g_pin_code >= 0 && btd_addr_eq(g_pin_addr, addr)) g_pin_code = -1;
		if (btd_pair_allowed(addr)) g_pair_until = 0;   /* (bonded: the window has done its work) */
		btd_addr_fmt(addr, astr, sizeof(astr));
		const char *nm = "";
		uint32_t cod = 0;
		for (int i = 0; i < g_nfound; i++) {
			if (btd_addr_eq(g_found[i].addr, addr)) { nm = g_found[i].name; cod = g_found[i].cod; break; }
		}
		btd_upsert_paired(addr, nm, cod, is_cod_keyboard(cod));
		btd_state_save();
		btd_log("bonded with %s (%s)", astr, nm[0] ? nm : "-");
		btd_broadcast("event paired %s %s", astr, nm[0] ? nm : "-");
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
			if (btd_addr_eq(g_found[i].addr, addr)) { f = &g_found[i]; break; }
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
			btd_addr_fmt(addr, astr, sizeof(astr));
			btd_broadcast("event found %s %d %06x %s", astr, f->rssi, (unsigned)f->cod, f->name[0] ? f->name : "-");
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
				if (btd_addr_eq(g_found[i].addr, addr)) {
					snprintf(g_found[i].name, sizeof(g_found[i].name), "%s", nm);
					btd_addr_fmt(addr, astr, sizeof(astr));
					btd_broadcast("event found %s %d %06x %s", astr, g_found[i].rssi, (unsigned)g_found[i].cod, nm);
					break;
				}
			}
			PairedDev *p = btd_find_paired(addr);
			if (p && !p->name[0]) { snprintf(p->name, sizeof(p->name), "%s", nm); btd_state_save(); }
			Slot *s = btd_slot_by_addr(addr);
			if (s && !s->name[0]) { snprintf(s->name, sizeof(s->name), "%s", nm); btd_emit_slot_event(s); }
		}
		break;
	}
	case GAP_EVENT_INQUIRY_COMPLETE:
		g_scanning = 0;
		btd_broadcast("event scan done %d", g_nfound);
		break;
	case GAP_EVENT_ADVERTISING_REPORT: {
		if (!g_ble.scanning || !any_ctl_subscribed()) break;
		uint8_t dlen = gap_event_advertising_report_get_data_length(packet);
		if (dlen == 0) break;
		uint8_t atype = gap_event_advertising_report_get_address_type(packet);
		int8_t rssi = gap_event_advertising_report_get_rssi(packet);
		gap_event_advertising_report_get_address(packet, addr);
		btd_addr_fmt(addr, astr, sizeof(astr));
		char hex[512];
		btd_ble_hex_encode(gap_event_advertising_report_get_data(packet), dlen, hex, sizeof(hex));
		btd_broadcast("event ble adv %s %u %d %s", astr, (unsigned)atype, (int)rssi, hex);
		break;
	}
	case HCI_EVENT_META_GAP: {
		if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE &&
		    g_ble.state == BLE_CONNECTING) {
			uint8_t st = gap_subevent_le_connection_complete_get_status(packet);
			if (st != ERROR_CODE_SUCCESS) {
				btd_log("BLE connect failed (status=0x%02x)", st);
				btd_ble_reset(0);
				btd_broadcast("event ble failed %u", (unsigned)st);
				break;
			}
			g_ble.con_handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
			g_ble.state = BLE_SVC_DISC;
			g_ble.mtu = 23;
			g_ble.have_svc = g_ble.have_chr = 0;
			uint8_t r = gatt_client_discover_primary_services_by_uuid128(
				btd_ble_gatt_handler, g_ble.con_handle, g_ble.svc_uuid);
			if (r != ERROR_CODE_SUCCESS) {
				btd_log("BLE service discovery start failed (0x%02x)", r);
				btd_broadcast("event ble failed %u", (unsigned)r);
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
			btd_ble_reset(1);
		}
		break;
	}
	case HCI_EVENT_CONNECTION_COMPLETE: {
		hci_event_connection_complete_get_bd_addr(packet, addr);
		btd_addr_fmt(addr, astr, sizeof(astr));
		btd_log("HCI conn complete %s handle=0x%04x type=%u status=0x%02x",
			astr, (unsigned)hci_event_connection_complete_get_connection_handle(packet),
			(unsigned)hci_event_connection_complete_get_link_type(packet),
			(unsigned)hci_event_connection_complete_get_status(packet));
		break;
	}
	case HCI_EVENT_LINK_KEY_REQUEST: {
		hci_event_link_key_request_get_bd_addr(packet, addr);
		btd_addr_fmt(addr, astr, sizeof(astr));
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
				if (!btd_find_paired(cur_addr)) {
					btd_upsert_paired(cur_addr, cur_name, cod, is_hid || is_cod_keyboard(cod));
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
		btd_state_save();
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
		btd_ensure_parent_dir(cfg_db);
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
	gap_ssp_set_auto_accept(false);   /* (hci_handler answers each request: btd_pair_allowed) */
	gap_register_classic_connection_filter(incoming_filter);

	l2cap_init();
	sm_init();
	gatt_client_init();
	g_ble.con_handle = HCI_CON_HANDLE_INVALID;
	g_ble.mtu = 23;
	rfcomm_init();
	sdp_init();

	/* A2DP Source with TWO independent SBC endpoints (Headset #1 and Headset #2) */
	a2dp_source_init();
	a2dp_source_register_packet_handler(btd_a2dp_handler);
	for (int i = 0; i < MAX_SLOTS; i++) {
		g_slots[i].slot_id = i + 1;
		btd_slot_reset(&g_slots[i]);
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
	avrcp_register_packet_handler(btd_avrcp_handler);
	avrcp_target_init();
	avrcp_target_register_packet_handler(btd_avrcp_target_handler);
	avrcp_controller_init();
	avrcp_controller_register_packet_handler(btd_avrcp_controller_handler);

	memset(sdp_avrcp_tgt_buf, 0, sizeof(sdp_avrcp_tgt_buf));
	avrcp_target_create_sdp_record(sdp_avrcp_tgt_buf, sdp_create_service_record_handle(),
				       (1 << AVRCP_TARGET_SUPPORTED_FEATURE_CATEGORY_PLAYER_OR_RECORDER),
				       "CyberSlate AVRCP Target", "CyberSlate");
	sdp_register_service(sdp_avrcp_tgt_buf);
	memset(sdp_avrcp_ctl_buf, 0, sizeof(sdp_avrcp_ctl_buf));
	avrcp_controller_create_sdp_record(sdp_avrcp_ctl_buf, sdp_create_service_record_handle(),
					   (1 << AVRCP_CONTROLLER_SUPPORTED_FEATURE_CATEGORY_MONITOR_OR_AMPLIFIER),
					   "CyberSlate AVRCP Controller", "CyberSlate");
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
	hfp_ag_register_packet_handler(btd_hfp_handler);
	hfp_ag_register_custom_call_sm_handler(btd_hfp_call_sm_handler);

	memset(sdp_hfp_buf, 0, sizeof(sdp_hfp_buf));
	hfp_ag_create_sdp_record_with_codecs(sdp_hfp_buf, sdp_create_service_record_handle(), 1,
					     "CyberSlate Hands-Free", 0, hfp_feats, sizeof(hfp_codecs), hfp_codecs);
	sdp_register_service(sdp_hfp_buf);

	/* HID Host (Bluetooth keyboards -> /dev/uhid) */
	hid_host_init(hid_desc_buf, sizeof(hid_desc_buf));
	hid_host_register_packet_handler(btd_hid_handler);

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
		btd_emit_state_event();
		hci_power_control(HCI_POWER_ON);
	}
}

static void radio_power_off(void) {
	/* Remember connected audio headsets so waking from sleep (radio off -> on) reconnects them seamlessly */
	if (g_hci_state == 2) {
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (btd_slot_connected(&g_slots[i]) && !btd_addr_zero(g_slots[i].addr)) {
				memcpy(g_resume_addr[i], g_slots[i].addr, 6);
				g_resume_valid[i] = 1;
			} else if (g_conn_q[i].active && !btd_addr_zero(g_conn_q[i].addr)) {
				memcpy(g_resume_addr[i], g_conn_q[i].addr, 6);
				g_resume_valid[i] = 1;
			} else {
				g_resume_valid[i] = 0;
			}
		}
	}
	conn_queue_clear();
	g_radio_want = 0;
	g_scanning = 0;
	if (g_ble.scanning) { gap_stop_scan(); g_ble.scanning = 0; }
	if (g_ble.state == BLE_CONNECTING) gap_connect_cancel();
	else if (g_ble.con_handle != HCI_CON_HANDLE_INVALID) gap_disconnect(g_ble.con_handle);
	btd_ble_reset(1);
	btd_sco_reset_state();
	for (int i = 0; i < MAX_CTL_CLIENTS; i++) g_ctl[i].holds_mic = 0;
	if (g_hci_state == 1 || g_hci_state == 2) {
		g_hci_state = 3;
		btd_log("radio off");
		btd_emit_state_event();
		hci_power_control(HCI_POWER_OFF);
	} else {
		btd_emit_state_event();
	}
}

/* The power daemon's word (power_hear.h): asked for every POWER_RETRY_MS by housekeep_cb, read as it comes */
static int sleep_is_on(void) { return g_radio_want; }
static void sleep_put(int on, const char *why) {
	char held[64] = "";
	if (on && radio_blocked_by_mode(held, sizeof(held))) { btd_log("%s: not put back: held by %s", why, held); return; }
	btd_log("%s: the radio %s", why, on ? "on again" : "off until the wake");
	if (on) radio_power_on();
	else radio_power_off();
}
static PowerHear g_power = {.fd = -1, .is_on = sleep_is_on, .put = sleep_put, .say = btd_log};
static btstack_data_source_t g_power_ds;
static void power_cb(btstack_data_source_t *ds, btstack_data_source_callback_type_t cb_type) {
	if (cb_type != DATA_SOURCE_CALLBACK_READ || g_power.fd < 0 || power_hear_read(&g_power) == 0) return;
	btstack_run_loop_disable_data_source_callbacks(ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_remove_data_source(ds);
	power_hear_lost(&g_power);
}
static void power_look(uint32_t now_ms) {
	static uint32_t looked_ms;
	if (g_power.fd >= 0 || (looked_ms && now_ms - looked_ms < POWER_RETRY_MS)) return;
	looked_ms = now_ms ? now_ms : 1;
	if (power_hear_open(&g_power) < 0) return;
	btstack_run_loop_set_data_source_fd(&g_power_ds, g_power.fd);
	btstack_run_loop_set_data_source_handler(&g_power_ds, power_cb);
	btstack_run_loop_enable_data_source_callbacks(&g_power_ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_add_data_source(&g_power_ds);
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
		if (s->active && !btd_addr_zero(s->addr)) btd_addr_fmt(s->addr, a, sizeof(a));
		if (g_has_pin[i] && !btd_addr_zero(g_pinned[i])) btd_addr_fmt(g_pinned[i], pin, sizeof(pin));
		snprintf(line, sizeof(line), "L %d %s %d %d %d %d %d %d %s %s\n",
			 s->slot_id, a, btd_slot_connected(s), s->a2dp_stream_open, s->hfp_connected,
			 btd_slot_reported_vol(s), s->batt, s->batt_chg, pin, s->name[0] ? s->name : "-");
		send_all(fd, line);
	}
	for (int i = 0; i < g_npaired; i++) {
		char a[20];
		btd_addr_fmt(g_paired[i].addr, a, sizeof(a));
		Slot *s = btd_slot_by_addr(g_paired[i].addr);
		int conn = (s && btd_slot_connected(s)) || (g_hid_cid && btd_addr_eq(g_hid_addr, g_paired[i].addr));
		int sid = s ? s->slot_id : 0;
		snprintf(line, sizeof(line), "P %s %d %d %06x %d %s\n",
			 a, conn, sid, (unsigned)g_paired[i].cod, g_paired[i].hid,
			 g_paired[i].name[0] ? g_paired[i].name : "-");
		send_all(fd, line);
	}
	for (int i = 0; i < g_nfound; i++) {
		char a[20];
		btd_addr_fmt(g_found[i].addr, a, sizeof(a));
		snprintf(line, sizeof(line), "F %s %d %06x %s\n",
			 a, g_found[i].rssi, (unsigned)g_found[i].cod,
			 g_found[i].name[0] ? g_found[i].name : "-");
		send_all(fd, line);
	}
	if (g_pin_code >= 0) {
		char pa[20];
		btd_addr_fmt(g_pin_addr, pa, sizeof(pa));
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
		snprintf(rep, sizeof(rep),
			 "ok pcm=%d s1[act=%d open=%d str=%d stg=%d psg=%d freq=%d bp=%d ring=%u rdy=%d sc=%d mps=%u in=%u req=%u cb=%u sent=%u err=%u] "
			 "s2[act=%d open=%d str=%d stg=%d psg=%d freq=%d bp=%d ring=%u rdy=%d sc=%d mps=%u in=%u req=%u cb=%u sent=%u err=%u]\n",
			 btd_pcm_active_count(),
			 g_slots[0].active, g_slots[0].a2dp_stream_open, g_slots[0].a2dp_streaming, g_slots[0].a2dp_starting, g_slots[0].a2dp_pausing,
			 g_slots[0].sbc_freq, g_slots[0].sbc_bitpool,
			 btd_ring_avail(&g_slots[0]), g_slots[0].sbc_ready_to_send, g_slots[0].sbc_storage_count, g_slots[0].max_media_payload,
			 g_slots[0].pcm_frames_in, g_slots[0].can_send_reqs, g_slots[0].can_send_cbs, g_slots[0].pkts_sent, g_slots[0].send_errs,
			 g_slots[1].active, g_slots[1].a2dp_stream_open, g_slots[1].a2dp_streaming, g_slots[1].a2dp_starting, g_slots[1].a2dp_pausing,
			 g_slots[1].sbc_freq, g_slots[1].sbc_bitpool,
			 btd_ring_avail(&g_slots[1]), g_slots[1].sbc_ready_to_send, g_slots[1].sbc_storage_count, g_slots[1].max_media_payload,
			 g_slots[1].pcm_frames_in, g_slots[1].can_send_reqs, g_slots[1].can_send_cbs, g_slots[1].pkts_sent, g_slots[1].send_errs);
		send_all(c->fd, rep);
	} else if (!strcmp(line, "status")) {
		char s1[20] = "-", s2[20] = "-";
		if (g_slots[0].active && !btd_addr_zero(g_slots[0].addr)) btd_addr_fmt(g_slots[0].addr, s1, sizeof(s1));
		if (g_slots[1].active && !btd_addr_zero(g_slots[1].addr)) btd_addr_fmt(g_slots[1].addr, s2, sizeof(s2));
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
		PairedDev *p = btd_find_paired(addr);
		uint32_t cod = p ? p->cod : 0;
		if (!cod) {
			for (int i = 0; i < g_nfound; i++) if (btd_addr_eq(g_found[i].addr, addr)) { cod = g_found[i].cod; break; }
		}
		if ((p && p->hid) || is_cod_keyboard(cod)) {
			uint16_t hcid = 0;
			uint8_t st = hid_host_connect(addr, HID_PROTOCOL_MODE_REPORT, &hcid);
			btd_log("HID connect %s -> 0x%02x", astr, st);
			snprintf(rep, sizeof(rep), st == ERROR_CODE_SUCCESS ? "ok connecting hid\n" : "err status=0x%02x\n", st);
			send_all(c->fd, rep);
			return;
		}
		Slot *ex = btd_slot_by_addr(addr);
		if (ex && ex->a2dp_stream_open) {
			snprintf(rep, sizeof(rep), "ok connected slot=%d\n", ex->slot_id);
			send_all(c->fd, rep);
			return;
		}
		int qidx = conn_queue_add(addr, want_slot, 0);
		btd_conn_queue_pump(btstack_run_loop_get_time_ms());
		Slot *s = btd_slot_by_addr(addr);
		int sid = s ? s->slot_id : (want_slot == 1 || want_slot == 2 ? want_slot : qidx + 1);
		snprintf(rep, sizeof(rep), "ok connecting slot=%d\n", sid);
		send_all(c->fd, rep);
	} else if (!strncmp(line, "disconnect ", 11)) {
		const char *arg = line + 11;
		if (!strcmp(arg, "all")) {
			conn_queue_clear();
			memset(g_resume_valid, 0, sizeof(g_resume_valid));
			btd_sco_call_end();
			btd_sco_reset_state();
			for (int i = 0; i < MAX_SLOTS; i++) {
				slot_disconnect_links(&g_slots[i]);
				btd_emit_slot_event(&g_slots[i]);
			}
			if (g_hid_cid) { hid_host_disconnect(g_hid_cid); g_hid_cid = 0; btd_uhid_destroy(); }
			btd_emit_state_event();
			send_all(c->fd, "ok disconnected\n");
			return;
		}
		Slot *s = NULL;
		bd_addr_t addr;
		if (!strcmp(arg, "1")) s = &g_slots[0];
		else if (!strcmp(arg, "2")) s = &g_slots[1];
		else if (addr_parse(arg, addr)) {
			if (g_hid_cid && btd_addr_eq(g_hid_addr, addr)) {
				hid_host_disconnect(g_hid_cid);
				g_hid_cid = 0;
				btd_uhid_destroy();
				send_all(c->fd, "ok disconnected hid\n");
				return;
			}
			s = btd_slot_by_addr(addr);
		}
		if (!s || !s->active) { send_all(c->fd, "ok not connected\n"); return; }
		conn_queue_drop_addr(s->addr);
		slot_disconnect_links(s);
		btd_emit_slot_event(s);
		btd_emit_state_event();
		send_all(c->fd, "ok disconnected\n");
	} else if (!strncmp(line, "forget ", 7)) {
		bd_addr_t addr;
		if (!addr_parse(line + 7, addr)) { send_all(c->fd, "err bad address\n"); return; }
		conn_queue_drop_addr(addr);
		Slot *s = btd_slot_by_addr(addr);
		if (s) {
			slot_disconnect_links(s);
			btd_emit_slot_event(s);
		}
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (g_has_pin[i] && btd_addr_eq(g_pinned[i], addr)) {
				g_has_pin[i] = 0;
				memset(g_pinned[i], 0, 6);
			}
		}
		for (int i = 0; i < g_npaired; i++) {
			if (btd_addr_eq(g_paired[i].addr, addr)) {
				memmove(&g_paired[i], &g_paired[i + 1], (size_t)(g_npaired - i - 1) * sizeof(PairedDev));
				g_npaired--;
				break;
			}
		}
		gap_drop_link_key_for_bd_addr(addr);
		btd_state_save();
		btd_emit_state_event();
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
			int other = 2 - sid;
			if (g_has_pin[other] && btd_addr_eq(g_pinned[other], addr)) {
				g_has_pin[other] = 0;
				memset(g_pinned[other], 0, 6);
			}
			memcpy(g_pinned[sid - 1], addr, 6);
			g_has_pin[sid - 1] = 1;
		}
		btd_state_save();
		btd_emit_slot_event(&g_slots[0]);
		btd_emit_slot_event(&g_slots[1]);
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
		g_sco_slot = btd_swap_slot_id(g_sco_slot);
		g_sco_want_slot = btd_swap_slot_id(g_sco_want_slot);
		g_sco_opening_slot = btd_swap_slot_id(g_sco_opening_slot);
		g_sco_call_slot = btd_swap_slot_id(g_sco_call_slot);
		g_last_apple_slot = btd_swap_slot_id(g_last_apple_slot);
		for (int i = 0; i < MAX_CTL_CLIENTS; i++)
			g_ctl[i].holds_mic = btd_swap_slot_id(g_ctl[i].holds_mic);
		btd_state_save();
		btd_emit_slot_event(&g_slots[0]);
		btd_emit_slot_event(&g_slots[1]);
		send_all(c->fd, "ok swapped\n");
	} else if (!strncmp(line, "route ", 6)) {
		const char *v = line + 6;
		if (!strcmp(v, "both")) g_default_route = 3;
		else if (!strcmp(v, "1")) g_default_route = 1;
		else if (!strcmp(v, "2")) g_default_route = 2;
		else { send_all(c->fd, "err usage: route <both|1|2>\n"); return; }
		btd_state_save();
		btd_broadcast("event route %s", v);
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
			if (mask & (1 << i)) btd_slot_set_volume(&g_slots[i], vol, quiet, now_ms);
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
				btd_slot_set_call_gain(&g_slots[i], gain, "callvol");
		}
		send_all(c->fd, "ok callvol\n");
	} else if (!strncmp(line, "mic ", 4)) {
		if (!strncmp(line + 4, "open", 4) && (line[8] == 0 || line[8] == ' ')) {
			/* Active HFP call state (+CIEV:2,1) is on by default so headset volume buttons control SCO gain;
			 * pass `nocall` only for raw diagnostics that want a bare SCO link without call signalling. */
			int sid = 0, want_wide = 1, want_hold = 0, want_call = 1;
			btd_mic_open_parse(line + 8, &sid, &want_wide, &want_hold, &want_call);
			if (sid != 1 && sid != 2) {
				sid = g_slots[0].hfp_connected ? 1 : g_slots[1].hfp_connected ? 2 : 1;
			}
			g_sco_want_wide = want_wide;
			g_sco_want_call = want_call;
			g_sco_closing = 0;
			g_sco_cancel_pending = 0;
			g_sco_keep_until = 0;
			if (want_hold) c->holds_mic = sid;
			if (g_sco_slot == sid) {
				if (want_call) btd_sco_call_begin(&g_slots[sid - 1]);
				else btd_sco_call_end();
				int codec = g_slots[sid - 1].hfp_codec ? g_slots[sid - 1].hfp_codec : 2;
				snprintf(rep, sizeof(rep), "ok sco open\nevent sco open %d %d\n", sid, codec);
				send_all(c->fd, rep);
				return;
			}
			g_sco_want_slot = sid;
			if (g_sco_slot && g_slots[g_sco_slot - 1].hfp_acl != HCI_CON_HANDLE_INVALID) {
				/* Release current slot's SCO first; release handler will open g_sco_want_slot */
				Slot *old = &g_slots[g_sco_slot - 1];
				g_sco_closing = 1;
				btd_sco_call_end();
				if (old->vra_active) old->vra_closing = 1;
				hfp_ag_release_audio_connection(old->hfp_acl);
				hfp_ag_deactivate_voice_recognition(old->hfp_acl);
			} else {
				btd_maybe_open_sco();
			}
			snprintf(rep, sizeof(rep), "ok opening sco slot=%d\n", sid);
			send_all(c->fd, rep);
		} else if (!strcmp(line + 4, "close keep")) {
			for (int i = 0; i < MAX_CTL_CLIENTS; i++) g_ctl[i].holds_mic = 0;
			btd_mic_close_keep(btstack_run_loop_get_time_ms());
			send_all(c->fd, g_sco_keep_until ? "ok keeping sco\n" : "ok closing sco\n");
		} else if (!strcmp(line + 4, "close")) {
			for (int i = 0; i < MAX_CTL_CLIENTS; i++) g_ctl[i].holds_mic = 0;
			btd_mic_close_internal("cmd");
			send_all(c->fd, "ok closing sco\n");
		} else {
			send_all(c->fd, "err usage: mic open [1|2] [wide|narrow] [hold] [nocall] | mic close [keep]\n");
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
			btd_slot_ensure_streaming(s, s->last_audio_ms);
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
			    btd_ble_hex_decode(svcs, g_ble.svc_uuid, 16) != 16 ||
			    btd_ble_hex_decode(chrs, g_ble.chr_uuid, 16) != 16) {
				send_all(c->fd, "err usage: ble connect <ADDR> <TYPE> <SVC32> <CHR32>\n");
				return;
			}
			if (g_ble.scanning) { gap_stop_scan(); g_ble.scanning = 0; }
			if (g_ble.state == BLE_CONNECTING) gap_connect_cancel();
			else if (g_ble.con_handle != HCI_CON_HANDLE_INVALID) gap_disconnect(g_ble.con_handle);
			btd_ble_reset(0);
			g_ble.addr_type = (uint8_t)(atype & 3u);
			g_ble.state = BLE_CONNECTING;
			uint8_t st = gap_connect(g_ble.addr, (bd_addr_type_t)g_ble.addr_type);
			if (st != ERROR_CODE_SUCCESS) {
				btd_ble_reset(0);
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
			int dlen = btd_ble_hex_decode(sub + 6, tmp, sizeof(tmp));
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
						btd_ble_gatt_handler, g_ble.con_handle, g_ble.chr.value_handle, g_ble.write_len, g_ble.write_buf);
				} else {
					st = gatt_client_write_long_value_of_characteristic(
						btd_ble_gatt_handler, g_ble.con_handle, g_ble.chr.value_handle, g_ble.write_len, g_ble.write_buf);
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
			btd_ble_reset(1);
			send_all(c->fd, "ok ble disconnected\n");
		} else {
			send_all(c->fd, "err usage: ble scan|scan-stop|connect|write|disconnect\n");
		}
	} else {
		send_all(c->fd, "err unknown command\n");
	}
}

/* ---- Control UNIX Socket Server (/var/run/cyberslate/btd.sock) -------------------------------------------------- */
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
		if (!other && !g_sco_keep_until) btd_mic_close_internal("client disconnected");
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
	btd_ensure_parent_dir(cfg_sock);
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
	uint32_t now_ms = btstack_run_loop_get_time_ms();
	/* Built-in Bluetooth idle auto-off (config/radio.conf bt_idle_min, default 15 min) */
	{
		static uint32_t idle_since_ms = 0;
		int im = 15;
		uint32_t wait_ms = radio_bt_idle_ms(&im);
		int busy = g_scanning || g_ble.scanning || g_ble.state != BLE_IDLE || g_hid_cid != 0 ||
		           g_slots[0].active || g_slots[1].active ||
		           g_conn_q[0].active || g_conn_q[1].active ||
		           (g_pair_until && (int32_t)(g_pair_until - now_ms) > 0) ||
		           front_is_bluetooth();
		if (g_radio_want && g_hci_state == 2 && wait_ms > 0 && !busy) {
			if (!idle_since_ms) idle_since_ms = now_ms ? now_ms : 1;
			else if (now_ms - idle_since_ms >= wait_ms) {
				btd_log("Bluetooth on with nothing connected for %d min: turning off (bt_idle_min)", im);
				idle_since_ms = 0;
				radio_power_off();
			}
		} else {
			idle_since_ms = 0;
		}
	}
	power_look(now_ms);
	btd_mic_keep_tick(now_ms);
	btd_conn_queue_pump(now_ms);
	/* Unwedge stale A2DP suspend or SCO open handshake */
	for (int i = 0; i < MAX_SLOTS; i++) {
		Slot *s = &g_slots[i];
		if (s->active && s->a2dp_pausing && now_ms - s->a2dp_pausing_ms > 2000u) {
			s->a2dp_pausing = 0;
			s->a2dp_streaming = 0;
			btd_log("slot %d: A2DP suspend timed out (housekeep)", s->slot_id);
			if (g_sco_want_slot) btd_maybe_open_sco();
			else if (s->a2dp_stream_open && btd_slot_has_audio(s))
				btd_slot_ensure_streaming(s, now_ms);
		}
	}
	if (g_sco_opening_slot && !g_sco_slot && now_ms - g_sco_opening_ms >= 8000u) {
		btd_log("slot %d: SCO establish timed out", g_sco_opening_slot);
		g_sco_opening_slot = 0;
		g_sco_want_slot = 0;
		g_sco_cancel_pending = 0;
		g_sco_want_call = 0;
		btd_broadcast("event sco err timeout");
		btd_resume_a2dp_after_sco();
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
		if (s->active && s->a2dp_sig_open && !s->hfp_connected && !s->hfp_connecting &&
		    s->hfp_retry_at_ms && (int32_t)(now_ms - s->hfp_retry_at_ms) >= 0) {
			s->hfp_retry_at_ms = 0;
			s->hfp_connecting = 1;
			uint8_t st = hfp_ag_establish_service_level_connection(s->addr);
			btd_log("slot %d: HFP SLC connect (try #%d) -> 0x%02x", s->slot_id, s->hfp_retries + 1, st);
			if (st != ERROR_CODE_SUCCESS) {
				s->hfp_connecting = 0;
				if (s->hfp_retries < 5) {
					s->hfp_retries++;
					uint32_t wait_ms = 1200u * (uint32_t)s->hfp_retries;
					s->hfp_retry_at_ms = (now_ms + wait_ms) ? (now_ms + wait_ms) : 1;
				}
			}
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
	for (int i = 0; i < MAX_SLOTS; i++) { g_slots[i].slot_id = i + 1; btd_slot_reset(&g_slots[i]); }

	btstack_memory_init();
	btstack_run_loop_init(btstack_run_loop_posix_get_instance());

	state_load();
	if (ctl_server_init() < 0) {
		btd_log("fatal: cannot bind %s: %s", cfg_sock, strerror(errno));
		return 1;
	}
	if (btd_pcm_server_init() < 0) {
		btd_log("warn: cannot bind pcm socket %s: %s", cfg_pcm_sock, strerror(errno));
	}

	btstack_run_loop_set_timer_handler(&g_audio_timer, btd_audio_timer_cb);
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
		btd_emit_state_event();
	}

	btstack_run_loop_execute();

	btd_log("stopping");
	btd_uhid_destroy();
	for (int i = 0; i < MAX_CTL_CLIENTS; i++) ctl_close_client(&g_ctl[i]);
	btd_pcm_server_shutdown();
	if (g_ctl_srv >= 0) close(g_ctl_srv);
	unlink(cfg_sock);
	btd_log("stopped");
	return 0;
}
