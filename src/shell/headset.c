/*
 * headset.c — Bluetooth headset state, volume/ANC control, and control center row via our Bluetooth stack.
 *
 * cyberslate-hfp.so (helpers/cyberslate_hfp.c, inside our btmanagerd) keeps /tmp/cyberslate/hfp.state: the headset's
 * battery (Apple's accessory report over Hands-Free, tens of a percent), its own volume for music (AVRCP's absolute
 * volume, 0–127: what its buttons change) and whether it is connected for calls (its microphone). Here that is read
 * (when asked, at most every 300 ms; at once after an event), the volume is set (`volume N` into cyberslate-hfp's FIFO)
 * and the control center's row is drawn (status.c's status_head, set by cyberslate.c):
 *     (its picture)  NAME                          − ▁▂▃▅▆ +
 *                    Battery 80 %
 * A headset that doesn't tell its volume has no − +; when no Bluetooth audio device is connected, the row is hidden
 * (together with the control center's Now Playing row). The players' volume pill controls this headset volume when
 * available (player_ui.c: player_vol_*), falling back to software gain otherwise.
 *
 * Its events (the shell's watcher child, prog_watch_main → headset_watch_main: inotify on cyberslate-hfp's log, no
 * polling) come as `headset N` to headset_event: 1 something changed (redraw what shows it), 2 the headset's
 * voice-assistant press (headset_voice, set by cyberslate.c: a voice memo in Journal).
 * Previews: CYBERSLATE_HEADSET="VOLUME BATTERY CALLS KIND [ANC [CHARGING]]" (0–127, 0–100, 0|1, the device class,
 * -1/0..3 ANC, 0|1 charging; -1 not told).
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/inotify.h>
#endif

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

#define HS_STATE "/tmp/cyberslate/hfp.state"
#define HS_CMD "/tmp/cyberslate/hfp.cmd"
#define HS_LOG "/tmp/cyberslate/hfp.log"
#define VOL_STEP 8   /* of 127: sixteen steps, as headsets' own buttons */

static int hs_vol = -1, hs_batt = -1, hs_batt_chg, hs_calls, hs_kind, hs_anc = -1;
static BtdSlot hs_slots[2];
static int hs_btd_n, hs_sco;
static double read_at = -1e9, set_at = -1e9, set_at2 = -1e9, anc_set_at = -1e9;
void (*headset_voice)(void);

static int kv(const char *b, const char *key, int def) {
	size_t n = strlen(key);
	for (const char *p = b; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL)
		if (!strncmp(p, key, n) && p[n] == '=') return atoi(p + n + 1);
	return def;
}
static int stack_up(void) {   /* our Bluetooth stack runs (cyberslate-btd or legacy btstack.sh) */
	if (btd_active()) return 1;
	char b[32];
	return read_file("/tmp/cyberslate/hfp.pid", b, sizeof(b)) > 0 && atoi(b) > 1 && kill(atoi(b), 0) == 0;
}
int headset_stack(void) {   /* (cyberslate.h; previews: CYBERSLATE_HEADSET set says it runs) */
	return getenv("CYBERSLATE_HEADSET") ? 1 : stack_up();
}
/* previews and tests: CYBERSLATE_HEADSET is "VOLUME BATTERY CALLS KIND", or "@FILE" holding that (a test changes it, then
 * tells `headset 1`: dictate-test.py's headset connecting under an open keyboard) */
static const char *preview(char *b, size_t n) {
	const char *pv = getenv("CYBERSLATE_HEADSET");
	if (pv && pv[0] == '@') return read_file(pv + 1, b, n) > 0 ? b : "";
	return pv;
}
static void hs_read(void) {
	if (now_ms() - read_at < 300) return;
	read_at = now_ms();
	char b[256], pb[64];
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
				/* SCO transitions switch between AVRCP (0..127) and HFP +VGS (0..15) domains;
				 * drop any optimistic UI cache so the active domain's real volume shows at once. */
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
	} else if (bt_state() != 0 && stack_up() && read_file(HS_STATE, b, sizeof(b)) > 0)   /* (a file left by a stack that ended says nothing) */
		vol = kv(b, "volume", -1), batt = kv(b, "battery", -1), chg = kv(b, "battery_charging", 0),
		calls = kv(b, "calls", 0), kind = kv(b, "kind", 0), anc = kv(b, "anc", -1);
	if (now_ms() - set_at < 1500 && hs_vol >= 0 && vol >= 0) vol = hs_vol;   /* (what was just asked stands till the headset's answer is in) */
	if (now_ms() - anc_set_at < 2000 && hs_anc >= 1 && anc >= 0) anc = hs_anc;
	hs_vol = vol, hs_batt = batt, hs_batt_chg = batt >= 0 && chg > 0 ? 1 : 0, hs_calls = calls, hs_kind = kind, hs_anc = anc;
}
/* connected for calls now, by the files themselves (cyberslate.h): for a process that isn't the app (radio.c's guard, a
 * child of the watcher: no events reach it, and bt_state() is never known there) */
