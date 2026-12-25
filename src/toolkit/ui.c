/*
 * ui.c — screen stack, hotspots, redraw, input/gestures, and main loop.
 * Framebuffer & FBInk refresh dispatch live in ui_fb.c; standard widgets live in ui_widgets.c.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "helper.h"
#include "icons.h"
#include "keyboard.h"
#include "blur.h"
#include "ui_int.h"

int ui_mode_pause = 1;
int ui_power_exit;
int exit_code;
int quit;
double ui_last_input_ms;
Screen *ui_drawing_screen;
Screen *ui_hex_owner;
double ui_hex_x, ui_hex_y, ui_hex_w, ui_hex_h;
int ui_overlay_fresh;

/* ---- hotspots ------------------------------------------------------------------------ */
typedef struct { int id; Rect r; double radius; int feedback; Screen *owner; Rect fx; } Hot;   /* (fx: what a press
										  * inverts, r unless hot_shape) */
#define MAXHOT 200
static Hot hots[MAXHOT];
static int nhot;

/* only while a screen's draw() runs: partial redraws keep the hotspots they have */
static double hot_band_y, hot_band_h;   /* (hots_band) */
void hots_band(double y, double h) { hot_band_y = y, hot_band_h = h; }
static void add_hot(int id, double x, double y, double w, double h, double radius, int fb_) {
	if (hot_band_h > 0) {   /* cut to the band; one with under 20 units left in it isn't there */
		double y0 = y < hot_band_y ? hot_band_y : y, y1 = y + h > hot_band_y + hot_band_h ? hot_band_y + hot_band_h : y + h;
		if (y1 - y0 < 20) return;
		y = y0, h = y1 - y0;
	}
	if (nhot >= MAXHOT && ui_drawing_screen) {   /* (said once a screen: its later buttons don't answer) */
		static Screen *said;
		if (said != ui_drawing_screen) said = ui_drawing_screen, logm("ui: %s draws more than %d hotspots: the rest are dropped", ui_drawing_screen->name, MAXHOT);
	}
	if (nhot >= MAXHOT || !ui_drawing_screen) return;
	hots[nhot] = (Hot){id, drect(x, y, w, h), radius, fb_, ui_drawing_screen, {0, 0, 0, 0}};
	hots[nhot].fx = hots[nhot].r, nhot++;
}
/* (ui.h) register a touch target X,Y,W,H whose press highlight inverts only the button's drawn shape SX,SY,SW,SH
 * (radius R; a circle when R is half its side) */
void hot_shape(int id, double x, double y, double w, double h, double sx, double sy, double sw, double sh, double r) {
	if (nhot >= MAXHOT || !ui_drawing_screen) return;
	add_hot(id, x, y, w, h, r, 1);
	hots[nhot - 1].fx = drect(sx, sy, sw, sh);
}
void hot(int id, double x, double y, double w, double h, double radius) { add_hot(id, x, y, w, h, radius, 1); }
void hot_plain(int id, double x, double y, double w, double h) { add_hot(id, x, y, w, h, 0, 0); }
static Hot *hot_find(double x, double y) {
	int dx = (int)lround(X(x)), dy = (int)lround(Y(y));
	for (int i = nhot - 1; i >= 0; i--) {
		Hot *h = &hots[i];
		if (h->owner != top()) continue;
		if (dx >= h->r.x && dx < h->r.x + h->r.w && dy >= h->r.y && dy < h->r.y + h->r.h) return h;
	}
	return NULL;
}
int hot_at(double x, double y) {
	Hot *h = hot_find(x, y);
	return h ? h->id : -1;
}

/* ---- screens -------------------------------------------------------------------------- */
static Screen *stack[16];
static int sp;
static int pending = RD_NONE;
/* a tapped control's highlight restored in the framebuffer while a redraw is pending: the panel still shows it inverted
 * until this rect is refreshed, including when a fresh overlay only refreshes its own area */
static Rect press_dirty;

Screen *top(void) { return sp ? stack[sp - 1] : NULL; }
Screen *top_base(void) {
	int i = sp - 1;
	while (i > 0 && stack[i]->overlay) i--;
	return i >= 0 ? stack[i] : NULL;
}
int depth(void) { return sp; }
Screen *screen_under(const Screen *s) {   /* (ui.h) the screen just under S on the stack; NULL: S is the bottom, or not on it */
	for (int i = sp - 1; i > 0; i--)
		if (stack[i] == s) return stack[i - 1];
	return NULL;
}
int stack_has(const Screen *s) {   /* (ui.h) S's place on the stack, 1 the bottom; 0: not on it */
	for (int i = sp - 1; i >= 0; i--)
		if (stack[i] == s) return i + 1;
	return 0;
}
Screen *top_drawn(void) { return ui_drawing_screen ? ui_drawing_screen : top(); }
int depth_drawn(void) {
	for (int i = sp - 1; ui_drawing_screen && i >= 0; i--)
		if (stack[i] == ui_drawing_screen) return i + 1;
	return sp;
}
void redraw(int how) {
	if (how > pending) pending = how;
}
int ui_hold_draw;   /* (ui.h) 1 while covered by another window: skip drawing to fb */
int redraw_pending(void) { return pending != RD_NONE || ui_hold_draw; }
void redraw_overlay(void) {
	Screen *t = top();
	if (t && t->overlay && t->area && pending == RD_NONE) ui_overlay_fresh = 1;
	redraw(RD_FAST);
}

/* Blurred popup backdrops: an overlay with .blur captures a blurred copy of the framebuffer below (blur.c) on its
 * first draw, restores it under the overlay on each draw, and frees it on pop. The first draw refreshes the whole
 * screen; subsequent redraw_overlay() calls refresh only the overlay's area. */
