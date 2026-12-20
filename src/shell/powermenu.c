/*
 * powermenu.c — CyberSlate power-button handler and Shortcuts overlay. Press behavior follows Settings › Button
 * (app_button.c, button_mode):
 *   Power button sleeps      a press sleeps the Kindle
 *   Power button shortcuts   one press opens Shortcuts (below); two within TAP2_MS sleep the Kindle
 *
 * The power button is captured in both modes whenever our app is up and awake via powerd's preventScreenSaver
 * (shell.c powerkey_take), so awake.c owns the sole idle-sleep timer while HAL powerButtonPressed events still arrive
 * as `powerkey` lines to power_tap. A press while Shortcuts or Screenshot is open closes it. A long hold still opens
 * Amazon's restart menu (distinguished by shell.c).
 * While audio is playing (Podcasts/Audiobooks/Storytime, Listen, Pink Noise) or a player's sleep screen is up, a press
 * toggles the player's pseudo-sleep (LOCK) in both modes; when paused, Shortcuts applies.
 * The press that wakes the Kindle (arriving before `power 0`, plus WOKE_MS margin) is ignored.
 * On sleep, the hold is released (player_sleep_kindle) and re-acquired on wake (powerkey_rehold). Idle sleep is
 * handled by awake.c.
 *
 * Shortcuts overlay: a card anchored near the bottom over a blurred screen with Home (returns to Apps), Screenshot
 * (captures the underlying screen into screenshot.c), ⏻ (popover for Restart and Turn off, each requiring confirmation),
 * Sleep (showing the active sleep screen name), and ▾ (expands sleep-screen picker cards above the rows). Over the
 * lock screen, a press sleeps immediately rather than opening Shortcuts (the card also hides Home/Screenshot if shown
 * over lock). Dismissed by tapping above the card, swiping down, pressing the power button, or MENU_IDLE_MS idle.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "player_ui.h"
#include "agent.h"
#include "cyberslate.h"
#include "shell.h"

#define TAP2_MS 600.0
#define WOKE_MS 800.0   /* (the wake's own press comes before power 0: asleep; this is a margin) */
#define MENU_IDLE_MS 30000.0
static double tap_at = -1e9, woke_at = -1e9, menu_at;
static int asleep;   /* from power 1 (power_sleeping) to power 0 (power_woke): a press then is powerd's (the wake) */
static int going, going_off;   /* 1 once Restart or Turn off is confirmed; full-screen shutdown screen stays up */
Screen power_menu_screen, power_opts_screen, power_going_screen;

static int menu_up(void) {   /* the power menu or the screenshot is up (a press closes them) */
	Screen *t = top();
	return t == &power_menu_screen || t == &power_opts_screen || t == &screenshot_screen || t == &markup_screen;
}
static void menu_close(void) {
	while (menu_up()) pop();
	screenshot_discard();
}
static int held_mode(void) { return button_mode() != BUTTON_KINDLE; }   /* (the shortcuts' mode) */
void power_menu_close(void) { menu_close(); }   /* (cyberslate.h: awake.c, before any sleep) */
void power_menu_toggle(void) {   /* open or close Shortcuts overlay directly (page-turn button gesture) */
	if (going || asleep || lock_showing()) return;
	dictate_cancel("the page button");
	if (pyapp_capture_active()) {
		logm("page button: active capture stopped");
		pyapp_power_stop();
		return;
	}
	if (menu_up()) { logm("page button: %s closed", top()->name); menu_close(); return; }
	if (!stack_has_secure()) screenshot_stage();
	if (top() == &status_screen) pop();
	logm("page button: the menu");
	push(&power_menu_screen);
}
void power_go_home(void) {   /* return straight to Apps Home (page-turn button gesture) */
	if (going || asleep || lock_showing()) return;
	dictate_cancel("the page button");
	if (pyapp_capture_active()) {
		logm("page button: active capture stopped");
		pyapp_power_stop();
		return;
	}
	menu_close();
	if (top() == &status_screen) pop();
	logm("page button: Home");
	cyberslate_close_app();
}
void power_take_screenshot(void) {   /* capture the visible screen directly (page-turn button gesture) */
	if (going || asleep || lock_showing() || stack_has_secure()) return;
	dictate_cancel("the page button");
	if (menu_up()) menu_close(), redraw_now(RD_FAST);
	screenshot_stage();
	int ok = screenshot_take();
	if (ok == 0) {
		logm("page button: screenshot");
		push(&screenshot_screen);
	}
}

