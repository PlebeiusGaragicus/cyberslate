/*
 * app_power.c — Utilities › Power (2026-11-21, docs/plan-power.md step 5: "What the user sets, and nothing else").
 * The CyberSlate's only.
 *
 *   SLEEP          Sleep after 2 | 5 | 10 | 30 min untouched: the one setting (awake.c, config/power.conf sleep_min;
 *                  the user: "One setting for how long until it sleeps itself"), for any app, a paused player, and
 *                  the wait before the player's sleep screen while it plays.
 *                  Auto Sleep while listening: the players' header toggle, the same switch (power.conf listen_doze).
 *   RADIOS         Boondocking: Wi-Fi off no matter what, Bluetooth works (radio.c; also the control center's tile).
 *                  No emissions: no Wi-Fi, no Bluetooth; asked once more while sound plays (it stops it: the Basic's
 *                  audio is Bluetooth only). Placed here by us, not the user: easy to move (one row).
 *                  Bluetooth off when unused: after 15 min on with nothing connected (radio.conf bt_idle_min; #55).
 *   KEEPING IT AWAKE NOW   awake.c's live holds, a line each, or when it sleeps if nothing holds it.
 * Each switch is the user's own tap; a mode holds until the same switch goes off again.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "abook.h"
#include "cfg.h"
#include "rossini.h"
#include "settings.h"

enum { HOT_SLEEP0 = SETTING_HOT0, HOT_AUTO = SETTING_HOT0 + 10, HOT_BOON, HOT_NOEMIT, HOT_BTIDLE };
static const int MINS[] = {2, 5, 10, 30};
static const char *const MIN_L[] = {"2 min", "5 min", "10 min", "30 min"};
static double ne_armed;   /* No emissions tapped once while sound plays: a second tap within 4 s */
static long shown = -1;

/* a lightning bolt (Start up has the ⏻) */
void icon_power(double cx, double cy, double s, int g) {
	double k = s * 1.3, b[] = {cx + k * 0.08, cy - k * 0.38, cx - k * 0.20, cy + k * 0.04, cx - k * 0.01, cy + k * 0.04,
				   cx - k * 0.08, cy + k * 0.38, cx + k * 0.20, cy - k * 0.06, cx + k * 0.01, cy - k * 0.06};
	polygon(b, 6, g);
}
/* Boondocking: a tent, its door open */
void icon_tent(double cx, double cy, double s, int g) {
	double w = s * 0.62, h = s * 0.48, t = s * 0.07, x0 = cx - w / 2, yb = cy + h / 2, yt = cy - h / 2;
	line(x0, yb, cx, yt, t, g), line(cx, yt, x0 + w, yb, t, g), line(x0 - t, yb, x0 + w + t, yb, t, g);
	line(cx, yt + h * 0.35, cx - w * 0.14, yb, t * 0.8, g), line(cx, yt + h * 0.35, cx + w * 0.14, yb, t * 0.8, g);
}
static int bt_idle_on(void) {
	char p[600];
	cfg_path(p, sizeof(p), "radio.conf");
	return cfg_int(p, "bt_idle_min", 15) > 0;
}
static int sounding(void) { return ab_state() == 1 || reader_listen_state() == 1 || pinknoise_playing(); }
static long look(void) {   /* what the page shows: a change, drawn again */
	char h[4][120];
	int n = awake_holds_text(h, 4);
	long k = awake_sleep_min() * 7 + awake_listen_doze() * 3 + radio_mode() * 11 + bt_idle_on() * 13 + n * 17 +
		 (long)(awake_idle_left() / 60) * 19 + (ne_armed > 0 && now_ms() - ne_armed < 4000) * 23;
	for (int i = 0; i < n; i++) k = k * 31 + (long)strlen(h[i]);
	return k;
}
static void pw_draw(void) {
	clear_screen(WHITE);
	header("Power", NULL, 0);
	shown = look();
	double y = HEADER_H + 6;
	y = setting_section(y, "SLEEP");
	int cur = 2, m = awake_sleep_min();
	for (int i = 0; i < 4; i++) cur = MINS[i] == m ? i : cur;
	y = setting_choice(y, "Sleep after, untouched", MIN_L, 4, cur, HOT_SLEEP0);
	y = setting_switch(y, HOT_AUTO, "Auto Sleep while listening", "Playing untouched that long: the sleep screen", awake_listen_doze());
	y = setting_section(y, "RADIOS");
	int rm = radio_mode();
	char sub[120];
	if (rm == RADIO_BOONDOCKING) {
		time_t t = (time_t)radio_mode_since();
		char d[40] = "";
		if (t) strftime(d, sizeof(d), " \xc2\xb7 since %b %e", localtime(&t));
		snprintf(sub, sizeof(sub), "Wi-Fi off, whatever asks%s", d);
	} else snprintf(sub, sizeof(sub), "Wi-Fi off, whatever asks; Bluetooth works");
	y = setting_switch(y, HOT_BOON, "Boondocking", sub, rm == RADIO_BOONDOCKING);
	int armed = ne_armed > 0 && now_ms() - ne_armed < 4000;
	y = setting_switch(y, HOT_NOEMIT, "No emissions", armed ? "Tap again: the sound stops with Bluetooth"
								  : "No Wi-Fi, no Bluetooth, no sound", rm == RADIO_NO_EMISSIONS);
	y = setting_switch(y, HOT_BTIDLE, "Bluetooth off when unused", "After 15 min on with nothing connected", bt_idle_on());
	y = setting_section(y, "KEEPING IT AWAKE NOW");
	char h[4][120];
	int n = awake_holds_text(h, 4);
	if (!n) {
		double left = awake_idle_left();
		snprintf(sub, sizeof(sub), left > 60 ? "Nothing: it sleeps in %.0f min untouched" : "Nothing: it sleeps in a minute untouched",
			 ceil(left / 60));
		text_wrap(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK, sub);
	}
	for (int i = 0; i < n; i++, y += 52) text_wrap(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 1, 0, LEFT, BLACK, h[i]);
}
static void pw_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_BACK) { pop(); return; }
	if (h >= HOT_SLEEP0 && h < HOT_SLEEP0 + 4) awake_set_sleep_min(MINS[h - HOT_SLEEP0]);
	else if (h == HOT_AUTO) awake_set_listen_doze(!awake_listen_doze());
	else if (h == HOT_BOON) radio_mode_set(radio_mode() == RADIO_BOONDOCKING ? RADIO_NORMAL : RADIO_BOONDOCKING, "Settings \xe2\x80\xba Power");
	else if (h == HOT_NOEMIT) {
		int on = radio_mode() == RADIO_NO_EMISSIONS;
		if (!on && sounding() && !(ne_armed > 0 && now_ms() - ne_armed < 4000)) { ne_armed = now_ms(); redraw(RD_FAST); return; }
		ne_armed = 0;
		radio_mode_set(on ? RADIO_NORMAL : RADIO_NO_EMISSIONS, "Settings \xe2\x80\xba Power");
	} else if (h == HOT_BTIDLE) {
		char p[600];
		cfg_path(p, sizeof(p), "radio.conf");
		cfg_seti(p, "bt_idle_min", bt_idle_on() ? 0 : 15);
		logm("power: Bluetooth off when unused: %s", bt_idle_on() ? "after 15 min" : "never");
	} else return;
	redraw(RD_FAST);
}
static void pw_tick(void) {
	if (look() != shown && !redraw_pending()) redraw(RD_FAST);
}
Screen power_screen = {.name = "power", .draw = pw_draw, .event = pw_event, .tick = pw_tick, .tick_ms = 2000};
