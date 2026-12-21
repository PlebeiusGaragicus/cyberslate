/*
 * btd_profiles.c — Bluetooth Classic & BLE profile handlers for cyberslate-btd:
 *   - A2DP Source stream lifecycle & SBC codec negotiation
 *   - AVRCP Target & Controller (media buttons, absolute volume, SCO call-gain sync)
 *   - HFP Audio Gateway (SLC, eSCO, active call state +CIEV:2,1 for single & dual headset,
 *     AT+CHUP interception, VRA lifecycle, speaker/mic gain +VGS, Apple battery AT+IPHONEACCEV)
 *   - HID Host + Linux /dev/uhid keyboard bridge
 *   - BLE GATT Client bridge (used by cyberslate-bitchat)
 */
#include "btd_int.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/uhid.h>
#endif

#ifdef __linux__
static int g_uhid_fd = -1;
#endif

/* ---- Volume mapping & routing (A2DP 0..127 <-> HFP +VGS 0..15) ------------------------------------------------- */
int btd_gain15_to_vol127(int gain) {
	if (gain <= 0) return 0;
	if (gain >= 15) return 127;
	return (gain * 127 + 7) / 15;
}

int btd_vol127_to_gain15(int vol) {
	if (vol <= 0) return 0;
	if (vol >= 127) return 15;
	return (vol * 15 + 63) / 127;
}

int btd_slot_reported_vol(const Slot *s) {
	if (g_sco_slot == s->slot_id && s->call_vol >= 0)
		return btd_gain15_to_vol127(s->call_vol);
	return s->vol;
}

void btd_slot_set_call_gain(Slot *s, int gain, const char *why) {
	if (!s || !s->hfp_connected || s->hfp_acl == HCI_CON_HANDLE_INVALID) return;
	if (gain < 0) gain = 0;
	if (gain > 15) gain = 15;
	s->call_vol = gain;
	btd_log("slot %d: set HFP speaker gain %d/15 (%s)", s->slot_id, gain, why);
	hfp_ag_set_speaker_gain(s->hfp_acl, gain);
	if (g_sco_slot == s->slot_id) {
		btd_broadcast("event headset %d vol %d", s->slot_id, btd_gain15_to_vol127(gain));
		btd_emit_slot_event(s);
	}
}

void btd_slot_set_volume(Slot *s, int vol, int quiet, uint32_t now_ms) {
	if (!s || vol < 0 || vol > 127) return;
	if (g_sco_slot == s->slot_id && s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID) {
		btd_slot_set_call_gain(s, btd_vol127_to_gain15(vol), "cmd");
	} else if (s->avrcp_connected && s->avrcp_cid) {
		s->vol = vol;
		avrcp_controller_set_absolute_volume(s->avrcp_cid, (uint8_t)vol);
		btd_emit_slot_event(s);
		if (!quiet) btd_slot_queue_vol_pip(s, vol, now_ms);
	}
}

/* ---- SCO & HFP active-call state management --------------------------------------------------------------------- */
void btd_sco_reset_state(void) {
	g_sco_slot = 0;
	g_sco_want_slot = 0;
	g_sco_opening_slot = 0;
	g_sco_cancel_pending = 0;
	g_sco_want_call = 0;
	g_sco_call_mode = 0;
	g_sco_call_slot = 0;
	g_sco_closing = 0;
	g_sco_keep_until = 0;
}

void btd_resume_a2dp_after_sco(void) {
	uint32_t now_ms = btstack_run_loop_get_time_ms();
	for (int i = 0; i < MAX_SLOTS; i++) {
		g_slots[i].a2dp_paused_for_sco = 0;
		if (g_slots[i].active && g_slots[i].a2dp_stream_open &&
		    btd_slot_has_audio(&g_slots[i])) {
			btd_slot_ensure_streaming(&g_slots[i], now_ms);
		}
	}
}

void btd_maybe_open_sco(void) {
	if (!g_sco_want_slot || g_sco_slot) return;
	Slot *s = &g_slots[g_sco_want_slot - 1];
	if (!s->active) {
		g_sco_want_slot = 0;
		g_sco_opening_slot = 0;
		g_sco_cancel_pending = 0;
		g_sco_want_call = 0;
		btd_broadcast("event sco err not_connected");
		btd_resume_a2dp_after_sco();
		return;
	}
	if (!s->hfp_connected || s->hfp_acl == HCI_CON_HANDLE_INVALID) {
		/* If A2DP is up on a headset whose HFP SLC hasn't completed yet (or failed an earlier SDP collision),
		 * recover HFP SLC on demand and wait for HFP_SUBEVENT_SERVICE_LEVEL_CONNECTION_ESTABLISHED. */
		if (s->a2dp_sig_open) {
			if (!s->hfp_connecting) {
				s->hfp_connecting = 1;
				s->hfp_retry_at_ms = 0;
				uint8_t st = hfp_ag_establish_service_level_connection(s->addr);
				btd_log("slot %d: on-demand HFP SLC for SCO -> 0x%02x", s->slot_id, st);
				if (st != ERROR_CODE_SUCCESS && st != ERROR_CODE_COMMAND_DISALLOWED) {
					s->hfp_connecting = 0;
				} else {
					g_sco_opening_ms = btstack_run_loop_get_time_ms();
					return;
				}
			} else {
				return;
			}
		}
		g_sco_want_slot = 0;
		g_sco_opening_slot = 0;
		g_sco_cancel_pending = 0;
		g_sco_want_call = 0;
		btd_broadcast("event sco err not_connected");
		btd_resume_a2dp_after_sco();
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
		g_sco_want_call = 0;
		btd_broadcast("event sco err status=0x%02x", st);
		btd_resume_a2dp_after_sco();
	}
}

