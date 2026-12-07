/*
 * app_sync.c — Utilities › Sync (2026-11-15, the user: "Add a new "Sync" utility and move the setting into that... we
 * can then set the schedule for updates there as well as other power related questions"). The CyberSlate's only.
 *
 *   Updates while asleep (Off | Midnight | 4 a day): Screensaver's setting until today, the same control
 *   (app_screensaver.c screensaver_updates_draw; config/screensaver.conf update=), now here (screensaver_updates_here 0).
 *   Under it: which sleep screens it changes (sleepscreen.c sleep_wake_modes: Today) and what the chosen one is.
 * The place for the sleep's other power settings as they come.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "rossini.h"

/* two arrows chasing each other round a circle */
void icon_sync(double cx, double cy, double s, int g) {
	double r = s * 0.30, t = s * 0.07, a = s * 0.13;
	arc(cx, cy, r, t, 200, 330, g), arc(cx, cy, r, t, 20, 150, g);
	for (int k = 0; k < 2; k++) {   /* (a head at each arc's clockwise end: 330° and 150°) */
		double th = (k ? 150 : 330) * M_PI / 180, ex = cx + r * cos(th), ey = cy + r * sin(th);
		double tx = -sin(th), ty = cos(th);   /* (clockwise, on a screen whose y grows down) */
		double nx = cos(th), ny = sin(th);
		double xy[] = {ex + tx * a, ey + ty * a, ex - nx * a * 0.9, ey - ny * a * 0.9, ex + nx * a * 0.9, ey + ny * a * 0.9};
		polygon(xy, 3, g);
	}
}

static void sy_draw(void) {
	clear_screen(WHITE);
	header("Sync", NULL, 0);
	text_wrap(SANS, 9.5, MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
		  "When the Kindle wakes by itself to fetch while it sleeps");
	double y = screensaver_updates_draw(HEADER_H + 90);
	const char *m = screensaver_mode();
	char say[200];
	snprintf(say, sizeof(say), "%s",
		 !strcmp(m, "today") ? "Your sleep screen is Today, the one these wakes update: its calendars and to-dos."
				     : "Only the Today sleep screen updates while asleep. Yours isn't Today (Screensaver), so the "
				       "Kindle never wakes for it.");
	text_wrap(SANS, 9, MARGIN, y + 10, DW - 2 * MARGIN, 3, 0, LEFT, DARK, say);
}
static void sy_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	screensaver_updates_event(e);
}
Screen sync_screen = {.name = "sync", .draw = sy_draw, .event = sy_event};