#define BLUR_WASH 70   /* (the control center's BLUR_FADE: the same wash toward white) */
static unsigned char *blur_bg[16];
static int blur_new;   /* a blur just made: the next refresh is the whole screen */
static void blur_under(int i) {   /* (stack[i] is about to draw) */
	if (!stack[i]->overlay || !stack[i]->blur) return;
	if (!blur_bg[i] && (blur_bg[i] = blur_backdrop(fb, (size_t)stride, inv_gray, BLUR_WASH))) blur_new = 1;
	if (blur_bg[i]) {
		for (int y = 0; y < H; y++) memcpy(fb + (size_t)y * stride, blur_bg[i] + (size_t)y * W, (size_t)W);
		draw_rgb_clear_rect(full_screen());
	}
}
static void blur_drop(int i) { free(blur_bg[i]), blur_bg[i] = NULL; }
/* (ui.h) the screen as the fb shows it now, blurred and washed as a popup's backdrop (W × H bytes, malloc'd; NULL: no
 * memory), and one put back as the whole screen: a sheet over what was in front (pyapp.c's backdrop) */
unsigned char *blur_take(void) { return blur_backdrop(fb, (size_t)stride, inv_gray, BLUR_WASH); }
void blur_put(const unsigned char *b) {
	if (!b) return;
	for (int y = 0; y < H; y++) memcpy(fb + (size_t)y * stride, b + (size_t)y * W, (size_t)W);
	draw_rgb_clear_rect(full_screen());
}
static Screen *active_screen;
Screen *ui_active_screen(void) { return active_screen ? active_screen : top(); }
static void call_sc(Screen *s, void (*fn)(void)) {
	if (!s || !fn) return;
	Screen *prev = active_screen;
	active_screen = s;
	fn();
	active_screen = prev;
}
static void call_sc_ev(Screen *s, const Ev *e) {
	if (!s || !s->event) return;
	Screen *prev = active_screen;
	active_screen = s;
	s->event(e);
	active_screen = prev;
}

void (*ui_before_draw)(Screen *s);   /* (app) a screen is about to be drawn again: what it drew for the front buttons goes */
static void draw_stack(void) {
	int base = sp - 1;
	while (base > 0 && stack[base]->overlay) base--;
	nhot = 0;
	ui_kb_up = 0;   /* (kb_draw sets it again) */
	ui_hex_owner = NULL, ui_hex_w = 0;
	for (int i = base; i < sp; i++) {
		ui_drawing_screen = stack[i];
		clear_clip();
		draw_tint_reset();
		blur_under(i);
		if (ui_before_draw) ui_before_draw(stack[i]);
		call_sc(stack[i], stack[i]->draw);
		draw_tint_reset();
	}
	ui_drawing_screen = NULL;
	clear_clip();
}
void (*ui_after_draw)(void);   /* (app) drawn over every full redraw, after the screens: cyberslate's "Waking…" pill */
void (*ui_on_frame)(void);     /* (app) called after a frame is refreshed to the panel (boot-once failsafe) */
void (*ui_on_input)(void);     /* (app) called when a real user touch/key/button is handled (boot-once failsafe) */
void (*ui_on_pagebtn)(int btn, int down);
int (*ui_pagebtn_timeout)(void);
void (*ui_pagebtn_tick)(void);
static void do_redraw(void) {
	if (ui_hold_draw) return;
	int how = pending;
	pending = RD_NONE;
	if (!sp || how == RD_NONE) return;
	Screen *t = top();
	if (ui_overlay_fresh && t->overlay && t->area) {
		ui_overlay_fresh = 0;
		int k = 0;   /* (its hotspots from an earlier draw go: redraw_overlay draws it again) */
		for (int i = 0; i < nhot; i++) if (hots[i].owner != t) hots[k++] = hots[i];
		nhot = k;
		ui_drawing_screen = t;
		clear_clip();
		blur_under(sp - 1);
		if (ui_before_draw) ui_before_draw(t);
		call_sc(t, t->draw);
		ui_drawing_screen = NULL;
		clear_clip();
		update(blur_new ? (Rect){0, 0, W, H} : t->area(), how == RD_FLASH ? WF_GC16 : WF_GL16, how == RD_FLASH);   /* (a flash asked: status.c's blank) */
		blur_new = 0;
		if (now_ms() - ui_last_input_ms < 250.0) ui_fb_arm_settle(how == RD_FLASH);
		if (press_dirty.w > 0) update(press_dirty, WF_GL16, 0), press_dirty.w = 0;
		if (ui_on_frame) ui_on_frame();
		return;
	}
	ui_overlay_fresh = 0;
	draw_stack();
	if (ui_after_draw) ui_after_draw();
	present(how);
	press_dirty.w = 0, blur_new = 0;
	if (ui_on_frame) ui_on_frame();
}
/* everything drawn again, but only R refreshed (GL16): a small thing over the screen taken away. A full redraw on its
 * way does it instead */
void redraw_area(Rect r) {
	if (!sp || redraw_pending()) return;
	draw_stack();
	if (ui_after_draw) ui_after_draw();
	update(r, WF_GL16, 0);
}
/* one timer: FN once, MS from now (another call replaces it; 0 FN cancels) */
static double after_at;
static void (*after_fn)(void);
void ui_after(double ms, void (*fn)(void)) { after_fn = fn, after_at = fn ? now_ms() + ms : 0; }
void redraw_now(int how) {
	redraw(how);
	do_redraw();
}

