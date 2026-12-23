/*
 * light.c — the screen light and its warmth, as the shell sees them.
 *
 * Both are cyberslate-powerd's (docs/device-contract.md): it keeps the level the user set, fades every change, takes
 * the light to 0 in a sleep and brings it back at the wake, holds a level set meanwhile for the wake, and in standby
 * lights a light that is at 0 while the slate is handled (standby.c says so: `stir`). Here
 * are the asking (light_set, warmth_set, warmth_ref) and what was last heard, to draw by. Nothing here decides a
 * level or times a fade.
 *
 * warmth_ref: an app showing pictures in colour asks for no warmth while it is in front. The daemon keeps the user's
 * warmth and gives it back when the app says so, or when the shell is gone.
 *
 * The bezel LED blinks while the microphone is hot and is steady while a message waits (light_mic_pulse).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "player_ui.h"
#include "cyberslate.h"

#define LIGHT_LAST run_path("light")   /* "LEVEL MAX", for the first draw of a process (light_recall) and battery.tsv */

static int light_lv = -1, light_mx = 24;   /* what the daemon last said, or was last asked */
static int light_said = -1, light_said_mx;
static int wm_lv = -2, wm_mx = 10, wm_ref;   /* the user's warmth (-2 not asked yet, -1 none on this device) */
static int led_said = -1;   /* the bezel LED as last asked: 0 off, 1 steady, 2 blinking (-1: not yet) */

static void light_note(void) {
	if (light_lv < 0 || (light_lv == light_said && light_mx == light_said_mx)) return;
	char b[32];
	snprintf(b, sizeof(b), "%d %d\n", light_lv, light_mx);
	write_file(LIGHT_LAST, b);
	light_said = light_lv, light_said_mx = light_mx;
}
static int clamp_int(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int light_ask(void) {   /* 1: the daemon answered, and it differs from what was known */
	char b[64];
	int lv = -1, mx = 24;
	if (!powerd_active() || powerd_cmd("light get", b, sizeof(b)) != 0 || sscanf(b, "ok %d %d", &lv, &mx) < 1 || lv < 0) return 0;
	if (mx <= 0) mx = light_mx;
	int diff = lv != light_lv || mx != light_mx;
	light_lv = lv, light_mx = mx;
	light_note();
	return diff;
}
void light_read(void) { light_ask(); }
void light_read_bg(void (*changed)(void)) {
	if (light_ask() && changed) changed();
}
int light_recall(void) {
	char b[32];
	int lv, mx;
	if (light_lv >= 0) return 1;
	if (read_file(LIGHT_LAST, b, sizeof(b)) <= 0 || sscanf(b, "%d %d", &lv, &mx) != 2 || lv < 0 || mx <= 0) return 0;
	light_lv = light_said = lv, light_mx = light_said_mx = mx;
	return 1;
}
int light_level(void) { return light_lv < 0 ? 0 : light_lv; }
int light_max(void) { return light_mx; }
void light_set(int n) {
	light_lv = clamp_int(n, 0, light_mx);
	if (powerd_active()) {
		char c[32];
		snprintf(c, sizeof(c), "light set %d", light_lv);
		powerd_cmd(c, NULL, 0);
	}
	light_note();
	logm("light %d", light_lv);
}

/* The bezel LED (docs/device-contract.md): blinking while the microphone is hot, steady while a message waits for the
 * owner (Messages only, for now), otherwise off; off in a sleep, the daemon's doing. Asked each second (os_mic_sync),
 * said to the daemon at a change. */
void light_mic_pulse(int hot) {
	int want = !cyberslate_awake() ? 0 : hot ? 2 : wn_unread_count() > 0 ? 1 : 0;
	if (want == led_said) return;
	led_said = want;
	if (powerd_active()) powerd_cmd(want == 2 ? "led blink" : want == 1 ? "led on" : "led off", NULL, 0);
	logm("led: %s", want == 2 ? "the microphone is hot: blinking" : want == 1 ? "a message waits: steady" : "off");
}
void light_sleeping(void) { led_said = 0; }   /* (power 1: the daemon has put the LED out) */
/* (the power daemon started again: what the shell is the one to say, it says anew: the LED at the next look, and
 * that an app in front wants no warmth) */
void light_said_again(void) {
	led_said = -1;
	if (wm_ref && powerd_active()) powerd_cmd("warmth ref on", NULL, 0);
}
/* (os.h) the night's hours have begun (WARMTH 0…: the night's own; < 0: the day's) or ended: the light in them is the
 * power daemon's to keep */
void light_night(int on, int warmth) {
	if (!powerd_active()) return;
	char c[32];
	if (on && warmth >= 0) snprintf(c, sizeof(c), "night on %d", warmth);
	else snprintf(c, sizeof(c), on ? "night on" : "night off");
	powerd_cmd(c, NULL, 0);
}

/* ---- warmth ----------------------------------------------------------------------------------------------------------- */
int warmth_read(void) {
	if (wm_lv == -1) return -1;
	char b[64] = "";
	int lv = -1, mx = 0, ref = 0;
	if (powerd_active() && powerd_cmd("warmth get", b, sizeof(b)) == 0 && sscanf(b, "ok %d %d %d", &lv, &mx, &ref) >= 2 && lv >= 0 && mx > 0) {
		wm_lv = lv, wm_mx = mx, wm_ref = ref;
		return wm_lv;
	}
	wm_lv = -1;
	return -1;
}
int warmth_level(void) { return wm_ref ? 0 : wm_lv; }   /* what is lit now */
int warmth_max(void) { return wm_mx; }
int warmth_is_ref(void) { return wm_ref; }
void warmth_set(int n) {   /* (set by hand: that is the user's now, and no app's reference any more) */
	if (wm_lv == -2) warmth_read();
	if (wm_lv < 0 || !powerd_active()) return;
	char c[32];
	wm_lv = clamp_int(n, 0, wm_mx);
	if (wm_ref) wm_ref = 0, powerd_cmd("warmth ref off", NULL, 0);
	snprintf(c, sizeof(c), "warmth set %d", wm_lv);
	powerd_cmd(c, NULL, 0);
	logm("warmth %d", wm_lv);
}
void warmth_ref(int on, const char *who) {
	on = on != 0;
	if (wm_lv == -2) warmth_read();
	if (wm_lv < 0 || on == wm_ref || !powerd_active()) return;
	wm_ref = on;
	powerd_cmd(on ? "warmth ref on" : "warmth ref off", NULL, 0);
	logm("warmth: %s: %s", who ? who : "an app", on ? "none, for colour" : "the user's again");
}

void icon_moon(double cx, double cy, double r, int g, int bg) {
	disc(cx, cy, r, g);
	disc(cx + r * 0.5, cy - r * 0.32, r * 0.86, bg);
}

void light_icon(double cx, double cy, double s) {
	if (light_lv <= 0) { icon_moon(cx, cy, s * 0.26, GRAY, WHITE); return; }
	int lit = (int)ceil(8.0 * light_lv / light_mx);
	disc(cx, cy, s * 0.17, BLACK);
	for (int i = 0; i < 8; i++) {
		double a = -M_PI / 2 + i * M_PI / 4;
		line(cx + s * 0.27 * cos(a), cy + s * 0.27 * sin(a), cx + s * 0.42 * cos(a), cy + s * 0.42 * sin(a), s * 0.075,
		     i < lit ? BLACK : LIGHT);
	}
}