bool btd_hfp_call_sm_handler(hfp_ag_call_event_t event) {
	if (event == HFP_AG_TERMINATE_CALL_BY_HF && g_sco_slot && g_sco_call_mode) {
		int sid = g_sco_slot;
		btd_log("slot %d: headset call button (AT+CHUP)", sid);
		btd_broadcast("event media %d play", sid);
		return false;   /* keep SCO + call=1 up; app decides pause/resume, stop playback, PTT, or end call */
	}
	return true;
}

/* Signal active HFP call state (+CIEV:2,1) so headsets route hardware volume buttons to SCO gain (AT+VGS).
 * Single-HFP uses BTstack's call SM (keeping AT+CIND?/AT+CLCC consistent); dual-HFP targets only the active SCO
 * slot via per-ACL unsolicited +CIEV:2,1 so BTstack's global call SM never disturbs the other headset's HFP link. */
void btd_sco_call_begin(Slot *s) {
	if (!s || g_sco_call_mode || !s->hfp_connected || s->hfp_acl == HCI_CON_HANDLE_INVALID) return;
	int nhfp = (g_slots[0].hfp_connected ? 1 : 0) + (g_slots[1].hfp_connected ? 1 : 0);
	if (nhfp == 1) {
		hfp_ag_outgoing_call_initiated();
		hfp_ag_outgoing_call_established();
		g_sco_call_mode = 1;
		g_sco_call_slot = s->slot_id;
		btd_log("slot %d: HFP call active (+CIEV call=1)", s->slot_id);
	} else {
		uint8_t st = hfp_ag_send_unsolicited_result_code(s->hfp_acl, "\r\n+CIEV:2,1\r\n");
		if (st == ERROR_CODE_SUCCESS) {
			g_sco_call_mode = 2;
			g_sco_call_slot = s->slot_id;
			btd_log("slot %d: HFP call active (+CIEV:2,1, dual-HFP)", s->slot_id);
		} else {
			btd_log("slot %d: dual-HFP +CIEV:2,1 failed (0x%02x)", s->slot_id, st);
		}
	}
}

void btd_sco_call_end(void) {
	int mode = g_sco_call_mode;
	int sid = g_sco_call_slot;
	g_sco_call_mode = 0;
	g_sco_call_slot = 0;
	if (mode == 1) {
		hfp_ag_terminate_call();
	} else if (mode == 2 && (sid == 1 || sid == 2)) {
		Slot *s = &g_slots[sid - 1];
		if (s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID) {
			hfp_ag_send_unsolicited_result_code(s->hfp_acl, "\r\n+CIEV:2,0\r\n");
			btd_log("slot %d: HFP call ended (+CIEV:2,0, dual-HFP)", sid);
		}
	}
}

void btd_mic_close_internal(const char *why) {
	int had_opening = g_sco_opening_slot;
	g_sco_want_slot = 0;
	g_sco_want_call = 0;
	g_sco_keep_until = 0;
	if (g_sco_slot && g_slots[g_sco_slot - 1].hfp_acl != HCI_CON_HANDLE_INVALID) {
		Slot *s = &g_slots[g_sco_slot - 1];
		hci_con_handle_t acl = s->hfp_acl;
		g_sco_cancel_pending = 0;
		g_sco_closing = 1;
		btd_log("slot %d: releasing SCO (%s)", g_sco_slot, why);
		btd_sco_call_end();
		if (s->vra_active) s->vra_closing = 1;
		hfp_ag_release_audio_connection(acl);
		hfp_ag_deactivate_voice_recognition(acl);
	} else if (had_opening) {
		g_sco_cancel_pending = 1;
		btd_log("slot %d: SCO close while opening (%s); will release on establish", had_opening, why);
		btd_resume_a2dp_after_sco();
	} else {
		g_sco_cancel_pending = 0;
		btd_sco_call_end();
		btd_resume_a2dp_after_sco();
	}
}

void btd_mic_close_keep(uint32_t now_ms) {
	if (g_sco_slot && g_slots[g_sco_slot - 1].hfp_acl != HCI_CON_HANDLE_INVALID) {
		uint32_t until = now_ms + 2000u;
		g_sco_keep_until = until ? until : 1u;
		btd_log("slot %d: keeping SCO up to 2 s for hand-over", g_sco_slot);
	} else {
		btd_mic_close_internal("cmd keep");
	}
}

void btd_mic_keep_tick(uint32_t now_ms) {
	if (!g_sco_keep_until) return;
	if ((int32_t)(now_ms - g_sco_keep_until) >= 0) {
		g_sco_keep_until = 0;
		if (g_sco_slot) btd_mic_close_internal("kept, not taken");
	}
}