/* Keep the power-button hold whenever our app is up and awake (both Button modes). Do not release it while our window
 * is covered: on wake the sleep screen briefly covers our window, and releasing the hold there hands the button back
 * to powerd mid-press; if Amazon's UI covers us for 2 s, shell.c closes the app anyway. */
void power_hold_sync(void) {
	if (asleep) return;   /* (let go for the sleep, taken again at the wake) */
	powerkey_take(1);
	powerkey_keep();   /* (powerd's property: acsbtfd's restart sets it 0) */
}

/* the Kindle sleeps: a player's sleep screen while one plays, else really (awake.c's awake_sleep) */
static void power_sleep(const char *why) {
	int had = menu_up();
	menu_close();
	if (power_player_wants()) { logm("power: %s: the player's sleep screen", why); power_player_tap(); return; }
	if (had) redraw_now(RD_FAST);
	awake_sleep("power", why);
}
void power_sleep_now(const char *why) {
	if (going || asleep) return;
	power_sleep(why);
}

void power_tap(void) {
	double t = now_ms();
	if (going) return;
	if (asleep || t - woke_at < WOKE_MS) { logm("power button: the press that woke it: nothing"); return; }
	/* Stop active voice capture (PTT hold or Continuous recording) first so the power button acts as a
	 * universal stop without opening Shortcuts or sleeping, and without discarding recorded speech. */
	dictate_cancel("the power button");
	if (pyapp_capture_active()) {
		logm("power button: active capture stopped");
		tap_at = -1e9;
		pyapp_power_stop();
		return;
	}
	/* While audio is playing on the player (or its sleep screen is up), the power button toggles player pseudo-sleep
	 * regardless of the Button setting; over Control Center or the read-along transcript, Shortcuts opens so a
	 * screenshot can be taken without yanking the user to the sleep screen. */
	Screen *t_now = top();
	int bypass_player = t_now == &status_screen || (t_now && !strcmp(t_now->name, "audiobook_transcript")) || menu_up();
	if (power_player_wants() && !bypass_player) { tap_at = -1e9; power_player_tap(); return; }
	if (!held_mode()) { tap_at = -1e9; power_sleep("the power button"); return; }   /* (Power button sleeps: as the Kindle) */
	int two = t - tap_at < TAP2_MS;
	tap_at = two ? -1e9 : t;
	if (two) { power_sleep("two taps"); return; }
	if (lock_showing() && !menu_up()) { power_sleep("a press over the lock"); return; }   /* over the lock screen, a
		press sleeps immediately rather than opening shortcuts */
	if (menu_up()) { logm("power button: %s closed", top()->name); menu_close(); return; }
	/* Snapshot the exact visible framebuffer before popping Control Center or pushing the blurred Shortcuts card. */
	if (!lock_showing() && !stack_has_secure()) screenshot_stage();
	if (top() == &status_screen) pop();   /* (never stack power menu and control center on each other) */
	logm("power button: the menu");
	push(&power_menu_screen);
}

