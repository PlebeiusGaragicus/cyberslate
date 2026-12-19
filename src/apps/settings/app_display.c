/*
 * app_display.c — Settings › Display: display power-down timeouts, magnetic sleep cover, and active wake holds.
 *
 *   SLEEP          Sleep after 2 | 5 | 10 | 30 min untouched: single idle timeout (awake.c, config/power.conf
 *                  sleep_min) covering every app, paused players, and the delay before a playing player's sleep screen.
 *                  Auto Sleep while listening: mirrors the players' header toggle (power.conf listen_doze).
 *   COVER          Magnetic sleep cover (cover.c, config/startup.conf cover=on|off): when on, opening the cover wakes
 *                  straight to the last screen without unlock and closing puts the slate to sleep; when off, the Hall
 *                  magnet sensor is ignored so stray magnets in a bag or pocket cannot wake it.
 *   KEEPING IT AWAKE NOW   lists awake.c's active wake holds, or shows the time remaining until sleep if none.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cyberslate.h"
#include "settings.h"

enum { HOT_SLEEP0 = SETTING_HOT0, HOT_AUTO = SETTING_HOT0 + 10, HOT_COVER };
static const int MINS[] = {2, 5, 10, 30};
static const char *const MIN_L[] = {"2 min", "5 min", "10 min", "30 min"};
static long shown = -1;

/* Display tile icon: a slate bezel with a lit screen corner/sun */
void icon_display(double cx, double cy, double s, int g) {
	double w = s * 0.64, h = s * 0.80, x = cx - w / 2, y = cy - h / 2, t = s * 0.06;
	round_frame(x, y, w, h, s * 0.08, t, g);
	round_frame(x + s * 0.09, y + s * 0.09, w - s * 0.18, h - s * 0.22, s * 0.03, t * 0.65, g);
	double sx = cx, sy = cy - s * 0.04, r = s * 0.09;
	disc(sx, sy, r, g);
	for (int k = 0; k < 8; k++) {
		double a = k * (M_PI / 4.0);
		line(sx + cos(a) * (r + s * 0.04), sy + sin(a) * (r + s * 0.04),
		     sx + cos(a) * (r + s * 0.09), sy + sin(a) * (r + s * 0.09), t * 0.6, g);
	}
}

static long look(void) {   /* what the page shows: a change, drawn again */
	char h[4][120];
	int n = awake_holds_text(h, 4);
	long k = awake_sleep_min() * 7 + awake_listen_doze() * 3 + cover_on() * 11 + n * 17 +
		 (long)(awake_idle_left() / 60) * 19;
	for (int i = 0; i < n; i++) k = k * 31 + (long)strlen(h[i]);
	return k;
}

static void dp_draw(void) {
	clear_screen(WHITE);
	header("Display", NULL, 0);
	shown = look();
	double y = HEADER_H + 6;
	y = setting_section(y, "SLEEP");
	int cur = 2, m = awake_sleep_min();
	for (int i = 0; i < 4; i++) cur = MINS[i] == m ? i : cur;
	y = setting_choice(y, "Sleep after, untouched", MIN_L, 4, cur, HOT_SLEEP0);
	y = setting_switch(y, HOT_AUTO, "Auto Sleep while listening",
			   "Playing untouched that long: the sleep screen", awake_listen_doze());
	y = setting_section(y, "COVER");
	int cv = cover_on();
	y = setting_switch(y, HOT_COVER, "Magnetic sleep cover",
			   cv ? "Opening wakes without unlock; closing sleeps"
			      : "Magnet sensor off; only the power button wakes", cv);
	y = setting_section(y, "KEEPING IT AWAKE NOW");
	char h[4][120];
	int n = awake_holds_text(h, 4);
	if (!n) {
		char sub[120];
		double left = awake_idle_left();
		snprintf(sub, sizeof(sub), left > 60 ? "Nothing: it sleeps in %.0f min untouched"
						     : "Nothing: it sleeps in a minute untouched",
			 ceil(left / 60));
		text_wrap(SANS, 10, MARGIN, y + 6, DW - 2 * MARGIN, 2, 0, LEFT, DARK, sub);
	}
	for (int i = 0; i < n; i++, y += 52) text_wrap(SANS, 9.5, MARGIN, y + 6, DW - 2 * MARGIN, 1, 0, LEFT, BLACK, h[i]);
}

static void dp_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_BACK) { pop(); return; }
	if (h >= HOT_SLEEP0 && h < HOT_SLEEP0 + 4) awake_set_sleep_min(MINS[h - HOT_SLEEP0]);
	else if (h == HOT_AUTO) awake_set_listen_doze(!awake_listen_doze());
	else if (h == HOT_COVER) cover_set(!cover_on());
	else return;
	redraw(RD_FAST);
}

static void dp_tick(void) {
	if (look() != shown && !redraw_pending()) redraw(RD_FAST);
}

Screen display_screen = {.name = "display", .draw = dp_draw, .event = dp_event, .tick = dp_tick, .tick_ms = 2000};
