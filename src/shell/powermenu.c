/*
 * powermenu.c — what the power button means, and the power pop-up.
 *
 * A tap (docs/device-contract.md): awake → standby, standby → awake. Asked of cyberslate-powerd, whose state it is
 * (standby.c). Before that, a tap ends what is being recorded or dictated and does nothing more. Over the lock a tap
 * sleeps the slate again.
 *
 * A hold opens the power pop-up, a card in the middle of the screen: Sleep, Restart, Power off, Return to Kobo
 * (each but Sleep asks for a second tap). While the button is still down the card says so and counts the seconds:
 * kept down, the hardware restarts the slate by force (some 20 s; nothing here decides that). The control center's
 * ⏻ opens the same card.
 *
 * The daemon tells every press (`powerkey` → power_tap), every hold (`powerhold` → power_held) and its end
 * (`powerup`), and decides nothing itself while a shell is listening to it, except asleep, where the press is the
 * wake; the press that woke it (arriving before `power 0`, plus WOKE_MS) is nothing here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "player_ui.h"
#include "agent.h"
#include "cyberslate.h"
#include "shell.h"

#define WOKE_MS 800.0   /* (the wake's own press comes before power 0: asleep; this is a margin) */
#define MENU_IDLE_MS 30000.0
static double woke_at = -1e9, menu_at;
static int going, going_off;   /* 1 once Restart or Turn off is confirmed; full-screen shutdown screen stays up */
Screen power_opts_screen, power_going_screen;

static int menu_up(void) {   /* Control Center, Power options, or Screenshot is up (a press closes them) */
	Screen *t = top();
	return t == &status_screen || t == &power_opts_screen || t == &screenshot_screen || t == &markup_screen;
}
static void menu_close(void) {
	while (menu_up()) pop();
	screenshot_discard();
}
void power_menu_close(void) {
	while (top() == &power_opts_screen || top() == &screenshot_screen || top() == &markup_screen) pop();
}
void power_menu_toggle(void) {   /* open or close Control Center directly (Hold Left button gesture) */
	if (going || !cyberslate_awake() || lock_showing()) return;
	dictate_cancel("the page button");
	if (pyapp_capture_active()) {
		logm("page button: active capture stopped");
		pyapp_power_stop();
		return;
	}
	if (menu_up()) { logm("page button: %s closed", top()->name); menu_close(); return; }
	logm("page button: control center");
	status_open();
}
void power_go_home(void) {   /* return straight to Apps Home (page-turn button gesture) */
	if (going || !cyberslate_awake() || lock_showing()) return;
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
	if (going || !cyberslate_awake() || lock_showing() || stack_has_secure()) return;
	dictate_cancel("the page button");
	if (menu_up()) menu_close(), redraw_now(RD_FAST);
	screenshot_stage();
	int ok = screenshot_take();
	if (ok == 0) {
		logm("page button: screenshot");
		push(&screenshot_screen);
	}
}


/* the slate sleeps (awake.c's awake_sleep) */
static void power_sleep(const char *why) {
	int had = menu_up();
	menu_close();
	if (had) redraw_now(RD_FAST);
	awake_sleep("power", why);
}
void power_sleep_now(const char *why) {
	if (going || !cyberslate_awake()) return;
	power_sleep(why);
}

void power_tap(void) {
	double t = now_ms();
	if (going) return;
	if (!cyberslate_awake() || t - woke_at < WOKE_MS) { logm("power button: the press that woke it: nothing"); return; }
	if (slate_standby()) { logm("power button: awake"); standby_wake("the power button"); return; }
	/* Stop active voice capture (PTT hold or Continuous recording) first so the power button acts as a
	 * universal stop, without discarding recorded speech. */
	dictate_cancel("the power button");
	if (pyapp_capture_active()) {
		logm("power button: active capture stopped");
		pyapp_power_stop();
		return;
	}
	if (lock_showing() && !menu_up()) { power_sleep("a press over the lock"); return; }
	if (menu_up()) { logm("power button: %s closed", top()->name); menu_close(); }
	logm("power button: standby");
	standby_ask("the power button");
}

void power_sleeping(void) { pagebtn_reset(); screenshot_discard(); }   /* (prog_sleeping, power 1) */
void power_woke(void) {   /* (prog_woke, power 0) */
	woke_at = now_ms();
	pagebtn_reset();
}


static void power_glyph(double cx, double cy, double s, int g) {   /* ⏻ */
	arc(cx, cy + s * 0.04, s * 0.27, s * 0.075, -60, 240, g);
	line(cx, cy - s * 0.34, cx, cy + s * 0.02, s * 0.075, g);
}