void push(Screen *s) {
	if (sp >= (int)(sizeof(stack) / sizeof(stack[0]))) { logm("ui: %d screens deep: %s not opened", sp, s->name); return; }
	int clean = pending == RD_NONE;
	stack[sp++] = s;
	if (s->secure) {
#ifdef __linux__
		prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
	}
	logm("open %s", s->name);
	set_moves(s->moves);
	call_sc(s, s->enter);
	if (top() != s) return;   /* enter() moved on already */
	if (s->overlay && clean) ui_overlay_fresh = 1;
	redraw(!s->overlay && sp == 2 ? RD_FLASH : RD_FAST);   /* clean GC16 flash when opening an app from Apps */
}
/* a deep clean: the whole panel driven to black and back to white, each with a
 * flashing GC16, so no trace of a simulation's frames survives (the screen below
 * is then drawn with one more flash) */
static void deghost(void) {
	wait_ink();
	clear_screen(BLACK);
	update_all(WF_GC16, 1);
	wait_ink();
	clear_screen(WHITE);
	update_all(WF_GC16, 1);
	wait_ink();
}
int (*pop_root)(void);
void pop(void) {
	if (sp <= 1) {
		if (pop_root && pop_root()) return;   /* hook may swap in another root screen instead of quitting */
		quit = 1;
		return;
	}
	Screen *s = stack[--sp];
	blur_drop(sp);
	call_sc(s, s->leave);
	int k = 0;
	for (int i = 0; i < nhot; i++)
		if (hots[i].owner != s) hots[k++] = hots[i];
	nhot = k;
	set_moves(top()->moves);
	ui_overlay_fresh = 0;
	call_sc(top(), top()->resume);
	if (s->deghost || s->secure) deghost();
	tap_reset();   /* a tap meant for the closed screen (or during deghost) doesn't land here */
	redraw(s->deghost || s->secure || (!s->overlay && sp == 1) ? RD_FLASH : RD_FAST);   /* clean GC16 flash returning to Apps */
}
int stack_has_secure(void) {
	for (int i = 0; i < sp; i++)
		if (stack[i]->secure) return 1;
	return 0;
}
void ui_pop_secure(void) {
	while (sp > 1 && stack[sp - 1]->secure) pop();
}
void replace_top(Screen *s) {   /* the top screen goes (leave; the one below isn't resumed), S in its place */
	if (!sp) { push(s); return; }
	Screen *old = stack[--sp];
	blur_drop(sp);
	call_sc(old, old->leave);
	int k = 0;
	for (int i = 0; i < nhot; i++)
		if (hots[i].owner != old) hots[k++] = hots[i];
	nhot = k;
	ui_overlay_fresh = 0;
	tap_reset();
	push(s);
}
void replace_root(Screen *s) {   /* the only screen left goes, S in its place */
	if (sp == 1) replace_top(s);
}

/* Widgets live in ui_widgets.c */

/* ---- input --------------------------------------------------------------------------------- */
static int in_fd = -1;
static char moves_flag[320], own_fifo[256];
static pid_t serve_pid;
static char inbuf[16384];
static int inlen;
static long accept_cs;      /* input stamped before this is ignored */

void tap_reset(void) { accept_cs = boot_cs(); }
void set_moves(int on) {
	if (!moves_flag[0]) return;
	if (on) close(open(moves_flag, O_WRONLY | O_CREAT, 0644));
	else unlink(moves_flag);
}

/* ---- per-finger multi-touch -----------------------------------------------------------------------------------
 * evdev_input.c (the single touchscreen reader) emits rotated per-slot finger events via ui_inject_finger() for
 * screens with .fingers set; on Mac tests, CYBERSLATE_INPUT accepts "CS finger down|move|up N X Y". */
static void deliver(Ev *e);
void ui_deliver_ev(Ev *e) { deliver(e); }
static void finger_ev(int type, int finger, int devx, int devy, long cs) {
	Screen *t = top();
	if (!t || !t->fingers || ui_input_off || cs < accept_cs) return;
	Ev e = {.type = type, .cs = cs, .hot = -1, .finger = finger, .devx = devx, .devy = devy, .rawx = devx, .rawy = devy};
	e.x = e.x0 = ux(devx), e.y = e.y0 = uy(devy);
	ui_last_input_ms = now_ms();
	deliver(&e);
}
void ui_inject_finger(const char *what, int finger, int devx, int devy) {
	Screen *t = top();
	if (!t || !t->fingers || ui_input_off) return;
	int ty = !strcmp(what, "down") ? EV_FDOWN : !strcmp(what, "move") ? EV_FMOVE : !strcmp(what, "up") ? EV_FUP : 0;
	if (!ty) return;
	if (ty == EV_FUP && ui_on_input) ui_on_input();
	finger_ev(ty, finger, devx, devy, boot_cs());
}

static int open_input(void) {
	if (getenv("CYBERSLATE_NO_INPUT")) return -1;
	const char *fifo = getenv("CYBERSLATE_INPUT");
	if (!fifo || !*fifo) {
		/* not under the launcher: run our own input server */
		snprintf(own_fifo, sizeof(own_fifo), "%s/input.%d", cs_run_dir(), getpid());
		if (mkfifo(own_fifo, 0600) != 0) { own_fifo[0] = 0; return -1; }
		fifo = own_fifo;
		char kinput[512];
		snprintf(kinput, sizeof(kinput), "%s/bin/kinput", cs_dir);
		serve_pid = fork();
		if (serve_pid == 0) { execl(kinput, "kinput", "serve", fifo, (char *)NULL); _exit(127); }
	}
	snprintf(moves_flag, sizeof(moves_flag), "%s.moves", fifo);
	unlink(moves_flag);
	return open(fifo, O_RDWR | O_NONBLOCK);   /* RDWR: never blocks, never EOF */
}

