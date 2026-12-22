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
 * plays (media_session.c's, as the headset's buttons are). With nothing playing the left button starts a recording
 * (Journal's voice memo, as the headset's hold does). A voice session begun in standby stays in standby and is shown
 * as it is, in place of a face (session_top): the live words, the answer, the whole exchange, with nothing on it
 * answering a finger. Left and right are then the session's own keys (ask for a turn; end my turn), and right held
 * hangs up.
 *
 * Not here yet: the pen's quick note; a recording begun here starts in Journal's notebook, not in a chat.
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
static int recording(void) { return (pyapp_sound_busy() & 1) != 0; }   /* (a voice memo's microphone is open) */
static int memo_open(void) { return pyapp_screen_is("journal", "journal_voice"); }   /* (Journal's voice notebook is up, under the face) */
static int has_audio(void) { return !recording() && !memo_open() && (media_sounding() != NULL || media_any_paused()); }
static char note[80];       /* a line in the foot for a few seconds (no microphone) */
static double note_until;
static int relaying;        /* the face is down for a moment so that a screen can be opened under it: its backdrop kept */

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
	int foot = has_audio() + recording() * 2 + (now_ms() < note_until) * 4 + memo_open() * 8;
	if (f && !recording() && !memo_open()) { snprintf(o, n, "face %p %ld %d", (const void *)f, f->look ? f->look() : 0, foot); return; }
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char clock[16], line[160];
	strftime(clock, sizeof(clock), "%H:%M", &tm);
	line_now(line, sizeof(line));
	snprintf(o, n, "%s|%s|%d", clock, line, foot);
}
/* the foot: a label over each front button that does something (they sit side by side at the middle of the bottom edge),
 * or how to come back */
