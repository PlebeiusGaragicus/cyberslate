/*
 * powermenu.c — the power button, the CyberSlate's (2026-11-16, tickets #72, #73; the user: "We already capture the
 * power button while listening … why don't we just do that **all the time**"). What a press does is Apps › Settings ›
 * Button's (app_button.c, button_mode):
 *   Power button sleeps      a press sleeps the Kindle (powerd's own until 2026-11-21; ours now, the same effect)
 *   Power button shortcuts   one press: the shortcuts (below); two (within TAP2_MS): the Kindle sleeps
 * Held in both modes whenever the app is up and awake (2026-11-21, docs/plan-power.md step 2: one timer, awake.c's; in
 * "sleeps" powerd's screenSaverTimeout was a second one): powerd's preventScreenSaver (shell.c powerkey_take: powerd
 * ignores the button; the HAL's powerButtonPressed still comes, as `powerkey` lines, to power_tap). A press while the
 * shortcuts or the screenshot is up closes them. A hold is Amazon's restart menu (shell.c tells it apart).
 * While a player plays (Podcasts/Audiobooks/Storytime, Listen, Pink Noise) or its sleep screen is up, a press is
 * theirs in both modes, as before: its pseudo-sleep (the player's LOCK), and back. Paused: the shortcuts.
 * The press that woke it (its HAL event comes before power 0: asleep, then WOKE_MS more) is no tap.
 * Asleep: the hold let go (player_sleep_kindle), taken again at the wake (powerkey_rehold). Held, powerd never sleeps the
 * Kindle when it's left alone: awake.c does (the one sleep setting; this file's idle sleep went there 2026-11-21).
 *
 * THE SHORTCUTS (the user, the third shape of the day: "These should be near the bottom of the screen: [Home]
 * [Screenshot] / [pwr][ Sleep|V] <- down arrow to show options for sleep screen and changes the currently active one.
 * [pwr] is a power button icon that throws up a popover so we can get reset and shut down options"): a card at the
 * foot, the screen blurred above it. Home (Apps, as ✕ does), Screenshot (the screen under the card, then its options:
 * screenshot.c), ⏻ (a popover: Restart, Turn off, each asked again), Sleep (the sleep screen's name under it) and its ▾
 * (the sleep screens' cards above the rows: a tap chooses one and folds them away). Over the lock a press sleeps the
 * Kindle again (no shortcuts there: the user, "this is wrong"); the card keeps its lock-safe shape (⏻ and Sleep) in case. A
 * tap above the card, a swipe down, the power button or MENU_IDLE_MS untouched: closed. (Earlier the same day: a full
 * screen with a slide down the right to sleep, then a card at the top; a Screenshot mode for the press itself.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "player_ui.h"
#include "rossini.h"
#include "shell.h"

#define TAP2_MS 600.0
#define WOKE_MS 800.0   /* (the wake's own press comes before power 0: asleep; this is a margin) */
#define MENU_IDLE_MS 30000.0
static double tap_at = -1e9, woke_at = -1e9, menu_at;
static int asleep;   /* from power 1 (power_sleeping) to power 0 (power_woke): a press then is powerd's (the wake) */
Screen power_menu_screen, power_opts_screen;

static int menu_up(void) {   /* the power menu or the screenshot is up (a press closes them) */
	Screen *t = top();
	return t == &power_menu_screen || t == &power_opts_screen || t == &screenshot_screen || t == &markup_screen;
}
static void menu_close(void) { while (menu_up()) pop(); }
static int held_mode(void) { return button_mode() != BUTTON_KINDLE; }   /* (the shortcuts' mode) */
void power_menu_close(void) { menu_close(); }   /* (rossini.h: awake.c, before any sleep) */

/* the hold: whenever the app is up and awake (Button: Kindle, only while a player wants it). Not let go while our
 * window is covered (2026-11-16, first try on the Kindle: at each wake the sleep screen still covered it, the button
 * went back to powerd, its taps slept and woke the Kindle at random); Amazon's side over us for 2 s closes the app
 * anyway (shell.c's input process) */