void btd_mic_open_parse(const char *args, int *sid, int *want_wide, int *want_hold, int *want_call) {
	int s = 0, wide = 1, hold = 0, call = 1;
	char argcopy[128];
	snprintf(argcopy, sizeof(argcopy), "%s", args ? args : "");
	char *save = NULL;
	for (char *tok = strtok_r(argcopy, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) {
		if (!strcmp(tok, "1") || !strcmp(tok, "2")) s = tok[0] - '0';
		else if (!strcmp(tok, "0")) s = 0;
		else if (!strcmp(tok, "wide")) wide = 1;
		else if (!strcmp(tok, "narrow")) wide = 0;
		else if (!strcmp(tok, "hold")) hold = 1;
		else if (!strcmp(tok, "nocall")) call = 0;
		else if (!strcmp(tok, "call")) call = 1;
	}
	if (sid) *sid = s;
	if (want_wide) *want_wide = wide;
	if (want_hold) *want_hold = hold;
	if (want_call) *want_call = call;
}

int btd_swap_slot_id(int id) {
	return id == 1 ? 2 : id == 2 ? 1 : id;
}

/* ---- Linux /dev/uhid Keyboard Bridge ---------------------------------------------------------------------------- */
void btd_uhid_destroy(void) {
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
	btd_uhid_destroy();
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
		btd_broadcast("event headset %d batt %d %d", s->slot_id, s->batt, s->batt_chg);
		btd_emit_slot_event(s);
	}
}

/* ---- A2DP Source Handler ---------------------------------------------------------------------------------------- */
void btd_a2dp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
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
		btd_addr_fmt(addr, astr, sizeof(astr));
		Slot *s = btd_slot_by_addr(addr);
		if (st != ERROR_CODE_SUCCESS) {
			btd_log("A2DP signaling failed for %s (status=0x%02x)", astr, st);
			if (s && !s->hfp_connected) { btd_slot_reset(s); btd_emit_slot_event(s); btd_emit_state_event(); }
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (g_conn_q[i].active && g_conn_q[i].in_flight && btd_addr_eq(g_conn_q[i].addr, addr))
					memset(&g_conn_q[i], 0, sizeof(g_conn_q[i]));
			}
			btd_conn_queue_pump(btstack_run_loop_get_time_ms());
			break;
		}
		if (!s && !btd_find_paired(addr) && !btd_pair_allowed(addr)) {
			btd_log("A2DP from %s dropped: not paired, no pairing asked for", astr);
			a2dp_source_disconnect(cid);
			break;
		}
		if (!s) s = btd_slot_assign(addr, 0);
		s->a2dp_cid = cid;
		s->a2dp_sig_open = 1;
		s->a2dp_sig_at_ms = btstack_run_loop_get_time_ms();
		s->a2dp_stream_nudged = 0;
		btd_upsert_paired(addr, s->name, s->cod, 0);
		btd_state_save();
		btd_log("slot %d: A2DP signaling established (%s, cid=0x%04x)", s->slot_id, astr, cid);
		btd_emit_slot_event(s);
		btd_emit_state_event();
		if (!s->avrcp_connected && !s->avrcp_cid) avrcp_connect(addr, &s->avrcp_cid);
		if (!s->hfp_connected && !s->hfp_connecting) {
			/* Stagger HFP SLC slightly past A2DP stream + AVRCP SDP setup so headsets like Shokz OpenRun
			 * do not reject concurrent L2CAP/SDP requests with 0x0d (Refused - no resources). */
			uint32_t t = btstack_run_loop_get_time_ms() + 650u;
			s->hfp_retries = 0;
			s->hfp_retry_at_ms = t ? t : 1u;
		}
		break;
	}
	case A2DP_SUBEVENT_SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION: {
		uint16_t cid = a2dp_subevent_signaling_media_codec_sbc_configuration_get_a2dp_cid(packet);
		Slot *s = btd_slot_by_a2dp_cid(cid);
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
		Slot *s = btd_slot_by_a2dp_cid(cid);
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
		btd_emit_slot_event(s);
		if (btd_slot_has_audio(s))
			btd_slot_ensure_streaming(s, btstack_run_loop_get_time_ms());
		btd_conn_queue_pump(btstack_run_loop_get_time_ms());
		break;
	}
	case A2DP_SUBEVENT_STREAM_STARTED: {
		uint16_t cid = a2dp_subevent_stream_started_get_a2dp_cid(packet);
		Slot *s = btd_slot_by_a2dp_cid(cid);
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
		btd_slot_set_avrcp_playing(s, btd_ring_avail(s) > 0 || s->tone_frames_left > 0);
		btd_log("slot %d: A2DP stream started", s->slot_id);
		break;
	}
	case A2DP_SUBEVENT_STREAMING_CAN_SEND_MEDIA_PACKET_NOW: {
		uint16_t cid = a2dp_subevent_streaming_can_send_media_packet_now_get_a2dp_cid(packet);
		Slot *s = btd_slot_by_a2dp_cid(cid);
		if (s) btd_slot_send_media_packet(s);
		break;
	}
	case A2DP_SUBEVENT_STREAM_SUSPENDED:
	case A2DP_SUBEVENT_STREAM_STOPPED: {
		uint16_t cid = (sub == A2DP_SUBEVENT_STREAM_SUSPENDED)
			       ? a2dp_subevent_stream_suspended_get_a2dp_cid(packet)
			       : a2dp_subevent_stream_stopped_get_a2dp_cid(packet);
		Slot *s = btd_slot_by_a2dp_cid(cid);
		if (!s) break;
		s->a2dp_streaming = 0;
		s->a2dp_starting = 0;
		s->a2dp_pausing = 0;
		s->sbc_ready_to_send = 0;
		s->sbc_storage_count = 0;
		btd_slot_set_avrcp_playing(s, 0);
		btd_log("slot %d: A2DP stream %s", s->slot_id, sub == A2DP_SUBEVENT_STREAM_SUSPENDED ? "suspended" : "stopped");
		if (g_sco_want_slot) btd_maybe_open_sco();
		else if (btd_slot_has_audio(s))
			btd_slot_ensure_streaming(s, btstack_run_loop_get_time_ms());
		break;
	}
	case A2DP_SUBEVENT_COMMAND_REJECTED: {
		uint16_t cid = a2dp_subevent_command_rejected_get_a2dp_cid(packet);
		uint8_t sig  = a2dp_subevent_command_rejected_get_signal_identifier(packet);
		Slot *s = btd_slot_by_a2dp_cid(cid);
		if (!s) break;
		btd_log("slot %d: A2DP command rejected (sig=0x%02x)", s->slot_id, sig);
		if (s->a2dp_starting) { s->a2dp_starting = 0; s->a2dp_start_fails++; }
		if (s->a2dp_pausing) {
			s->a2dp_pausing = 0;
			s->a2dp_streaming = 0;
			if (g_sco_want_slot) btd_maybe_open_sco();
		}
		break;
	}
	case A2DP_SUBEVENT_STREAM_RELEASED:
	case A2DP_SUBEVENT_SIGNALING_CONNECTION_RELEASED: {
		uint16_t cid = (sub == A2DP_SUBEVENT_STREAM_RELEASED)
			       ? a2dp_subevent_stream_released_get_a2dp_cid(packet)
			       : a2dp_subevent_signaling_connection_released_get_a2dp_cid(packet);
		Slot *s = btd_slot_by_a2dp_cid(cid);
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
			if (!s->hfp_connected) btd_slot_reset(s);
			btd_emit_slot_event(s);
			btd_emit_state_event();
		}
		if (was_pausing && g_sco_want_slot) btd_maybe_open_sco();
		break;
	}
	default:
		break;
	}
}

