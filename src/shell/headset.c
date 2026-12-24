/*
 * headset.c — Bluetooth headset state, volume control, and control center row via cyberslate-btd.
 *
 * Previews: CYBERSLATE_HEADSET="VOLUME BATTERY CALLS KIND [ANC [CHARGING]]" (0–127, 0–100, 0|1, device class,
 * -1/0..3 ANC, 0|1 charging; -1 not told), and optional CYBERSLATE_HEADSET2="NAME|VOL|BATT|CALLS|CHG".
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "btstate.h"
#include "editor.h"
#include "icons.h"
#include "cyberslate.h"
#include "shell.h"
#include "player_ui.h"
#include "abook.h"
#include "apps.h"
#include "pyapp.h"
#include "call.h"
#include "speak.h"

#define VOL_STEP 8   /* of 127: sixteen steps, as headsets' own buttons */

static int hs_vol = -1, hs_batt = -1, hs_batt_chg, hs_calls, hs_kind, hs_anc = -1;
static BtdSlot hs_slots[2];
static int hs_btd_n, hs_sco;
static double read_at = -1e9, set_at = -1e9, set_at2 = -1e9, anc_set_at = -1e9;
void (*headset_voice)(void);

int headset_stack(void) {
	return getenv("CYBERSLATE_HEADSET") ? 1 : btd_active();
}
static const char *preview(char *b, size_t n) {
	const char *pv = getenv("CYBERSLATE_HEADSET");
	if (pv && pv[0] == '@') return read_file(pv + 1, b, n) > 0 ? b : "";
	return pv;
}
static void hs_read(void) {
	if (now_ms() - read_at < 300) return;
	read_at = now_ms();
	char pb[64];
	const char *pv = preview(pb, sizeof(pb));
	int vol = -1, batt = -1, chg = 0, calls = 0, kind = 0, anc = -1;
	hs_btd_n = 0;
	if (pv) {
		sscanf(pv, "%d %d %d %d %d %d", &vol, &batt, &calls, &kind, &anc, &chg);
		const char *pv2 = getenv("CYBERSLATE_HEADSET2");
		if (pv2 && pv2[0]) {
			memset(hs_slots, 0, sizeof(hs_slots));
			hs_slots[0].connected = hs_slots[0].a2dp = 1;
			hs_slots[0].vol = vol; hs_slots[0].batt = batt; hs_slots[0].chg = chg; hs_slots[0].hfp = calls;
			snprintf(hs_slots[0].name, sizeof(hs_slots[0].name), "%s", bt_name()[0] ? bt_name() : "Headset 1");
			int v2 = -1, b2 = -1, c2 = 0, ch2 = 0;
			char n2[64] = "Headset 2";
			sscanf(pv2, "%63[^|]|%d|%d|%d|%d", n2, &v2, &b2, &c2, &ch2);
			hs_slots[1].connected = hs_slots[1].a2dp = 1;
			hs_slots[1].vol = v2; hs_slots[1].batt = b2; hs_slots[1].hfp = c2; hs_slots[1].chg = ch2;
			snprintf(hs_slots[1].name, sizeof(hs_slots[1].name), "%s", n2);
			hs_btd_n = 2;
		}
	} else if (btd_active()) {
		BtdSlot sl[2];
		int sco = 0;
		if (btd_read_slots(sl, NULL, &sco) == 0) {
			if (sco != hs_sco) {
				set_at = -1e9;
				set_at2 = -1e9;
				hs_sco = sco;
			}
			if (now_ms() - set_at < 1500 && hs_slots[0].vol >= 0 && sl[0].vol >= 0) sl[0].vol = hs_slots[0].vol;
			if (now_ms() - set_at2 < 1500 && hs_slots[1].vol >= 0 && sl[1].vol >= 0) sl[1].vol = hs_slots[1].vol;
			memcpy(hs_slots, sl, sizeof(hs_slots));
			for (int i = 0; i < 2; i++) if (hs_slots[i].connected) hs_btd_n++;
			const BtdSlot *p = hs_slots[0].connected ? &hs_slots[0] : hs_slots[1].connected ? &hs_slots[1] : NULL;
			if (p) {
				vol = p->vol; batt = p->batt; chg = p->chg;
				calls = (hs_slots[0].hfp || hs_slots[1].hfp) ? 1 : 0;
			}
		}
	}
	if (now_ms() - set_at < 1500 && hs_vol >= 0 && vol >= 0) vol = hs_vol;
	if (now_ms() - anc_set_at < 2000 && hs_anc >= 1 && anc >= 0) anc = hs_anc;
	hs_vol = vol, hs_batt = batt, hs_batt_chg = batt >= 0 && chg > 0 ? 1 : 0, hs_calls = calls, hs_kind = kind, hs_anc = anc;
}
int headset_calls_now(void) {
	char pb[64];
	const char *pv = preview(pb, sizeof(pb));
	int vol, batt, calls = 0, kind;
	if (pv) return sscanf(pv, "%d %d %d %d", &vol, &batt, &calls, &kind) >= 3 && calls > 0;
	if (btd_active()) {
		BtdSlot sl[2];
		return btd_read_slots(sl, NULL, NULL) == 0 && (sl[0].hfp || sl[1].hfp);
	}
	return 0;
}
/* (cyberslate.h) There is a microphone: a headset is connected for calls (the recorder opens one over Hands-Free
 * alone: a link that only plays has none). The slate has no microphone of its own, so this is the one answer to
 * whether anything can be recorded; who records asks it before anything opens. */