void power_hold_sync(void) {
	if (asleep) return;   /* (let go for the sleep, taken again at the wake) */
	powerkey_take(1);
	powerkey_keep();   /* (powerd's property: acsbtfd's restart sets it 0) */
}

/* the Kindle sleeps: a player's sleep screen while one plays, else really (awake.c's awake_sleep) */
static void power_sleep(const char *why) {
	menu_close();
	if (power_player_wants()) { logm("power: %s: the player's sleep screen", why); power_player_tap(); return; }
	awake_sleep("power", why);
}

void power_tap(void) {
	double t = now_ms();
	if (asleep || t - woke_at < WOKE_MS) { logm("power button: the press that woke it: nothing"); return; }
	/* the microphone, if it is on, is let go first (the user, 2026-12-02: "we need to cancel dictation/voice recording
	 * if the power button is pressed": a press while dictating opened the shortcuts, a screenshot, a ticket, and the
	 * dictation went on under them into the ticket's text). Dictation: nothing typed. A voice memo: stopped and saved
	 * (a recording is never thrown away by a press), as the headphones' Play stops it. Then the press does what it does */
	dictate_cancel("the power button");
	{
		const char *mic = pyapp_mic_owner();
		if (mic && !strcmp(mic, "journal")) { logm("power button: a recording is on: it stops, saved"); journal_voice_press(); return; }
	}
	/* playing (or its sleep screen up): the player's, whatever Button says (the user: "we need to retain our power button
	 * to pseudo sleep in podcasts, audiobooks, read along, storytime … while it's playing the 'LOCK' button indicates
	 * that we can enter pseudo-sleep, no matter our power button setting"); paused: the shortcuts */
	if (power_player_wants()) { tap_at = -1e9; power_player_tap(); return; }
	if (!held_mode()) { tap_at = -1e9; power_sleep("the power button"); return; }   /* (Power button sleeps: as the Kindle) */
	int two = t - tap_at < TAP2_MS;
	tap_at = two ? -1e9 : t;
	if (two) { power_sleep("two taps"); return; }
	if (lock_showing() && !menu_up()) { power_sleep("a press over the lock"); return; }   /* (the user: the shortcuts over
		the slide to unlock "is wrong": a press there sleeps it again, as the Kindle's own does) */
	if (menu_up()) { logm("power button: %s closed", top()->name); menu_close(); return; }
	if (top() == &status_screen) pop();   /* (never stack power menu and control center on each other) */
	logm("power button: the menu");
	push(&power_menu_screen);
}

void power_sleeping(void) { asleep = 1, tap_at = -1e9; }   /* (prog_sleeping, power 1) */
void power_woke(void) {   /* (prog_woke, power 0) */
	asleep = 0, woke_at = now_ms();
	powerkey_rehold();
	power_hold_sync();
}

void power_tick(void) { power_hold_sync(); }   /* (prog_tick, once a second; the idle sleep: awake.c's) */

/* ---- the shortcuts: a card near the foot ------------------------------------------------------------------------
 *   [Home] [Screenshot]          (not over the lock)
 *   [⏻]    [Sleep        | ▾ ]   ▾: the sleep screens' cards above the rows; ⏻: the popover, Restart and Turn off */