void power_sleeping(void) { asleep = 1, tap_at = -1e9; pagebtn_reset(); screenshot_discard(); }   /* (prog_sleeping, power 1) */
void power_woke(void) {   /* (prog_woke, power 0) */
	asleep = 0, woke_at = now_ms();
	pagebtn_reset();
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
	screenshot_discard();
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
	text_box(SANS, 9, IN_X, title_y(), IN_W, 52, RIGHT, DARK,
		 hwkbd_has_pagekeys() && !held_mode() ? "Tap above to close" : "Press again to close");
	if (picking) screensaver_cards_draw();
	if (row1()) {
		if (stack_has_secure()) {
			button(HOT_HOME, IN_X, row1_y(), IN_W, ROW1_H, "Home", 0);
		} else {
			double bw = (IN_W - 20) / 2;
			button(HOT_HOME, IN_X, row1_y(), bw, ROW1_H, "Home", 0);
			button(HOT_SHOT, IN_X + bw + 20, row1_y(), bw, ROW1_H, "Screenshot", 0);
		}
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
		cyberslate_close_app();
		return;
	}
	if (e->hot == HOT_SHOT && row1() && !stack_has_secure()) {   /* promote the pixels staged when Power was pressed */
		int ok = screenshot_take();
		menu_close();
		if (ok == 0) push(&screenshot_screen);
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

/* ---- Full-screen shutdown / restart screen (flashed cleanly over the whole panel on confirmation) --------------- */
static void pg_enter(void) {
	if (!going && getenv("CYBERSLATE_POWER_OFF")) going_off = 1;
}
static void pg_draw(void) {
	static const char *NAME = "CYBERSLATE";
	clear_screen(WHITE);
	apps_wordmark_load();
	double cx = DW / 2, gy = 382;
	ring(cx, gy, 52, 2.5, LIGHT);
	power_glyph(cx, gy, 88, BLACK);
	double w0 = text_w(CYBER, 20, NAME), c0 = cap_h(CYBER, 20);
	double pt = 20 * (DW - 2 * MARGIN - 120.0) / (w0 > 1 ? w0 : 1);
	if (c0 > 0.5 && 20 * 44.0 / c0 < pt) pt = 20 * 44.0 / c0;
	double cap = cap_h(CYBER, pt), asc = ascent(CYBER, pt);
	double wy = 478;
	text(CYBER, pt, (DW - text_w(CYBER, pt, NAME)) / 2, wy - (asc - cap), BLACK, NAME);
	double ry = wy + cap + 30;
	hline(cx - 140, cx + 140, ry, 2.0, LIGHT);
	text_box(SEMI, 14, MARGIN, ry + 26, DW - 2 * MARGIN, 50, CENTRE, BLACK,
		 going_off ? "Turning off\xe2\x80\xa6" : "Restarting\xe2\x80\xa6");
	if (going_off)
		text_wrap(SANS, 10, MARGIN + 60, ry + 86, DW - 2 * MARGIN - 120, 3, 0, CENTRE, DARK,
			  "Hold the power button to start it again.");
}
static void pg_event(const Ev *e) { (void)e; }
Screen power_going_screen = {.name = "power_going", .enter = pg_enter, .draw = pg_draw, .event = pg_event};

/* ---- ⏻'s popover: Restart, Turn off (each a second tap: "Tap again to …"), over the ⏻ ------------------------- */
#define PO_X PM_X
#define PO_W 460.0
#define PO_H 330.0
#define PO_Y (ROW2_Y - 14 - PO_H)
static int armed;   /* HOT_RESTART or HOT_OFF asked once */
static Rect po_area(void) { return drect(PO_X - 4, PO_Y - 4, PO_W + 16, PO_H + 16); }
static void po_enter(void) { armed = 0; }
static void po_draw(void) {
	round_rect(PO_X + 8, PO_Y + 8, PO_W, PO_H, 22, BLACK);
	round_rect(PO_X, PO_Y, PO_W, PO_H, 22, WHITE);
	round_frame(PO_X, PO_Y, PO_W, PO_H, 22, 4, BLACK);
	double x = PO_X + 24, w = PO_W - 48;
	text_wrap(SANS, 8.5, x, PO_Y + 14, w, 3, 0, LEFT, DARK,
		  startup_only_active() || powerd_active()
			  ? "Turn off: powers down completely. Hold the power button to start it again."
			  : "Turn off: Amazon's screen says \"restarting\", but the Kindle turns off. Hold the power button to start it.");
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
		going = 1, going_off = off;
		push(&power_going_screen);
		wait_ink();
		redraw_now(RD_FLASH);
		wait_ink();
		const char *ov = getenv(off ? "CYBERSLATE_POWEROFF_CMD" : "CYBERSLATE_RESTART_CMD");
		if (ov && *ov) {
			run_bg(ov);
			return;
		}
		if (startup_only_active() || powerd_active()) {
			startup_power(off);
			return;
		}
		run_bg(off ? "sleep 2; sync; poweroff" : "sleep 2; lipc-set-prop com.lab126.powerd deviceRestart 1");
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