/* ---- Full-screen shutdown / restart screen (flashed cleanly over the whole panel on confirmation) --------------- */
static void pg_enter(void) {
	if (!going && getenv("CYBERSLATE_POWER_OFF")) going_off = 1;
}
static void pg_draw(void) {
	static const char *NAME = "CYBERSLATE";
	clear_screen(WHITE);
	apps_wordmark_load();
	double cx = DW / 2, gy = DH * 0.34;
	ring(cx, gy, 52, 2.5, LIGHT);
	power_glyph(cx, gy, 88, BLACK);
	double w0 = text_w(CYBER, 20, NAME), c0 = cap_h(CYBER, 20);
	double pt = 20 * (DW - 2 * MARGIN - 120.0) / (w0 > 1 ? w0 : 1);
	if (c0 > 0.5 && 20 * 44.0 / c0 < pt) pt = 20 * 44.0 / c0;
	double cap = cap_h(CYBER, pt), asc = ascent(CYBER, pt);
	double wy = gy + 94;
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

/* ---- the power pop-up: Sleep, Restart, Power off, Return to Kobo ---------------------------------------------------- */
enum { HOT_SLEEP = 100, HOT_RESTART, HOT_OFF, HOT_KOBO };
#define PO_W 720.0
#define PO_H 372.0
#define PO_X ((DW - PO_W) / 2)
#define PO_Y ((DH - PO_H) / 2)
#define HOLD_S 1.2          /* the daemon's hold: the button was down this long when it said so */
static int armed;           /* HOT_RESTART, HOT_OFF or HOT_KOBO asked once */
static double held_at;      /* the button went down then, and is down still (0: let go) */
static Rect po_area(void) { return drect(PO_X - 4, PO_Y - 4, PO_W + 16, PO_H + 16); }
static void po_enter(void) { armed = 0, menu_at = now_ms(); }
static void po_leave(void) { held_at = 0; }
static void po_draw(void) {
	round_rect(PO_X + 8, PO_Y + 8, PO_W, PO_H, 22, BLACK);
	round_rect(PO_X, PO_Y, PO_W, PO_H, 22, WHITE);
	round_frame(PO_X, PO_Y, PO_W, PO_H, 22, 4, BLACK);
	double x = PO_X + 28, w = PO_W - 56, y = PO_Y + 20;
	if (held_at > 0) {   /* still down: say so, black, where the title is */
		char t[120];
		snprintf(t, sizeof(t), "Held %.0f s. Kept down, the slate restarts by force at about 20 s.", (now_ms() - held_at) / 1000);
		round_rect(x, y, w, 92, 16, BLACK);
		text_box(BOLD, 13, x, y + 6, w, 44, CENTRE, WHITE, "You can let go");
		text_box(SANS, 8.5, x + 10, y + 50, w - 20, 34, CENTRE, WHITE, t);
	} else {
		power_glyph(x + 26, y + 46, 70, BLACK);
		text_box(BOLD, 14, x + 62, y, w - 62, 92, LEFT, BLACK, "Power");
		text_box(SANS, 9, x, y, w, 92, RIGHT, DARK, "Tap outside to close");
	}
	double bw = (w - 20) / 2, bh = 96, r1 = y + 112, r2 = r1 + bh + 20;
	button(HOT_SLEEP, x, r1, bw, bh, "Sleep", 1);
	button(HOT_RESTART, x + bw + 20, r1, bw, bh, armed == HOT_RESTART ? "Tap again to restart" : "Restart", 0);
	button(HOT_OFF, x, r2, bw, bh, armed == HOT_OFF ? "Tap again to turn off" : "Power off", 0);
	button(HOT_KOBO, x + bw + 20, r2, bw, bh, armed == HOT_KOBO ? "Tap again for Kobo" : "Return to Kobo", 0);
}
static void po_event(const Ev *e) {
	if (going || e->type != EV_TAP) return;
	menu_at = now_ms();
	if (e->hot == HOT_SLEEP) { power_sleep("the power pop-up's Sleep"); return; }
	if (e->hot == HOT_RESTART || e->hot == HOT_OFF || e->hot == HOT_KOBO) {
		if (armed != e->hot) { armed = e->hot; redraw_overlay(); return; }
		if (e->hot == HOT_KOBO) {
			logm("power: Return to Kobo");
			menu_close();
			startup_open_kobo();
			return;
		}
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
		startup_power(off);
		return;
	}
	armed = 0;   /* (a tap outside the card) */
	pop();
}
static void po_tick(void) {
	if (going) return;
	if (held_at > 0) { menu_at = now_ms(); redraw_overlay(); return; }   /* (the seconds, while it is down) */
	if (now_ms() - menu_at >= MENU_IDLE_MS) menu_close();
}
Screen power_opts_screen = {.name = "power_opts", .enter = po_enter, .leave = po_leave, .draw = po_draw, .event = po_event,
			    .tick = po_tick, .overlay = 1, .blur = 1, .area = po_area, .tick_ms = 1000};

/* the daemon: the button has been held (`powerhold`), and let go after that (`powerup`) */
void power_held(void) {
	if (going || !cyberslate_awake() || lock_showing()) return;
	if (slate_standby()) standby_wake("the power button held");   /* (a finger does nothing on standby's face) */
	dictate_cancel("the power button");
	logm("power button: held: the power pop-up");
	held_at = now_ms() - HOLD_S * 1000;
	if (top() == &power_opts_screen) { redraw_overlay(); return; }
	menu_close();
	push(&power_opts_screen);
}
void power_released(void) {
	if (held_at <= 0) return;
	held_at = 0;
	if (top() == &power_opts_screen) redraw_overlay();
}