enum { HOT_HOME = 100, HOT_SHOT, HOT_SLEEP, HOT_RESTART, HOT_OFF, HOT_PICK, HOT_PWR };
#define PM_X (MARGIN - 14)
#define PM_W (DW - 2 * MARGIN + 28)
#define PM_B (DH - 24)            /* the card's foot */
#define IN_X (PM_X + 28)
#define IN_W (PM_W - 56)
#define ROW2_H 120.0
#define ROW2_Y (PM_B - 28 - ROW2_H)
#define ROW1_H 100.0
#define PWR_W 120.0
#define PICK_W 112.0
#define CARDS_H 520.0
static int picking;   /* the sleep screens' cards shown (▾) */
static int row1(void) { return !lock_showing(); }   /* (Home and Screenshot: not over the lock) */
static double row1_y(void) { return ROW2_Y - 16 - ROW1_H; }
static double above_rows(void) { return row1() ? row1_y() : ROW2_Y; }
static double cards_y(void) { return above_rows() - 20 - CARDS_H; }
static double title_y(void) { return (picking ? cards_y() : above_rows()) - 16 - 52; }
static double pm_y(void) { return title_y() - 20; }
static Rect pm_area(void) { return drect(PM_X - 4, pm_y() - 4, PM_W + 16, PM_B - pm_y() + 16); }
static void pm_enter(void) { menu_at = now_ms(), picking = 0; }
static void pm_leave(void) {
	if (picking) screensaver_cards_close();
	picking = 0;
}
static void chevron(double cx, double cy, double s, double t, int up, int g) {   /* ⌄ (⌃) */
	double d = up ? -s / 2 : s / 2;
	line(cx - s, cy - d, cx, cy + d, t, g), line(cx, cy + d, cx + s, cy - d, t, g);
}
static void power_glyph(double cx, double cy, double s, int g) {   /* ⏻ */
	arc(cx, cy + s * 0.04, s * 0.27, s * 0.075, -60, 240, g);
	line(cx, cy - s * 0.34, cx, cy + s * 0.02, s * 0.075, g);
}
static void pm_draw(void) {
	double y0 = pm_y(), h = PM_B - y0;
	round_rect(PM_X + 8, y0 + 8, PM_W, h, 24, BLACK);   /* (the control center's look: a hard shadow) */
	round_rect(PM_X, y0, PM_W, h, 24, WHITE);
	round_frame(PM_X, y0, PM_W, h, 24, 4, BLACK);
	text_box(BOLD, 14, IN_X, title_y(), IN_W, 52, LEFT, BLACK, "Shortcuts");
	text_box(SANS, 9, IN_X, title_y(), IN_W, 52, RIGHT, DARK, "Press again to close");
	if (picking) screensaver_cards_draw();
	if (row1()) {
		double bw = (IN_W - 20) / 2;
		button(HOT_HOME, IN_X, row1_y(), bw, ROW1_H, "Home", 0);
		button(HOT_SHOT, IN_X + bw + 20, row1_y(), bw, ROW1_H, "Screenshot", 0);
	}
	/* ⏻, then Sleep (the sleep screen's name under it) and its ▾ */
	round_frame(IN_X, ROW2_Y, PWR_W, ROW2_H, 24, 3, BLACK);
	power_glyph(IN_X + PWR_W / 2, ROW2_Y + ROW2_H / 2, 70, BLACK);
	hot(HOT_PWR, IN_X, ROW2_Y, PWR_W, ROW2_H, 24);
	double sx = IN_X + PWR_W + 16, ax = IN_X + IN_W - PICK_W, mw = ax - 10 - sx;
	round_rect(sx, ROW2_Y, mw, ROW2_H, 24, BLACK);
	hot(HOT_SLEEP, sx, ROW2_Y, mw, ROW2_H, 24);
	text_box(BOLD, 16, sx, ROW2_Y + 12, mw, 60, CENTRE, WHITE, "Sleep");
	char with[80];
	snprintf(with, sizeof(with), "with %s", screensaver_mode_name());
	text_box(SANS, 10, sx, ROW2_Y + 70, mw, 38, CENTRE, WHITE, with);
	if (picking) round_rect(ax, ROW2_Y, PICK_W, ROW2_H, 24, PALE);
	round_frame(ax, ROW2_Y, PICK_W, ROW2_H, 24, 3, BLACK);
	chevron(ax + PICK_W / 2, ROW2_Y + ROW2_H / 2, 20, 6, picking, BLACK);
	hot(HOT_PICK, ax, ROW2_Y, PICK_W, ROW2_H, 24);
}
static void pm_event(const Ev *e) {
	menu_at = now_ms();
	if (e->type == EV_SWIPE && e->dir == 'd') { pop(); return; }   /* (swiped away, down) */
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_SLEEP) { power_sleep("the shortcuts' Sleep"); return; }
	if (e->hot == HOT_PICK) {
		picking = !picking;
		if (picking) screensaver_cards_open(IN_X, cards_y(), IN_W, CARDS_H, 3);
		else screensaver_cards_close();
		redraw(RD_FAST);
		return;
	}
	if (picking && screensaver_cards_tap(e->hot)) {   /* (chosen: folded away again) */
		picking = 0, screensaver_cards_close();
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_HOME && row1()) {
		logm("power: Home");
		menu_close();
		rossini_close_app();
		return;
	}
	if (e->hot == HOT_SHOT && row1()) {   /* the screen as it is under the card: drawn without it, then copied */
		menu_close();
		ui_draw_now();
		if (screenshot_take() == 0) push(&screenshot_screen);
		return;
	}
	if (e->hot == HOT_PWR) { push(&power_opts_screen); return; }
	if (e->y < pm_y()) { pop(); return; }   /* (a tap above the card) */
}
static void pm_tick(void) {
	if (now_ms() - menu_at < MENU_IDLE_MS) return;
	logm("power: the shortcuts untouched %.0f s: closed", MENU_IDLE_MS / 1000);
	pop();
}
Screen power_menu_screen = {.name = "power_menu", .enter = pm_enter, .draw = pm_draw, .event = pm_event, .tick = pm_tick,
			    .leave = pm_leave, .tick_ms = 1000, .overlay = 1, .blur = 1, .area = pm_area};