/* ---- AVRCP Handlers --------------------------------------------------------------------------------------------- */
void btd_avrcp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
	bd_addr_t addr;
	switch (hci_event_avrcp_meta_get_subevent_code(packet)) {
	case AVRCP_SUBEVENT_CONNECTION_ESTABLISHED: {
		uint8_t st = avrcp_subevent_connection_established_get_status(packet);
		uint16_t cid = avrcp_subevent_connection_established_get_avrcp_cid(packet);
		avrcp_subevent_connection_established_get_bd_addr(packet, addr);
		Slot *s = btd_slot_by_addr(addr);
		if (st != ERROR_CODE_SUCCESS) { if (s) s->avrcp_cid = 0; break; }
		if (!s) s = btd_slot_assign(addr, 0);
		s->avrcp_cid = cid;
		s->avrcp_connected = 1;
		s->avrcp_playing = -1;
		avrcp_target_support_event(cid, AVRCP_NOTIFICATION_EVENT_PLAYBACK_STATUS_CHANGED);
		avrcp_controller_enable_notification(cid, AVRCP_NOTIFICATION_EVENT_VOLUME_CHANGED);
		btd_slot_set_avrcp_playing(s, s->a2dp_streaming && (btd_ring_avail(s) > 0 || s->tone_frames_left > 0));
		btd_log("slot %d: AVRCP connected (cid=0x%04x)", s->slot_id, cid);
		break;
	}
	case AVRCP_SUBEVENT_CONNECTION_RELEASED: {
		uint16_t cid = avrcp_subevent_connection_released_get_avrcp_cid(packet);
		Slot *s = btd_slot_by_avrcp_cid(cid);
		if (s) { s->avrcp_connected = 0; s->avrcp_cid = 0; s->avrcp_playing = -1; }
		break;
	}
	default:
		break;
	}
}