static void foot_label(int right, const char *t) {
	double w = 190, h = 42, gap = 14, by = DH - FOOT_H + 8, x = right ? DW / 2 + gap : DW / 2 - gap - w;
	round_frame(x, by, w, h, h / 2, 2.5, BLACK);
	text_box(SEMI, 10, x, by, w, h, CENTRE, BLACK, t);
}
static void foot_draw(void) {
	double y = DH - FOOT_H;
	fill_rect(0, y, DW, FOOT_H, WHITE);
	if (now_ms() < note_until) { text_box(SEMI, 10.5, 0, y + 10, DW, 40, CENTRE, BLACK, note); return; }
	if (recording()) { foot_label(0, "Mute"); return; }   /* (muted, it is still the owner's turn: the notebook stays) */
	if (memo_open()) { foot_label(0, "Unmute"); return; }
	if (has_audio()) { foot_label(0, "Pause"), foot_label(1, "Play"); return; }
	foot_label(0, "Hold: record");
	text_box(SANS, 9.5, DW / 2 + 28, y + 10, DW / 2 - 28 - MARGIN, 40, LEFT, DARK, "Power button: come back");
}
static void sb_enter(void) {
	if (!relaying) bg = face_now() ? NULL : blur_take();
	shown[0] = 0;
}
static void sb_leave(void) {
	if (!relaying) free(bg), bg = NULL;
}
static void sb_draw(void) {
	look_now(shown, sizeof(shown));
	const StandbyFace *f = face_now();
	if (f && !recording() && !memo_open()) {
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
	text_box(SEMI, 11, cx, cy + 30, cw, 30, CENTRE, DARK, recording() ? "RECORDING" : memo_open() ? "MUTED" : "STANDBY");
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

/* A voice session is on top: Journal's voice notebook, or a conversation with the Assistant or Blank Slate. In standby
 * it is shown as it is, in place of a face: the words as they are transcribed, the answer, the whole exchange. Nothing
 * on it answers a finger (ui_input_off); the front buttons are its own keys, as they are awake. */
static int session_top(void) {
	Screen *t = top_base();   /* (under the hold's bar, if that is up) */
	/* (a Python app's screen with the microphone open counts too: Journal's notebook has not said its name yet while it
	 * is starting, and the face must not be put over it then) */
	return t && t != &standby_screen && pyapp_has(t) &&
	       (recording() || pyapp_screen_is("journal", "journal_voice") || pyapp_screen_is("assistant", "assistant_session") ||
		pyapp_screen_is("blankslate", "blankslate_session"));
}
/* A front button in standby (ui.c's ui_on_pagebtn_off): acted on when it is let go, a hold being HOLD_MS or more.
 *   a session on top: left asks for a turn (record, or interrupt the answer), right ends it (what was said is kept),
 *     right again within 5 s sends it to the agent; right held hangs up: the session closed (it saves what it has),
 *     standby's face again
 *   the face: with something in a player, left pauses and right plays; otherwise left held starts a recording */
#define SB_HOLD_MS 600.0
#define SB_DOUBLE_MS 5000.0   /* right pressed again this soon after it ended a turn: send */
/* While a button is down a bar over it fills, full when the press has become a hold: what is being held, and when it
 * counts, is seen (a small overlay of its own, drawn every 60 ms, over the face or the session alike). */
static int hold_which;
static double hold_from;
#define HB_W 220.0
#define HB_H 26.0
static double hold_x(void) { return hold_which ? DW / 2 + 14 : DW / 2 - 14 - HB_W; }
static Rect hold_area(void) { return drect(hold_x() - 4, DH - HB_H - 12, HB_W + 8, HB_H + 10); }
static void hold_draw(void) {
	double x = hold_x(), y = DH - HB_H - 8, f = (now_ms() - hold_from) / SB_HOLD_MS;
	if (f > 1) f = 1;
	round_rect(x, y, HB_W, HB_H, HB_H / 2, WHITE);
	round_frame(x, y, HB_W, HB_H, HB_H / 2, 2.5, BLACK);
	if (f * (HB_W - 8) > HB_H - 8) round_rect(x + 4, y + 4, f * (HB_W - 8), HB_H - 8, (HB_H - 8) / 2, BLACK);
}
static void hold_tick(void) { redraw_overlay(); }
static void hold_event(const Ev *e) { (void)e; }
static Screen hold_screen = {.name = "standby_hold", .draw = hold_draw, .event = hold_event, .tick = hold_tick, .tick_ms = 60,
			     .overlay = 1, .area = hold_area, .no_home = 1};
static void sb_button(int which, int down) {
	static double down_at[2];
	if (!on) return;
	if (down) {
		down_at[which] = now_ms();
		hold_which = which, hold_from = down_at[which];
		if (top() != &hold_screen) push(&hold_screen);
		return;
	}
	if (top() == &hold_screen) pop();
	int held = down_at[which] > 0 && now_ms() - down_at[which] >= SB_HOLD_MS;
	down_at[which] = 0;
	if (session_top()) {
		if (which && held) {
			logm("standby: the right button held: hung up");
			pop();
			standby_raise();
			return;
		}
		/* the session's standby keys (py/kit_audio.py's dock): left asks for a turn, right ends it, right twice sends */
		static double right_at;
		const char *k = !which ? "sb_left" : now_ms() - right_at < SB_DOUBLE_MS ? "sb_send" : "sb_right";
		right_at = which && strcmp(k, "sb_send") ? now_ms() : 0;
		logm("standby: the %s button: %s", which ? "right" : "left", k);
		ui_send_key(k);
		return;
	}
	if (has_audio()) {
		logm("standby: the %s button: %s", which ? "right" : "left", which ? "play" : "pause");
		os_media_route_button(which ? OS_MEDIA_PLAY : OS_MEDIA_PAUSE);
	} else if (!which && held) {   /* (a hold, not a brush in a pocket) */
		if (bt_state() != 2) {   /* (the slate has no microphone of its own) */
			logm("standby: the left button: no microphone connected");
			snprintf(note, sizeof(note), "No microphone connected"), note_until = now_ms() + 4000;
		} else {
			logm("standby: the left button held: a recording");
			journal_voice_press();
		}
	}
	if (top() == &standby_screen) redraw(RD_FAST);
}

/* Something opens a screen while the face is up (a recording's): the face is taken down for the opening and put back
 * over it. The slate stays in standby throughout: a finger still does nothing. */
void standby_lower(void) {
	if (!on || top() != &standby_screen) return;
	relaying = 1;
	pop();
}
void standby_raise(void) {   /* (not over a voice session: that is shown as it is) */
	if (on && !stack_has(&standby_screen) && !session_top()) push(&standby_screen);
	else if (on && session_top()) ui_send_key("sb_on");   /* (its dock drawn with no buttons) */
	relaying = 0;
}
void standby_tick(void) {   /* (prog_tick) a session that closed by itself leaves standby its face again */
	if (!on || top() == &hold_screen) return;   /* (not while a button is down: the bar is over the session, and the
		session can't be told from under it) */
	if (!stack_has(&standby_screen) && !session_top()) push(&standby_screen);
}

static void face_down(void) {
	on = 0;
	if (top() == &hold_screen) pop();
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
	if (session_top()) ui_send_key("sb_on");   /* (a conversation in front: it stays, drawn with no buttons) */
	else if (!stack_has(&standby_screen)) push(&standby_screen);
}

void standby_ended(const char *why) {   /* (the daemon: `awake WHY`) */
	if (!on) return;
	logm("standby: awake again (%s)", why && *why ? why : "asked");
	if (session_top()) ui_send_key("sb_off");   /* (its buttons drawn again: a finger works now) */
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