/* ---- ⏻'s popover: Restart, Turn off (each a second tap: "Tap again to …"), over the ⏻ ------------------------- */
#define PO_X PM_X
#define PO_W 460.0
#define PO_H 330.0
#define PO_Y (ROW2_Y - 14 - PO_H)
static int armed;   /* HOT_RESTART or HOT_OFF asked once */
static const char *going;   /* "Restarting…" / "Turning off…": drawn, then done */
static Rect po_area(void) { return drect(PO_X - 4, PO_Y - 4, PO_W + 16, PO_H + 16); }
static void po_enter(void) { armed = 0, going = NULL; }
static void po_draw(void) {
	round_rect(PO_X + 8, PO_Y + 8, PO_W, PO_H, 22, BLACK);
	round_rect(PO_X, PO_Y, PO_W, PO_H, 22, WHITE);
	round_frame(PO_X, PO_Y, PO_W, PO_H, 22, 4, BLACK);
	double x = PO_X + 24, w = PO_W - 48;
	if (going) {
		text_wrap(SANS, 11, x, PO_Y + 40, w, 0, 0, LEFT, BLACK, going);
		return;
	}
	text_wrap(SANS, 8.5, x, PO_Y + 14, w, 3, 0, LEFT, DARK,
		  "Turn off: Amazon's screen says \"restarting\", but the Kindle turns off. Hold the power button to start it.");
	button(HOT_RESTART, x, PO_Y + 126, w, 86, armed == HOT_RESTART ? "Tap again to restart" : "Restart", 0);
	button(HOT_OFF, x, PO_Y + 226, w, 86, armed == HOT_OFF ? "Tap again to turn off" : "Turn off", 0);
}
static void po_event(const Ev *e) {
	if (going || e->type != EV_TAP) return;
	menu_at = now_ms();
	if (e->hot == HOT_RESTART || e->hot == HOT_OFF) {
		if (armed != e->hot) { armed = e->hot; redraw_overlay(); return; }
		int off = e->hot == HOT_OFF;
		logm("power: %s", off ? "Turn off" : "Restart");
		going = off ? "Turning off\xe2\x80\xa6 Hold the power button to start it again." : "Restarting\xe2\x80\xa6";
		redraw_overlay();
		/* (Amazon's own restart: powerd's deviceRestart; off: poweroff, after the card is on the screen) */
		run_bg(env_or(off ? "ROSSINI_POWEROFF_CMD" : "ROSSINI_RESTART_CMD",
			      off ? "sleep 2; poweroff" : "sleep 2; lipc-set-prop com.lab126.powerd deviceRestart 1"));
		return;
	}
	armed = 0;   /* (a tap outside the popover: back to the shortcuts) */
	pop();
}
static void po_tick(void) {
	if (!going && now_ms() - menu_at >= MENU_IDLE_MS) menu_close();
}
Screen power_opts_screen = {.name = "power_opts", .enter = po_enter, .draw = po_draw, .event = po_event, .tick = po_tick,
			    .overlay = 1, .area = po_area, .tick_ms = 1000};