void btd_avrcp_target_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
	if (hci_event_avrcp_meta_get_subevent_code(packet) != AVRCP_SUBEVENT_OPERATION) return;
	if (!avrcp_subevent_operation_get_button_pressed(packet)) return;   /* act on press only */
	uint16_t cid = avrcp_subevent_operation_get_avrcp_cid(packet);
	Slot *s = btd_slot_by_avrcp_cid(cid);
	int sid = s ? s->slot_id : 1;
	avrcp_operation_id_t op = (avrcp_operation_id_t)avrcp_subevent_operation_get_operation_id(packet);
	if (op == AVRCP_OPERATION_ID_VOLUME_UP || op == AVRCP_OPERATION_ID_VOLUME_DOWN) {
		int dir = (op == AVRCP_OPERATION_ID_VOLUME_UP) ? 1 : -1;
		btd_log("slot %d: AVRCP volume button %s (sco=%d call_vol=%d av_vol=%d)",
			sid, dir > 0 ? "up" : "down", g_sco_slot, s ? s->call_vol : -1, s ? s->vol : -1);
		if (s && g_sco_slot == s->slot_id && s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID) {
			int cur = s->call_vol >= 0 ? s->call_vol : (s->vol >= 0 ? btd_vol127_to_gain15(s->vol) : 10);
			btd_slot_set_call_gain(s, cur + dir, "avrcp-btn");
		} else if (s && s->avrcp_connected && s->avrcp_cid) {
			int cur = s->vol >= 0 ? s->vol : 64;
			int nv = cur + dir * 8;
			if (nv < 0) nv = 0;
			if (nv > 127) nv = 127;
			s->vol = nv;
			avrcp_controller_set_absolute_volume(s->avrcp_cid, (uint8_t)nv);
			btd_broadcast("event headset %d vol %d", s->slot_id, nv);
			btd_emit_slot_event(s);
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
		btd_broadcast("event media %d %s", sid, cmd);
	} else {
		btd_log("slot %d: AVRCP button op=0x%02x (sco=%d)", sid, (unsigned)op, g_sco_slot);
	}
}

void btd_avrcp_controller_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
	uint8_t sub = hci_event_avrcp_meta_get_subevent_code(packet);
	if (sub == AVRCP_SUBEVENT_NOTIFICATION_VOLUME_CHANGED) {
		uint16_t cid = avrcp_subevent_notification_volume_changed_get_avrcp_cid(packet);
		int vol = avrcp_subevent_notification_volume_changed_get_absolute_volume(packet);
		Slot *s = btd_slot_by_avrcp_cid(cid);
		if (s && vol >= 0 && vol <= 127) {
			s->vol = vol;
			btd_log("slot %d: AVRCP volume %d/127 (sco=%d)", s->slot_id, vol, g_sco_slot);
			if (g_sco_slot == s->slot_id && s->hfp_connected && s->hfp_acl != HCI_CON_HANDLE_INVALID) {
				int gain = btd_vol127_to_gain15(vol);
				if (gain != s->call_vol)
					btd_slot_set_call_gain(s, gain, "avrcp-sync");
			} else {
				btd_broadcast("event headset %d vol %d", s->slot_id, vol);
				btd_emit_slot_event(s);
			}
		}
	}
}

static void pause_a2dp_for_sco(void) {
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (g_slots[i].active && g_slots[i].a2dp_streaming && g_slots[i].a2dp_cid && !g_slots[i].a2dp_pausing) {
			g_slots[i].a2dp_paused_for_sco = 1;
			g_slots[i].a2dp_pausing = 1;
			g_slots[i].a2dp_pausing_ms = btstack_run_loop_get_time_ms();
			a2dp_source_pause_stream(g_slots[i].a2dp_cid, g_slots[i].local_seid);
		}
	}
}

static void hfp_log_at_cmd(const Slot *s, const char *cmd) {
	char clean[96];
	size_t n = 0;
	while (cmd[n] && n + 1 < sizeof(clean)) {
		unsigned char c = (unsigned char)cmd[n];
		if (c == '\r' || c == '\n') break;
		clean[n++] = (c >= 0x20 && c < 0x7f) ? (char)c : ' ';
	}
	clean[n] = 0;
	if (!clean[0]) return;
	if (strstr(clean, "BVRA") || strstr(clean, "CHUP") || strstr(clean, "BLDN") ||
	    strstr(clean, "BCC") || strstr(clean, "CKPD") || strstr(clean, "BTRH") ||
	    strstr(clean, "VTS") || !strncmp(clean, "ATA", 3) || !strncmp(clean, "ATD", 3)) {
		btd_log("slot %d: HFP AT: %s", s->slot_id, clean);
	}
}

