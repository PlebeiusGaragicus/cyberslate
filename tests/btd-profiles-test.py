#!/usr/bin/env python3
"""btd-profiles-test.py — unit tests for cyberslate-btd's HFP, SCO, AVRCP, and A2DP state machine.

Compiles a lightweight C harness directly against src/daemons/btd_profiles.c with BTstack stubs so every
profile transition, volume mapping, active-call +CIEV (single- and dual-HFP), AT+CHUP interception,
AT+BVRA close race, and SCO cancel/A2DP-suspend handshake runs deterministically in milliseconds.

Usage: python3 -I tests/btd-profiles-test.py [BUILD_DIR/cyberslate-host]
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if len(sys.argv) > 1:
    BDIR = os.path.dirname(os.path.abspath(sys.argv[1]))
else:
    BDIR = os.environ.get("BUILD_DIR") or os.path.join(os.path.dirname(ROOT), ".build", "cyberslate")

BT_SRC = os.path.join(BDIR, "btstack-1.8.3")
DAEMONS = os.path.join(ROOT, "src", "daemons")

HARNESS_C = r"""
#include "btd_int.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Exported daemon state normally defined in cyberslate_btd.c ---- */
const char *cfg_pcm_sock = "none";
int g_default_route = 3;
int g_sco_slot = 0;
int g_sco_want_slot = 0;
int g_sco_opening_slot = 0;
uint32_t g_sco_opening_ms = 0;
int g_sco_cancel_pending = 0;
int g_sco_want_wide = 1;
int g_sco_want_call = 0;
int g_sco_call_mode = 0;
int g_sco_call_slot = 0;
int g_sco_closing = 0;
uint32_t g_sco_keep_until = 0;
int g_last_apple_slot = 0;
Slot g_slots[MAX_SLOTS];
ConnReq g_conn_q[MAX_SLOTS];
uint16_t g_hid_cid = 0;
bd_addr_t g_hid_addr;
BleClient g_ble;

/* ---- Mock call recorder ---- */
static uint32_t m_now_ms = 1000;
static int m_call_init_cnt, m_call_est_cnt, m_call_term_cnt;
static int m_unsol_cnt;
static hci_con_handle_t m_unsol_acl[16];
static char m_unsol_str[16][64];
static int m_spk_gain_cnt;
static hci_con_handle_t m_spk_gain_acl;
static int m_spk_gain_val;
static int m_avrcp_vol_cnt;
static uint16_t m_avrcp_vol_cid;
static uint8_t m_avrcp_vol_val;
static int m_pip_cnt;
static int m_pip_slot, m_pip_vol;
static int m_a2dp_pause_cnt, m_a2dp_resume_cnt, m_sco_est_cnt, m_sco_rel_cnt, m_vr_deact_cnt;
static hci_con_handle_t m_sco_est_acl, m_sco_rel_acl, m_vr_deact_acl;
static int m_slot_has_audio_val;
static char m_events[32][256];
static int m_nevents;
static char m_logs[32][256];
static int m_nlogs;

static void reset_mocks(void) {
	m_call_init_cnt = m_call_est_cnt = m_call_term_cnt = 0;
	m_unsol_cnt = 0;
	m_spk_gain_cnt = 0; m_spk_gain_acl = 0; m_spk_gain_val = -1;
	m_avrcp_vol_cnt = 0; m_avrcp_vol_cid = 0; m_avrcp_vol_val = 0;
	m_pip_cnt = 0; m_pip_slot = 0; m_pip_vol = -1;
	m_a2dp_pause_cnt = m_a2dp_resume_cnt = m_sco_est_cnt = m_sco_rel_cnt = m_vr_deact_cnt = 0;
	m_sco_est_acl = m_sco_rel_acl = m_vr_deact_acl = HCI_CON_HANDLE_INVALID;
	m_slot_has_audio_val = 0;
	m_nevents = 0;
	m_nlogs = 0;
}

static int has_log(const char *needle) {
	for (int i = 0; i < m_nlogs; i++) {
		if (strstr(m_logs[i], needle)) return 1;
	}
	return 0;
}

static int has_event(const char *needle) {
	for (int i = 0; i < m_nevents; i++) {
		if (strstr(m_events[i], needle)) return 1;
	}
	return 0;
}

