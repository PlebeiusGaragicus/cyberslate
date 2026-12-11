/*
 * headset.c — the Bluetooth headset, as our own stack tells it (2026-11-30; the user: "do the battery reading and put
 * it in the control center. Also, let's add a volume control to control center", then "replace the volume control we
 * currently have in our players with a true headset control group").
 *
 * rossini-hfp.so (helpers/rossini_hfp.c, inside our btmanagerd) keeps /var/tmp/rossini-hfp.state: the headset's
 * battery (Apple's accessory report over Hands-Free, tens of a percent), its own volume for music (AVRCP's absolute
 * volume, 0–127: what its buttons change) and whether it is connected for calls (its microphone). Here that is read
 * (when asked, at most every 300 ms; at once after an event), the volume is set (`volume N` into rossini-hfp's FIFO)
 * and the control center's row is drawn (status.c's status_head, set by cyberslate.c):
 *     (its picture)  NAME                          − ▁▂▃▅▆ +
 *                    Battery 80 %
 * A headset that doesn't tell its volume has no − +; nothing connected (or Amazon's stack: ours off, or the Oasis):
 * grey headphones, "No headphones", and Bluetooth off or "Not connected" (the row is always there since 2026-12-05).
 * The players' volume pill is this volume too when the headset tells it (player_ui.c: player_vol_*), their own gain
 * otherwise.
 *
 * Its events (the shell's watcher child, prog_watch_main → headset_watch_main: inotify on rossini-hfp's log, no
 * polling) come as `headset N` to headset_event: 1 something changed (redraw what shows it), 2 the headset's
 * voice-assistant press (headset_voice, set by cyberslate.c: a voice memo in Journal).
 * Previews: KAPPS_HEADSET="VOLUME BATTERY CALLS KIND [ANC [CHARGING]]" (0–127, 0–100, 0|1, the device class,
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
#include "rossini.h"
#include "shell.h"
#include "player_ui.h"

#define HS_STATE "/var/tmp/rossini-hfp.state"
#define HS_CMD "/var/tmp/rossini-hfp.cmd"
#define HS_LOG "/var/tmp/rossini-hfp.log"
#define VOL_STEP 8   /* of 127: sixteen steps, as headsets' own buttons */

static int hs_vol = -1, hs_batt = -1, hs_batt_chg, hs_calls, hs_kind, hs_anc = -1;
static double read_at = -1e9, set_at = -1e9, anc_set_at = -1e9;
void (*headset_voice)(void);

static int kv(const char *b, const char *key, int def) {
	size_t n = strlen(key);
	for (const char *p = b; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL)
		if (!strncmp(p, key, n) && p[n] == '=') return atoi(p + n + 1);
	return def;
}
static int stack_up(void) {   /* our btmanagerd runs (btstack.sh's pid file) */
	char b[32];
	return read_file("/var/tmp/rossini-hfp.pid", b, sizeof(b)) > 0 && atoi(b) > 1 && kill(atoi(b), 0) == 0;
}
int headset_stack(void) {   /* (rossini.h; previews: KAPPS_HEADSET set says it runs) */
	return getenv("KAPPS_HEADSET") ? 1 : stack_up();
}
/* previews and tests: KAPPS_HEADSET is "VOLUME BATTERY CALLS KIND", or "@FILE" holding that (a test changes it, then
 * tells `headset 1`: dictate-test.py's headset connecting under an open keyboard) */
static const char *preview(char *b, size_t n) {
	const char *pv = getenv("KAPPS_HEADSET");
	if (pv && pv[0] == '@') return read_file(pv + 1, b, n) > 0 ? b : "";
	return pv;
}
static void hs_read(void) {
	if (now_ms() - read_at < 300) return;
	read_at = now_ms();
	char b[256], pb[64];
	const char *pv = preview(pb, sizeof(pb));
	int vol = -1, batt = -1, chg = 0, calls = 0, kind = 0, anc = -1;
	if (pv) sscanf(pv, "%d %d %d %d %d %d", &vol, &batt, &calls, &kind, &anc, &chg);
	else if (bt_state() != 0 && stack_up() && read_file(HS_STATE, b, sizeof(b)) > 0)   /* (a file left by a stack that ended says nothing) */
		vol = kv(b, "volume", -1), batt = kv(b, "battery", -1), chg = kv(b, "battery_charging", 0),
		calls = kv(b, "calls", 0), kind = kv(b, "kind", 0), anc = kv(b, "anc", -1);
	if (now_ms() - set_at < 1500 && hs_vol >= 0 && vol >= 0) vol = hs_vol;   /* (what was just asked stands till the headset's answer is in) */
	if (now_ms() - anc_set_at < 2000 && hs_anc >= 1 && anc >= 0) anc = hs_anc;
	hs_vol = vol, hs_batt = batt, hs_batt_chg = batt >= 0 && chg > 0 ? 1 : 0, hs_calls = calls, hs_kind = kind, hs_anc = anc;
}
/* connected for calls now, by the files themselves (rossini.h): for a process that isn't the app (radio.c's guard, a
 * child of the watcher: no events reach it, and bt_state() is never known there) */
