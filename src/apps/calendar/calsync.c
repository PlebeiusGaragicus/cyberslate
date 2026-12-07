/*
 * calsync.c — the sync arrows: in the header of a Python app's screen that asks for them (slate's Screen.sync_arrows:
 * Calendar's tabs; the toolkit's second header slot, header_extra2_*, left of the Wi-Fi icon), and the control
 * center's Sync row (sync_icon). Two arcs chasing each other: turning, black, while the app's own sync runs (its
 * App(sync=): pyapp_sync_*); then grey with a black ✓ inside (it worked) or a black ! (it didn't); plain grey before
 * any, or while something waits to be sent. A tap runs the sync now. The tick (once a second) repaints just the
 * arrows when their look changes. Until 2026-11-30 they stood for the C Calendar's downloads too.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "rossini.h"

/* two arcs chasing each other, each with a head, turned ROT degrees clockwise */
static void arrows(double cx, double cy, double r, double rot, int g) {
	arc(cx, cy, r, 4, 200 + rot, 330 + rot, g);
	arc(cx, cy, r, 4, 20 + rot, 150 + rot, g);
	for (int k = 0; k < 2; k++) {   /* the heads, at 330° and 150°, pointing along the clockwise turn */
		double a = ((k ? 150 : 330) + rot) * M_PI / 180, hx = cx + r * cos(a), hy = cy + r * sin(a);
		double tx = -sin(a), ty = cos(a), nx = cos(a), ny = sin(a);   /* (the tangent, clockwise; the normal, out) */
		double p[] = {hx + tx * 9, hy + ty * 9, hx - tx * 3 + nx * 8, hy - ty * 3 + ny * 8, hx - tx * 3 - nx * 8, hy - ty * 3 - ny * 8};
		polygon(p, 3, g);
	}
}
void sync_icon(double cx, double cy, int step, int result) {
	double r = 17;
	if (step >= 0) { arrows(cx, cy, r, 45.0 * (step % 4), BLACK); return; }
	arrows(cx, cy, r, 0, result < 0 ? GRAY : LIGHT);
	if (result == 1) {   /* ✓ */
		line(cx - 7.5, cy + 0.5, cx - 2.5, cy + 5.5, 3.8, BLACK);
		line(cx - 2.5, cy + 5.5, cx + 7.5, cy - 5.5, 3.8, BLACK);
	} else if (result == 0) {   /* ! */
		line(cx, cy - 9, cx, cy + 2, 4, BLACK);
		disc(cx, cy + 7.5, 2.4, BLACK);
	}
}

/* ---- Calendar's header ---------------------------------------------------------------------------------------- */
static int shown = -1;
static double lx, ly, lw, lh;   /* where the header drew them (design units) */
static const char *slot_app(void) { return pyapp_sync_slot(top_drawn()); }   /* (the app in front, if its screen asks) */
static int app_state(int *b) {
	const char *id = slot_app();
	*b = 0;
	return id ? pyapp_sync_state(id, b) : 2;
}
static int busy(void) { int b; app_state(&b); return b; }
static int result(void) {   /* 1 ✓, 0 !, -1 plain */
	int b, t = app_state(&b);   /* (1 ok, 0 failed, -1 something waits, 2 not set up or not known) */
	return t == 0 ? 0 : t == -1 ? -1 : 1;
}
static int look(void) { return busy() ? 10 + (int)(now_ms() / 1000) % 4 : result() + 1; }
static void draw(double x, double y, double w, double h) {
	lx = x, ly = y, lw = w, lh = h;
	shown = look();
	fill_rect(x, y, w, h, WHITE);
	sync_icon(x + w / 2, y + h / 2, busy() ? (int)(now_ms() / 1000) % 4 : -1, result());
}
static int show(void) { return slot_app() != NULL; }
void calsync_repaint(void) {   /* just the arrows, if Calendar is in front */
	Rect r = header_extra2_rect();
	if (rect_empty(r) || lw <= 0 || !show() || redraw_pending()) return;
	draw(lx, ly, lw, lh);
	update(r, WF_GL16, 0);
}
static void tap(void) {
	if (busy()) return;
	if (!slot_app()) return;
	logm("%s: sync arrows tapped", slot_app());
	pyapp_sync_now(slot_app());   /* (open: the app syncs) */
	calsync_repaint();
}
void calsync_setup(void) {
	header_extra2_w = 56;
	header_extra2_draw = draw;
	header_extra2_tap = tap;
	header_extra2_show = show;
}
void calsync_tick(void) {   /* (main.c's tick, once a second) */
	if (show() && look() != shown) calsync_repaint();
}
