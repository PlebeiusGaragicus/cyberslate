/*
 * standby.c — standby as the shell sees it (docs/device-contract.md, "The three states").
 *
 * The state is cyberslate-powerd's. The shell asks for it (standby_ask: a tap of the power button, the time untouched:
 * powermenu.c, awake.c) and for the way out (standby_wake), and is told (`standby`, `awake`: watchers.c →
 * standby_began, standby_ended). What it keeps is what it was told, to draw by: slate_standby(). What keeps a standby
 * from becoming a sleep is awake.c's to report (`stay`); the 2 minutes and the sleep are the daemon's.
 *
 * In standby a finger, the pen, the front buttons and a keyboard do nothing (ui_input_off), and the system's face is on
 * top: the screen it came from, blurred, with the time and what keeps the slate from sleeping.
 *
 * Not here yet: a face an app supplies (a player playing still shows its own sleep screen, and the slate stays awake
 * under it), the recording's face, the front buttons' labels, the pen's quick note.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cyberslate.h"
#include "shell.h"

static int on;              /* the daemon said standby, and not yet awake or a sleep */
static unsigned char *bg;   /* the screen it came from, blurred (W × H; NULL: white) */
static char shown[200];     /* what the face last drew: the minute, what stays it */

int slate_standby(void) { return on; }

void standby_began(const char *why);
void standby_ask(const char *why) {
	if (on || !powerd_active() || !cyberslate_awake() || lock_showing()) return;
	char cmd[96], r[64] = "";
	snprintf(cmd, sizeof(cmd), "standby %s", why && *why ? why : "asked");
	if (powerd_cmd(cmd, r, sizeof(r)) != 0) {
		logm("standby: %s: not taken (%s)", why ? why : "asked", r[0] ? r : "no answer");
		return;
	}
	standby_began(why);   /* (the face is up by the time this returns; the daemon's own `standby` line finds it so) */
}

void standby_ended(const char *why);
/* The face is down by the time this returns, so that what the caller opens next is not laid over it; the daemon's own
 * `awake` line then finds nothing left to do. */
void standby_wake(const char *why) {
	if (!on || !powerd_active()) return;
	char cmd[96];
	snprintf(cmd, sizeof(cmd), "wake %s", why && *why ? why : "asked");
	if (powerd_cmd(cmd, NULL, 0) == 0) standby_ended(why);
}

/* what the face says under the time: the first thing keeping the slate from sleeping, or that it is about to */
static void line_now(char *o, size_t n) {
	char h[2][120];
	if (awake_stays_text(h, 2) > 0) snprintf(o, n, "%s", h[0]);
	else snprintf(o, n, "Nothing is keeping it: asleep in 2 minutes");
}

static void sb_enter(void) { bg = blur_take(), shown[0] = 0; }
static void sb_leave(void) { free(bg), bg = NULL; }
static void sb_draw(void) {
	if (bg) blur_put(bg);
	else clear_screen(WHITE);
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char clock[16], line[160];
	strftime(clock, sizeof(clock), "%H:%M", &tm);
	line_now(line, sizeof(line));
	snprintf(shown, sizeof(shown), "%s|%s", clock, line);
	double cw = 640, ch = 330, cx = (DW - cw) / 2, cy = (DH - ch) / 2;
	round_rect(cx, cy, cw, ch, 28, WHITE);
	round_frame(cx, cy, cw, ch, 28, 3, BLACK);
	text_box(SEMI, 11, cx, cy + 30, cw, 30, CENTRE, DARK, "STANDBY");
	text_box(BOLD, 32, cx, cy + 84, cw, 110, CENTRE, BLACK, clock);
	text_wrap(SANS, 10.5, cx + 36, cy + 226, cw - 72, 2, 0, CENTRE, BLACK, line);
	text_box(SANS, 9.5, 0, DH - 54, DW, 30, CENTRE, DARK, "Press the power button to come back");
}
static void sb_tick(void) {   /* (once a second: drawn again only when the minute or the line changed) */
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char clock[16], line[160], now[200];
	strftime(clock, sizeof(clock), "%H:%M", &tm);
	line_now(line, sizeof(line));
	snprintf(now, sizeof(now), "%s|%s", clock, line);
	if (strcmp(now, shown)) redraw(RD_FAST);
}
static void sb_event(const Ev *e) { (void)e; }   /* (nothing reaches it: ui_input_off; a wake's event is not its) */
Screen standby_screen = {.name = "standby", .enter = sb_enter, .draw = sb_draw, .event = sb_event, .tick = sb_tick,
			 .leave = sb_leave, .no_home = 1};

static void face_down(void) {
	on = 0;
	ui_input_set_off(0);
	if (top() == &standby_screen) pop();
	else if (stack_has(&standby_screen)) logm("standby: its face is under %s: left there", top()->name ? top()->name : "a screen");
}

void standby_began(const char *why) {   /* (the daemon: `standby WHY`) */
	if (on) return;
	on = 1;
	logm("standby: %s", why && *why ? why : "asked");
	dictate_cancel("standby");
	power_menu_close();
	if (top() == &status_screen) pop();
	pagebtn_reset();   /* (a front button down across the change: its gesture is dropped) */
	ui_input_set_off(1);
	if (!stack_has(&standby_screen)) push(&standby_screen);
}

void standby_ended(const char *why) {   /* (the daemon: `awake WHY`) */
	if (!on) return;
	logm("standby: awake again (%s)", why && *why ? why : "asked");
	face_down();
	redraw(RD_FULL);
}

void standby_sleeping(void) {   /* (the daemon: `sleep_prepare`, before the sleep face is drawn) the face goes first */
	if (!on) return;
	logm("standby: the slate sleeps");
	face_down();
}

void standby_init(void) {   /* (as the shell starts) a shell started over a slate already in standby shows it */
	char st[32] = "";
	if (powerd_active() && powerd_state(st, sizeof(st)) == 0 && !strcmp(st, "standby")) standby_began("found so as the shell starts");
}