int headset_mic(void) { return headset_stack() && headset_calls() > 0; }
int headset_volume(void) { hs_read(); return hs_vol < 0 ? -1 : (hs_vol * 100 + 63) / 127; }
int headset_battery(void) { hs_read(); return hs_batt; }
int headset_battery_charging(void) { hs_read(); return hs_batt_chg; }
int headset_calls(void) { hs_read(); return hs_calls; }
int headset_anc(void) { hs_read(); return hs_anc; }
int headset_look(void) {
	hs_read();
	unsigned h = (unsigned)(hs_vol + 2) * 1000u + (unsigned)(hs_batt + 2) * 3u + (unsigned)hs_batt_chg * 19u +
		     (unsigned)hs_calls + (unsigned)hs_kind * 7u + (unsigned)(hs_anc + 2) * 13u + (unsigned)hs_btd_n * 31u;
	if (hs_btd_n >= 2)
		h = h * 17u + (unsigned)(hs_slots[1].vol + 2) * 23u + (unsigned)(hs_slots[1].batt + 2) * 5u + (unsigned)hs_slots[1].chg * 11u;
	return (int)(h & 0x7fffffff);
}
void headset_anc_set(int mode) {
	if (mode < 1 || mode > 3) return;
	hs_read();
	if (hs_anc < 0) return;
	hs_anc = mode, anc_set_at = now_ms();
	logm("headset: anc %d", mode);
}
static void hs_step_slot(int slot_idx, int dir) {
	hs_read();
	int idx = slot_idx == 1 ? 1 : 0;
	int cur = (btd_active() || hs_btd_n >= 2) ? hs_slots[idx].vol : hs_vol;
	if (cur < 0) return;
	int v = cur + (dir > 0 ? VOL_STEP : -VOL_STEP);
	v = v < 0 ? 0 : v > 127 ? 127 : v;
	if (cur == 127 && dir < 0) v = 120;
	if (btd_active() || hs_btd_n >= 2) hs_slots[idx].vol = v;
	if (idx == 0) hs_vol = v, set_at = now_ms();
	else set_at2 = now_ms();
	char cmd[56];
	int in_call = call_busy();
	int in_mic = (pyapp_sound_busy() & 1) != 0;
	int sco_on = hs_sco > 0 || in_call || in_mic;
	int audio_on = ab_state() == 1 || reader_listen_state() == 1 || pinknoise_playing() ||
		       (pyapp_sound_busy() & 3) || speak_busy();
	snprintf(cmd, sizeof(cmd), "volume %d %d%s", idx + 1, v, (audio_on || sco_on) ? " quiet" : "");
	if (btd_active()) btd_cmd(cmd, NULL, 0);
	if (in_call) call_vol_pip(v);
	else if (in_mic) pyapp_mic_vol_pip(v);
	logm("headset: slot %d volume %d of 127%s", idx + 1, v,
	     in_call ? " (call)" : in_mic ? " (mic)" : sco_on ? " (sco)" : audio_on ? " (quiet)" : "");
}
void headset_volume_step(int dir) {
	hs_read();
	if (btd_active() && hs_btd_n >= 2) {
		hs_step_slot(0, dir);
		hs_step_slot(1, dir);
		return;
	}
	hs_step_slot(hs_slots[0].connected || hs_btd_n == 0 ? 0 : 1, dir);
}
static int linked = -1;
int headset_linked(void) {
	if (linked < 0) linked = headset_calls() > 0;
	return linked && bt_state() != 0;
}
void (*headset_changed)(void);
void headset_event(int what) {
	read_at = -1e9;
	if (what == 2) {
		logm("headset: the voice button");
		if (headset_voice) headset_voice();
		return;
	}
	if (now_ms() - set_at > 1500) set_at = -1e9;
	if (now_ms() - set_at2 > 1500) set_at2 = -1e9;
	if (now_ms() - anc_set_at > 2000) anc_set_at = -1e9;
	logm("headset: volume %d, battery %d%s, calls %d, anc %d", headset_volume(), headset_battery(),
	     headset_battery_charging() ? " (charging)" : "", headset_calls(), headset_anc());
	linked = headset_calls() > 0;
	status_slot_now();
	if (top() == &status_screen) redraw_overlay();
	else if (headset_changed) headset_changed();
	ed_mic_show();
}

