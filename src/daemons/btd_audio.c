/*
 * btd_audio.c — Dual-headset A2DP ring buffer, SBC encoder/resampler, volume pip / click overlay,
 * and direct PCM UNIX socket server (/var/run/cyberslate/a2dp.pcm) for cyberslate-btd.
 */
#include "btd_int.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int g_pcm_srv = -1;
static btstack_data_source_t g_pcm_srv_ds;
static PcmClient g_pcm[MAX_PCM_CLIENTS];

/* ---- Ring Buffer & Dual-Headset Audio Mixing / SBC Streaming ---------------------------------------------------- */
uint32_t btd_ring_avail(const Slot *s) {
	return s->r_tail - s->r_head;
}

static uint32_t ring_free(const Slot *s) {
	return RING_FRAMES - btd_ring_avail(s);
}

int btd_slot_has_audio(const Slot *s) {
	return btd_ring_avail(s) > 0 || s->tone_frames_left > 0 || s->pip_pad_left > 0 || s->pip_pos < s->pip_total ||
	       s->click_pad_left > 0 || s->click_pos < s->click_len;
}

void btd_slot_queue_vol_pip(Slot *s, int vol, uint32_t now_ms) {
	if (!s || !s->active || !s->a2dp_stream_open) return;
	if (g_sco_slot || g_sco_want_slot || g_sco_opening_slot) return;
	if (btd_ring_avail(s) > 0 || s->tone_frames_left > 0) return;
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
	btd_slot_ensure_streaming(s, now_ms);
}

void btd_slot_ensure_streaming(Slot *s, uint32_t now_ms) {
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
		btd_slot_ensure_streaming(s, now_ms);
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
	btd_slot_ensure_streaming(s, now_ms);
}