static void reset_all(void) {
	reset_mocks();
	btd_sco_reset_state();
	memset(g_slots, 0, sizeof(g_slots));
	for (int i = 0; i < MAX_SLOTS; i++) {
		g_slots[i].slot_id = i + 1;
		g_slots[i].vol = -1;
		g_slots[i].call_vol = -1;
		g_slots[i].batt = -1;
		g_slots[i].hfp_acl = HCI_CON_HANDLE_INVALID;
		g_slots[i].sco_handle = HCI_CON_HANDLE_INVALID;
	}
}

static void setup_slot(int sid, hci_con_handle_t acl, uint16_t a2dp_cid, uint16_t avrcp_cid) {
	Slot *s = &g_slots[sid - 1];
	s->active = 1;
	s->addr[5] = (uint8_t)sid;
	s->hfp_connected = 1;
	s->hfp_acl = acl;
	s->hfp_codec = HFP_CODEC_MSBC;
	s->a2dp_sig_open = 1;
	s->a2dp_stream_open = 1;
	s->a2dp_cid = a2dp_cid;
	s->local_seid = (uint8_t)sid;
	s->avrcp_connected = 1;
	s->avrcp_cid = avrcp_cid;
	s->vol = 80;
}

/* ---- Core stubs (cyberslate_btd.c / btd_audio.c) ---- */
void btd_log(const char *fmt, ...) {
	if (m_nlogs >= 32) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m_logs[m_nlogs++], sizeof(m_logs[0]), fmt, ap);
	va_end(ap);
}
void btd_broadcast(const char *fmt, ...) {
	if (m_nevents >= 32) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m_events[m_nevents++], sizeof(m_events[0]), fmt, ap);
	va_end(ap);
}
int btd_addr_zero(const bd_addr_t a) { return !(a[0]|a[1]|a[2]|a[3]|a[4]|a[5]); }
int btd_addr_eq(const bd_addr_t a, const bd_addr_t b) { return memcmp(a, b, 6) == 0; }
void btd_addr_fmt(const bd_addr_t a, char *out, size_t n) {
	snprintf(out, n, "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
}
int btd_pair_allowed(const bd_addr_t a) { (void)a; return 1; }
PairedDev *btd_find_paired(const bd_addr_t a) { (void)a; return NULL; }
PairedDev *btd_upsert_paired(const bd_addr_t a, const char *n, uint32_t c, int h) { (void)a;(void)n;(void)c;(void)h; return NULL; }
void btd_state_save(void) {}
void btd_conn_queue_pump(uint32_t now_ms) { (void)now_ms; }
Slot *btd_slot_by_addr(const bd_addr_t a) {
	for (int i = 0; i < MAX_SLOTS; i++) if (g_slots[i].active && btd_addr_eq(g_slots[i].addr, a)) return &g_slots[i];
	return NULL;
}
Slot *btd_slot_by_a2dp_cid(uint16_t cid) {
	for (int i = 0; i < MAX_SLOTS; i++) if (g_slots[i].active && g_slots[i].a2dp_cid == cid) return &g_slots[i];
	return NULL;
}
Slot *btd_slot_by_avrcp_cid(uint16_t cid) {
	for (int i = 0; i < MAX_SLOTS; i++) if (g_slots[i].active && g_slots[i].avrcp_cid == cid) return &g_slots[i];
	return NULL;
}
Slot *btd_slot_by_hfp_acl(hci_con_handle_t h) {
	for (int i = 0; i < MAX_SLOTS; i++) if (g_slots[i].active && g_slots[i].hfp_acl == h) return &g_slots[i];
	return NULL;
}
Slot *btd_slot_assign(const bd_addr_t a, int w) { (void)a; return &g_slots[w == 2 ? 1 : 0]; }
void btd_slot_clear_audio(Slot *s) { (void)s; }
void btd_slot_reset(Slot *s) {
	int id = s->slot_id;
	memset(s, 0, sizeof(*s));
	s->slot_id = id; s->vol = -1; s->call_vol = -1; s->batt = -1;
	s->hfp_acl = HCI_CON_HANDLE_INVALID; s->sco_handle = HCI_CON_HANDLE_INVALID;
}
int btd_slot_connected(const Slot *s) { return s->active && (s->a2dp_sig_open || s->hfp_connected); }
void btd_emit_state_event(void) {}
void btd_emit_slot_event(const Slot *s) { (void)s; }
uint32_t btd_ring_avail(const Slot *s) { (void)s; return 0; }
int btd_slot_has_audio(const Slot *s) { (void)s; return m_slot_has_audio_val; }
void btd_slot_queue_vol_pip(Slot *s, int vol, uint32_t now_ms) {
	(void)now_ms;
	m_pip_cnt++; m_pip_slot = s->slot_id; m_pip_vol = vol;
}
void btd_slot_ensure_streaming(Slot *s, uint32_t now_ms) { (void)s; (void)now_ms; m_a2dp_resume_cnt++; }
void btd_slot_send_media_packet(Slot *s) { (void)s; }
void btd_slot_set_avrcp_playing(Slot *s, int playing) { (void)s; (void)playing; }

/* ---- BTstack stubs ---- */
uint32_t btstack_run_loop_get_time_ms(void) { return m_now_ms; }
uint8_t a2dp_source_disconnect(uint16_t cid) { (void)cid; return ERROR_CODE_SUCCESS; }
uint8_t a2dp_source_pause_stream(uint16_t cid, uint8_t seid) { (void)cid; (void)seid; m_a2dp_pause_cnt++; return ERROR_CODE_SUCCESS; }
int a2dp_max_media_payload_size(uint16_t cid, uint8_t seid) { (void)cid; (void)seid; return 895; }
const btstack_sbc_encoder_t *btstack_sbc_encoder_bluedroid_init_instance(btstack_sbc_encoder_bluedroid_t *s) { (void)s; return NULL; }
uint8_t avrcp_connect(bd_addr_t addr, uint16_t *cid) { (void)addr; (void)cid; return ERROR_CODE_SUCCESS; }
uint8_t avrcp_target_support_event(uint16_t cid, avrcp_notification_event_id_t ev) { (void)cid; (void)ev; return ERROR_CODE_SUCCESS; }
uint8_t avrcp_target_set_playback_status(uint16_t cid, avrcp_playback_status_t st) { (void)cid; (void)st; return ERROR_CODE_SUCCESS; }
uint8_t avrcp_controller_enable_notification(uint16_t cid, avrcp_notification_event_id_t ev) { (void)cid; (void)ev; return ERROR_CODE_SUCCESS; }
uint8_t avrcp_controller_set_absolute_volume(uint16_t cid, uint8_t vol) {
	m_avrcp_vol_cnt++; m_avrcp_vol_cid = cid; m_avrcp_vol_val = vol; return ERROR_CODE_SUCCESS;
}
uint8_t hfp_ag_establish_service_level_connection(bd_addr_t addr) { (void)addr; return ERROR_CODE_SUCCESS; }
uint8_t hfp_ag_establish_audio_connection(hci_con_handle_t acl) { m_sco_est_cnt++; m_sco_est_acl = acl; return ERROR_CODE_SUCCESS; }
uint8_t hfp_ag_release_audio_connection(hci_con_handle_t acl) { m_sco_rel_cnt++; m_sco_rel_acl = acl; return ERROR_CODE_SUCCESS; }
uint8_t hfp_ag_deactivate_voice_recognition(hci_con_handle_t acl) { m_vr_deact_cnt++; m_vr_deact_acl = acl; return ERROR_CODE_SUCCESS; }
void hfp_ag_outgoing_call_initiated(void) { m_call_init_cnt++; }
void hfp_ag_outgoing_call_established(void) { m_call_est_cnt++; }
void hfp_ag_terminate_call(void) { m_call_term_cnt++; }
uint8_t hfp_ag_send_unsolicited_result_code(hci_con_handle_t acl, const char *code) {
	if (m_unsol_cnt < 16) {
		m_unsol_acl[m_unsol_cnt] = acl;
		snprintf(m_unsol_str[m_unsol_cnt], sizeof(m_unsol_str[0]), "%s", code ? code : "");
	}
	m_unsol_cnt++;
	return ERROR_CODE_SUCCESS;
}
uint8_t hfp_ag_set_speaker_gain(hci_con_handle_t acl, int gain) {
	m_spk_gain_cnt++; m_spk_gain_acl = acl; m_spk_gain_val = gain;
	return ERROR_CODE_SUCCESS;
}
uint8_t hid_host_accept_connection(uint16_t cid, hid_protocol_mode_t m) { (void)cid; (void)m; return ERROR_CODE_SUCCESS; }
uint8_t hid_host_decline_connection(uint16_t cid) { (void)cid; return ERROR_CODE_SUCCESS; }
const uint8_t *hid_descriptor_storage_get_descriptor_data(uint16_t cid) { (void)cid; return NULL; }
uint16_t hid_descriptor_storage_get_descriptor_len(uint16_t cid) { (void)cid; return 0; }
void gatt_client_stop_listening_for_characteristic_value_updates(gatt_client_notification_t *n) { (void)n; }
uint8_t gatt_client_get_mtu(hci_con_handle_t h, uint16_t *m) { (void)h; (void)m; return ERROR_CODE_SUCCESS; }
uint8_t gatt_client_discover_characteristics_for_service_by_uuid128(btstack_packet_handler_t cb, hci_con_handle_t h, gatt_client_service_t *s, const uint8_t *u) {
	(void)cb;(void)h;(void)s;(void)u; return ERROR_CODE_SUCCESS;
}
void gatt_client_listen_for_characteristic_value_updates(gatt_client_notification_t *n, btstack_packet_handler_t cb, hci_con_handle_t h, gatt_client_characteristic_t *c) {
	(void)n;(void)cb;(void)h;(void)c;
}
uint8_t gatt_client_write_client_characteristic_configuration(btstack_packet_handler_t cb, hci_con_handle_t h, gatt_client_characteristic_t *c, uint16_t v) {
	(void)cb;(void)h;(void)c;(void)v; return ERROR_CODE_SUCCESS;
}
uint8_t gap_disconnect(hci_con_handle_t h) { (void)h; return ERROR_CODE_SUCCESS; }
uint16_t little_endian_read_16(const uint8_t *buf, int pos) {
	return (uint16_t)buf[pos] | ((uint16_t)buf[pos + 1] << 8);
}
void little_endian_store_16(uint8_t *buf, uint16_t pos, uint16_t val) {
	buf[pos] = (uint8_t)(val & 0xff);
	buf[pos + 1] = (uint8_t)(val >> 8);
}
void reverse_bytes(const uint8_t *src, uint8_t *dst, int len) {
	for (int i = 0; i < len; i++) dst[len - 1 - i] = src[i];
}
void gatt_client_deserialize_service(const uint8_t *p, int o, gatt_client_service_t *s) {
	(void)p; (void)o; memset(s, 0, sizeof(*s));
}
void gatt_client_deserialize_characteristic(const uint8_t *p, int o, gatt_client_characteristic_t *c) {
	(void)p; (void)o; memset(c, 0, sizeof(*c));
}

/* ---- Synthetic BTstack event builders ---- */
static void send_sco_established(hci_con_handle_t acl, uint8_t status, hci_con_handle_t sco, uint8_t codec) {
	uint8_t p[24] = {0};
	p[0] = HCI_EVENT_HFP_META; p[1] = 20; p[2] = HFP_SUBEVENT_AUDIO_CONNECTION_ESTABLISHED;
	little_endian_store_16(p, 3, acl);
	p[5] = status;
	little_endian_store_16(p, 6, sco);
	p[14] = codec;
	btd_hfp_handler(HCI_EVENT_PACKET, 0, p, sizeof(p));
}
static void send_sco_released(hci_con_handle_t acl, hci_con_handle_t sco) {
	uint8_t p[8] = {0};
	p[0] = HCI_EVENT_HFP_META; p[1] = 5; p[2] = HFP_SUBEVENT_AUDIO_CONNECTION_RELEASED;
	little_endian_store_16(p, 3, acl);
	little_endian_store_16(p, 5, sco);
	btd_hfp_handler(HCI_EVENT_PACKET, 0, p, sizeof(p));
}
static void send_hfp_slc_released(hci_con_handle_t acl) {
	uint8_t p[6] = {0};
	p[0] = HCI_EVENT_HFP_META; p[1] = 3; p[2] = HFP_SUBEVENT_SERVICE_LEVEL_CONNECTION_RELEASED;
	little_endian_store_16(p, 3, acl);
	btd_hfp_handler(HCI_EVENT_PACKET, 0, p, sizeof(p));
}
static void send_hfp_spk_vol(hci_con_handle_t acl, uint8_t gain) {
	uint8_t p[6] = {0};
	p[0] = HCI_EVENT_HFP_META; p[1] = 3; p[2] = HFP_SUBEVENT_SPEAKER_VOLUME;
	little_endian_store_16(p, 3, acl);
	p[5] = gain;
	btd_hfp_handler(HCI_EVENT_PACKET, 0, p, sizeof(p));
}
static void send_vra(hci_con_handle_t acl, int active) {
	uint8_t p[8] = {0};
	p[0] = HCI_EVENT_HFP_META; p[1] = 4;
	p[2] = active ? HFP_SUBEVENT_VOICE_RECOGNITION_ACTIVATED : HFP_SUBEVENT_VOICE_RECOGNITION_DEACTIVATED;
	little_endian_store_16(p, 3, acl);
	btd_hfp_handler(HCI_EVENT_PACKET, 0, p, sizeof(p));
}
static void send_avrcp_op(uint16_t cid, uint8_t op, uint8_t pressed) {
	uint8_t p[10] = {0};
	p[0] = HCI_EVENT_AVRCP_META; p[1] = 6; p[2] = AVRCP_SUBEVENT_OPERATION;
	little_endian_store_16(p, 3, cid);
	p[5] = op; p[6] = pressed;
	btd_avrcp_target_handler(HCI_EVENT_PACKET, 0, p, sizeof(p));
}
static void send_avrcp_vol(uint16_t cid, uint8_t vol) {
	uint8_t p[8] = {0};
	p[0] = HCI_EVENT_AVRCP_META; p[1] = 5; p[2] = AVRCP_SUBEVENT_NOTIFICATION_VOLUME_CHANGED;
	little_endian_store_16(p, 3, cid);
	p[6] = vol;
	btd_avrcp_controller_handler(HCI_EVENT_PACKET, 0, p, sizeof(p));
}
static void send_a2dp_suspended(uint16_t cid, uint8_t seid) {
	uint8_t p[8] = {0};
	p[0] = HCI_EVENT_A2DP_META; p[1] = 4; p[2] = A2DP_SUBEVENT_STREAM_SUSPENDED;
	little_endian_store_16(p, 3, cid);
	p[5] = seid;
	btd_a2dp_handler(HCI_EVENT_PACKET, 0, p, sizeof(p));
}

static int failed = 0;
#define CHECK(name, cond) do { \
	if (cond) printf("ok   %s\n", (name)); \
	else { printf("FAIL %s\n", (name)); failed++; } \
} while (0)