/* ---- control center headset row ----------------------------------------------------------------------------------- */
static int row_on(void) { hs_read(); return hs_vol >= 0 || hs_batt >= 0 || hs_calls || bt_state() == 2; }
static int row_shown(void) { return row_on(); }
static double row_height(void) {
	if (!row_on()) return 96.0;
	if (hs_btd_n >= 2) return 188.0;
	return hs_anc >= 0 ? 166.0 : 96.0;
}
static void icon_headphones(double cx, double cy, double s, int g, int mic) {
	double r = s * 0.36;
	Rect old = current_clip();
	set_clip(drect(cx - r - 6, cy - r - 6, 2 * r + 12, r + 8));
	disc(cx, cy, r + 2.5, g), disc(cx, cy, r - 2.5, WHITE);
	set_clip(old);
	round_rect(cx - r - 5, cy - 2, 11, s * 0.36, 4, g);
	round_rect(cx + r - 6, cy - 2, 11, s * 0.36, 4, g);
	if (!mic) return;
	double px = cx - r, py = cy + s * 0.3, mx = cx - 1, my = cy + s * 0.46;
	line(px, py, px + 4, my - 2, 3, g);
	line(px + 4, my - 2, mx - 4, my, 3, g);
	round_rect(mx - 6, my - 5, 14, 10, 5, g);
}
static void icon_speaker(double cx, double cy, double s, int g) {
	double h = s * 0.3, x = cx - s * 0.32;
	double horn[] = {x, cy - h * 0.45, x + s * 0.14, cy - h * 0.45, x + s * 0.34, cy - h * 1.15, x + s * 0.34, cy + h * 1.15,
			 x + s * 0.14, cy + h * 0.45, x, cy + h * 0.45};
	polygon(horn, 6, g);
	Rect old = current_clip();
	set_clip(drect(x + s * 0.4, cy - s * 0.5, s * 0.5, s));
	for (int k = 1; k <= 2; k++) {
		double r = s * (0.13 + 0.15 * k);
		disc(x + s * 0.3, cy, r, g), disc(x + s * 0.3, cy, r - 3.5, WHITE);
	}
	set_clip(old);
}
static int is_speaker(void) { return hs_kind == 5 || hs_kind == 7 || hs_kind == 8 || hs_kind == 10; }
static void draw_slot_row(double x, double y, double w, double h, int slot_num, const BtdSlot *sl,
			  int hot_down, int hot_up, int hot_abs) {
	double cy = y + h / 2, vw = sl->vol >= 0 ? 290 : 0;
	double bx = x, bw = 42, bh = 34;
	round_rect(bx, cy - bh / 2, bw, bh, 10, BLACK);
	char tag[8];
	snprintf(tag, sizeof(tag), "#%d", slot_num);
	text_box(BOLD, 10, bx, cy - bh / 2, bw, bh, CENTRE, WHITE, tag);

	double tx = bx + bw + 14, tw = w - (tx - x) - vw - (vw ? 14 : 0);
	char name[96], sub[96] = "";
	snprintf(name, sizeof(name), "%s", sl->name[0] ? sl->name : slot_num == 1 ? "Headset #1" : "Headset #2");
	hot_plain(hot_abs, x, y, w, h);
	fit_text(name, sizeof(name), SEMI, 11.5, tw);
	text_box(SEMI, 11.5, tx, y + 6, tw, 42, LEFT, BLACK, name);
	if (sl->batt >= 0) {
		draw_battery_icon(tx + 19, y + 62, 34, 16, sl->batt, sl->chg);
		if (sl->chg) snprintf(sub, sizeof(sub), "%d%% \xc2\xb7 Charging", sl->batt);
		else if (sl->batt <= 15) snprintf(sub, sizeof(sub), "%d%% \xc2\xb7 Low", sl->batt);
		else snprintf(sub, sizeof(sub), "%d%%", sl->batt);
		fit_text(sub, sizeof(sub), SANS, 9.5, tw - 48);
		text_box(SANS, 9.5, tx + 48, y + 46, tw - 48, 32, LEFT, sl->batt <= 15 && !sl->chg ? BLACK : DARK, sub);
	} else {
		snprintf(sub, sizeof(sub), sl->hfp ? "Audio & mic" : "Connected");
		fit_text(sub, sizeof(sub), SANS, 9.5, tw);
		text_box(SANS, 9.5, tx, y + 46, tw, 32, LEFT, DARK, sub);
	}
	if (vw) player_volume_at(x + w - vw, cy - 2, vw, (sl->vol * 100 + 63) / 127, hot_down, hot_up);
}
static void row_draw(double x, double y, double w, double h, int hot0) {
	int on = row_on();
	if (!on) return;
	if (hs_btd_n >= 2) {
		double rh = 90.0;
		draw_slot_row(x, y, w, rh, 1, &hs_slots[0], hot0, hot0 + 1, hot0 + 2);
		hline(x, x + w, y + rh + 2, 1.0, LIGHT);
		draw_slot_row(x, y + rh + 6, w, rh, 2, &hs_slots[1], hot0 + 6, hot0 + 7, hot0 + 8);
		return;
	}
	double top_h = hs_anc >= 0 ? 92.0 : h;
	double cy = y + top_h / 2, tx = x + 86, vw = hs_vol >= 0 ? 300 : 0, tw = w - 86 - vw - (vw ? 16 : 0);
	char name[96], sub[96] = "";
	if (is_speaker()) icon_speaker(x + 40, cy - 2, 62, BLACK);
	else icon_headphones(x + 40, cy - (hs_calls ? 6 : 2), 62, BLACK, hs_calls);
	snprintf(name, sizeof(name), "%s", bt_name()[0] ? bt_name() : is_speaker() ? "Speaker" : "Headphones");
	hot_plain(hot0 + 2, x, y, w, h);
	fit_text(name, sizeof(name), SEMI, 11.5, tw);
	text_box(SEMI, 11.5, tx, y + 8, tw, 44, LEFT, BLACK, name);
	if (hs_batt >= 0) {
		draw_battery_icon(tx + 19, y + 65, 34, 16, hs_batt, hs_batt_chg);
		if (hs_batt_chg) snprintf(sub, sizeof(sub), "%d%% \xc2\xb7 Charging", hs_batt);
		else if (hs_batt <= 15) snprintf(sub, sizeof(sub), "%d%% \xc2\xb7 Low", hs_batt);
		else snprintf(sub, sizeof(sub), "%d%%", hs_batt);
		fit_text(sub, sizeof(sub), SANS, 9.5, tw - 48);
		text_box(SANS, 9.5, tx + 48, y + 48, tw - 48, 34, LEFT, hs_batt <= 15 && !hs_batt_chg ? BLACK : DARK, sub);
	} else {
		snprintf(sub, sizeof(sub), "Connected");
		fit_text(sub, sizeof(sub), SANS, 9.5, tw);
		text_box(SANS, 9.5, tx, y + 48, tw, 34, LEFT, DARK, sub);
	}
	if (vw) player_volume_at(x + w - vw, cy - 2, vw, headset_volume(), hot0, hot0 + 1);
	if (hs_anc >= 0) {
		static const char *const lbl[3] = {"Noise Cancellation", "Transparency", "Off"};
		static const int modes[3] = {2, 3, 1};
		static const double share[3] = {0.43, 0.35, 0.22};
		double gap = 12.0, ph = 56.0, py = y + 96.0, r = ph / 2.0, avail = w - 2 * gap, bx = x;
		for (int i = 0; i < 3; i++) {
			double bw = i == 2 ? (x + w - bx) : avail * share[i];
			int active = hs_anc == modes[i];
			if (active) round_rect(bx, py, bw, ph, r, BLACK);
			else {
				round_rect(bx, py, bw, ph, r, WHITE);
				round_frame(bx, py, bw, ph, r, 2.5, BLACK);
			}
			text_box(SEMI, 9.5, bx + 8, py, bw - 16, ph, CENTRE, active ? WHITE : BLACK, lbl[i]);
			hot(hot0 + 3 + i, bx, py, bw, ph, r);
			bx += bw + gap;
		}
	}
}
static int row_tap(int k) {
	if (k == 0 || k == 1) {
		if (hs_btd_n >= 2) hs_step_slot(0, k ? 1 : -1);
		else headset_volume_step(k ? 1 : -1);
	} else if (k == 6 || k == 7) hs_step_slot(1, k == 7 ? 1 : -1);
	else if (k == 3) headset_anc_set(2);
	else if (k == 4) headset_anc_set(3);
	else if (k == 5) headset_anc_set(1);
	return 1;
}
const StatusHead headset_row = {row_shown, row_height, row_draw, row_tap, headset_look};
