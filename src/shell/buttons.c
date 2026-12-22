/*
 * buttons.c — the two front buttons, left and right (docs/device-contract.md, "The front buttons").
 *
 * One reader for both, awake and in standby. A button let go before BTN_HOLD_MS is a press. Where a second press means
 * something, a press waits AGAIN_MS after it is let go to be told from the first of two, so a skip never pauses; a
 * button that goes down again in that time is the second, done as it goes down (the time is from letting go to
 * pressing again: measured to the second letting go, an unhurried pair was read as two presses). A button still
 * down at BTN_HOLD_MS is a hold, which counts then and not when it is let go. What each does is fixed, with nothing
 * to set but which side turns a page on:
 *
 *   awake     A press is the screen's. On a player's own screen (Screen.player, or an app whose player runs) the left
 *             one pauses and the right one plays, and pressed twice they skip back and forward. Anywhere else the
 *             screen in front is sent the key "pageup" or "pagedown": a page, a place in a list, or nothing.
 *             A hold is the system's, the same over every app: left a voice memo (as in standby, where the left one
 *             held records), right the control center (open or shut).
 *   standby   The dock's (standby.c): what it shows over a button is what that button does, and while a button with a
 *             hold there is down, that place fills. Nothing is a Screen of its own for it: whatever opens meanwhile
 *             opens over what was there.
 *   asleep, or the lock up: nothing.
 */
#include <string.h>

#include "cfg.h"
#include "cyberslate.h"
#include "os.h"
#include "pyapp.h"

#define BTN_HOLD_MS 500.0
#define AGAIN_MS 350.0
#define FILL_MS 60.0   /* standby: a frame of a hold's place filling */
#define FILL_WAIT_MS 150.0   /* … the first of them, after the button went down */
static struct {
	double down_at;    /* down since (0: up, or its press belongs to a state that is over) */
	double tap_at;     /* a press where two mean something, waiting to be the first of them */
	double drawn_at;   /* standby: its fill last drawn */
	int held;          /* its hold was done: letting go does nothing */
} b[2];                    /* 0 left, 1 right */

void pagebtn_reset(void) { memset(b, 0, sizeof(b)); }

int pagebtn_swapped(void) {
	char p[700];
	cfg_path(p, sizeof(p), "button.conf");
	return cfg_int(p, "reverse", 0) != 0;
}
void pagebtn_swap(int on) {
	char p[700];
	cfg_path(p, sizeof(p), "button.conf");
	cfg_seti(p, "reverse", on ? 1 : 0);
	logm("front buttons: the left one turns to the %s page", on ? "next" : "previous");
}

static const char *side(int w) { return w ? "right" : "left"; }
static int on_player(void) {
	Screen *t = top();
	return t && (t->player || (pyapp_has(t) && pyapp_play_hears_buttons()));
}
static int has(int w, int how) {   /* the button does something by a press, two, or a hold (BTN_…), where the slate is now */
	return slate_standby() ? standby_button_has(w, how) : how != BTN_TWICE || on_player();
}
static void act(int w, int how) {
	if (slate_standby()) { standby_button(w, how); return; }
	if (how == BTN_HOLD) {
		logm("front buttons: the %s one held: %s", side(w), w ? "the control center" : "a voice memo");
		if (w) power_menu_toggle();
		else if (headset_voice) headset_voice();
		else journal_voice_press();
	} else if (on_player()) {   /* (media_session.c's, as the headset's buttons are) */
		static const char *const SAID[2][2] = {{"pause", "play"}, {"skip back", "skip forward"}};
		static const int CODE[2][2] = {{OS_MEDIA_PAUSE, OS_MEDIA_PLAY}, {OS_MEDIA_SEEK_BACK, OS_MEDIA_SEEK_FWD}};
		int twice = how == BTN_TWICE;
		logm("front buttons: the %s one%s: %s%s", side(w), twice ? " twice" : "", SAID[twice][w],
		     os_media_press(CODE[twice][w]) ? "" : " (nothing in a player)");
	} else {
		/* (a voice session's are its turns, left to take one and right to end it: never swapped) */
		int back = (w == 0) ^ (pagebtn_swapped() && pyapp_voice_session() != 1);
		logm("front buttons: the %s one: %s", side(w), back ? "pageup" : "pagedown");
		ui_send_key(back ? "pageup" : "pagedown");
	}
}

void pagebtn_event(int w, int down) {   /* (ui.c: ui_on_pagebtn) */
	if (w < 0 || w > 1) return;
	if (!slate_standby() && (!cyberslate_awake() || lock_showing())) { b[w].down_at = 0; return; }
	if (down) {
		if (b[1 - w].tap_at) b[1 - w].tap_at = 0, act(1 - w, BTN_TAP);   /* (the other one's press was not the first of two) */
		b[w].down_at = now_ms(), b[w].held = 0;
		b[w].drawn_at = b[w].down_at + FILL_WAIT_MS - FILL_MS;   /* (a plain press is over before anything fills) */
		if (b[w].tap_at) {   /* the second of two: done now, and nothing more comes of this press */
			b[w].tap_at = 0, b[w].held = 1;
			act(w, BTN_TWICE);
		}
		return;
	}
	if (!b[w].down_at) return;
	b[w].down_at = 0;
	if (slate_standby()) standby_button_fill(w, 0);
	if (b[w].held) return;
	if (has(w, BTN_TWICE)) b[w].tap_at = now_ms();
	else act(w, BTN_TAP);
}
int pagebtn_timeout(void) {   /* (ui.c's loop) ms until the reader next has something to do; -1: nothing */
	double t = now_ms(), at = -1;
	for (int w = 0; w < 2; w++) {
		double d = b[w].tap_at ? b[w].tap_at + AGAIN_MS : -1;
		if (b[w].down_at && !b[w].held && has(w, BTN_HOLD)) {
			double h = b[w].down_at + BTN_HOLD_MS;
			if (slate_standby() && b[w].drawn_at + FILL_MS < h) h = b[w].drawn_at + FILL_MS;
			if (d < 0 || h < d) d = h;
		}
		if (d >= 0 && (at < 0 || d < at)) at = d;
	}
	return at < 0 ? -1 : at <= t ? 0 : (int)(at - t) + 1;
}
void pagebtn_tick(void) {   /* (ui.c's loop) */
	double t = now_ms();
	for (int w = 0; w < 2; w++) {
		if (b[w].tap_at && t >= b[w].tap_at + AGAIN_MS) b[w].tap_at = 0, act(w, BTN_TAP);
		if (!b[w].down_at || b[w].held || !has(w, BTN_HOLD)) continue;
		if (t >= b[w].down_at + BTN_HOLD_MS) {
			b[w].held = 1;
			act(w, BTN_HOLD);
		} else if (slate_standby() && t >= b[w].drawn_at + FILL_MS) {
			b[w].drawn_at = t;
			standby_button_fill(w, (t - b[w].down_at) / BTN_HOLD_MS);
		}
	}
}