/* press feedback */
static struct { int active, id; Saved saved; Rect r; } press;
int press_feedback = 1;
static void press_start(double x, double y) {
	if (!press_feedback) return;
	Hot *h = hot_find(x, y);
	if (!h || !h->feedback) return;
	press.saved = save_rect(h->fx);
	invert_round(h->fx, h->radius);
	update(h->fx, WF_DU, 0);
	press.active = 1, press.id = h->id, press.r = h->fx;
}
static void press_end(int keep) {   /* keep: the tap fires; else just undo */
	if (!press.active) return;
	press.active = 0;
	restore_rect(&press.saved);
	if (!keep) update(press.r, WF_GL16, 0);
	else press_dirty = press.r;   /* (refreshed after the tap: below, or by the redraw it causes) */
}

static void deliver(Ev *e) {
	Screen *t = top();
	call_sc_ev(t, e);
}

int hw_keyboard;
Screen *type_screen;
void (*hw_keyboard_changed)(void);
static void typed(long cs, const char *k) {
	Screen *t = top();
	Ev e = {.type = EV_TYPE, .cs = cs, .hot = -1};
	if (t && t == type_screen) {
		snprintf(e.key, sizeof(e.key), "%s", k);
		deliver(&e);
		return;
	}
	const char *pg = !strcmp(k, "left") || !strcmp(k, "up") ? "pageup"
		       : !strcmp(k, "right") || !strcmp(k, "down") || !strcmp(k, " ") ? "pagedown" : NULL;
	if (!pg) return;
	e.type = EV_KEY;
	snprintf(e.key, sizeof(e.key), "%s", pg);
	deliver(&e);
}

static int touching;
static double tx0, ty0;
/* long press: armed on a down, disarmed by moving away; fires from the loop */
static int hold_armed, hold_fired;
static double hold_at;
static Ev hold_ev;
static int cc_pull;   /* 0: idle, 1: armed on top-right down, 2: Control Center opened mid-swipe (dragging) */
static void wake_global(void);

static int in_cc_corner(Screen *t, double x, double y) {
	if (!t || t->overlay || t->no_home) return 0;
	if (hot_at(x, y) == HOT_HEADER_EXTRA) return 1;
	if (ui_hex_owner == t && ui_hex_w > 0 && x >= ui_hex_x && x <= ui_hex_x + ui_hex_w && y >= ui_hex_y && y <= ui_hex_y + ui_hex_h) return 1;
	/* Also allow pulling down directly from the top-right corner on full-screen apps (Books, Scratch, etc.) */
	return x >= DW - 210.0 && y < HOME_EDGE_H;
}

static void do_redraw(void);
static void dispatch_touch(long cs, const char *what, int devx, int devy, int rawx, int rawy) {
	Ev e = {.cs = cs, .devx = devx, .devy = devy, .rawx = rawx, .rawy = rawy, .hot = -1};
	e.x = ux(devx), e.y = uy(devy);
	Screen *t = top();
	if (!strcmp(what, "down")) {
		if (ui_fb_settling()) { if (tlog_on) tlog("down dropped: the screen is still being shown"); return; }
		touching = 1;
		tx0 = e.x, ty0 = e.y;
		cc_pull = (header_extra_drag && in_cc_corner(t, e.x, e.y)) ? 1 : 0;
		e.type = EV_DOWN, e.x0 = e.x, e.y0 = e.y;
		e.hot = hot_at(e.x, e.y);
		hold_fired = 0;
		hold_armed = t && t->moves;
		hold_at = now_ms() + HOLD_MS, hold_ev = e;
		if (t && t->moves) deliver(&e);
		press_start(e.x, e.y);
		return;
	}
	if (!touching) return;
	e.x0 = tx0, e.y0 = ty0;
	if (!strcmp(what, "move")) {
		if (cc_pull == 1) {
			double ddy = e.y - ty0, ddx = fabs(e.x - tx0);
			if (ddx > 65.0 && ddy < 40.0) {
				cc_pull = 0;
			} else if (ddy >= 54.0 && ddy > 1.5 * ddx && header_extra_drag) {
				press_end(1);
				press_dirty = (Rect){0, 0, 0, 0};
				hold_armed = 0;
				if (header_extra_drag(0, e.x, e.y)) {
					cc_pull = 2;
					return;
				}
				cc_pull = 0;
			}
		} else if (cc_pull == 2 && header_extra_drag) {
			header_extra_drag(1, e.x, e.y);
			return;
		}
		e.type = EV_MOVE;
		if (hold_armed && fabs(e.x - tx0) + fabs(e.y - ty0) > 30) hold_armed = 0;
		if (t && t->moves) deliver(&e);
		return;
	}
	if (strcmp(what, "up") != 0) return;
	touching = 0;
	hold_armed = 0;
	if (ui_on_input) ui_on_input();
	if (cc_pull == 2) {
		cc_pull = 0;
		if (header_extra_drag) header_extra_drag(2, e.x, e.y);
		return;
	}
	cc_pull = 0;
	if (t && t->moves) {
		e.type = EV_UP;
		deliver(&e);
	}
	if (hold_fired) { hold_fired = 0; return; }   /* the hold was the gesture */
	double ddx = e.x - tx0, ddy = e.y - ty0, ax = fabs(ddx), ay = fabs(ddy);
	if (ax + ay <= 40) {
		e.type = EV_TAP;
		e.x = tx0, e.y = ty0;
		e.hot = hot_at(tx0, ty0);
		int was = press.active && press.id == e.hot;
		press_end(was);
		if (top() != t) return;   /* (screen changed under us) */
		if (e.hot == HOT_HEADER_EXTRA && header_extra_tap) { header_extra_tap(); return; }
		if (e.hot == HOT_HEADER_GENIE && header_genie_tap) { header_genie_tap(); return; }
		if (e.hot >= HOT_DOCK0 && e.hot < HOT_DOCK0 + 6 && ui_dock_tap) { ui_dock_tap((e.hot - HOT_DOCK0) / 3, (e.hot - HOT_DOCK0) % 3); return; }
		if (e.hot == HOT_HEADER_EXTRA2 && header_extra2_tap) { header_extra2_tap(); return; }
		deliver(&e);
		if (was && pending == RD_NONE && press_dirty.w > 0) update(press_dirty, WF_GL16, 0), press_dirty.w = 0;
		return;
	}
	press_end(0);
	if (ui_input_off) return;   /* (standby, the pen on a drawing surface's controls: it picks one, and swipes nothing) */
	if (ay >= 120 && ay > 2 * ax) e.type = EV_SWIPE, e.dir = ddy < 0 ? 'u' : 'd';
	else if (ax >= 120 && ax > 2 * ay) e.type = EV_SWIPE, e.dir = ddx < 0 ? 'l' : 'r';
	else return;
	if (top() != t) return;   /* EV_UP already closed the screen this gesture belonged to */
	/* a swipe down starting in the top-right corner / control-center slot opens Control Center */
	int in_cc = in_cc_corner(t, tx0, ty0);
	if (e.dir == 'd' && header_extra_tap && in_cc) {
		header_extra_tap();
		return;
	}
	/* down from the top edge (outside the control-center slot): Home (ui.h's ui_home) */
	if (e.dir == 'd' && ty0 < HOME_EDGE_H && ddy >= HOME_SWIPE_H && ui_home && !t->overlay && !t->no_home && !ui_kb_up && ui_home()) return;
	deliver(&e);
}