static void slot_push_click(Slot *s, const int16_t *lr, uint32_t nframes) {
	if (!s || !s->active || nframes == 0) return;
	uint32_t now_ms = btstack_run_loop_get_time_ms();
	if (!s->a2dp_stream_open) {
		btd_slot_ensure_streaming(s, now_ms);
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
	btd_slot_ensure_streaming(s, now_ms);
}

static inline int16_t clamp_i16(int32_t v) {
	return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
}

static inline int16_t cubic_i16(int16_t p0, int16_t p1, int16_t p2, int16_t p3, double t) {
	double a = -0.5 * p0 + 1.5 * p1 - 1.5 * p2 + 0.5 * p3;
	double b = p0 - 2.5 * p1 + 2.0 * p2 - 0.5 * p3;
	double c = -0.5 * p0 + 0.5 * p2;
	double v = ((a * t + b) * t + c) * t + p1;
	return v < -32768.0 ? -32768 : v > 32767.0 ? 32767 : (int16_t)v;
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

/* Pull `nframes` stereo samples at `s->sbc_freq` (48000 direct, or 44100 via Catmull-Rom cubic resampling from 48000) */
static int slot_pull_audio(Slot *s, int16_t *out, uint32_t nframes) {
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
	uint32_t avail = btd_ring_avail(s);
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
			double ratio = (double)PCM_IN_RATE / (double)s->sbc_freq;
			for (uint32_t i = 0; i < nframes; i++) {
				while (s->rs_pos >= 1.0 && btd_ring_avail(s) > 0) {
					uint32_t pos = (s->r_head & RING_MASK) * 2;
					s->rs_prev[0][0] = s->rs_prev[1][0];
					s->rs_prev[0][1] = s->rs_prev[1][1];
					s->rs_prev[1][0] = s->ring[pos];
					s->rs_prev[1][1] = s->ring[pos + 1];
					s->r_head++;
					s->rs_pos -= 1.0;
				}
				uint32_t av = btd_ring_avail(s);
				int16_t p2_0 = s->rs_prev[1][0], p2_1 = s->rs_prev[1][1];
				int16_t p3_0 = p2_0, p3_1 = p2_1;
				if (av > 0) {
					uint32_t pos = (s->r_head & RING_MASK) * 2;
					p2_0 = s->ring[pos];
					p2_1 = s->ring[pos + 1];
					if (av > 1) {
						uint32_t pos2 = ((s->r_head + 1u) & RING_MASK) * 2;
						p3_0 = s->ring[pos2];
						p3_1 = s->ring[pos2 + 1];
					} else {
						p3_0 = p2_0;
						p3_1 = p2_1;
					}
				}
				double f = s->rs_pos;
				out[i * 2]     = cubic_i16(s->rs_prev[0][0], s->rs_prev[1][0], p2_0, p3_0, f);
				out[i * 2 + 1] = cubic_i16(s->rs_prev[0][1], s->rs_prev[1][1], p2_1, p3_1, f);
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
		if (btd_slot_has_audio(s))
			btd_slot_ensure_streaming(s, now_ms);
		return;
	}
	if (s->a2dp_pausing) {
		if (now_ms - s->a2dp_pausing_ms > 2000u) {
			s->a2dp_pausing = 0;
			s->a2dp_streaming = 0;
			btd_log("slot %d: A2DP suspend timed out", s->slot_id);
			if (g_sco_want_slot) btd_maybe_open_sco();
		}
		return;
	}
	if (!s->sbc_configured || !s->sbc_enc) return;

	/* Auto-suspend A2DP cleanly after silence BEFORE encoding more silence frames */
	if (!btd_slot_has_audio(s) && s->last_audio_ms &&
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

void btd_slot_send_media_packet(Slot *s) {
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

void btd_audio_timer_cb(btstack_timer_source_t *ts) {
	uint32_t now = btstack_run_loop_get_time_ms();
	for (int i = 0; i < MAX_SLOTS; i++) {
		slot_encode_and_schedule(&g_slots[i], now);
	}
	pcm_update_backpressure();
	btstack_run_loop_set_timer(ts, AUDIO_TICK_MS);
	btstack_run_loop_add_timer(ts);
}

/* ---- Direct PCM Socket Server (/var/run/cyberslate/a2dp.pcm) ---------------------------------------------------- */
static uint32_t effective_route(const PcmClient *c);

void btd_slot_set_avrcp_playing(Slot *s, int playing) {
	if (!s) return;
	int p = playing ? 1 : 0;
	if (!s->avrcp_connected || !s->avrcp_cid) {
		s->avrcp_playing = p;
		return;
	}
	if (s->avrcp_playing == p) return;
	s->avrcp_playing = p;
	avrcp_target_set_playback_status(s->avrcp_cid,
					 p ? AVRCP_PLAYBACK_STATUS_PLAYING : AVRCP_PLAYBACK_STATUS_PAUSED);
}

static int slot_has_unpaused_pcm_client(int slot_idx, const PcmClient *ignore) {
	for (int i = 0; i < MAX_PCM_CLIENTS; i++) {
		const PcmClient *o = &g_pcm[i];
		if (o == ignore || o->fd < 0 || !o->sent_pcm || o->paused) continue;
		if (effective_route(o) & (1u << slot_idx)) return 1;
	}
	return 0;
}

static void pcm_close_client(PcmClient *c) {
	if (c->fd < 0) return;
	int was_active = c->sent_pcm && !c->paused;
	uint32_t mask = effective_route(c);
	btstack_run_loop_disable_data_source_callbacks(&c->ds, DATA_SOURCE_CALLBACK_READ);
	btstack_run_loop_remove_data_source(&c->ds);
	close(c->fd);
	c->fd = -1;
	c->sent_pcm = 0;
	if (was_active) {
		for (int i = 0; i < MAX_SLOTS; i++) {
			if ((mask & (1u << i)) && !slot_has_unpaused_pcm_client(i, c))
				btd_slot_set_avrcp_playing(&g_slots[i], 0);
		}
	}
}

static uint32_t effective_route(const PcmClient *c) {
	uint32_t r = c->route ? c->route : (uint32_t)g_default_route;
	return r & 3u;
}

static int route_has_space(uint32_t mask) {
	for (int i = 0; i < MAX_SLOTS; i++) {
		if ((mask & (1u << i)) && g_slots[i].active && g_slots[i].a2dp_stream_open) {
			if (btd_ring_avail(&g_slots[i]) > (RING_FRAMES * 3) / 4) return 0;
		}
	}
	return 1;
}

static int route_is_drained(uint32_t mask) {
	for (int i = 0; i < MAX_SLOTS; i++) {
		if ((mask & (1u << i)) && g_slots[i].active && g_slots[i].a2dp_stream_open && btd_ring_avail(&g_slots[i]) > 0)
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
		c->sent_pcm = 1;
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (mask & (1u << i)) {
				slot_push_pcm(&g_slots[i], lr, nframes);
				btd_slot_set_avrcp_playing(&g_slots[i], 1);
			}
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
			if (mask & (1u << i)) btd_slot_clear_audio(&g_slots[i]);
		}
		break;
	case PCM_CMD_PAUSE:
		c->paused = 1;
		for (int i = 0; i < MAX_SLOTS; i++) {
			if (mask & (1u << i)) {
				btd_slot_clear_audio(&g_slots[i]);
				g_slots[i].last_pcm_ms = 0;
				if (!slot_has_unpaused_pcm_client(i, c))
					btd_slot_set_avrcp_playing(&g_slots[i], 0);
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

int btd_pcm_server_init(void) {
	for (int i = 0; i < MAX_PCM_CLIENTS; i++) g_pcm[i].fd = -1;
	if (!cfg_pcm_sock || !cfg_pcm_sock[0] || !strcmp(cfg_pcm_sock, "none")) return 0;
	btd_ensure_parent_dir(cfg_pcm_sock);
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

void btd_pcm_server_shutdown(void) {
	for (int i = 0; i < MAX_PCM_CLIENTS; i++) pcm_close_client(&g_pcm[i]);
	if (g_pcm_srv >= 0) { close(g_pcm_srv); g_pcm_srv = -1; }
	if (cfg_pcm_sock && strcmp(cfg_pcm_sock, "none") != 0) unlink(cfg_pcm_sock);
}

int btd_pcm_active_count(void) {
	int n = 0;
	for (int i = 0; i < MAX_PCM_CLIENTS; i++) if (g_pcm[i].fd >= 0) n++;
	return n;
}
