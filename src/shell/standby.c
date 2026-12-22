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
 * came from, blurred, with the time and what keeps the slate from sleeping. A voice session begun in standby stays in
 * standby and is shown as it is, in place of a face (session_top): the live words, the answer, the whole exchange.
 *
 * At the foot of either, the system's dock: what the two front buttons do now, drawn over them (dock_set), and nothing
 * else says it. What is drawn there is what a button does (sb_button).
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
#define DOCK_H 86.0         /* the foot of the screen: the front buttons' dock (py/kit_audio.py's SB_DOCK_H) */
#define MAXFACES 8
static const StandbyFace *faces[MAXFACES];
static int nfaces;
void standby_face(const StandbyFace *f) {
	if (f && nfaces < MAXFACES) faces[nfaces++] = f;
}
double standby_face_h(void) { return DH - DOCK_H; }
static const StandbyFace *face_now(void) {
	for (int i = 0; i < nfaces; i++)
		if (faces[i]->on && faces[i]->on()) return faces[i];
	return NULL;
}
/* a voice session's microphone is open, or the recorder a press started is waiting for its app to come up and take it */
static int recording(void) { return (pyapp_sound_busy() & 1) != 0 || pyapp_record_early_on(); }
static int has_audio(void) { return media_sounding() != NULL || media_any_paused(); }
static char note[80];       /* a line in the dock's place for a few seconds (no microphone) */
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

/* A voice session is in front: Journal's voice notebook, or a conversation with the Assistant or Blank Slate. In standby
 * it is shown as it is, in place of a face: the words as they are transcribed, the answer, the whole exchange. Nothing
 * on it answers a finger (ui_input_off); the front buttons run it. */
static int session_top(void) {
	Screen *t = top_base();   /* (under a hold's fill, if that is up) */
	/* (a Python app's screen with the microphone open counts too: Journal's notebook has not said its name yet while it
	 * is starting, and the face must not be put over it then) */
	return t && t != &standby_screen && pyapp_has(t) &&
	       (recording() || pyapp_screen_is("journal", "journal_voice") || pyapp_screen_is("assistant", "assistant_session") ||
		pyapp_screen_is("blankslate", "blankslate_session"));
}

/* ---- the dock: what the two front buttons do now, drawn over them --------------------------------------------------
 * The buttons sit side by side under the middle of the bottom edge. Over each, a pill of up to three places, from the
 * middle out: a press, a second press (within SB_DOUBLE_MS of the first), a hold (SB_HOLD_MS); under each label a mark
 * of which (a dot, two, a bar). A place is drawn only where the button does something by it on this screen: grey when
 * not at the moment, inverted when it is the press expected next. While a button with a hold is down, its hold's place
 * fills from the edge towards the button, full when the press has become a hold. Nothing on the dock answers a finger. */
#define SB_HOLD_MS 600.0
#define SB_DOUBLE_MS 5000.0
enum { D_TAP, D_TWICE, D_HOLD };
typedef struct {
	const char *label;
	char icon;           /* r: a disc (record) · s: a square (stop) · u: an arrow up (send) · x (hang up) · p (pause) · t (play) */
	char now;            /* 0: not at the moment · 1: yes · 2: the one expected next */
	void (*act)(void);
} DockCell;
static DockCell dock[2][3];   /* [left | right][D_…]; no label: the button has no such press here */
static char sess_turn;        /* a session's turn as its last draw said (standby_dock): r, a, i; 0: not said yet */
static int sess_send;         /* … and that it has an agent to send to */
static void k_left(void) { ui_send_key("sb_left"); }     /* (the session's standby keys: py/kit_audio.py's dock) */
static void k_right(void) { ui_send_key("sb_right"); }
static void k_send(void) { ui_send_key("sb_send"); }
static void k_hangup(void) { pop(), standby_raise(); }   /* (the session closed: it saves what it has; the face again) */
static void k_pause(void) { os_media_route_button(OS_MEDIA_PAUSE); }   /* (media_session.c's, as the headset's buttons are) */
static void k_play(void) { os_media_route_button(OS_MEDIA_PLAY); }
static void k_record(void) {   /* (Journal's voice memo, as the headset's hold starts one) */
	if (bt_state() == 2) { journal_voice_press(); return; }
	logm("standby: no microphone connected");   /* (the slate has none of its own) */
	snprintf(note, sizeof(note), "No microphone connected"), note_until = now_ms() + 4000;
}
/* what the buttons do: on a session, left asks for a turn (record, or interrupt the answer), right ends it (what was
 * said is kept), right again sends it to the agent, right held hangs up; on a face, left pauses and right plays what
 * is in a player, and left held starts a recording */