int main(void) {
	/* 1. Single-HFP SCO establish with want_call=1 uses call SM and cleans up on release */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_want_call = 1;
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	CHECK("single-HFP SCO establish activates +CIEV call=1 via call SM",
	      g_sco_slot == 1 && g_sco_call_mode == 1 && g_sco_call_slot == 1 &&
	      m_call_init_cnt == 1 && m_call_est_cnt == 1 && m_unsol_cnt == 0 &&
	      has_event("event sco open 1 2"));
	send_sco_released(0x0011, 0x0101);
	CHECK("single-HFP SCO release terminates call SM cleanly",
	      g_sco_slot == 0 && g_sco_call_mode == 0 && g_sco_call_slot == 0 &&
	      m_call_term_cnt == 1 && has_event("event sco closed 1"));

	/* 2. nocall opt-out skips +CIEV completely */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_want_call = 0;
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	CHECK("nocall skips +CIEV call signalling",
	      g_sco_slot == 1 && g_sco_call_mode == 0 && m_call_init_cnt == 0 && m_unsol_cnt == 0);

	/* 3. Dual-HFP SCO establish on slot 2 targets only slot 2 ACL with +CIEV:2,1 / +CIEV:2,0 */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	setup_slot(2, 0x0022, 0x102, 0x202);
	g_sco_want_call = 1;
	send_sco_established(0x0022, ERROR_CODE_SUCCESS, 0x0102, HFP_CODEC_MSBC);
	CHECK("dual-HFP SCO establish sends per-ACL +CIEV:2,1 to slot 2 only",
	      g_sco_slot == 2 && g_sco_call_mode == 2 && g_sco_call_slot == 2 &&
	      m_call_init_cnt == 0 && m_unsol_cnt == 1 && m_unsol_acl[0] == 0x0022 &&
	      strcmp(m_unsol_str[0], "\r\n+CIEV:2,1\r\n") == 0);
	send_sco_released(0x0022, 0x0102);
	CHECK("dual-HFP SCO release sends per-ACL +CIEV:2,0 to slot 2 without global terminate",
	      g_sco_slot == 0 && g_sco_call_mode == 0 && m_call_term_cnt == 0 &&
	      m_unsol_cnt == 2 && m_unsol_acl[1] == 0x0022 &&
	      strcmp(m_unsol_str[1], "\r\n+CIEV:2,0\r\n") == 0);

	/* 4. AT+VGS speaker volume updates call_vol, reported volume during SCO, and reverts after SCO */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_slots[0].vol = 64;
	g_sco_want_call = 1;
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	reset_mocks();
	send_hfp_spk_vol(0x0011, 12);
	CHECK("AT+VGS updates call_vol and broadcasts mapped 0..127 volume during SCO",
	      g_slots[0].call_vol == 12 && btd_slot_reported_vol(&g_slots[0]) == btd_gain15_to_vol127(12) &&
	      has_event("event headset 1 vol 102"));
	send_sco_released(0x0011, 0x0101);
	CHECK("reported volume reverts to A2DP AVRCP volume once SCO closes",
	      btd_slot_reported_vol(&g_slots[0]) == 64);

	/* 5. btd_slot_set_volume routes to HFP during SCO (no A2DP pip) and AVRCP when idle */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_slot = 1;
	btd_slot_set_volume(&g_slots[0], 110, 0, 2000);
	CHECK("volume command routes to HFP +VGS during SCO without A2DP pip",
	      m_spk_gain_cnt == 1 && m_spk_gain_acl == 0x0011 && m_spk_gain_val == btd_vol127_to_gain15(110) &&
	      m_avrcp_vol_cnt == 0 && m_pip_cnt == 0);
	reset_mocks();
	g_sco_slot = 0;
	btd_slot_set_volume(&g_slots[0], 96, 0, 2500);
	CHECK("volume command routes to AVRCP + idle pip when SCO is inactive",
	      m_avrcp_vol_cnt == 1 && m_avrcp_vol_cid == 0x201 && m_avrcp_vol_val == 96 &&
	      m_spk_gain_cnt == 0 && m_pip_cnt == 1 && m_pip_vol == 96);
	reset_mocks();
	btd_slot_set_volume(&g_slots[0], 88, 1, 2600);
	CHECK("volume quiet suppresses A2DP pip",
	      m_avrcp_vol_cnt == 1 && m_avrcp_vol_val == 88 && m_pip_cnt == 0);

	/* 6. AVRCP volume button & volume-changed notification route to HFP during SCO */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_slot = 1;
	g_slots[0].call_vol = 10;
	send_avrcp_op(0x201, AVRCP_OPERATION_ID_VOLUME_UP, 1);
	CHECK("AVRCP VOLUME_UP steps HFP speaker gain during SCO",
	      m_spk_gain_cnt == 1 && m_spk_gain_val == 11 && g_slots[0].call_vol == 11 && m_avrcp_vol_cnt == 0);
	reset_mocks();
	send_avrcp_vol(0x201, 42);
	CHECK("AVRCP volume notification syncs HFP speaker gain during SCO",
	      m_spk_gain_cnt == 1 && m_spk_gain_val == btd_vol127_to_gain15(42));
	reset_mocks();
	g_sco_slot = 0;
	g_slots[0].vol = 64;
	send_avrcp_op(0x201, AVRCP_OPERATION_ID_VOLUME_DOWN, 1);
	CHECK("AVRCP VOLUME_DOWN steps AVRCP volume when SCO idle",
	      m_avrcp_vol_cnt == 1 && m_avrcp_vol_val == 56 && m_spk_gain_cnt == 0);

	/* 7. AT+CHUP interception in single-HFP, dual-HFP, and idle states */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_slot = 1; g_sco_call_mode = 1; g_sco_call_slot = 1;
	bool pass1 = btd_hfp_call_sm_handler(HFP_AG_TERMINATE_CALL_BY_HF);
	CHECK("AT+CHUP intercepted in single-HFP call (emits event media 1 play, returns false)",
	      pass1 == false && has_event("event media 1 play"));
	reset_mocks();
	g_sco_slot = 2; g_sco_call_mode = 2; g_sco_call_slot = 2;
	bool pass2 = btd_hfp_call_sm_handler(HFP_AG_TERMINATE_CALL_BY_HF);
	CHECK("AT+CHUP intercepted in dual-HFP call (emits event media 2 play, returns false)",
	      pass2 == false && has_event("event media 2 play"));
	reset_mocks();
	g_sco_slot = 0; g_sco_call_mode = 0;
	bool pass3 = btd_hfp_call_sm_handler(HFP_AG_TERMINATE_CALL_BY_HF);
	CHECK("AT+CHUP passes through when SCO is idle",
	      pass3 == true && m_nevents == 0);

	/* 8. VRA close race: AUDIO_CONNECTION_RELEASED before VOICE_RECOGNITION_DEACTIVATED emits no phantom button */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	send_vra(0x0011, 1);
	g_sco_want_call = 1;
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	reset_mocks();
	btd_mic_close_internal("cmd");
	send_sco_released(0x0011, 0x0101);
	send_vra(0x0011, 0);
	CHECK("AG-initiated SCO close suppresses phantom voice button even if SCO releases before VRA_DEACTIVATED",
	      !has_event("event button") && g_slots[0].vra_active == 0 && g_slots[0].vra_closing == 0 &&
	      m_vr_deact_cnt == 1 && m_sco_rel_cnt == 1);

	/* 9. Remote AT+BVRA=0 from headset without AG close still emits event button voice */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	send_vra(0x0011, 1);
	reset_mocks();
	send_vra(0x0011, 0);
	CHECK("remote headset AT+BVRA=0 broadcasts event button 1 voice",
	      has_event("event button 1 voice") && g_slots[0].vra_active == 0);

	/* 10. Cancel while SCO opening releases immediately on establish without activating call */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_want_slot = 1; g_sco_want_call = 1;
	btd_maybe_open_sco();
	btd_mic_close_internal("client disconnected");
	reset_mocks();
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	CHECK("SCO established after cancel releases immediately with no call=1 or sco open event",
	      m_sco_rel_cnt == 1 && m_vr_deact_cnt == 1 && m_call_init_cnt == 0 && !has_event("event sco open"));

	/* 11. A2DP pauses before SCO open and resumes after SCO release */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_slots[0].a2dp_streaming = 1;
	g_sco_want_slot = 1; g_sco_want_call = 1;
	btd_maybe_open_sco();
	CHECK("maybe_open_sco pauses active A2DP before opening SCO",
	      m_a2dp_pause_cnt == 1 && m_sco_est_cnt == 0 && g_slots[0].a2dp_pausing == 1);
	send_a2dp_suspended(0x101, 1);
	CHECK("A2DP suspend completion triggers SCO establish",
	      m_sco_est_cnt == 1 && m_sco_est_acl == 0x0011 && g_sco_opening_slot == 1);
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	m_slot_has_audio_val = 1;
	m_a2dp_resume_cnt = 0;
	send_sco_released(0x0011, 0x0101);
	CHECK("SCO release resumes A2DP streaming when audio is queued",
	      m_a2dp_resume_cnt == 1 && g_slots[0].a2dp_paused_for_sco == 0);

	/* 12. HFP SLC disconnect mid-SCO tears down active call cleanly */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_want_call = 1;
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	reset_mocks();
	send_hfp_slc_released(0x0011);
	CHECK("HFP SLC release mid-SCO ends call SM and broadcasts sco closed",
	      g_sco_slot == 0 && g_sco_call_mode == 0 && m_call_term_cnt == 1 && has_event("event sco closed 1"));

	/* 13. mic close keep holds SCO for 2 s and releases on timeout ("kept, not taken") */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_want_call = 1;
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	reset_mocks();
	btd_mic_close_keep(1000);
	btd_mic_keep_tick(2500);
	CHECK("mic close keep holds SCO and active call within 2 s window",
	      g_sco_keep_until == 3000 && g_sco_slot == 1 && m_sco_rel_cnt == 0 && m_call_term_cnt == 0 && m_a2dp_resume_cnt == 0);
	btd_mic_keep_tick(3000);
	CHECK("mic close keep releases SCO after 2 s when no next opener arrives",
	      g_sco_keep_until == 0 && m_sco_rel_cnt == 1 && m_call_term_cnt == 1);

	/* 14. mic open cancels keep window without tearing down SCO */
	reset_all();
	setup_slot(1, 0x0011, 0x101, 0x201);
	g_sco_want_call = 1;
	send_sco_established(0x0011, ERROR_CODE_SUCCESS, 0x0101, HFP_CODEC_MSBC);
	reset_mocks();
	btd_mic_close_keep(5000);
	g_sco_keep_until = 0;   /* simulates mic open taking over before deadline */
	btd_mic_keep_tick(8000);
	CHECK("cancelling keep on mic open leaves SCO and call intact past deadline",
	      g_sco_slot == 1 && m_sco_rel_cnt == 0 && m_call_term_cnt == 0);

	/* 15. btd_mic_open_parse and btd_swap_slot_id */
	int sid = -1, wide = -1, hold = -1, call = -1;
	btd_mic_open_parse(" 2 narrow hold nocall", &sid, &wide, &hold, &call);
	CHECK("mic open parser handles slot, narrow, hold, nocall",
	      sid == 2 && wide == 0 && hold == 1 && call == 0);
	btd_mic_open_parse("", &sid, &wide, &hold, &call);
	CHECK("mic open parser defaults to auto slot, wide, no hold, call=1",
	      sid == 0 && wide == 1 && hold == 0 && call == 1);
	CHECK("btd_swap_slot_id swaps 1<->2 and leaves 0 unchanged",
	      btd_swap_slot_id(0) == 0 && btd_swap_slot_id(1) == 2 && btd_swap_slot_id(2) == 1);

	/* 16. HFP_SUBEVENT_AT_MESSAGE_RECEIVED logs button AT commands and pauses A2DP on AT+BVRA=1 before SCO */
	reset_all();
	setup_slot(1, 0x0011, 0x0021, 0x0031);
	g_slots[0].a2dp_streaming = 1;
	{
		uint8_t atp[64] = {0};
		const char *c1 = "AT+BVRA=1\r";
		size_t l1 = strlen(c1);
		atp[0] = HCI_EVENT_HFP_META; atp[1] = (uint8_t)(3 + l1 + 1); atp[2] = HFP_SUBEVENT_AT_MESSAGE_RECEIVED;
		little_endian_store_16(atp, 3, 0x0011);
		memcpy(&atp[5], c1, l1 + 1);
		btd_hfp_handler(HCI_EVENT_PACKET, 0, atp, (uint16_t)(5 + l1 + 1));
	}
	CHECK("AT+BVRA=1 pauses A2DP immediately before VOICE_RECOGNITION_ACTIVATED and logs AT command",
	      m_a2dp_pause_cnt == 1 && g_slots[0].a2dp_paused_for_sco == 1 && g_slots[0].a2dp_pausing == 1 &&
	      has_log("slot 1: HFP AT: AT+BVRA=1"));
	{
		uint8_t vrp[8] = {HCI_EVENT_HFP_META, 4, HFP_SUBEVENT_VOICE_RECOGNITION_ACTIVATED, 0, 0, 0};
		little_endian_store_16(vrp, 3, 0x0011);
		btd_hfp_handler(HCI_EVENT_PACKET, 0, vrp, sizeof(vrp));
	}
	CHECK("subsequent VOICE_RECOGNITION_ACTIVATED does not double-pause A2DP",
	      m_a2dp_pause_cnt == 1 && has_event("event button 1 voice"));
	reset_mocks();
	g_slots[0].a2dp_pausing = 0;
	{
		uint8_t atp[64] = {0};
		const char *c2 = "AT+CHUP\r";
		size_t l2 = strlen(c2);
		atp[0] = HCI_EVENT_HFP_META; atp[1] = (uint8_t)(3 + l2 + 1); atp[2] = HFP_SUBEVENT_AT_MESSAGE_RECEIVED;
		little_endian_store_16(atp, 3, 0x0011);
		memcpy(&atp[5], c2, l2 + 1);
		btd_hfp_handler(HCI_EVENT_PACKET, 0, atp, (uint16_t)(5 + l2 + 1));
	}
	CHECK("AT+CHUP logs incoming button command without pausing A2DP",
	      m_a2dp_pause_cnt == 0 && has_log("slot 1: HFP AT: AT+CHUP"));

	printf("btd-profiles-test: %s\n", failed ? "FAILED" : "ok");
	return failed ? 1 : 0;
}
"""


def main():
    if not os.path.isdir(os.path.join(BT_SRC, "src")):
        print(f"FAIL BTstack sources missing under {BT_SRC} (run build.sh --host first)")
        sys.exit(1)
    with tempfile.TemporaryDirectory(prefix="btd-prof-") as tmp:
        hpath = os.path.join(tmp, "harness.c")
        exe = os.path.join(tmp, "btd_profiles_test")
        with open(hpath, "w") as f:
            f.write(HARNESS_C)
        cmd = [
            "cc", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            f"-I{DAEMONS}",
            f"-I{BT_SRC}/src",
            f"-I{BT_SRC}/platform/posix",
            f"-I{BT_SRC}/3rd-party/bluedroid/encoder/include",
            f"-I{BT_SRC}/3rd-party/bluedroid/decoder/include",
            hpath,
            os.path.join(DAEMONS, "btd_profiles.c"),
            "-o", exe,
        ]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            print("FAIL compile btd-profiles-test:")
            print(r.stderr)
            sys.exit(1)
        run = subprocess.run([exe], capture_output=True, text=True)
        sys.stdout.write(run.stdout)
        if run.stderr:
            sys.stderr.write(run.stderr)
        sys.exit(run.returncode)


if __name__ == "__main__":
    main()