/* ---- HFP Audio Gateway Handler ---------------------------------------------------------------------------------- */
void btd_hfp_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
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
		btd_addr_fmt(addr, astr, sizeof(astr));
		Slot *s = btd_slot_by_addr(addr);
		if (st != ERROR_CODE_SUCCESS) {
			btd_log("HFP SLC failed for %s (0x%02x)", astr, st);
			if (s) {
				s->hfp_connecting = 0;
				if (s->active && s->a2dp_sig_open && s->hfp_retries < 5) {
					s->hfp_retries++;
					uint32_t delay = 1200u * (uint32_t)s->hfp_retries;
					uint32_t next = btstack_run_loop_get_time_ms() + delay;
					s->hfp_retry_at_ms = next ? next : 1u;
					btd_log("slot %d: scheduling HFP SLC retry #%d in %u ms",
						s->slot_id, s->hfp_retries, (unsigned)delay);
				} else if (g_sco_want_slot == s->slot_id) {
					g_sco_want_slot = 0;
					g_sco_opening_slot = 0;
					g_sco_cancel_pending = 0;
					g_sco_want_call = 0;
					btd_broadcast("event sco err status=0x%02x", st);
					btd_resume_a2dp_after_sco();
				}
			}
			break;
		}
		if (!s) s = btd_slot_assign(addr, 0);
		s->hfp_acl = acl;
		s->hfp_connected = 1;
		s->hfp_connecting = 0;
		s->hfp_retries = 0;
		s->hfp_retry_at_ms = 0;
		s->hfp_codec = HFP_CODEC_CVSD;
		s->hfp_only_at_ms = btstack_run_loop_get_time_ms();
		s->hfp_a2dp_nudged = 0;
		btd_log("slot %d: HFP SLC established (%s, acl=0x%04x)", s->slot_id, astr, acl);
		btd_emit_slot_event(s);
		btd_emit_state_event();
		if (g_sco_want_slot == s->slot_id) btd_maybe_open_sco();
		break;
	}
	case HFP_SUBEVENT_SERVICE_LEVEL_CONNECTION_RELEASED: {
		hci_con_handle_t acl = hfp_subevent_service_level_connection_released_get_acl_handle(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		if (!s) break;
		s->hfp_connected = 0;
		s->hfp_connecting = 0;
		s->vra_active = 0;
		s->vra_closing = 0;
		s->hfp_acl = HCI_CON_HANDLE_INVALID;
		s->sco_handle = HCI_CON_HANDLE_INVALID;
		if (g_sco_slot == s->slot_id) {
			g_sco_slot = 0;
			g_sco_closing = 0;
			g_sco_keep_until = 0;
			g_sco_want_call = 0;
			btd_sco_call_end();
			btd_broadcast("event sco closed %d", s->slot_id);
		}
		if (g_sco_want_slot == s->slot_id) g_sco_want_slot = 0;
		if (g_sco_opening_slot == s->slot_id) { g_sco_opening_slot = 0; g_sco_cancel_pending = 0; }
		if (!s->a2dp_sig_open) btd_slot_reset(s);
		btd_log("slot %d: HFP SLC released", s->slot_id);
		btd_emit_slot_event(s);
		btd_emit_state_event();
		if (!g_sco_slot && !g_sco_want_slot && !g_sco_opening_slot) btd_resume_a2dp_after_sco();
		break;
	}
	case HFP_SUBEVENT_AUDIO_CONNECTION_ESTABLISHED: {
		uint8_t st = hfp_subevent_audio_connection_established_get_status(packet);
		hci_con_handle_t acl = hfp_subevent_audio_connection_established_get_acl_handle(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		g_sco_opening_slot = 0;
		if (!s) {
			g_sco_want_slot = 0;
			g_sco_cancel_pending = 0;
			g_sco_want_call = 0;
			btd_resume_a2dp_after_sco();
			break;
		}
		if (st != ERROR_CODE_SUCCESS) {
			g_sco_want_slot = 0;
			g_sco_cancel_pending = 0;
			g_sco_want_call = 0;
			btd_log("slot %d: SCO open failed (0x%02x)", s->slot_id, st);
			btd_broadcast("event sco err status=0x%02x", st);
			btd_resume_a2dp_after_sco();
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
		if (g_sco_want_call) btd_sco_call_begin(s);
		btd_broadcast("event sco open %d %d", s->slot_id, s->hfp_codec);
		btd_emit_slot_event(s);
		break;
	}
	case HFP_SUBEVENT_AUDIO_CONNECTION_RELEASED: {
		hci_con_handle_t acl = hfp_subevent_audio_connection_released_get_acl_handle(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		int sid = s ? s->slot_id : g_sco_slot;
		if (s) s->sco_handle = HCI_CON_HANDLE_INVALID;
		g_sco_slot = 0;
		g_sco_opening_slot = 0;
		g_sco_cancel_pending = 0;
		g_sco_keep_until = 0;
		if (g_sco_closing && s && s->vra_active) s->vra_closing = 1;
		g_sco_closing = 0;
		btd_sco_call_end();
		if (!g_sco_want_slot) g_sco_want_call = 0;
		btd_log("slot %d: SCO released", sid);
		btd_broadcast("event sco closed %d", sid);
		if (s) btd_emit_slot_event(s);
		if (g_sco_want_slot) {
			btd_maybe_open_sco();
		} else {
			btd_resume_a2dp_after_sco();
		}
		break;
	}
	case HFP_SUBEVENT_CALL_TERMINATED: {
		if (g_sco_call_mode == 1) {
			g_sco_call_mode = 0;
			g_sco_call_slot = 0;
		}
		btd_log("HFP call terminated");
		break;
	}
	case HFP_SUBEVENT_SPEAKER_VOLUME: {
		hci_con_handle_t acl = hfp_subevent_speaker_volume_get_acl_handle(packet);
		int gain = hfp_subevent_speaker_volume_get_gain(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		if (s && gain >= 0 && gain <= 15) {
			s->call_vol = gain;
			btd_log("slot %d: HFP speaker gain %d/15", s->slot_id, gain);
			if (g_sco_slot == s->slot_id) {
				btd_broadcast("event headset %d vol %d", s->slot_id, btd_gain15_to_vol127(gain));
				btd_emit_slot_event(s);
			}
		}
		break;
	}
	case HFP_SUBEVENT_MICROPHONE_VOLUME: {
		hci_con_handle_t acl = hfp_subevent_microphone_volume_get_acl_handle(packet);
		int gain = hfp_subevent_microphone_volume_get_gain(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		if (s) btd_log("slot %d: HFP mic gain %d/15", s->slot_id, gain);
		break;
	}
	case HFP_SUBEVENT_VOICE_RECOGNITION_ACTIVATED: {
		hci_con_handle_t acl = hfp_subevent_voice_recognition_activated_get_acl_handle(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		int sid = s ? s->slot_id : 1;
		if (s) { s->vra_active = 1; s->vra_closing = 0; }
		g_sco_closing = 0;
		g_sco_cancel_pending = 0;
		pause_a2dp_for_sco();
		btd_log("slot %d: headset voice button", sid);
		btd_broadcast("event button %d voice", sid);
		break;
	}
	case HFP_SUBEVENT_VOICE_RECOGNITION_DEACTIVATED: {
		hci_con_handle_t acl = hfp_subevent_voice_recognition_deactivated_get_acl_handle(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		int sid = s ? s->slot_id : 1;
		int ignore = g_sco_closing || (s && s->vra_closing);
		if (s) { s->vra_active = 0; s->vra_closing = 0; }
		if (!ignore) {
			btd_log("slot %d: headset voice button (stop)", sid);
			btd_broadcast("event button %d voice", sid);
		}
		g_sco_closing = 0;
		break;
	}
	case HFP_SUBEVENT_HF_INDICATOR: {
		hci_con_handle_t acl = hfp_subevent_hf_indicator_get_acl_handle(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		if (s && hfp_subevent_hf_indicator_get_uuid(packet) == HFP_HF_INDICATOR_UUID_BATTERY_LEVEL) {
			int pct = hfp_subevent_hf_indicator_get_value(packet);
			if (pct >= 0 && pct <= 100 && pct != s->batt) {
				s->batt = pct;
				btd_broadcast("event headset %d batt %d %d", s->slot_id, s->batt, s->batt_chg);
				btd_emit_slot_event(s);
			}
		}
		break;
	}
	case HFP_SUBEVENT_APPLE_ACCESSORY_INFORMATION: {
		hci_con_handle_t acl = hfp_subevent_apple_accessory_information_get_acl_handle(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		if (s) g_last_apple_slot = s->slot_id;
		break;
	}
	case HFP_SUBEVENT_APPLE_BATTERY_LEVEL: {
		/* BTstack 1.8.3 emits a 4-byte packet [meta, 2, subevent, level]; newer versions include 2-byte acl_handle */
		Slot *s = NULL;
		int val = -1;
		if (size >= 6) {
			s = btd_slot_by_hfp_acl(little_endian_read_16(packet, 3));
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
				btd_broadcast("event headset %d batt %d %d", s->slot_id, s->batt, s->batt_chg);
				btd_emit_slot_event(s);
			}
		}
		break;
	}
	case HFP_SUBEVENT_APPLE_DOCKED_STATE: {
		Slot *s = NULL;
		int chg = -1;
		if (size >= 6) {
			s = btd_slot_by_hfp_acl(little_endian_read_16(packet, 3));
			chg = packet[5];
		} else if (size >= 4) {
			chg = packet[3];
			if (g_last_apple_slot == 1 || g_last_apple_slot == 2) s = &g_slots[g_last_apple_slot - 1];
			if (!s || !s->hfp_connected) s = g_slots[0].hfp_connected ? &g_slots[0] : g_slots[1].hfp_connected ? &g_slots[1] : NULL;
		}
		if (s && (chg == 0 || chg == 1) && chg != s->batt_chg) {
			s->batt_chg = chg;
			btd_broadcast("event headset %d batt %d %d", s->slot_id, s->batt, s->batt_chg);
			btd_emit_slot_event(s);
		}
		break;
	}
	case HFP_SUBEVENT_AT_MESSAGE_RECEIVED: {
		hci_con_handle_t acl = hfp_subevent_at_message_received_get_acl_handle(packet);
		const char *cmd = hfp_subevent_at_message_received_get_command(packet);
		Slot *s = btd_slot_by_hfp_acl(acl);
		if (s && cmd) {
			hfp_log_at_cmd(s, cmd);
			/* Pause A2DP immediately on AT+BVRA=1 (before BTstack parses it and opens SCO). */
			if (strstr(cmd, "BVRA=1")) pause_a2dp_for_sco();
			parse_apple_battery(s, cmd);
		}
		break;
	}
	default:
		break;
	}
}

/* ---- HID Host Handler ------------------------------------------------------------------------------------------- */
void btd_hid_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
	(void)channel; (void)size;
	if (ptype != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_HID_META) return;
	bd_addr_t addr;
	char astr[20];
	switch (hci_event_hid_meta_get_subevent_code(packet)) {
	case HID_SUBEVENT_INCOMING_CONNECTION: {
		uint16_t cid = hid_subevent_incoming_connection_get_hid_cid(packet);
		hid_subevent_incoming_connection_get_address(packet, addr);
		PairedDev *kb = btd_find_paired(addr);
		if ((kb && kb->hid) || btd_pair_allowed(addr)) {
			hid_host_accept_connection(cid, HID_PROTOCOL_MODE_REPORT);
		} else {   /* (what it sends is typed into the slate: only a keyboard the user paired) */
			btd_addr_fmt(addr, astr, sizeof(astr));
			btd_log("HID from %s declined: not a paired keyboard", astr);
			hid_host_decline_connection(cid);
		}
		break;
	}
	case HID_SUBEVENT_CONNECTION_OPENED: {
		uint8_t st = hid_subevent_connection_opened_get_status(packet);
		uint16_t cid = hid_subevent_connection_opened_get_hid_cid(packet);
		hid_subevent_connection_opened_get_bd_addr(packet, addr);
		btd_addr_fmt(addr, astr, sizeof(astr));
		if (st != ERROR_CODE_SUCCESS) {
			btd_log("HID connection failed for %s (0x%02x)", astr, st);
			break;
		}
		g_hid_cid = cid;
		memcpy(g_hid_addr, addr, 6);
		PairedDev *p = btd_upsert_paired(addr, NULL, 0x002540, 1);
		btd_state_save();
		btd_log("HID connected: %s (cid=0x%04x)", astr, cid);
		btd_broadcast("event hid %s connected", astr);
		(void)p;
		break;
	}
	case HID_SUBEVENT_DESCRIPTOR_AVAILABLE: {
		uint8_t st = hid_subevent_descriptor_available_get_status(packet);
		uint16_t cid = hid_subevent_descriptor_available_get_hid_cid(packet);
		if (st == ERROR_CODE_SUCCESS) {
			const uint8_t *desc = hid_descriptor_storage_get_descriptor_data(cid);
			uint16_t dlen = hid_descriptor_storage_get_descriptor_len(cid);
			PairedDev *p = btd_find_paired(g_hid_addr);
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
			btd_addr_fmt(g_hid_addr, astr, sizeof(astr));
			g_hid_cid = 0;
			btd_uhid_destroy();
			btd_log("HID disconnected: %s", astr);
			btd_broadcast("event hid %s disconnected", astr);
		}
		break;
	}
	default:
		break;
	}
}

/* ---- BLE GATT Client Bridge (cyberslate-bitchat) ---------------------------------------------------------------- */
void btd_ble_hex_encode(const uint8_t *in, size_t n, char *out, size_t cap) {
	static const char hx[] = "0123456789abcdef";
	size_t k = 0;
	for (size_t i = 0; i < n && k + 2 < cap; i++) {
		out[k++] = hx[in[i] >> 4];
		out[k++] = hx[in[i] & 0x0F];
	}
	out[k] = 0;
}

int btd_ble_hex_decode(const char *s, uint8_t *out, size_t max_n) {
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

void btd_ble_reset(int emit_closed) {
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
	if (emit_closed && was_up) btd_broadcast("event ble closed");
}

void btd_ble_gatt_handler(uint8_t ptype, uint16_t channel, uint8_t *packet, uint16_t size) {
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
					btd_ble_gatt_handler, g_ble.con_handle, &g_ble.svc, g_ble.chr_uuid);
				if (r != ERROR_CODE_SUCCESS) {
					btd_broadcast("event ble failed %u", (unsigned)r);
					gap_disconnect(g_ble.con_handle);
				}
			} else {
				btd_broadcast("event ble nosvc");
				gap_disconnect(g_ble.con_handle);
			}
		} else if (g_ble.state == BLE_CHR_DISC) {
			if (st == ATT_ERROR_SUCCESS && g_ble.have_chr) {
				gatt_client_listen_for_characteristic_value_updates(
					&g_ble.notif, btd_ble_gatt_handler, g_ble.con_handle, &g_ble.chr);
				g_ble.notif_registered = 1;
				g_ble.state = BLE_CCCD;
				uint8_t r = gatt_client_write_client_characteristic_configuration(
					btd_ble_gatt_handler, g_ble.con_handle, &g_ble.chr,
					GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION);
				if (r != ERROR_CODE_SUCCESS) {
					btd_broadcast("event ble failed %u", (unsigned)r);
					gap_disconnect(g_ble.con_handle);
				}
			} else {
				btd_broadcast("event ble nosvc");
				gap_disconnect(g_ble.con_handle);
			}
		} else if (g_ble.state == BLE_CCCD) {
			if (st == ATT_ERROR_SUCCESS) {
				uint16_t m = 0;
				if (gatt_client_get_mtu(g_ble.con_handle, &m) == ERROR_CODE_SUCCESS && m > 0) g_ble.mtu = m;
				g_ble.state = BLE_READY;
				btd_log("BLE GATT linked (mtu=%u)", (unsigned)g_ble.mtu);
				btd_broadcast("event ble linked %u", (unsigned)g_ble.mtu);
			} else {
				btd_broadcast("event ble failed %u", (unsigned)st);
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
		btd_ble_hex_encode(val, vlen, hex, sizeof(hex));
		btd_broadcast("event ble notify %s", hex);
		break;
	}
	default:
		break;
	}
}