void ui_inject_wake(void) {
	touching = 0;
	if (press.active) { press.active = 0; free_saved(&press.saved); }
	wake_global();
	Ev e = {.type = EV_WAKE, .cs = boot_cs(), .hot = -1};
	deliver(&e);
}

int ui_input_off;   /* (ui.h) */
int ui_pen_standby;   /* (ui.h) */
void (*ui_closed_touch)(void);   /* (ui.h) */
void (*ui_often)(void);          /* (ui.h) */
int ui_often_ms;
void ui_input_set_off(int off) {
	off = off != 0;
	if (off == ui_input_off) return;
	ui_input_off = off;
	touching = 0;   /* (a finger down across the change: its up is not waited for) */
	if (press.active) { press.active = 0; free_saved(&press.saved); }
	if (!off) ui_last_input_ms = now_ms();
}

void ui_inject_kbd(int present) {
	int on = present > 0 ? 1 : 0;
	if (hw_keyboard == on) return;
	hw_keyboard = on;
	logm("keyboard %s", hw_keyboard ? "connected" : "gone");
	if (hw_keyboard_changed) hw_keyboard_changed();
}

void ui_inject_pagebtn(int which, int down) {
	long cs = boot_cs();
	if (tlog_on) tlog("in %ld pagebtn %s %d", cs, which == 0 ? "top" : "bot", down ? 1 : 0);
	if (down && !ui_input_off) {
		ui_last_input_ms = now_ms();
		if (ui_on_input) ui_on_input();
	}
	if (ui_on_pagebtn) ui_on_pagebtn(which ? 1 : 0, down ? 1 : 0);
}

void ui_inject_type(const char *key) {
	long cs = boot_cs();
	if (cs < accept_cs || ui_input_off) return;
	ui_last_input_ms = now_ms();
	if (ui_on_input) ui_on_input();
	typed(cs, !strcmp(key, "space") ? " " : key);
}

void ui_inject_key(const char *key) {
	long cs = boot_cs();
	if (cs < accept_cs || ui_input_off) return;
	ui_last_input_ms = now_ms();
	Ev e = {.type = EV_KEY, .cs = cs, .hot = -1};
	snprintf(e.key, sizeof(e.key), "%s", key);
	if (ui_on_input) ui_on_input();
	deliver(&e);
}

void ui_inject_touch(const char *what, int devx, int devy, int rawx, int rawy) {
	long cs = boot_cs();
	if (tlog_on) tlog("in %ld %s %d %d %d %d", cs, what, devx, devy, rawx, rawy);
	if (ui_input_off && ui_closed_touch && !strcmp(what, "down")) ui_closed_touch();
	if (cs < accept_cs || ui_input_off) return;
	ui_last_input_ms = now_ms();
	dispatch_touch(cs, what, devx, devy, rawx, rawy);
}

static int pen_as_ui;

void ui_inject_pen(const char *what, int devx, int devy, int pressure, int btns, int tilt_x, int tilt_y) {
	long cs = boot_cs();
	if (tlog_on) tlog("in %ld pen_%s %d %d p=%d b=%d", cs, what, devx, devy, pressure, btns);
	if (ui_input_off && ui_closed_touch && !strcmp(what, "down")) ui_closed_touch();   /* (answered or not: the slate is handled) */
	if (cs < accept_cs || (ui_input_off && !ui_pen_standby)) return;
	ui_last_input_ms = now_ms();
	int ty = !strcmp(what, "down") ? EV_PEN_DOWN : !strcmp(what, "move") ? EV_PEN_MOVE : !strcmp(what, "up") ? EV_PEN_UP : 0;
	if (!ty) return;
	if (ty == EV_PEN_DOWN || ty == EV_PEN_UP) {
		if (ui_on_input) ui_on_input();
	}
	Screen *t = top();
	if (!t) { pen_as_ui = 0; return; }
	double dx = ux(devx), dy = uy(devy);
	if (ty == EV_PEN_DOWN) {
		int on_paper = t->stylus && (!t->stylus_on_paper || t->stylus_on_paper(dx, dy));
		if (on_paper) {
			pen_as_ui = 0;
		} else if (t->stylus_ui) {
			pen_as_ui = 1;
			dispatch_touch(cs, "down", devx, devy, devx, devy);
			return;
		} else {
			pen_as_ui = 0;
			return;   /* Stylus never drives non-paper UI screens outside opt-in apps. */
		}
	} else if (pen_as_ui) {
		if (ty == EV_PEN_UP) pen_as_ui = 0;
		dispatch_touch(cs, what, devx, devy, devx, devy);
		return;
	}
	if (!t->stylus) return;
	Ev e = {
		.type = ty,
		.x = dx, .y = dy,
		.devx = devx, .devy = devy,
		.cs = cs, .hot = -1,
		.pressure = pressure <= 0 ? 0.0 : pressure >= 4095 ? 1.0 : pressure / 4095.0,
		.pen_btns = btns,
		.tilt_x = tilt_x, .tilt_y = tilt_y,
	};
	deliver(&e);
}