static void dock_set(int session) {
	memset(dock, 0, sizeof(dock));
	if (session) {
		char t = sess_turn ? sess_turn : recording() ? 'r' : 'i';
		dock[0][D_TAP] = (DockCell){t == 'a' ? "Interrupt" : "Record", t == 'a' ? 's' : 'r', t == 'r' ? 0 : 2, k_left};
		dock[1][D_TAP] = (DockCell){"Done", 's', t == 'r' ? 2 : 0, k_right};
		if (sess_send) dock[1][D_TWICE] = (DockCell){"Send", 'u', t != 'a', k_send};
		dock[1][D_HOLD] = (DockCell){"Hang up", 'x', 1, k_hangup};
		return;
	}
	sess_turn = 0, sess_send = 0;
	if (has_audio()) {
		int playing = media_sounding() != NULL;
		dock[0][D_TAP] = (DockCell){"Pause", 'p', playing ? 2 : 0, k_pause};
		dock[1][D_TAP] = (DockCell){"Play", 't', playing ? 0 : 2, k_play};
	}
	dock[0][D_HOLD] = (DockCell){"Record", 'r', 1, k_record};
}
#define DOCK_GAP 64.0   /* between the two buttons' places */
#define DOCK_BH 62.0
static const double dock_w[3] = {160, 122, 162};
static double cell_x(int side, int n) {
	double off = n == D_TAP ? 0 : n == D_TWICE ? dock_w[D_TAP] : dock_w[D_TAP] + dock_w[D_TWICE];
	return side ? DW / 2 + DOCK_GAP / 2 + off : DW / 2 - DOCK_GAP / 2 - off - dock_w[n];
}
static void cell_ink(const DockCell *c, int n, double x, double by, int g) {
	double w = dock_w[n], tw = text_w(SEMI, 9.5, c->label), ix = x + (w - 26 - tw) / 2, cy = by + DOCK_BH / 2 - 5;
	switch (c->icon) {
	case 'r': disc(ix + 9, cy, 8, g); break;
	case 's': round_rect(ix + 2, cy - 7.5, 15, 15, 2.5, g); break;
	case 'p': round_rect(ix + 2, cy - 9, 5.5, 18, 2, g), round_rect(ix + 11, cy - 9, 5.5, 18, 2, g); break;
	case 't': { double p[] = {ix + 3, cy - 9, ix + 18, cy, ix + 3, cy + 9}; polygon(p, 3, g); } break;
	case 'u': line(ix + 9, cy + 8, ix + 9, cy - 7, 2.8, g), line(ix + 3, cy - 1, ix + 9, cy - 7, 2.8, g), line(ix + 15, cy - 1, ix + 9, cy - 7, 2.8, g); break;
	case 'x': line(ix + 3, cy - 6.5, ix + 16, cy + 6.5, 2.8, g), line(ix + 16, cy - 6.5, ix + 3, cy + 6.5, 2.8, g); break;
	}
	text_box(SEMI, 9.5, ix + 26, by, tw + 8, DOCK_BH - 10, LEFT, g, c->label);
	double px = x + w / 2, py = by + DOCK_BH - 10;   /* how it is pressed: once, twice, held */
	if (n == D_TAP) disc(px, py, 2.6, g);
	else if (n == D_TWICE) disc(px - 5, py, 2.6, g), disc(px + 5, py, 2.6, g);
	else round_rect(px - 11, py - 2.6, 22, 5.2, 2.6, g);
}
/* one button's places, each run of neighbours a pill; FILL: how far its hold has come (0…1) */
static void dock_side(int side, double fill) {
	const DockCell *c = dock[side];
	double by = DH - DOCK_H + (DOCK_H - DOCK_BH) / 2, r = DOCK_BH / 2;
	for (int a = 0, b; a < 3; a = b + 1) {
		for (b = a; b < 2 && c[a].label && c[b + 1].label; b++) {}
		if (!c[a].label) continue;
		double x0 = cell_x(side, side ? a : b), pw = cell_x(side, side ? b : a) + dock_w[side ? b : a] - x0;
		round_rect(x0, by, pw, DOCK_BH, r, WHITE);
		for (int n = a; n <= b; n++) {
			/* (a place at a pill's rounded end: its label a little towards the pill's middle) */
			double x = cell_x(side, n), w = dock_w[n], in = a == b ? 0 : (side ? -4.0 : 4.0) * ((n == b) - (n == a));
			double f = n == D_HOLD ? fill : c[n].now == 2 ? 1 : 0;
			if (n > a && f < 1) line(side ? x : x + w, by + 12, side ? x : x + w, by + DOCK_BH - 12, 2.0, LIGHT);
			cell_ink(c + n, n, x + in, by, c[n].now ? BLACK : GRAY);
			if (f <= 0) continue;
			Rect was = current_clip();   /* the part in black: the pill's own shape, from the place's outer edge in */
			set_clip(drect(side ? x + w * (1 - f) : x, by, w * f, DOCK_BH));
			round_rect(x0, by, pw, DOCK_BH, r, BLACK);
			cell_ink(c + n, n, x + in, by, WHITE);
			set_clip(was);
		}
		round_frame(x0, by, pw, DOCK_BH, r, 2.5, BLACK);
	}
}
static void dock_draw(void) {
	fill_rect(0, DH - DOCK_H, DW, DOCK_H, WHITE);
	dock_side(0, 0), dock_side(1, 0);
}
void standby_dock(const char *turn, int can_send) {   /* (os.h) a session draws its screen: the dock at its foot */
	sess_turn = turn && *turn ? *turn : 'i', sess_send = can_send;
	dock_set(1);
	dock_draw();
}