int headset_calls_now(void) {
	char b[256], pb[64];
	const char *pv = preview(pb, sizeof(pb));
	int vol, batt, calls = 0, kind;
	if (pv) return sscanf(pv, "%d %d %d %d", &vol, &batt, &calls, &kind) >= 3 && calls > 0;
	if (btd_active()) {
		BtdSlot sl[2];
		return btd_read_slots(sl, NULL, NULL) == 0 && (sl[0].hfp || sl[1].hfp);
	}
	return stack_up() && read_file(HS_STATE, b, sizeof(b)) > 0 && kv(b, "calls", 0) > 0;
}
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
	char s[32];
	int n = snprintf(s, sizeof(s), "anc %d\n", mode), fd = open(HS_CMD, O_WRONLY | O_NONBLOCK);
	if (fd >= 0) {
		if (write(fd, s, (size_t)n) < 0) {}
		close(fd);
	}
	logm("headset: anc %d%s", mode, fd < 0 ? " (cyberslate-hfp isn't listening)" : "");
}
static void hs_step_slot(int slot_idx, int dir) {
	hs_read();
	if (btd_active() || hs_btd_n >= 2) {
		int idx = slot_idx == 1 ? 1 : 0;
		int cur = hs_slots[idx].vol;
		if (cur < 0) return;
		int v = cur + (dir > 0 ? VOL_STEP : -VOL_STEP);
		v = v < 0 ? 0 : v > 127 ? 127 : v;
		if (cur == 127 && dir < 0) v = 120;
		hs_slots[idx].vol = v;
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
		return;
	}
	if (hs_vol < 0) return;
	int v = hs_vol + (dir > 0 ? VOL_STEP : -VOL_STEP);
	v = v < 0 ? 0 : v > 127 ? 127 : v;
	if (hs_vol == 127 && dir < 0) v = 120;   /* (down from the top lands on the steps again) */
	hs_vol = v, set_at = now_ms();
	char s[32];
	int n = snprintf(s, sizeof(s), "volume %d\n", v), fd = open(HS_CMD, O_WRONLY | O_NONBLOCK);
	if (fd >= 0) {
		if (write(fd, s, (size_t)n) < 0) {}
		close(fd);
	}
	logm("headset: volume %d of 127%s", v, fd < 0 ? " (cyberslate-hfp isn't listening)" : "");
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
/* connected for calls, for what is drawn every second (the header's slot): kept from the last event, no file read */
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
	status_slot_now();   /* (the header's rune: its dots come and go with the headset, at once) */
	if (top() == &status_screen) redraw_overlay();   /* (the control center's row, if it is up) */
	else if (headset_changed) headset_changed();     /* (a player's pill, if one is on screen: player_ui.c) */
	ed_mic_show();   /* (the keyboard's microphone key, there while a headset's mic is: dictate.c) */
}

/* ---- the control center's row --------------------------------------------------------------------------------- */
/* shown only when Bluetooth headphones/speaker are connected (A2DP or HFP); hidden as a group with Now Playing */
static int row_on(void) { hs_read(); return hs_vol >= 0 || hs_batt >= 0 || hs_calls || bt_state() == 2; }
static int row_shown(void) { return row_on(); }
static double row_height(void) {
	if (!row_on()) return 96.0;
	if (hs_btd_n >= 2) return 188.0;
	return hs_anc >= 0 ? 166.0 : 96.0;
}
/* Icon by Bluetooth device class: speaker for loudspeaker/portable/car/hi-fi, headphones with a boom mic when
 * connected for calls, plain headphones otherwise */