/* ---- what is on the screen, for a test (tests/drive.py: Slate.seen, press, back) ---------------------------------------
 * `CS seen PATH` draws the screens once more, refreshing nothing, and writes what that drew to PATH: a line for the
 * screen on top, one a control (its id, its place, its screen), one a text (its place, its words), tab-separated,
 * places in design units. So a test presses "Reset" or ‹ and not a place, and a change of layout breaks no test. */
static FILE *seen_f;
static double seen_ox, seen_oy;   /* the screen's own origin: a scrolled list moves OY while it draws its rows */
static void seen_text(double x, double y, double w, double h, const char *s) {
	Rect c = current_clip(), r = drect(x, y, w, h);
	if (r.x + r.w <= c.x || r.x >= c.x + c.w || r.y + r.h <= c.y || r.y >= c.y + c.h) return;   /* (clipped away: not seen) */
	fprintf(seen_f, "text\t%.1f\t%.1f\t%.1f\t%.1f\t", (r.x - seen_ox) / U, (r.y - seen_oy) / U, w, h);   /* (where it is on the screen) */
	for (; *s && *s != '\n'; s++) fputc(*s == '\t' ? ' ' : *s, seen_f);
	fputc('\n', seen_f);
}
static void seen_write(const char *path) {
	char tmp[600];
	snprintf(tmp, sizeof(tmp), "%s.part", path);
	if (!sp || !(seen_f = fopen(tmp, "w"))) return;
	fprintf(seen_f, "screen\t%s\n", top()->name ? top()->name : "");
	text_seen = seen_text, seen_ox = OX, seen_oy = OY;
	draw_stack();
	if (ui_after_draw) ui_after_draw();
	text_seen = NULL;
	for (int i = 0; i < nhot; i++)
		fprintf(seen_f, "hot\t%d\t%.1f\t%.1f\t%.1f\t%.1f\t%s\n", hots[i].id, (hots[i].r.x - OX) / U, (hots[i].r.y - OY) / U,
			hots[i].r.w / U, hots[i].r.h / U, hots[i].owner && hots[i].owner->name ? hots[i].owner->name : "");
	kb_seen(seen_f);
	fclose(seen_f), seen_f = NULL;
	rename(tmp, path);
}

static void handle_line(char *line) {
	/* `CS shot PATH` (when CYBERSLATE_SHOT_LINES is set, used by tools/drive.py): flush any pending redraw and save the
	 * framebuffer as a PNG. `CS seen PATH`: what is on the screen, as words (above). */
	if (getenv("CYBERSLATE_SHOT_LINES")) {
		char *sp = strstr(line, " shot ");
		if (sp && sp - line < 24) {
			do_redraw();
			int ok = draw_write_png(sp + 6);
			logm("shot: %s%s", sp + 6, ok ? "" : " (not written)");
			return;
		}
		sp = strstr(line, " seen ");
		if (sp && sp - line < 24) {
			do_redraw();
			seen_write(sp + 6);
			return;
		}
	}
	if (tlog_on) tlog("in %s", line);
	long cs;
	char what[16] = "", a[24] = "";
	int b = 0, c = 0, d = 0;
	int k = sscanf(line, "%ld %15s %23s %d %d %d", &cs, what, a, &b, &c, &d);
	if (k < 2) return;
	if (!strcmp(what, "wake")) { ui_inject_wake(); return; }
	if (!strcmp(what, "kbd")) { ui_inject_kbd(atoi(a)); return; }
	if (!strcmp(what, "radio") || !strcmp(what, "hpbutton") || !strcmp(what, "vis") || !strcmp(what, "wakesrc") ||
	    !strcmp(what, "resumed") || !strcmp(what, "headset") || !strcmp(what, "rot")) {
		on_power(what, atoi(a));
		return;
	}
	/* System power/cover/powerkey events NEVER drop across tap_reset()! */
	if (!strcmp(what, "power") || !strcmp(what, "cover") || !strcmp(what, "powerkey")) {
		if (!strcmp(what, "powerkey") && atoi(a) == 1) {
			ui_last_input_ms = now_ms();
			if (ui_on_input) ui_on_input();
		} else if (!strcmp(what, "power") && atoi(a) == 0) {
			ui_last_input_ms = now_ms();
		}
		on_power(what, atoi(a));
		return;
	}
	if (ui_input_off && ui_closed_touch &&
	    (!strcmp(what, "down") || (!strcmp(what, "finger") && !strcmp(a, "down")) || (!strcmp(what, "pen") && !strcmp(a, "down") && !ui_pen_standby)))
		ui_closed_touch();   /* (the pen where it is answered: ui_inject_pen says it) */
	if (ui_input_off && strcmp(what, "pagebtn") && !(ui_pen_standby && !strcmp(what, "pen"))) return;
	if (!strcmp(what, "pagebtn")) {
		if (b && !ui_input_off) {
			ui_last_input_ms = now_ms();
			if (ui_on_input) ui_on_input();
		}
		if (ui_on_pagebtn) ui_on_pagebtn((!strcmp(a, "top") || !strcmp(a, "left") || !strcmp(a, "0")) ? 0 : 1, b);
		return;
	}
	if (cs < accept_cs) return;
	ui_last_input_ms = now_ms();
	if (!strcmp(what, "type")) {
		if (ui_on_input) ui_on_input();
		typed(cs, !strcmp(a, "space") ? " " : a);
		return;
	}
	if (!strcmp(what, "key")) {
		Ev e = {.type = EV_KEY, .cs = cs, .hot = -1};
		snprintf(e.key, sizeof(e.key), "%s", a);
		if (ui_on_input) ui_on_input();
		deliver(&e);
		return;
	}
	if (!strcmp(what, "finger") && k == 6) {   /* (the Mac's: "finger down|move|up N X Y") */
		int ty = !strcmp(a, "down") ? EV_FDOWN : !strcmp(a, "move") ? EV_FMOVE : !strcmp(a, "up") ? EV_FUP : 0;
		if (ty == EV_FUP && ui_on_input) ui_on_input();
		if (ty) finger_ev(ty, b, c, d, cs);
		return;
	}
	if (!strcmp(what, "pen")) {   /* synthetic host test line: "CS pen down|move|up DEVX DEVY [P [BTNS]]" */
		int px_ = 0, py_ = 0, pp_ = 2048, pb_ = 0;
		if (sscanf(line, "%*ld %*15s %23s %d %d %d %d", a, &px_, &py_, &pp_, &pb_) >= 3)
			ui_inject_pen(a, px_, py_, pp_, pb_, 0, 0);
		return;
	}
	if (k < 4) return;
	dispatch_touch(cs, what, atoi(a), b, c, d);
}

