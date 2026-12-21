/*
 * icons.c — the app icons and the status bar symbols, drawn as antialiased
 * vector shapes. Each icon is laid out on a 100x100 grid centred on (cx, cy)
 * and scaled to s design units; app icons are white on a black rounded square.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "icons.h"
#include "ui.h"

static double ox, oy, sc;   /* icon grid → design units */
static double gx(double v) { return ox + v * sc; }
static double gy(double v) { return oy + v * sc; }
static void grid(double cx, double cy, double s) { sc = s / 100, ox = cx - s / 2, oy = cy - s / 2; }

static void L(double x0, double y0, double x1, double y1, double t, int g) { line(gx(x0), gy(y0), gx(x1), gy(y1), t * sc, g); }
static void D(double x, double y, double r, int g) { disc(gx(x), gy(y), r * sc, g); }
static void Rg(double x, double y, double r, double t, int g) { ring(gx(x), gy(y), r * sc, t * sc, g); }
static void RR(double x, double y, double w, double h, double r, int g) { round_rect(gx(x), gy(y), w * sc, h * sc, r * sc, g); }
static void RF(double x, double y, double w, double h, double r, double t, int g) {
	round_frame(gx(x), gy(y), w * sc, h * sc, r * sc, t * sc, g);
}
static void P(const double *pts, int n, int g) {
	double q[64];
	for (int i = 0; i < n && i < 32; i++) q[2 * i] = gx(pts[2 * i]), q[2 * i + 1] = gy(pts[2 * i + 1]);
	polygon(q, n, g);
}
static void A(double x, double y, double r, double t, double a0, double a1, int g) { arc(gx(x), gy(y), r * sc, t * sc, a0, a1, g); }

/* the black rounded square behind every app icon */
void icon_tile(double cx, double cy, double s) { round_rect(cx - s / 2, cy - s / 2, s, s, s * 0.24, BLACK); }

void icon_kindle(double cx, double cy, double s, int g) {   /* an open book */
	grid(cx, cy, s);
	double lp[] = {16, 30, 47, 37, 47, 77, 16, 70};
	double rp[] = {53, 37, 84, 30, 84, 70, 53, 77};
	P(lp, 4, g);
	P(rp, 4, g);
	L(22, 44, 41, 48, 3, g == WHITE ? BLACK : WHITE);
	L(22, 54, 41, 58, 3, g == WHITE ? BLACK : WHITE);
	L(59, 48, 78, 44, 3, g == WHITE ? BLACK : WHITE);
	L(59, 58, 78, 54, 3, g == WHITE ? BLACK : WHITE);
}

void icon_ssh(double cx, double cy, double s, int g) {   /* a key */
	grid(cx, cy, s);
	Rg(32, 50, 14, 7, g);
	L(45, 50, 86, 50, 7, g);
	L(72, 50, 72, 63, 7, g);
	L(83, 50, 83, 60, 7, g);
}

void icon_chat(double cx, double cy, double s, int g) {   /* a speech bubble over a book */
	grid(cx, cy, s);
	int ink = g == WHITE ? BLACK : WHITE;
	RR(14, 16, 72, 46, 14, g);   /* the bubble */
	double tail[] = {30, 56, 46, 56, 26, 72};
	P(tail, 3, g);
	D(34, 39, 5, ink), D(50, 39, 5, ink), D(66, 39, 5, ink);
	double lp[] = {40, 74, 58, 78, 58, 90, 40, 86}, rp[] = {62, 78, 80, 74, 80, 86, 62, 90};   /* the book */
	P(lp, 4, g);
	P(rp, 4, g);
}

/* Books' read-aloud glyph: a head in profile, facing right, speaking */
void icon_speaking_head(double cx, double cy, double s, int g) {
	grid(cx, cy, s);
	D(36, 40, 26, g);   /* the skull */
	double face[] = {36, 14, 50, 18, 58, 30, 60, 40, 67, 52, 60, 55, 61, 62, 56, 64, 57, 70, 52, 76, 40, 76, 38, 92,
			 12, 92, 16, 60, 12, 46};
	P(face, 15, g);
	for (int k = 0; k < 3; k++) A(64, 46, 16 + 11 * k, 5, -40, 40, g);   /* the voice */
}
/* The Agent: a speech bubble with a large and small four-pointed spark inside (Apps' tile, New chat, Reader chat) */
void icon_agent(double cx, double cy, double s, int g) {
	grid(cx, cy, s);
	int ink = g == WHITE ? BLACK : WHITE;
	double tail[] = {24, 68, 46, 68, 20, 92};
	double big[] = {44, 19, 49.5, 37.5, 68, 43, 49.5, 48.5, 44, 67, 38.5, 48.5, 20, 43, 38.5, 37.5};
	double small[] = {72, 22, 74.6, 29.4, 82, 32, 74.6, 34.6, 72, 42, 69.4, 34.6, 62, 32, 69.4, 29.4};
	if (fb_color && (g == WHITE || g == BLACK)) {
		int on_dark = g == WHITE;
		double o = on_dark ? 3.2 : 3.4;
		/* contrasted outline: luminous yellow on black tiles/cards, crisp black on isolated white-background buttons */
		if (on_dark) draw_ink_begin(254, 214, 42);
		RR(8 - o, 12 - o, 84 + 2 * o, 62 + 2 * o, 20 + o, g);
		L(24, 68, 20, 92, 2 * o, g);
		L(46, 68, 20, 92, 2 * o, g);
		P(tail, 3, g);
		/* royal purple bubble interior */
		draw_ink_begin(on_dark ? 132 : 128, on_dark ? 52 : 48, on_dark ? 214 : 212);
		RR(8, 12, 84, 62, 20, WHITE);
		P(tail, 3, WHITE);
		/* bright yellow sparkles inside */
		draw_ink_begin(254, 214, 42);
		P(big, 8, WHITE);
		P(small, 8, WHITE);
		draw_tint_end();
		return;
	}
	RR(8, 12, 84, 62, 20, g);
	P(tail, 3, g);
	P(big, 8, ink);
	P(small, 8, ink);
}
void icon_bot_head(double cx, double cy, double s, int g) { icon_agent(cx, cy, s, g); }   /* alias for icon_agent */

