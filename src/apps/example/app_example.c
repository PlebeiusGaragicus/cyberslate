/*
 * app_example.c — the smallest whole app, to copy (docs/writing-an-app.md walks through it). "Tally": a number with
 * − and +, kept in config/example.conf; Reset asks first (the no-single-tap-delete rule); "Ask the clock" runs a
 * command off the loop; its Settings page (Apps › hold the tile) picks the step.
 *
 * It has no tile (util -1 in the app table): `cyberslate example` opens it, tools/shots.sh draws it, so it is
 * built and checked with everything else and cannot go stale. Nothing here is special-cased anywhere else: the row in
 * app_apps.c's table, what that row names in app_example.h and the file's name in tools/build.sh are all an app needs.
 * It includes the toolkit and its own header; what it would ask of the system is in src/shell/os.h, and no other
 * header of the system's is an app's to include (tools/layers.py checks it).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_example.h"
#include "cfg.h"
#include "settings.h"
#include "ui.h"

/* ---- what it keeps: CYBERSLATE_HOME/config/example.conf (count=, step=) ---------------------------------------------------- */
static void conf(char *p, size_t n) { cfg_path(p, n, "example.conf"); }
static long conf_get(const char *key, long def) {
	char p[700], v[24];
	conf(p, sizeof(p));
	return cfg_get(p, key, v, sizeof(v)) ? atol(v) : def;
}
static void conf_set(const char *key, long v) {
	char p[700];
	conf(p, sizeof(p));
	if (cfg_seti(p, key, v) != 0) logm("example: can't write %s", p);
}

/* ---- the screen: everything is drawn in draw(); an event changes state and asks for a redraw -------------------------- */
enum { HOT_LESS = 1, HOT_MORE, HOT_RESET, HOT_CLOCK };   /* (HOT_BACK is the header's: ui.h) */
static long count;
static char clock_said[64];   /* what the command printed ("" before, "…" while it runs) */
#define BTN 120.0             /* − and +: outlined circles, so a press inverts the circle (the highlight rule) */

static void ex_draw(void) {
	clear_screen(WHITE);
	header("Tally", NULL, 0);
	char t[32];
	snprintf(t, sizeof(t), "%ld", count);
	text_box(BOLD, 60, MARGIN, 250, DW - 2 * MARGIN, 160, CENTRE, BLACK, t);
	double cy = 520, lx = DW / 2 - 130, rx = DW / 2 + 130;
	ring(lx, cy, BTN / 2, 3, BLACK), hline(lx - 22, lx + 22, cy, 5, BLACK);
	hot(HOT_LESS, lx - BTN / 2, cy - BTN / 2, BTN, BTN, BTN / 2);
	ring(rx, cy, BTN / 2, 3, BLACK), hline(rx - 22, rx + 22, cy, 5, BLACK), line(rx, cy - 22, rx, cy + 22, 5, BLACK);
	hot(HOT_MORE, rx - BTN / 2, cy - BTN / 2, BTN, BTN, BTN / 2);
	button(HOT_CLOCK, MARGIN, 680, DW - 2 * MARGIN, 84, "Ask the clock", 0);
	if (clock_said[0]) text_box(SANS, 11, MARGIN, 774, DW - 2 * MARGIN, 44, CENTRE, DARK, clock_said);
	button(HOT_RESET, MARGIN, DH - 130, DW - 2 * MARGIN, 96, "Reset", 0);
}
static void reset_yes(void *ctx) { (void)ctx; count = 0, conf_set("count", 0), logm("example: reset"), redraw(RD_FAST); }
/* a slow thing never runs on the loop: spawn() runs the command in a child and calls back with what it printed */
static void clock_done(int status, const char *out, void *ctx) {
	(void)ctx;
	snprintf(clock_said, sizeof(clock_said), "%.*s", (int)strcspn(out ? out : "", "\n"), status == 0 && out ? out : "It didn't answer");
	redraw(RD_FAST);
}
static void ex_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_LESS || e->hot == HOT_MORE) {
		count += (e->hot == HOT_MORE ? 1 : -1) * conf_get("step", 1);
		conf_set("count", count);
	} else if (e->hot == HOT_RESET) {
		ui_confirm(e->y, "Reset count?", "The count goes back to 0.", "Reset", reset_yes, NULL);
		return;
	} else if (e->hot == HOT_CLOCK) {
		snprintf(clock_said, sizeof(clock_said), "\xe2\x80\xa6");
		spawn("date '+%H:%M:%S'", clock_done, NULL);
	} else return;
	redraw(RD_FAST);
}
static void ex_enter(void) { count = conf_get("count", 0), clock_said[0] = 0; }
Screen example_screen = {.name = "example", .enter = ex_enter, .draw = ex_draw, .event = ex_event};

/* ---- its Settings page (Apps › hold the tile): rows drawn with toolkit/settings.h, named in the app table -------------- */
static const int STEPS[] = {1, 5, 10};
enum { HOT_SET_STEP0 = SETTING_HOT0 };
double example_settings(double y) {
	static const char *const L[] = {"1", "5", "10"};
	long s = conf_get("step", 1);
	y = setting_section(y, "COUNTING");
	y = setting_choice(y, "Each tap adds", L, 3, s == 5 ? 1 : s == 10 ? 2 : 0, HOT_SET_STEP0);
	return y;
}
int example_settings_tap(const Ev *e) {
	if (e->hot < HOT_SET_STEP0 || e->hot >= HOT_SET_STEP0 + 3) return 0;
	conf_set("step", STEPS[e->hot - HOT_SET_STEP0]);
	redraw(RD_FAST);
	return 1;
}

/* its tile's drawing (white on the black tile in Apps; G is the colour to draw in) */
void icon_example(double cx, double cy, double s, int g) {
	for (int k = -1; k <= 1; k++) line(cx + k * s * 0.16, cy - s * 0.22, cx + k * s * 0.16, cy + s * 0.22, s * 0.07, g);
	line(cx - s * 0.30, cy + s * 0.14, cx + s * 0.30, cy - s * 0.14, s * 0.07, g);
}