static void read_input(void) {
	for (;;) {
		ssize_t n = read(in_fd, inbuf + inlen, sizeof(inbuf) - 1 - inlen);
		if (n <= 0) break;
		inlen += (int)n;
		inbuf[inlen] = 0;
		char *line = inbuf, *nl;
		while ((nl = strchr(line, '\n'))) {
			*nl = 0;
			handle_line(line);
			line = nl + 1;
			if (quit) return;
		}
		inlen = (int)strlen(line);
		memmove(inbuf, line, inlen + 1);
		if (inlen >= (int)sizeof(inbuf) - 1) inlen = 0;   /* garbage: drop */
	}
}

void ui_send_key(const char *k) {
	Ev e = {.type = EV_KEY, .cs = boot_cs(), .hot = -1};
	snprintf(e.key, sizeof(e.key), "%s", k);
	deliver(&e);
}

static void check_hold(void) {
	if (!hold_armed || !touching || now_ms() < hold_at) return;
	hold_armed = 0, hold_fired = 1;
	press_end(0);
	Screen *t = top();
	hold_ev.type = EV_HOLD;
	if (t && t->moves) deliver(&hold_ev);
}

/* ---- global housekeeping ----------------------------------------------------------------------- */
static void wake_global(void) {
	tap_reset();
	ui_last_input_ms = now_ms();
	ui_wake_hook();
}
double ui_last_input(void) { return ui_last_input_ms; }


static void cleanup(void) {
	if (moves_flag[0]) unlink(moves_flag);
	if (serve_pid > 0) kill(serve_pid, SIGTERM);
	if (own_fifo[0]) unlink(own_fifo);
}
static volatile sig_atomic_t got_signal;
static void on_signal(int sig) { got_signal = sig; quit = 1; }

int ui_init(void) {
	cs_dir = env_or("CYBERSLATE_DIR", CS_DEFAULT_DIR);
	cs_home = env_or("CYBERSLATE_HOME", CS_DEFAULT_HOME);
	cs_tz_set();
	tzset();
	tlog_check();
	ui_mode_pause = strcmp(env_or("CYBERSLATE_UI_MODE", "pause"), "stop") != 0;
	ui_power_exit = ui_mode_pause && !strcmp(env_or("POWER_EXIT", "0"), "1");

	if (ui_fb_open() < 0) return -1;
	if (fonts_load() < 0) return -1;

	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	atexit(cleanup);

	in_fd = open_input();
	tap_reset();
	ui_last_input_ms = now_ms();
	const char *dname = "", *dcode = "";
	ui_fb_info(&dname, &dcode);
	logm("ui: %s %s %dx%d stride %d @ %d dpi, rotate %d, scale %.3f, %s mode", dname,
	     dcode, W, H, stride, screen_dpi, fb_rotate, U, ui_mode_pause ? "pause" : "stop");
	return 0;
}

void ui_close(void) {
	ui_fb_close();
	cleanup();
}

void ui_draw_now(void) {
	pending = pending == RD_NONE ? RD_FAST : pending;
	draw_stack();
	pending = RD_NONE;
}

void ui_run_jobs(double ms) { ui_run_since(0, ms); }
/* (ui.h) wait (without reading input) only for jobs started after MARK, so unrelated background downloads or syncs
 * do not stall a screen's initial draw for the full MS timeout */
void ui_run_since(unsigned mark, double ms) {
	double end = now_ms() + ms;
	while (jobs_running_since(mark) && now_ms() < end) {
		struct pollfd p[JOBS_MAX];
		int fds[JOBS_MAX], n = jobs_fds(fds, JOBS_MAX);
		for (int i = 0; i < n; i++) p[i] = (struct pollfd){fds[i], POLLIN, 0};
		if (poll(p, n, 100) > 0)
			for (int i = 0; i < n; i++)
				if (p[i].revents) jobs_read(p[i].fd);
		jobs_reap();
		jobs_flush_failed();
	}
}

#define UI_WATCH_MAX 16
typedef struct { int fd; void (*fn)(int fd, void *ud); void *ud; } UiWatch;
static UiWatch ui_watches[UI_WATCH_MAX];