void icon_bubble(double cx, double cy, double s, int g) {   /* a speech bubble with three dots */
	grid(cx, cy, s);
	int ink = g == WHITE ? BLACK : WHITE;
	RR(12, 18, 76, 54, 16, g);
	double tail[] = {28, 64, 48, 64, 22, 86};
	P(tail, 3, g);
	D(32, 45, 6, ink), D(50, 45, 6, ink), D(68, 45, 6, ink);
}

void icon_tool(const char *name, double cx, double cy, double s, int g) {
	if (!strcmp(name, "read")) { icon_kindle(cx, cy, s * 1.25, g); return; }
	grid(cx, cy, s);
	if (!strcmp(name, "grep") || !strcmp(name, "search")) {
		int sr = name[0] == 's';
		Rg(sr ? 38 : 42, sr ? 48 : 42, 24, 9, g);
		L(sr ? 56 : 60, sr ? 66 : 60, sr ? 80 : 86, sr ? 90 : 86, 12, g);
		if (sr) {   /* a four-pointed sparkle */
			double st[] = {80, 2, 85, 15, 98, 20, 85, 25, 80, 38, 75, 25, 62, 20, 75, 15};
			P(st, 8, g);
		}
	} else if (!strcmp(name, "ls")) {
		for (int i = 0; i < 3; i++) D(16, 22 + i * 28, 8, g), L(34, 22 + i * 28, 90, 22 + i * 28, 9, g);
	} else D(50, 50, 14, g);
}

/* ---- status bar symbols (black on white) ---------------------------------------------------- */
void icon_sun(double cx, double cy, double s, int g) {
	grid(cx, cy, s);
	D(50, 50, 17, g);
	for (int i = 0; i < 8; i++) {
		double a = i * M_PI / 4;
		L(50 + 28 * cos(a), 50 + 28 * sin(a), 50 + 40 * cos(a), 50 + 40 * sin(a), 7, g);
	}
}

void icon_wifi(double cx, double cy, double s, int on, int g) {
	grid(cx, cy, s);
	int c = on ? g : GRAY;
	D(50, 78, 7, c);
	A(50, 78, 22, 8, 225, 315, c);
	A(50, 78, 40, 8, 225, 315, c);
	A(50, 78, 58, 8, 225, 315, c);
	if (!on) L(18, 22, 82, 86, 7, g);   /* struck through: radio off */
}

void icon_news(double cx, double cy, double s, int g) {   /* a newspaper: masthead, a picture, columns of text */
	grid(cx, cy, s);
	RF(14, 16, 72, 68, 6, 5, g);   /* the page */
	L(25, 30, 75, 30, 7, g);       /* the masthead */
	RR(25, 40, 22, 20, 2, g);      /* a picture */
	L(55, 42, 75, 42, 4, g);       /* the column beside it */
	L(55, 50, 75, 50, 4, g);
	L(55, 58, 75, 58, 4, g);
	L(25, 69, 75, 69, 4, g);       /* the text below */
}

void icon_paper(double cx, double cy, double s, int g) {   /* a paper: a page with a folded corner, its title, a chart, lines */
	grid(cx, cy, s);
	int ink = g == WHITE ? BLACK : WHITE;
	double page[] = {20, 10, 64, 10, 82, 28, 82, 90, 20, 90};
	P(page, 5, g);
	L(64, 11, 64, 28, 3, ink);   /* the fold */
	L(64, 28, 81, 28, 3, ink);
	L(30, 24, 55, 24, 6, ink);   /* the title */
	RR(30, 46, 6, 16, 1.5, ink);   /* a chart: three bars */
	RR(39, 40, 6, 22, 1.5, ink);
	RR(48, 50, 6, 12, 1.5, ink);
	L(60, 42, 72, 42, 3.5, ink);   /* the text beside it, and below */
	L(60, 51, 72, 51, 3.5, ink);
	L(60, 60, 72, 60, 3.5, ink);
	L(30, 71, 72, 71, 3.5, ink);
	L(30, 80, 64, 80, 3.5, ink);
}

