/*
 * standby.c — standby as the shell sees it (docs/device-contract.md, "The three states").
 *
 * The state is cyberslate-powerd's. The shell asks for it (standby_ask: a tap of the power button, the time untouched:
 * powermenu.c, awake.c) and for the way out (standby_wake), and is told (`standby`, `awake`: watchers.c →
 * standby_began, standby_ended). What it keeps is what it was told, to draw by: slate_standby(). What keeps a standby
 * from becoming a sleep is awake.c's to report (`stay`); the 2 minutes and the sleep are the daemon's.
 *
 * In standby a finger, the pen and a keyboard do nothing (ui_input_off), and a face is on top. The app in front
 * supplies it if it has one (standby_face: a player, with what it plays); otherwise it is the system's: the screen it
 * came from, blurred, with the time and what keeps the slate from sleeping. Under either, the system's foot: a label
 * over each front button that does something. With something in a player, the left button pauses and the right one
 * plays (media_session.c's, as the headset's buttons are).
 *
 * Not here yet: the recording's face and its buttons, the pen's quick note.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cyberslate.h"
#include "media_session.h"
#include "os.h"
#include "shell.h"

static int on;              /* the daemon said standby, and not yet awake or a sleep */
static unsigned char *bg;   /* the screen it came from, blurred (W × H; NULL: white) */
static char shown[200];     /* what the face last drew: the minute, what stays it */
#define FOOT_H 60.0         /* the foot under a face: the front buttons' labels */
#define MAXFACES 8
static const StandbyFace *faces[MAXFACES];
static int nfaces;
void standby_face(const StandbyFace *f) {
	if (f && nfaces < MAXFACES) faces[nfaces++] = f;
}
double standby_face_h(void) { return DH - FOOT_H; }
static const StandbyFace *face_now(void) {
	for (int i = 0; i < nfaces; i++)
		if (faces[i]->on && faces[i]->on()) return faces[i];
	return NULL;
}
static int has_audio(void) { return media_sounding() != NULL || media_any_paused(); }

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

/* what is on the face, as text: a change of it is a redraw */
static void look_now(char *o, size_t n) {
	const StandbyFace *f = face_now();
	if (f) { snprintf(o, n, "face %p %ld %d", (const void *)f, f->look ? f->look() : 0, has_audio()); return; }
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char clock[16], line[160];
	strftime(clock, sizeof(clock), "%H:%M", &tm);
	line_now(line, sizeof(line));
	snprintf(o, n, "%s|%s|%d", clock, line, has_audio());
}
/* the foot: a label over each front button that does something (they sit side by side at the middle of the bottom edge),
 * or how to come back */
static void foot_draw(void) {
	double y = DH - FOOT_H;
	fill_rect(0, y, DW, FOOT_H, WHITE);
	if (!has_audio()) {
		text_box(SANS, 9.5, 0, y + 12, DW, 36, CENTRE, DARK, "Press the power button to come back");
		return;
	}
	double w = 170, h = 42, gap = 14, by = y + 8;
	round_frame(DW / 2 - gap - w, by, w, h, h / 2, 2.5, BLACK);
	text_box(SEMI, 10, DW / 2 - gap - w, by, w, h, CENTRE, BLACK, "Pause");
	round_frame(DW / 2 + gap, by, w, h, h / 2, 2.5, BLACK);
	text_box(SEMI, 10, DW / 2 + gap, by, w, h, CENTRE, BLACK, "Play");
}
static void sb_enter(void) { bg = face_now() ? NULL : blur_take(), shown[0] = 0; }
static void sb_leave(void) { free(bg), bg = NULL; }
static void sb_draw(void) {
	look_now(shown, sizeof(shown));
	const StandbyFace *f = face_now();
	if (f) {
		clear_screen(WHITE);
		f->draw();
		foot_draw();
		return;
	}
	if (bg) blur_put(bg);
	else clear_screen(WHITE);
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char clock[16], line[160];
	strftime(clock, sizeof(clock), "%H:%M", &tm);
	line_now(line, sizeof(line));
	double cw = 640, ch = 330, cx = (DW - cw) / 2, cy = (DH - FOOT_H - ch) / 2;
	round_rect(cx, cy, cw, ch, 28, WHITE);
	round_frame(cx, cy, cw, ch, 28, 3, BLACK);
	text_box(SEMI, 11, cx, cy + 30, cw, 30, CENTRE, DARK, "STANDBY");
	text_box(BOLD, 32, cx, cy + 84, cw, 110, CENTRE, BLACK, clock);
	text_wrap(SANS, 10.5, cx + 36, cy + 226, cw - 72, 2, 0, CENTRE, BLACK, line);
	foot_draw();
}
/* At night a standby that has gone dark is lit at 1 when the slate is moved (the daemon's `nudge`; it knows whether it is
 * dark). Looked at once a second, in the night's hours only: the tilt sensor read, a change of over MOVED_G on an axis. */
#define MOVED_G 0.12
static void moved_look(void) {
	static double at, lx, ly, lz;
	static int have;
	if (!nightshift_now()) { have = 0; return; }
	if (now_ms() - at < 1000) return;
	at = now_ms();
	double x, y, z;
	if (os_accel_read(&x, &y, &z) != 0) return;
	if (have && (fabs(x - lx) > MOVED_G || fabs(y - ly) > MOVED_G || fabs(z - lz) > MOVED_G)) powerd_cmd("nudge", NULL, 0);
	have = 1, lx = x, ly = y, lz = z;
}
/* The app under the face goes on: its screen's tick runs as if it were on top (a player's sleep timer, the voice's next
 * sentence), as often as it asks. The face is drawn again only when what it shows changed. */
static void sb_tick(void) {
	Screen *u = screen_under(&standby_screen);
	if (u && u->tick) u->tick();
	standby_screen.tick_ms = u ? u->tick_ms : 0;
	moved_look();
	char now[200];
	look_now(now, sizeof(now));
	if (strcmp(now, shown)) redraw(RD_FAST);
}
static void sb_event(const Ev *e) { (void)e; }   /* (nothing reaches it: ui_input_off; a wake's event is not its) */
Screen standby_screen = {.name = "standby", .enter = sb_enter, .draw = sb_draw, .event = sb_event, .tick = sb_tick,
			 .leave = sb_leave, .no_home = 1};

/* a front button pressed in standby (ui.c's ui_on_pagebtn_off): with something in a player, left pauses and right plays */
static void sb_button(int which) {
	if (!on || !has_audio()) return;
	logm("standby: the %s button: %s", which ? "right" : "left", which ? "play" : "pause");
	os_media_route_button(which ? OS_MEDIA_PLAY : OS_MEDIA_PAUSE);
}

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
	wifi_retry("back to awake");
	redraw(RD_FULL);
}

void standby_sleeping(void) {   /* (the daemon: `sleep_prepare`, before the sleep face is drawn) the face goes first */
	if (!on) return;
	logm("standby: the slate sleeps");
	face_down();
}

void standby_init(void) {   /* (as the shell starts) a shell started over a slate already in standby shows it */
	ui_on_pagebtn_off = sb_button;
	char st[32] = "";
	if (powerd_active() && powerd_state(st, sizeof(st)) == 0 && !strcmp(st, "standby")) standby_began("found so as the shell starts");
}