int ui_poll_watch(int fd, void (*fn)(int fd, void *ud), void *ud) {
	if (fd < 0 || !fn) return -1;
	for (int i = 0; i < UI_WATCH_MAX; i++) {
		if (ui_watches[i].fd == fd) { ui_watches[i].fn = fn; ui_watches[i].ud = ud; return 0; }
	}
	for (int i = 0; i < UI_WATCH_MAX; i++) {
		if (ui_watches[i].fn == NULL) {
			ui_watches[i].fd = fd;
			ui_watches[i].fn = fn;
			ui_watches[i].ud = ud;
			return 0;
		}
	}
	return -1;
}

void ui_poll_unwatch(int fd) {
	for (int i = 0; i < UI_WATCH_MAX; i++)
		if (ui_watches[i].fn && ui_watches[i].fd == fd)
			ui_watches[i].fd = -1, ui_watches[i].fn = NULL, ui_watches[i].ud = NULL;
}

static int ui_watch_dispatch(int fd) {
	for (int i = 0; i < UI_WATCH_MAX; i++) {
		if (ui_watches[i].fn && ui_watches[i].fd == fd) {
			void (*fn)(int, void *) = ui_watches[i].fn;
			void *ud = ui_watches[i].ud;
			fn(fd, ud);
			return 1;
		}
	}
	return 0;
}

void ui_loop(void) {
	double next_tick = now_ms() + 1000, next_fast = next_tick;   /* fast: a screen's own tick_ms */
	double next_often = 0;   /* (ui_often) */
	while (!quit) {
		/* a hung loop (busy) is killed after 30 s of CPU; the launcher restarts us */
		struct itimerval it = {{0, 0}, {30, 0}};
		setitimer(ITIMER_VIRTUAL, &it, NULL);

		jobs_flush_failed();   /* (before the poll: a job that couldn't start is answered at once) */
		if (pending != RD_NONE) do_redraw();
		struct pollfd p[1 + UI_WATCH_MAX + JOBS_MAX + HELPERS_WATCHED];
		int n = 0;
		if (in_fd >= 0) p[n++] = (struct pollfd){in_fd, POLLIN, 0};
		int w0 = n;
		for (int i = 0; i < UI_WATCH_MAX; i++)
			if (ui_watches[i].fn && ui_watches[i].fd >= 0)
				p[n++] = (struct pollfd){ui_watches[i].fd, POLLIN, 0};
		int w1 = n;
		int fds[JOBS_MAX + HELPERS_WATCHED];
		int nj = jobs_fds(fds, JOBS_MAX);
		nj += helpers_fds(fds + nj, HELPERS_WATCHED);   /* (the voice's, the player's, …: helper_watch) */
		for (int i = 0; i < nj; i++) p[n++] = (struct pollfd){fds[i], POLLIN, 0};
		Screen *ts = top();
		double due = ts && ts->tick_ms > 0 && next_fast < next_tick ? next_fast : next_tick;
		int timeout = (int)(due - now_ms());
		if (hold_armed && hold_at - now_ms() < timeout) timeout = (int)(hold_at - now_ms()) + 1;
		if (ui_pagebtn_timeout) {
			int pt = ui_pagebtn_timeout();
			if (pt >= 0 && pt < timeout) timeout = pt;
		}
		if (ui_often && ui_often_ms > 0 && next_often - now_ms() < timeout) timeout = (int)(next_often - now_ms()) + 1;
		if (ui_fb_want_at() > 0 && ui_fb_want_at() - now_ms() < timeout) timeout = (int)(ui_fb_want_at() - now_ms()) + 1;   /* (update_free's rest) */
		if (after_fn && after_at - now_ms() < timeout) timeout = (int)(after_at - now_ms()) + 1;   /* (ui_after) */
		if (timeout < 0) timeout = 0;
		if (timeout > 1000) timeout = 1000;
		int r = poll(p, n, timeout);
		if (r < 0 && errno != EINTR) break;
		jobs_reap();
		check_hold();
		if (ui_pagebtn_tick) ui_pagebtn_tick();
		if (ui_often && ui_often_ms > 0 && now_ms() >= next_often) next_often = now_ms() + ui_often_ms, ui_often();
		if (ui_fb_want_at() > 0 && now_ms() >= ui_fb_want_at()) ui_fb_send_wanted();
		if (after_fn && now_ms() >= after_at) {
			void (*f)(void) = after_fn;
			after_fn = NULL, after_at = 0;
			f();
		}
		if (r > 0) {
			for (int i = 0; i < n && !quit; i++) {
				if (!(p[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
				if (in_fd >= 0 && p[i].fd == in_fd) {
					read_input();
					Screen *t = top();
					if (t) call_sc(t, t->flush);
				} else if (i >= w0 && i < w1) {
					if (ui_watch_dispatch(p[i].fd)) {
						Screen *t = top();
						if (t) call_sc(t, t->flush);
					}
				} else if (!helpers_ready(p[i].fd)) {
					jobs_read(p[i].fd);
				}
			}
		}
		if (now_ms() >= next_tick) {
			next_tick = now_ms() + 1000;
			tlog_check();
			ui_tick_hook();
			Screen *t = top();
			if (t && !t->tick_ms) call_sc(t, t->tick);
		}
		Screen *t = top();
		if (t && t->tick && t->tick_ms > 0 && now_ms() >= next_fast) {
			next_fast = now_ms() + t->tick_ms;
			call_sc(t, t->tick);
		}
	}
	if (got_signal) logm("signal %d: exiting", (int)got_signal);
	struct itimerval off = {{0, 0}, {0, 0}};
	setitimer(ITIMER_VIRTUAL, &off, NULL);
}
