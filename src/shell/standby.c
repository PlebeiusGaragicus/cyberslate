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
 * else says it. What is drawn there is what a button does (standby_button; the buttons are read in buttons.c). Over a
 * session each button keeps one job: the left one is the microphone (held: a new recording; pressed: it opens and
 * shuts), the right one is what becomes of what was said (pressed: the turn ends; held: the exchange is put away).
 * An exchange nobody speaks in puts itself away after SESSION_IDLE_MS.
 *
 * On a face the right button held opens a quick note (k_note): a fresh page of the app for drawing, laid over what is
 * in front and shown as it is, like a session. The slate stays in standby and a finger still does nothing; the pen
 * alone is answered (ui_pen_standby), on the page and on its tools. The presses turn its pages, and the right button
 * held again saves it.
 *
 * A slate in standby is handled without being woken: lifted, carried, its screen touched, a front button pressed.
 * None of it changes the state or is answered by the screen, but the light is asked for (standby_handled → the
 * power daemon's `stir`), so that a screen whose light is at 0 can be seen in the dark. Asleep nothing is: the
 * face is down by then, and only the power button wakes the slate.
 *
 * Not here yet: the quick note opened by the pen's touch on a face.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "call.h"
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
/* something is in a player to pause or to play: it sounds, it is paused, or a player's face is up (what is in it was
 * stopped for a recording and not played on: Play still starts it) */
static int has_audio(void) {
	const StandbyFace *f = face_now();
	return media_sounding() != NULL || media_any_paused() || (f && media_has_face(f));
}
static char note[80];       /* a line in the dock's place for a few seconds (no microphone) */
static double note_until;
static int relaying;        /* the face is down for a moment so that a screen can be opened under it: its backdrop kept */

int slate_standby(void) { return on; }

/* The slate is handled in standby: WHAT of it. The light is the power daemon's, and so is what it does about this
 * (at 0, lit at 1 for half a minute): it is told, at most every TELL_MS while the handling goes on. */
#define TELL_MS 1000.0
#define TELL_GAP_MS 10000.0   /* (logged: each kind of handling once in a bout of it; a bout ends with this long of none) */
static double told_at;
static const char *told_what[6];
void standby_handled(const char *what) {
	if (!on || !powerd_active()) return;
	double t = now_ms();
	if (told_at && t - told_at < TELL_MS) return;
	if (!told_at || t - told_at > TELL_GAP_MS) memset(told_what, 0, sizeof(told_what));
	for (int i = 0; i < 6; i++) {
		if (told_what[i] && !strcmp(told_what[i], what)) break;
		if (told_what[i]) continue;
		told_what[i] = what;
		logm("standby: %s: the light is asked for", what);
		break;
	}
	told_at = t;
	powerd_cmd("stir", NULL, 0);
}
static void touched(void) { standby_handled("the screen touched"); }   /* (ui_closed_touch) */
/* Moved: the pull on the accelerometer differs by MOVE_G from what it was when last told (a slate lying still reads
 * within a few thousandths of a g; one picked up or carried, tenths). Looked at every LOOK_MS in standby alone. */
#define MOVE_G 0.05
#define LOOK_MS 250
static double pull[3];
static int pull_ok, pull_bad;
static void look(void) {   /* (ui_often) */
	double g[3];
	if (!on) { ui_often_ms = 0; return; }
	if (os_accel_read(&g[0], &g[1], &g[2]) != 0) {   /* (no accelerometer: after 2 s of none, not looked for again this standby) */
		if (++pull_bad >= 8) ui_often_ms = 0;
		return;
	}
	pull_bad = 0;
	double d = sqrt((g[0] - pull[0]) * (g[0] - pull[0]) + (g[1] - pull[1]) * (g[1] - pull[1]) + (g[2] - pull[2]) * (g[2] - pull[2]));
	if (pull_ok && d < MOVE_G) return;
	pull[0] = g[0], pull[1] = g[1], pull[2] = g[2];
	if (pull_ok) standby_handled("moved");
	pull_ok = 1;
}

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

/* the microphone is S's own app's (not another's, recording over it) */
static int mic_of(const Screen *s) {
	const char *m = pyapp_mic_owner();
	return m && s && s->name && !strcmp(m, s->name);
}
/* A voice session is in front: Journal's voice notebook, a conversation (a Python screen that says it is one). In
 * standby it is shown as it is, in place of a face: the words as they are transcribed, the answer, the whole exchange.
 * Nothing on it answers a finger (ui_input_off); the front buttons run it. An app that is still starting counts, and
 * one with the microphone open: the face is not put over a session before it has said what it is. The microphone
 * counts only for the app whose it is: an app a recording was begun over is no session, and is left where it is
 * when the recording is put away. */
static int session_top(void) {
	Screen *t = top_base();
	return t && t != &standby_screen && pyapp_has(t) && (pyapp_voice_session() || mic_of(t));
}

/* ---- the dock: what the two front buttons do now, drawn over them --------------------------------------------------
 * The buttons sit side by side under the middle of the bottom edge. Over each, up to three places, from the middle
 * out: what a press does and what two quick presses do, in one pill (they are of a kind: Pause and its skip), and
 * apart from it at the edge, a pill of its own, what a hold does (which is of another: Record); under each label a
 * mark of which (a dot, two, a bar). A place is drawn only where the button does something by it at this moment, so
 * the dock changes with what goes on: no Send where nothing was said. Grey: not now (Pause with nothing playing).
 * Inverted: the press expected next. While a button with a hold is down, the hold's place fills from the edge towards
 * the button, and the hold is done when it is full. Nothing on the dock answers a finger. */
enum { D_TAP = BTN_TAP, D_TWICE = BTN_TWICE, D_HOLD = BTN_HOLD };
typedef struct {
	const char *label;
	char icon;           /* r: a disc (record) · s: a square (stop) · u: an arrow up (send) · v: a tick (save) · x (close) · p (pause, mute) · t (play) · b, f: « » (skip) · n: a pen over its line (a note) */
	char now;            /* 0: not at the moment · 1: yes · 2: the one expected next */
	void (*act)(void);   /* (with no label: a press the dock doesn't show, the session's all the same) */
} DockCell;
static DockCell dock[2][3];   /* [left | right][D_…]: standby's, set anew at each look (dock_set) */
/* Awake, the screen in front draws the same dock at its foot (dock_cells and what is made of it: os.h): the buttons'
 * places are where they are in standby, so going there and back moves nothing of them. Its table is kept as that
 * screen last drew it, for the hold's fill and for what a place that names a key of the screen's own does. */
static DockCell adock[2][3];
static char alabel[2][3][24], akey[2][3][16], amid[16];   /* (amid: between the two buttons, the page of how many) */
static Screen *adock_on;      /* the screen that drew the awake dock last (NULL: none has) */
static int adock_plays;       /* … and it is a player's: Pause and Play, by the audio's own player */
static char sess_turn;        /* a session's turn as its last draw said (standby_dock): r: it records · m: muted, the
			       * turn still the owner's · a: the agent answers · i: the owner's turn, nothing said · 0: not said yet */
static char sess_act[12];     /* … and what the right button's press does with what was said ("Save", "Send"); "": nothing to end */
#define SESSION_IDLE_MS 120000.0   /* (CYBERSLATE_SESSION_IDLE_MS: a test's) */
static double sess_at;        /* when a session last changed its turn or was given a button (0: none is shown) */
static double new_at;         /* a new recording asked for over a session: begun once that one has let go of the microphone */
static Screen *note_screen(void) {
	const char *id = pyapp_role(PA_ROLE_QUICK_NOTE);
	return id ? pyapp_screen(id) : NULL;
}
#define NOTE_HOLD_MS 30000.0       /* drawing is told as a job until this long after the pen's last touch: with the job's own
				    * half minute (awake.c) the standby is kept about a minute, and then the daemon's 2 */
#define NOTE_IDLE_MS 300000.0      /* a note not touched this long is put away, saved (CYBERSLATE_NOTE_IDLE_MS: a test's) */
static int note_on;           /* a quick note is open over what was in front … */
static int note_was;          /* … in an app that was open already (under the face): it is left open when the note is put away */
static int note_awake;        /* … or one is open awake, by the same hold (quick_note_press): the hold again puts it away */
static double note_at;        /* … last touched: opened, a button, the pen */
static char note_can[4];      /* … and which of its presses has a page to turn to, as its last draw said: '<' one before, '>' one after */
static int said_over;         /* a line is said in the dock's place over a note: its page is drawn again when the line has gone */
static int fill_w = -1;       /* the button whose hold's place is drawn filling (-1: none) … */
static double fill_f;         /* … and how far (0…1) */
static void k_left(void) { ui_send_key("sb_left"); }     /* (the session's standby keys: py/kit_audio.py's dock) */
static void k_right(void) { ui_send_key("sb_right"); }
static int session_top(void);
/* A quick note is in front: shown as it is in place of a face, as a session is (its sheets too: the pen's colours). */
static int note_top(void) {
	Screen *t = top_base(), *ns = note_screen();
	return on && note_on && t && ns && t == ns;
}
/* what is shown in standby: 0 a face, 1 a voice session, 2 a quick note */
static int shown_kind(void) { return session_top() ? 1 : note_top() ? 2 : 0; }
static void sessions_close(void) {   /* the exchange is over: each closes, saving what it has (a recording under its chat too) */
	for (int i = 0; i < 4 && depth() > 1 && session_top(); i++) pop();
}
static void k_close(void) { sessions_close(), standby_raise(); }   /* (the face is standby's own again) */
static void k_pause(void) { os_media_press(OS_MEDIA_PAUSE); }   /* (media_session.c's, as the headset's buttons are, and heard) */
static void k_play(void) {
	if (!os_media_press(OS_MEDIA_PLAY)) logm("standby: Play: nothing in a player took it");
}
static void k_back(void) { os_media_press(OS_MEDIA_SEEK_BACK); }
static void k_fwd(void) { os_media_press(OS_MEDIA_SEEK_FWD); }
static void k_record(void) { journal_voice_press(); }   /* (Journal's voice memo, as the headset's hold starts one; with no microphone it says so) */
/* The left button held over a session: a new recording, always. The exchange in front is closed (what it has is kept),
 * and the recording begins once its microphone is let go (standby_tick). With no microphone to record by, the
 * exchange is left as it is. */
static void k_new(void) {
	if (!headset_mic()) { k_record(); return; }
	k_close();
	new_at = now_ms();
}
/* The right button held on a face: a quick note. A fresh page of the app for drawing is laid over what is in front and
 * shown in place of the face. The slate stays in standby: the pen draws on it and picks its tools, and nothing else on
 * the screen is answered. */
static void note_off(void) {   /* the note's page closes, kept as it was drawn: each stroke was written as it was made */
	Screen *s = note_screen();
	for (int i = 0; !note_was && s && i < 4 && depth() > 1 && stack_has(s); i++) pop();
	/* (its app was open before the note: left open, on the page it was on) */
	if (note_was && s && top_base() == s) pyapp_open_at(s, "note_done");
}
static void note_close(void) {
	if (note_on) note_off();
	note_on = 0, ui_pen_standby = 0, said_over = 0;
}
/* Awake, the right button held, over any app: the same quick note, opened over what is in front, and held again put
 * away, with what was in front there again. Awake its page is the drawing app's own: a finger works its tools, and ✕ closes it. */
void quick_note_press(void) {
	Screen *s = note_screen();
	if (on || !power_cards_away("a quick note")) return;
	if (note_awake && s && top_base() == s) {
		logm("a quick note: put away");
		note_awake = 0;
		note_off();
		return;
	}
	if (!s) {
		logm("a quick note: no app to draw in");
		toast_note("No app to draw in", "A quick note needs a drawing app");
		return;
	}
	note_was = stack_has(s);
	logm("a quick note%s", note_was ? " (its app is open already: a fresh page of it)" : "");
	pyapp_push_at(s, "note");
	note_awake = 1;
}
static void k_saved(void) {
	note_close();
	standby_raise();
}
static void k_note(void) {
	Screen *s = note_screen();
	if (!s) {
		logm("standby: a quick note: no app to draw in");
		standby_say("No app to draw in");
		return;
	}
	standby_lower();
	note_awake = 0;
	note_was = stack_has(s);
	logm("standby: a quick note%s", note_was ? " (its app is open already: a fresh page of it)" : "");
	pyapp_push_at(s, "note");
	note_on = 1, note_at = now_ms(), ui_pen_standby = 1;
	standby_raise();
}
static void k_page(int back) {   /* (a note's pages, by the keys a page has awake; one turned is heard, as there) */
	if (strchr(note_can, back ? '<' : '>')) os_click(OS_CLICK_PAGE);
	ui_send_key(back ? "pageup" : "pagedown");
}
static void k_page0(void) { k_page(!pagebtn_swapped()); }
static void k_page1(void) { k_page(pagebtn_swapped()); }
/* What the buttons do. Over a session each has one job, whatever the turn. The left one is the microphone: pressed, it
 * opens and shuts (Mute, Unmute; Speak where nothing was said yet; Interrupt while the agent answers, which cuts the
 * answer short and opens it); held, a new recording, the exchange in front closed and kept. The right one is what
 * becomes of what was said: pressed, the turn ends (the session's own word for it: Save, Send); held, the exchange is
 * put away and the face is standby's again. A press is the session's, which knows its own turn at that moment, shown
 * on the dock or not. On a face: left pauses and right plays what is in a player, pressed twice they skip back and
 * forward by the player's own seconds, left held starts a recording and right held opens a quick note. Over a quick
 * note: a press turns its pages (after the last one a new page, once something is drawn on that one; grey where
 * there is no page to turn to), left held is a recording as ever, and right held saves it: the hold that opened it
 * shuts it. */
static void dock_set(int kind) {
	memset(dock, 0, sizeof(dock));
	if (kind == 2) {
		int back = !pagebtn_swapped();
		dock[0][D_TAP] = (DockCell){"Page", back ? '<' : '>', strchr(note_can, back ? '<' : '>') != NULL, k_page0};
		dock[1][D_TAP] = (DockCell){"Page", back ? '>' : '<', strchr(note_can, back ? '>' : '<') != NULL, k_page1};
		dock[0][D_HOLD] = (DockCell){"Journal", 'r', 1, k_record};
		dock[1][D_HOLD] = (DockCell){"Save", 'v', 1, k_saved};
		return;
	}
	if (kind == 1) {
		char t = sess_turn ? sess_turn : recording() ? 'r' : 'i';
		dock[0][D_TAP] = (DockCell){t == 'r' ? "Mute" : t == 'm' ? "Unmute" : t == 'a' ? "Interrupt" : "Speak",
					    t == 'r' ? 'p' : t == 'a' ? 's' : 'r', t == 'r' ? 1 : 2, k_left};
		dock[1][D_TAP].act = k_right;
		if (t != 'a' && sess_act[0]) dock[1][D_TAP] = (DockCell){sess_act, !strcmp(sess_act, "Send") ? 'u' : 'v', t == 'r' ? 2 : 1, k_right};
		dock[0][D_HOLD] = (DockCell){"New", '+', 1, k_new};
		dock[1][D_HOLD] = (DockCell){"Close", 'x', 1, k_close};
		return;
	}
	sess_turn = 0, sess_act[0] = 0;
	if (has_audio()) {
		int playing = media_sounding() != NULL;
		dock[0][D_TAP] = (DockCell){"Pause", 'p', playing ? 2 : 0, k_pause};
		dock[1][D_TAP] = (DockCell){"Play", 't', playing ? 0 : 2, k_play};
		static char skip[2][8];
		const StandbyFace *f = face_now();
		int back_s = 0, fwd_s = 0;
		if (f && f->skips) f->skips(&back_s, &fwd_s);
		snprintf(skip[0], sizeof(skip[0]), "%ds", back_s), snprintf(skip[1], sizeof(skip[1]), "%ds", fwd_s);
		if (back_s > 0) dock[0][D_TWICE] = (DockCell){skip[0], 'b', 1, k_back};
		if (fwd_s > 0) dock[1][D_TWICE] = (DockCell){skip[1], 'f', 1, k_fwd};
	}
	dock[0][D_HOLD] = (DockCell){"Journal", 'r', 1, k_record};
	dock[1][D_HOLD] = (DockCell){"Scratch", 'n', 1, k_note};
}
/* The dock has two sizes. Whole: standby's, a player's, a session's and a screen's own places, each a finger wide, and
 * awake each answers one. Marks: under a screen that turns pages (a list, a book's page) the same places at half the
 * size, low on the edge. They say what the buttons do and are not buttons: no finger is answered, and the screen above
 * keeps nearly all of its room. A mark sits over the middle of the whole place it stands for, so neither sits
 * differently over its button. Under a page that is read the marks are grey, as its title and its percent are. */
typedef struct {
	double h, bh;      /* the band at the screen's foot, and a pill in it */
	double pt, k;      /* a label, and the scale of an icon */
	double gap, sep;   /* between the two buttons' places, and between a button's presses and its hold */
	double w[3];       /* a press, two presses, a hold */
	int ink, off;      /* what it is drawn in, and a place with nothing to do at the moment */
} DockSize;
static const DockSize WHOLE = {DOCK_H, 62, 9.5, 1, 64, 14, {172, 114, 158}, BLACK, GRAY},
		      MARKS = {44, 32, 6.6, 0.6, 146, 132, {90, 64, 104}, BLACK, GRAY},
		      QUIET = {44, 32, 6.6, 0.6, 146, 132, {90, 64, 104}, GRAY, LIGHT};
static const DockSize *dz = &WHOLE;      /* the one being drawn */
static const DockSize *asize = &WHOLE;   /* the awake dock's */
static double cell_x(int side, int n) {
	double off = n == D_TAP ? 0 : n == D_TWICE ? dz->w[D_TAP] : dz->w[D_TAP] + dz->w[D_TWICE] + dz->sep;
	return side ? DW / 2 + dz->gap / 2 + off : DW / 2 - dz->gap / 2 - off - dz->w[n];
}
static double dock_by(void) { return DH - dz->h + (dz->h - dz->bh) / 2; }   /* a pill's top */
static void cell_ink(const DockCell *c, int n, double x, double by, int g) {
	int small = dz->k < 1;
	/* (a label over how it is pressed; in a mark the label sits higher, clear of that) */
	double k = dz->k, lw = small ? 2.0 : 2.8, iw = 26 * k, th = dz->bh - (small ? 8 : 10), cy = by + th / 2;
	double w = dz->w[n], tw = text_w(SEMI, dz->pt, c->label), ix = x + (w - iw - tw) / 2;
#define K(v) ((v) * k)
	switch (c->icon) {
	case 'r': disc(ix + K(9), cy, K(8), g); break;
	case 's': round_rect(ix + K(2), cy - K(7.5), K(15), K(15), K(2.5), g); break;
	case 'p': round_rect(ix + K(2), cy - K(9), K(5.5), K(18), K(2), g), round_rect(ix + K(11), cy - K(9), K(5.5), K(18), K(2), g); break;
	case 't': { double p[] = {ix + K(3), cy - K(9), ix + K(18), cy, ix + K(3), cy + K(9)}; polygon(p, 3, g); } break;
	case 'u':
		line(ix + K(9), cy + K(8), ix + K(9), cy - K(7), lw, g);
		line(ix + K(3), cy - K(1), ix + K(9), cy - K(7), lw, g), line(ix + K(15), cy - K(1), ix + K(9), cy - K(7), lw, g);
		break;
	case 'x': line(ix + K(3), cy - K(6.5), ix + K(16), cy + K(6.5), lw, g), line(ix + K(16), cy - K(6.5), ix + K(3), cy + K(6.5), lw, g); break;
	case 'v': line(ix + K(2), cy + K(1), ix + K(7.5), cy + K(7), lw, g), line(ix + K(7.5), cy + K(7), ix + K(17), cy - K(7), lw, g); break;
	case 'n': line(ix + K(5), cy + K(4), ix + K(15), cy - K(8), lw * 1.7, g), line(ix + K(2), cy + K(8), ix + K(17), cy + K(8), lw * 0.8, g); break;
	case 'b': case 'f':
		for (int j = 0; j < 2; j++) {
			double d = c->icon == 'f' ? 1 : -1, ax = ix + K(9) + d * K(j * 8 - 1);
			line(ax - d * K(4), cy - K(7), ax + d * K(3), cy, lw, g), line(ax + d * K(3), cy, ax - d * K(4), cy + K(7), lw, g);
		}
		break;
	case '<': line(ix + K(13), cy - K(8), ix + K(5), cy, lw, g), line(ix + K(5), cy, ix + K(13), cy + K(8), lw, g); break;
	case '+': line(ix + K(2), cy, ix + K(17), cy, lw, g), line(ix + K(9.5), cy - K(7.5), ix + K(9.5), cy + K(7.5), lw, g); break;
	case '>': {   /* (after its label: the way the page goes) */
		double ax = ix + tw + K(14);
		line(ax, cy - K(8), ax + K(8), cy, lw, g), line(ax + K(8), cy, ax, cy + K(8), lw, g);
		text_box(SEMI, dz->pt, ix, by, tw + 8, th, LEFT, g, c->label);
	} break;
	}
#undef K
	if (c->icon != '>') text_box(SEMI, dz->pt, ix + (c->icon ? iw : iw / 2), by, tw + 8, th, LEFT, g, c->label);
	double px = x + w / 2, py = by + dz->bh - (small ? 5 : 10), r = small ? 1.7 : 2.6, m = small ? 0.7 : 1;   /* how it is pressed: once, twice, held */
	if (n == D_TAP) disc(px, py, r, g);
	else if (n == D_TWICE) disc(px - 5 * m, py, r, g), disc(px + 5 * m, py, r, g);
	else round_rect(px - 11 * m, py - r, 22 * m, 2 * r, r, g);
}
/* one button's places: its press and its two presses a pill, its hold another; FILL: how far the hold has come (0…1) */
static void dock_side(const DockCell *c, int side, double fill) {
	double by = dock_by(), bh = dz->bh, r = bh / 2, k = dz->k;
	for (int a = 0, b; a < 3; a = b + 1) {
		for (b = a; b < D_TWICE && c[a].label && c[b + 1].label; b++) {}
		if (!c[a].label) continue;
		double x0 = cell_x(side, side ? a : b), pw = cell_x(side, side ? b : a) + dz->w[side ? b : a] - x0;
		round_rect(x0, by, pw, bh, r, WHITE);
		for (int n = a; n <= b; n++) {
			/* (a place at a pill's rounded end: its label a little towards the pill's middle) */
			double x = cell_x(side, n), w = dz->w[n], in = a == b ? 0 : (side ? -4.0 : 4.0) * k * ((n == b) - (n == a));
			double f = n == D_HOLD ? fill : c[n].now == 2 ? 1 : 0;
			if (n > a && f < 1) line(side ? x : x + w, by + 12 * k, side ? x : x + w, by + bh - 12 * k, 2.0, LIGHT);
			cell_ink(c + n, n, x + in, by, c[n].now ? dz->ink : dz->off);
			if (f <= 0) continue;
			Rect was = current_clip();   /* the part in black: the pill's own shape, from the place's outer edge in */
			set_clip(drect(side ? x + w * (1 - f) : x, by, w * f, bh));
			round_rect(x0, by, pw, bh, r, BLACK);
			cell_ink(c + n, n, x + in, by, WHITE);
			set_clip(was);
		}
		round_frame(x0, by, pw, bh, r, k < 1 ? 1.8 : 2.5, dz->ink);
	}
}
/* … and the power button's mark, on the screen beside where it sits on the slate's top right corner: the way back to
 * awake, on a face and on a session alike */
static void power_mark(void) {
	double cx = DW * 0.92, cy = 56, rad = 25;   /* (clear of a header's rule) */
	disc(cx, cy, rad + 3, WHITE), disc(cx, cy, rad, LIGHT);
	power_glyph(cx, cy, 42, BLACK);
}
/* where the screen is in its pages, between the two buttons' places ("1/3": dots up to four, the page's number of how
 * many beyond) */
static void dock_between(const char *between) {
	double by = dock_by(), bh = dz->bh;
	int small = dz->k < 1, page = 0, pages = 0;
	if (!between || sscanf(between, "%d/%d", &page, &pages) != 2 || pages < 2) return;
	if (pages <= 4) {
		double gap = small ? 12 : 15, r = small ? 3.6 : 5, x0 = DW / 2 - (pages - 1) * gap / 2, cy = by + bh / 2;
		for (int i = 0; i < pages; i++) {
			if (i + 1 == page) disc(x0 + i * gap, cy, r, BLACK);
			else ring(x0 + i * gap, cy, r, small ? 1.5 : 2, GRAY);
		}
	} else text_box(SEMI, small ? 6.4 : 8.2, DW / 2 - dz->gap / 2, by, dz->gap, bh, CENTRE, BLACK, between);
}
/* the dock in the size DZ: both buttons' places and that. HOTS: awake, a whole place answers a finger as it answers
 * its button. */
static void dock_draw(const DockCell t[2][3], const char *between, int hots) {
	double by = dock_by(), bh = dz->bh;
	fill_rect(0, DH - dz->h, DW, dz->h, WHITE);
	for (int w = 0; w < 2; w++) {
		dock_side(t[w], w, w == fill_w && t[w][D_HOLD].label ? fill_f : 0);
		for (int n = 0; hots && dz->k >= 1 && n < 3; n++)
			if (t[w][n].label && t[w][n].now) hot(HOT_DOCK0 + w * 3 + n, cell_x(w, n) + 3, by + 3, dz->w[n] - 6, bh - 6, 14);
	}
	dock_between(between);
}
static void foot_draw(int kind);
void standby_dock(const char *turn, const char *act) {   /* (os.h) a session draws its screen: the dock at its foot */
	if (!on) return;   /* (a frame drawn as the slate came awake: nothing of standby's on an awake screen) */
	if (turn && *turn == 'n') {   /* a quick note's page (ACT: the pages its presses have: "<", ">", "<>", "") */
		snprintf(note_can, sizeof(note_can), "%s", act ? act : "");
		foot_draw(2);
		return;
	}
	char t = turn && strchr("rmai", *turn) && *turn ? *turn : 'i';
	if (!act) act = "";
	if (t != sess_turn || strcmp(act, sess_act)) {
		logm("standby: a session's dock: %s%s%s", t == 'r' ? "recording" : t == 'm' ? "muted" : t == 'a' ? "the agent answering" : "the owner's turn",
		     act[0] ? ", to " : "", act);
		sess_at = now_ms();
	}
	sess_turn = t, snprintf(sess_act, sizeof(sess_act), "%s", act);
	foot_draw(1);
}

/* ---- the dock awake (os.h) ------------------------------------------------------------------------------------------- */
double dock_top(void) { return DH - WHOLE.h; }
double dock_marks_top(void) { return DH - MARKS.h; }
/* (ui.c, before a screen is drawn) the dock it drew last time is forgotten: it has one again if this draw draws one */
void dock_forget(Screen *s) { if (adock_on == s) adock_on = NULL; }
static void adock_set(const DockSpec spec[2][3], const char *between, const DockSize *size) {
	if (DW < 900) {   /* upright the buttons are at the screen's side, not under it: no places, only where its pages are */
		if (size != &WHOLE) dz = size, fill_rect(0, DH - dz->h, DW, dz->h, WHITE), dock_between(between);
		return;
	}
	memset(adock, 0, sizeof(adock)), memset(akey, 0, sizeof(akey));
	for (int w = 0; w < 2; w++)
		for (int n = 0; n < 3; n++) {
			const DockSpec *c = &spec[w][n];
			if (!c->label || !c->label[0]) continue;
			snprintf(alabel[w][n], sizeof(alabel[w][n]), "%s", c->label);
			adock[w][n] = (DockCell){alabel[w][n], c->icon, c->now, NULL};
			if (c->key) snprintf(akey[w][n], sizeof(akey[w][n]), "%s", c->key);
		}
	snprintf(amid, sizeof(amid), "%s", between ? between : "");
	adock_on = top_drawn(), adock_plays = 0;
	dz = asize = size;
	dock_draw(adock, amid, !on);
}
void dock_cells(const DockSpec spec[2][3], const char *between) { adock_set(spec, between, &WHOLE); }
void dock_pages(int page, int pages, const char *hold) {
	int back = !pagebtn_swapped(), turns = pages != 1;   /* (0: pages without end, a calendar's weeks) */
	char at[16] = "";
	if (page >= 0 && pages > 0) snprintf(at, sizeof(at), "%d/%d", page + 1, pages);
	DockSpec c[2][3] = {{{0}}};
	c[0][D_TAP] = (DockSpec){"Page", back ? '<' : '>', turns, NULL};
	c[1][D_TAP] = (DockSpec){"Page", back ? '>' : '<', turns, NULL};
	c[0][D_HOLD] = (DockSpec){hold && *hold ? hold : "Journal", hold && *hold == '+' ? 0 : 'r', 1, NULL};
	c[1][D_HOLD] = (DockSpec){"Scratch", 'n', 1, NULL};
	adock_set(c, at, page < 0 ? &QUIET : &MARKS);
}
int dock_pager(int page, int pages) { dock_pages(page, pages, NULL); return !pagebtn_swapped(); }   /* (ui.c's pager) */
void dock_player(int playing, int back_s, int fwd_s, const char *hold) {
	char skip[2][8];
	snprintf(skip[0], sizeof(skip[0]), "%ds", back_s), snprintf(skip[1], sizeof(skip[1]), "%ds", fwd_s);
	DockSpec c[2][3] = {{{0}}};
	c[0][D_TAP] = (DockSpec){"Pause", 'p', playing ? 2 : 0, NULL};
	c[1][D_TAP] = (DockSpec){"Play", 't', playing ? 0 : 2, NULL};
	if (back_s > 0) c[0][D_TWICE] = (DockSpec){skip[0], 'b', 1, NULL};
	if (fwd_s > 0) c[1][D_TWICE] = (DockSpec){skip[1], 'f', 1, NULL};
	c[0][D_HOLD] = (DockSpec){hold && *hold ? hold : "Journal", hold && *hold == '+' ? 0 : 'r', 1, NULL};
	c[1][D_HOLD] = (DockSpec){"Scratch", 'n', 1, NULL};
	dock_cells(c, NULL);
	adock_plays = 1;
}
/* (buttons.c) What the awake dock of the screen in front has for button W pressed so: -1 that screen drew none (the
 * buttons do what they do everywhere), 0 nothing, 1 a place · that it is a player's · and, where the place names a
 * key of the screen's own, the key sent: 1 */
static int adock_here(void) { return !on && adock_on && adock_on == top(); }
int dock_awake_has(int w, int how) { return !adock_here() ? -1 : adock[w][how].label != NULL; }
int dock_awake_live(int w, int how) { return adock_here() && adock[w][how].label && adock[w][how].now; }
int dock_awake_plays(void) { return adock_here() && adock_plays; }
int dock_awake_key(int w, int how) {
	if (!adock_here() || !akey[w][how][0]) return 0;
	logm("front buttons: the %s one%s: %s (%s)", w ? "right" : "left", how == BTN_HOLD ? " held" : how == BTN_TWICE ? " twice" : "",
	     alabel[w][how], akey[w][how]);
	ui_send_key(akey[w][how]);
	return 1;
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
static void foot_draw(int kind) {   /* the foot of a face or of a note: the dock, or a line said for a few seconds */
	dock_set(kind);
	dz = &WHOLE;
	dock_draw(dock, NULL, 0);
	power_mark();
	if (now_ms() < note_until) fill_rect(0, DH - DOCK_H, DW, DOCK_H, WHITE), text_box(SEMI, 10.5, 0, DH - DOCK_H, DW, DOCK_H, CENTRE, BLACK, note);
}
static void sb_enter(void) {
	if (!relaying) free(bg), bg = face_now() ? NULL : blur_take();   /* (one kept across a session shown in between: let go) */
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
		foot_draw(0);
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
	foot_draw(0);
}
/* The app under the face goes on: its screen's tick runs as if it were on top (a player's sleep timer, the voice's next
 * sentence), as often as it asks. The face is drawn again only when what it shows changed. */
static void sb_tick(void) {
	Screen *u = screen_under(&standby_screen);
	if (u && u->tick) u->tick();
	standby_screen.tick_ms = u ? u->tick_ms : 0;
	char now[200];
	look_now(now, sizeof(now));
	if (strcmp(now, shown)) redraw(RD_FAST);
}
static void sb_event(const Ev *e) { (void)e; }   /* (nothing reaches it: ui_input_off; a wake's event is not its) */
Screen standby_screen = {.name = "standby", .enter = sb_enter, .draw = sb_draw, .event = sb_event, .tick = sb_tick,
			 .leave = sb_leave, .no_home = 1};

/* A front button in standby (buttons.c reads it): what the dock has for it pressed so (BTN_…), and that done. On a
 * session a press is always the session's, shown on the dock or not. */
int standby_button_has(int w, int how) {
	if (!on) return 0;
	dock_set(shown_kind());
	return dock[w][how].act != NULL;
}
void standby_button(int w, int how) {
	if (!on) return;
	fill_w = -1;
	dock_set(shown_kind());
	const DockCell *c = &dock[w][how];
	if (!c->act) return;
	sess_at = note_at = now_ms();
	logm("standby: the %s button%s: %s", w ? "right" : "left", how == BTN_HOLD ? " held" : how == BTN_TWICE ? " twice" : "",
	     c->label ? c->label : "the session's (not on the dock)");
	c->act();
	if (top() == &standby_screen) redraw(RD_FAST);
}
/* A button's hold's place drawn F full (0: as it is with no button down), in standby over the face or a session, awake
 * over the screen that drew the dock, and that part of the panel alone refreshed. Not a Screen: a session that opens
 * another meanwhile (a recording sent to an agent) opens it over itself, with nothing of the dock's left in between. */
void dock_fill(int w, double f) {
	if ((!on && !adock_here()) || (f <= 0 && fill_w != w)) return;
	fill_w = f > 0 ? w : -1, fill_f = f > 1 ? 1 : f;
	if (redraw_pending()) return;   /* (the screen is about to be drawn, the dock with it) */
	if (on) dock_set(shown_kind());
	const DockCell *c = on ? dock[w] : adock[w];
	if (!c[D_HOLD].label) return;
	dz = on ? &WHOLE : asize;
	dock_side(c, w, fill_w == w ? fill_f : 0);
	update(drect(cell_x(w, D_HOLD) - 4, DH - dz->h, dz->w[D_HOLD] + 8, dz->h), WF_GL16, 0);
}

void standby_say(const char *s) {
	snprintf(note, sizeof(note), "%s", s), note_until = now_ms() + 4000;
	if (top() == &standby_screen) redraw(RD_FAST);
	else if (shown_kind()) said_over = 1, ui_send_key("sb_on");   /* (a note's page or a session draws its foot again: the line in it) */
}
void standby_face_dirty(void) {
	if (!on || top() != &standby_screen) return;
	char now[200];
	look_now(now, sizeof(now));
	if (strcmp(now, shown)) redraw(RD_FAST);
}
/* Something opens a screen while the face is up (a recording's): the face is taken down for the opening and put back
 * over it. The slate stays in standby throughout: a finger still does nothing. */
void standby_lower(void) {
	/* (a note over the face, "Saved in Journal": it goes first, or what opens would be laid over the face) */
	if (on && top() == &toast_screen && screen_under(&toast_screen) == &standby_screen) pop();
	if (!on || top() != &standby_screen) return;
	relaying = 1;
	pop();
}
void standby_raise(void) {   /* (not over a voice session or a quick note: those are shown as they are) */
	if (on && !stack_has(&standby_screen) && !shown_kind()) push(&standby_screen);
	else if (on && shown_kind()) ui_send_key("sb_on");   /* (its foot drawn as standby's: the dock) */
	relaying = 0;
}
void standby_tick(void) {   /* (prog_tick) a session that closed by itself leaves standby its face again … */
	Screen *ns = note_screen();
	if (note_awake && (!ns || !stack_has(ns))) note_awake = 0;   /* (closed by its ✕) */
	if (!on) return;
	if (note_on && (!ns || !stack_has(ns))) note_on = 0, ui_pen_standby = 0;   /* (its app closed by itself) */
	if (!stack_has(&standby_screen) && !shown_kind()) push(&standby_screen);
	/* a quick note: the pen on it keeps the standby from a sleep, and one left alone is put away */
	if (note_top()) {
		static double idle;
		if (!idle) idle = atof(env_or("CYBERSLATE_NOTE_IDLE_MS", "0")), idle = idle > 0 ? idle : NOTE_IDLE_MS;
		if (ui_last_input() > note_at) note_at = ui_last_input();   /* (in standby only the pen is input) */
		double still = now_ms() - note_at;
		if (still > idle) {
			logm("standby: the quick note untouched for %d s: put away", (int)(idle / 1000));
			k_saved();
		} else if (still < NOTE_HOLD_MS) awake_working("a quick note");
	}
	if (said_over && now_ms() >= note_until) {   /* (a line said over a note or a session has gone: its foot again) */
		said_over = 0;
		if (shown_kind()) ui_send_key("sb_on");
	}
	/* a new recording asked for over a session (k_new): begun as soon as that one's microphone is free */
	if (new_at && !recording() && !pyapp_mic_owner() && !call_busy()) new_at = 0, k_record();
	else if (new_at && now_ms() - new_at > 6000) {
		new_at = 0;
		logm("standby: the microphone was not let go: no new recording");
		standby_say("No new recording: the microphone was busy");
	}
	/* an exchange nobody speaks in is put away: what it has is kept, and the face is standby's again */
	if (!session_top()) sess_at = 0;
	else if (!sess_at || sess_turn == 'r' || sess_turn == 'a' || (!sess_turn && recording())) sess_at = now_ms();
	else {
		static double idle;
		if (!idle) idle = atof(env_or("CYBERSLATE_SESSION_IDLE_MS", "0")), idle = idle > 0 ? idle : SESSION_IDLE_MS;
		if (now_ms() - sess_at > idle) {
			logm("standby: nothing said in the exchange for %d s: put away", (int)(idle / 1000));
			k_close();
		}
	}
	/* … and a session that came to be recording under the face (its app took longer to start than the opening waited)
	 * is shown: the face comes off it */
	Screen *u = screen_under(&standby_screen);
	if (top() == &standby_screen && u && pyapp_has(u) && mic_of(u)) {
		logm("standby: a session is recording under the face: shown");
		relaying = 1, pop(), relaying = 0;
		ui_send_key("sb_on");
	}
}

static void face_down(void) {
	on = 0, fill_w = -1, new_at = 0, sess_at = 0;
	ui_often_ms = 0;
	note_on = 0, ui_pen_standby = 0;   /* (a note in front at a wake stays in front: its app's own screen, awake) */
	pagebtn_reset();   /* (a front button down across the change: its press is dropped) */
	ui_input_set_off(0);
	if (top() == &standby_screen) pop();
	else if (stack_has(&standby_screen)) logm("standby: its face is under %s: left there", top()->name ? top()->name : "a screen");
	if (pyapp_has(top())) ui_send_key("sb_off");   /* (an app shown through the standby: its own buttons drawn again) */
}

void standby_began(const char *why) {   /* (the daemon: `standby WHY`) */
	if (on) return;
	on = 1;
	logm("standby: %s", why && *why ? why : "asked");
	dictate_cancel("standby");
	power_menu_close();
	if (top() == &status_screen) pop();
	pagebtn_reset();   /* (a front button down across the change: its gesture is dropped) */
	sess_at = 0, new_at = 0, note_on = 0, ui_pen_standby = 0;
	told_at = 0, pull_ok = 0, pull_bad = 0;
	ui_closed_touch = touched, ui_often = look, ui_often_ms = LOOK_MS;
	ui_input_set_off(1);
	if (session_top()) ui_send_key("sb_on");   /* (a conversation in front: it stays, its foot drawn as standby's) */
	else if (!stack_has(&standby_screen)) push(&standby_screen);
}

void standby_ended(const char *why) {   /* (the daemon: `awake WHY`) */
	if (!on) return;
	logm("standby: awake again (%s)", why && *why ? why : "asked");
	face_down();
	wifi_retry("back to awake");
	redraw(RD_FULL);
}

/* (the daemon: `sleep_prepare`, before the sleep face is drawn) An exchange shown through the standby ends with it:
 * nothing held the slate, so its headset has gone. Then the face goes. */
void standby_sleeping(void) {
	if (!on) return;
	logm("standby: the slate sleeps");
	sessions_close();
	note_close();
	face_down();
}

/* (power_state.c: power_daemon_back) The power daemon is there again after going, in the state ST: standby is taken
 * from it as a sleep is. */
void standby_daemon_back(const char *st) {
	if (on && strcmp(st, "standby")) standby_ended("the power daemon started again");
	else if (!on && !strcmp(st, "standby")) standby_began("found so as the power daemon came back");
}
void standby_init(void) {   /* (as the shell starts) a shell started over a slate already in standby shows it */
	char st[32] = "";
	if (powerd_active() && powerd_state(st, sizeof(st)) == 0 && !strcmp(st, "standby")) standby_began("found so as the shell starts");
}