int headset_calls_now(void) {
	char b[256], pb[64];
	const char *pv = preview(pb, sizeof(pb));
	int vol, batt, calls = 0, kind;
	if (pv) return sscanf(pv, "%d %d %d %d", &vol, &batt, &calls, &kind) >= 3 && calls > 0;
	return stack_up() && read_file(HS_STATE, b, sizeof(b)) > 0 && kv(b, "calls", 0) > 0;
}
int headset_volume(void) { hs_read(); return hs_vol < 0 ? -1 : (hs_vol * 100 + 63) / 127; }
int headset_battery(void) { hs_read(); return hs_batt; }
int headset_battery_charging(void) { hs_read(); return hs_batt_chg; }
int headset_calls(void) { hs_read(); return hs_calls; }
int headset_anc(void) { hs_read(); return hs_anc; }
int headset_look(void) { hs_read(); return (hs_vol + 2) * 1000 + (hs_batt + 2) * 3 + hs_batt_chg * 19 + hs_calls + hs_kind * 7 + (hs_anc + 2) * 13; }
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
	logm("headset: anc %d%s", mode, fd < 0 ? " (rossini-hfp isn't listening)" : "");
}
void headset_volume_step(int dir) {
	hs_read();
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
	logm("headset: volume %d of 127%s", v, fd < 0 ? " (rossini-hfp isn't listening)" : "");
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
/* always shown (the user, 2026-12-05: "The headphones row in the control center should always show - even with nothing
 * connected"): with nothing connected, grey headphones and why (Bluetooth off, or nothing connected) */
static int row_shown(void) { return 1; }
static int row_on(void) { hs_read(); return hs_vol >= 0 || hs_batt >= 0 || hs_calls || (bt_state() == 2 && bt_name()[0]); }
static double row_height(void) { return row_on() && hs_anc >= 0 ? 166.0 : 96.0; }
/* What it is, as a picture (the user, 2026-11-30: "instead of 'Mic ready' we can show a headset icon vs headsets without
 * mics get the current headphone icon.. devices that are 'speakers' can have a speaker icon"): a speaker for what calls
 * itself a loudspeaker, portable audio, car audio or hi-fi (Bluetooth's device class); headphones with a microphone on
 * a boom when it is connected for calls; headphones otherwise */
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
static void row_draw(double x, double y, double w, double h, int hot0) {
	int on = row_on();
	double top_h = on && hs_anc >= 0 ? 92.0 : h;
	double cy = y + top_h / 2, tx = x + 86, vw = hs_vol >= 0 ? 300 : 0, tw = w - 86 - vw - (vw ? 16 : 0);
	char name[96], sub[96] = "";
	if (!on) {
		icon_headphones(x + 40, cy - 2, 62, GRAY, 0);
		hot_plain(hot0 + 2, x, y, w, h);
		text_box(SEMI, 11.5, tx, y + 8, tw, 44, LEFT, DARK, "No headphones");
		text_box(SANS, 9.5, tx, y + 48, tw, 34, LEFT, DARK, bt_state() == 0 ? "Bluetooth is off" : "Not connected");
		return;
	}
	if (is_speaker()) icon_speaker(x + 40, cy - 2, 62, BLACK);
	else icon_headphones(x + 40, cy - (hs_calls ? 6 : 2), 62, BLACK, hs_calls);
	snprintf(name, sizeof(name), "%s", bt_name()[0] ? bt_name() : is_speaker() ? "Speaker" : "Headphones");
	hot_plain(hot0 + 2, x, y, w - vw - (vw ? 12 : 0), top_h);   /* (the row itself: a tap on it does nothing, and doesn't close the panel: ticket #92) */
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
	if (k == 0 || k == 1) headset_volume_step(k ? 1 : -1);
	else if (k == 3) headset_anc_set(2);
	else if (k == 4) headset_anc_set(3);
	else if (k == 5) headset_anc_set(1);
	return 1;
}
const StatusHead headset_row = {row_shown, row_height, row_draw, row_tap, headset_look};

/* ---- the watcher's child: rossini-hfp's log, as it grows ------------------------------------------------------- */
void headset_watch_main(void (*tell)(const char *what, int value)) {
#ifdef __linux__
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
				if (strstr(b, " button voice ")) voice = 1;   /* (1 or 0: the headset's idea of on or off isn't ours;
					a press either way. 0 came after every call before sco_session sent novr, 2026-11-30) */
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