static void icon_headphones(double cx, double cy, double s, int g, int mic) {
	double r = s * 0.36;
	Rect old = current_clip();
	set_clip(drect(cx - r - 6, cy - r - 6, 2 * r + 12, r + 8));
	disc(cx, cy, r + 2.5, g), disc(cx, cy, r - 2.5, WHITE);   /* the band: the top half of a ring */
	set_clip(old);
	round_rect(cx - r - 5, cy - 2, 11, s * 0.36, 4, g);     /* the two pads */
	round_rect(cx + r - 6, cy - 2, 11, s * 0.36, 4, g);
	if (!mic) return;
	double px = cx - r, py = cy + s * 0.3, mx = cx - 1, my = cy + s * 0.46;   /* the boom, from the left pad round to the mouth */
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
	set_clip(drect(x + s * 0.4, cy - s * 0.5, s * 0.5, s));   /* two waves: the right sides of rings */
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
	hot_plain(hot_abs, x, y, w, h);   /* cover full row incl. volume bars; −/+ registered after take precedence */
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
	hot_plain(hot0 + 2, x, y, w, h);   /* absorb taps across the row (incl. volume bars); −/+ and ANC pills win above it */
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

/* ---- the watcher's child: cyberslate-hfp's log, as it grows ------------------------------------------------------- */
void headset_watch_main(void (*tell)(const char *what, int value)) {
#ifdef __linux__
	if (btd_active()) {
		char buf[1024];
		for (;;) {
			int s = btd_subscribe_fd();
			if (s < 0) { sleep(2); continue; }
			size_t len = 0;
			for (;;) {
				ssize_t n = read(s, buf + len, sizeof(buf) - 1 - len);
				if (n <= 0) break;
				len += (size_t)n;
				buf[len] = 0;
				char *nl;
				while ((nl = strchr(buf, '\n')) != NULL) {
					*nl = 0;
					if (!strncmp(buf, "event slot ", 11) || !strncmp(buf, "event headset ", 14) ||
					    !strncmp(buf, "event state ", 12) || !strncmp(buf, "event sco ", 10))
						tell("headset", 1);
					else if (!strncmp(buf, "event button ", 13) && strstr(buf, " voice"))
						tell("headset", 2);
					size_t rem = len - (size_t)(nl - buf + 1);
					memmove(buf, nl + 1, rem);
					len = rem;
					buf[len] = 0;
				}
				if (len >= sizeof(buf) - 1) len = 0;
			}
			close(s);
			sleep(1);
		}
	}
	int in = inotify_init();
	long at = -1;
	char b[4096];
	for (;;) {
		int fd = open(HS_LOG, O_RDONLY), wd = fd >= 0 ? inotify_add_watch(in, HS_LOG, IN_MODIFY) : -1;
		if (fd < 0 || wd < 0) {   /* (our stack isn't up yet: looked for again, slowly) */
			if (fd >= 0) close(fd);
			sleep(20);
			continue;
		}
		if (at < 0) at = lseek(fd, 0, SEEK_END);   /* (from now on: what was said before isn't news) */
		for (;;) {
			long end = lseek(fd, 0, SEEK_END);
			if (end < at) at = 0;   /* (emptied: the stack started again) */
			ssize_t n;
			int changed = 0, voice = 0;
			lseek(fd, at, SEEK_SET);
			while ((n = read(fd, b, sizeof(b) - 1)) > 0) {
				b[n] = 0, at += n;
				if (strstr(b, " battery ") || strstr(b, " volume ") || strstr(b, " conn ") || strstr(b, " anc ")) changed = 1;
				if (strstr(b, " button voice ")) voice = 1;   /* treat both 1 and 0 as a press: the headset's
					on/off state does not match ours */
			}
			if (changed) tell("headset", 1);
			if (voice) tell("headset", 2);
			char ev[256];
			if (read(in, ev, sizeof(ev)) <= 0 && errno != EINTR) break;   /* (blocks: no CPU until the log grows) */
			struct inotify_event *e = (struct inotify_event *)ev;
			if (e->mask & IN_IGNORED) break;   /* (the file replaced) */
		}
		inotify_rm_watch(in, wd);
		close(fd);
		at = 0;
		sleep(2);
	}
#else
	(void)tell;
#endif
}