void icon_trash(double cx, double cy, double s, int g) {   /* a small bin: lid with handle, can, three vertical ribs */
	double w = s * 0.62, h = s * 0.62, t = s * 0.07 > 2.5 ? s * 0.07 : 2.5;
	if (fb_color && g == BLACK) {
		draw_tint_begin(TRASH_R, TRASH_G, TRASH_B);   /* dark red filled bin on color panels */
		hline(cx - w / 2 - s * 0.1, cx + w / 2 + s * 0.1, cy - h / 2, t, BLACK);
		round_frame(cx - s * 0.13, cy - h / 2 - s * 0.14, s * 0.26, s * 0.16, 2, t * 0.8, BLACK);
		round_rect(cx - w / 2, cy - h / 2 + t, w, h, 4, BLACK);
		draw_tint_end();
		for (int k = -1; k <= 1; k++) line(cx + k * w * 0.24, cy - h / 2 + t + s * 0.12, cx + k * w * 0.24, cy + h / 2 - s * 0.04, t * 0.72, WHITE);
		return;
	}
	hline(cx - w / 2 - s * 0.1, cx + w / 2 + s * 0.1, cy - h / 2, t, g);
	round_frame(cx - s * 0.13, cy - h / 2 - s * 0.14, s * 0.26, s * 0.16, 2, t * 0.8, g);
	round_frame(cx - w / 2, cy - h / 2 + t, w, h, 4, t, g);
	for (int k = -1; k <= 1; k++) line(cx + k * w * 0.24, cy - h / 2 + t + s * 0.1, cx + k * w * 0.24, cy + h / 2 - s * 0.06, t * 0.8, g);
}
void icon_localsend(double cx, double cy, double s, int g) {   /* an arrow down into a tray */
	int bg = g == WHITE ? BLACK : WHITE;
	double w = s * 0.64, h = s * 0.30, x = cx - w / 2, y = cy + s * 0.10;
	round_rect(x, y, w, h, s * 0.08, g);
	round_rect(x + s * 0.07, y - s * 0.04, w - s * 0.14, h - s * 0.04, s * 0.03, bg);
	line(cx, cy - s * 0.36, cx, cy + s * 0.14, s * 0.08, g);
	line(cx - s * 0.17, cy - s * 0.03, cx, cy + s * 0.15, s * 0.08, g);
	line(cx + s * 0.17, cy - s * 0.03, cx, cy + s * 0.15, s * 0.08, g);
}
/* a speech bubble: a thick dotted outline (dots along a rounded rectangle) with a small tail at the
 * bottom right, below it */
void dotted_bubble(double x, double y, double w, double h, double r) {
	const double dot = 2.6, step = 9.5;
	double straight[4] = {w - 2 * r, h - 2 * r, w - 2 * r, h - 2 * r}, arc = M_PI * r / 2;
	double per = 2 * (w - 2 * r) + 2 * (h - 2 * r) + 4 * arc;
	int n = (int)(per / step);
	double tx0 = x + w - 44, tx1 = x + w - 18;   /* where the tail leaves the bottom edge */
	for (int i = 0; i < n; i++) {
		double d = per * i / n, px = 0, py = 0;
		for (int side = 0; side < 4; side++) {   /* top, right, bottom, left, each followed by its corner */
			if (d <= straight[side]) {
				if (side == 0) px = x + r + d, py = y;
				else if (side == 1) px = x + w, py = y + r + d;
				else if (side == 2) px = x + w - r - d, py = y + h;
				else px = x, py = y + h - r - d;
				break;
			}
			d -= straight[side];
			if (d <= arc) {
				double a = d / r, cx, cy, a0;
				if (side == 0) cx = x + w - r, cy = y + r, a0 = -M_PI / 2;
				else if (side == 1) cx = x + w - r, cy = y + h - r, a0 = 0;
				else if (side == 2) cx = x + r, cy = y + h - r, a0 = M_PI / 2;
				else cx = x + r, cy = y + r, a0 = M_PI;
				px = cx + r * cos(a0 + a), py = cy + r * sin(a0 + a);
				break;
			}
			d -= arc;
		}
		if (fabs(py - (y + h)) < 0.5 && px > tx0 + 2 && px < tx1 - 2) continue;   /* (the tail's mouth) */
		disc(px, py, dot, BLACK);
	}
	double tipx = x + w - 6, tipy = y + h + 16.0 - 2;   /* the tail: two dotted strokes */
	for (int k = 0; k < 2; k++) {
		double bx = k ? tx1 : tx0, len = hypot(tipx - bx, tipy - (y + h));
		int m = (int)(len / step) + 1;
		for (int i = 1; i <= m; i++) disc(bx + (tipx - bx) * i / m, y + h + (tipy - (y + h)) * i / m, dot, BLACK);
	}
}