/* what is on the face, as text: a change of it is a redraw */
static void look_now(char *o, size_t n) {
	const StandbyFace *f = face_now();
	int foot = has_audio() + (media_sounding() != NULL) * 2 + (now_ms() < note_until) * 4;
	if (f) { snprintf(o, n, "face %p %ld %d", (const void *)f, f->look ? f->look() : 0, foot); return; }
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char clock[16], line[160];
	strftime(clock, sizeof(clock), "%H:%M", &tm);
	line_now(line, sizeof(line));
	snprintf(o, n, "%s|%s|%d", clock, line, foot);
}
static void foot_draw(void) {   /* the foot of a face: the dock, or a line said for a few seconds */
	dock_set(0);
	dock_draw();
	if (now_ms() < note_until) fill_rect(0, DH - DOCK_H, DW, DOCK_H, WHITE), text_box(SEMI, 10.5, 0, DH - DOCK_H, DW, DOCK_H, CENTRE, BLACK, note);
	else if (!dock[1][D_TAP].label) text_box(SANS, 9.5, DW / 2 + DOCK_GAP / 2, DH - DOCK_H, DW / 2 - DOCK_GAP / 2 - MARGIN, DOCK_H, LEFT, DARK, "Power button: come back");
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
	double cw = 640, ch = 330, cx = (DW - cw) / 2, cy = (DH - DOCK_H - ch) / 2;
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

/* A front button in standby (ui.c's ui_on_pagebtn_off): acted on when it is let go, by the dock's table: its hold if it
 * has one and was held, its second press if it has one and this is one, otherwise its press. While a button with a
 * hold is down, a small overlay of its own draws that place filling, every 60 ms, over the face or the session alike. */
static int hold_which;
static double hold_from;
static Rect hold_area(void) { return drect(cell_x(hold_which, D_HOLD) - 4, DH - DOCK_H, dock_w[D_HOLD] + 8, DOCK_H); }
static void hold_draw(void) {
	double f = (now_ms() - hold_from) / SB_HOLD_MS;
	dock_side(hold_which, f > 1 ? 1 : f);
}
static void hold_tick(void) { redraw_overlay(); }
static void hold_event(const Ev *e) { (void)e; }
static Screen hold_screen = {.name = "standby_hold", .draw = hold_draw, .event = hold_event, .tick = hold_tick, .tick_ms = 60,
			     .overlay = 1, .area = hold_area, .no_home = 1};
static void sb_button(int which, int down) {
	static double down_at[2], tap_at[2];
	if (!on) return;
	if (down) {
		down_at[which] = now_ms();
		dock_set(session_top());
		if (dock[which][D_HOLD].label && top() != &hold_screen) hold_which = which, hold_from = down_at[which], push(&hold_screen);
		return;
	}
	if (top() == &hold_screen) pop();
	if (down_at[which] <= 0) return;   /* (pressed before the standby) */
	double t = now_ms();
	int held = t - down_at[which] >= SB_HOLD_MS, twice = t - tap_at[which] < SB_DOUBLE_MS;
	down_at[which] = 0;
	dock_set(session_top());
	const DockCell *c = dock[which];
	int n = held && c[D_HOLD].label ? D_HOLD : twice && c[D_TWICE].label ? D_TWICE : D_TAP;
	tap_at[which] = n == D_TAP ? t : 0;
	if (!c[n].label) return;
	logm("standby: the %s button%s: %s", which ? "right" : "left", n == D_HOLD ? " held" : n == D_TWICE ? " again" : "", c[n].label);
	c[n].act();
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
	else if (on && session_top()) ui_send_key("sb_on");   /* (its foot drawn as standby's: the dock) */
	relaying = 0;
}
void standby_tick(void) {   /* (prog_tick) a session that closed by itself leaves standby its face again … */
	if (!on || top() == &hold_screen) return;   /* (not under a hold's fill: that comes off when the button is let go) */
	if (!stack_has(&standby_screen) && !session_top()) push(&standby_screen);
	/* … and a session that came to be recording under the face (its app took longer to start than the opening waited)
	 * is shown: the face comes off it */
	Screen *u = screen_under(&standby_screen);
	if (top() == &standby_screen && u && pyapp_has(u) && recording()) {
		logm("standby: a session is recording under the face: shown");
		relaying = 1, pop(), relaying = 0;
		ui_send_key("sb_on");
	}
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
	if (session_top()) ui_send_key("sb_on");   /* (a conversation in front: it stays, its foot drawn as standby's) */
	else if (!stack_has(&standby_screen)) push(&standby_screen);
}

void standby_ended(const char *why) {   /* (the daemon: `awake WHY`) */
	if (!on) return;
	logm("standby: awake again (%s)", why && *why ? why : "asked");
	face_down();
	if (pyapp_has(top())) ui_send_key("sb_off");   /* (a session shown through the standby: its buttons drawn again) */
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
