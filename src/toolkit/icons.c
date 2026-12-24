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

/* The "AI" twinkle: a four-pointed star, its sides curved in, at (X, Y) on a 0–100 grid whose corner is (LEFT_X, TOP_Y),
 * a grid unit SCALE design units */
void icon_sparkle(double left_x, double top_y, double scale, double x, double y, double r, int g) {
	double p[32];
	for (int k = 0; k < 16; k++) {
		double a = k * M_PI / 8, rr = k % 4 == 0 ? r : k % 2 ? r * 0.30 : r * 0.17;
		p[2 * k] = left_x + (x + cos(a) * rr) * scale, p[2 * k + 1] = top_y + (y + sin(a) * rr) * scale;
	}
	polygon(p, 16, g);
}

/* Storytime: a pop-up book with a castle rising out of the open pages (keep, roof and flag, two crenellated towers,
 * windows, door), a dragon overhead, a crescent moon, stars, and a trail of sparkles */
/* one page of Storytime's open book, seen from the front (SIDE -1 left, 1 right): its top arched up from the spine and
 * down to the outer corner, the cover a little bigger under it (grey), the stacked pages' edges along the bottom, two
 * lines of text */
#define BK_TOP(t) (77 - 8 * sin(M_PI * (t) * 0.85) + 3 * (t))
#define BK_BOT(t) (97 - 2.5 * (t) - 2.5 * sin(M_PI * (t)))
static void book_page(int side, int g, int ink) {
	double q[2 * 24];
	int n = 0;
	for (int k = 0; k <= 11; k++) {   /* the cover: the page's shape, lower and wider */
		double t = k / 11.0;
		q[n++] = 50 + side * 49.5 * t, q[n++] = BK_TOP(t) + 4;
	}
	for (int k = 11; k >= 0; k--) {
		double t = k / 11.0;
		q[n++] = 50 + side * 49.5 * t, q[n++] = BK_BOT(t) + 2.5;
	}
	P(q, n / 2, 0x99);
	n = 0;
	for (int k = 0; k <= 11; k++) {   /* the page */
		double t = k / 11.0;
		q[n++] = 50 + side * 47 * t, q[n++] = BK_TOP(t);
	}
	for (int k = 11; k >= 0; k--) {
		double t = k / 11.0;
		q[n++] = 50 + side * 47 * t, q[n++] = BK_BOT(t);
	}
	P(q, n / 2, g);
	for (int e = 1; e <= 2; e++)   /* the stacked pages' edges */
		for (int k = 0; k < 11; k++) {
			double t0 = k / 11.0, t1 = (k + 1) / 11.0;
			L(50 + side * 47 * t0, BK_BOT(t0) - e * 1.6, 50 + side * 47 * t1, BK_BOT(t1) - e * 1.6, 0.6, 0x88);
		}
	for (int l = 0; l < 2; l++)   /* its text */
		for (int k = 1; k < 9; k++) {
			double t0 = k / 11.0, t1 = (k + 1) / 11.0;
			L(50 + side * 47 * t0, BK_TOP(t0) + 6 + l * 4.5, 50 + side * 47 * t1, BK_TOP(t1) + 6 + l * 4.5, 1.0, ink);
		}
}
void icon_storytime(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	grid(cx, cy, s);
	for (int side = -1; side <= 1; side += 2) book_page(side, g, ink);   /* the open book */
	L(50, 77, 50, 98, 1.4, ink);                                      /* its spine */
	RR(22, 52, 14, 28, 1, g), RR(64, 52, 14, 28, 1, g);              /* the towers */
	for (int k = 0; k < 3; k++) RR(22 + k * 5.5, 47, 3.2, 6, 0.5, g), RR(64 + k * 5.5, 47, 3.2, 6, 0.5, g);
	RR(36, 42, 28, 38, 1, g);                                         /* the keep */
	double roof[] = {33, 43, 50, 20, 67, 43};
	P(roof, 3, g);
	L(50, 21, 50, 9, 1.4, g);                                         /* its flag */
	double flag[] = {50, 9, 61, 12, 50, 15};
	P(flag, 3, g);
	RR(45, 64, 10, 16, 5, ink);                                       /* the door, windows */
	RR(41, 50, 5, 7, 2.5, ink), RR(54, 50, 5, 7, 2.5, ink), RR(27, 59, 4, 6, 2, ink), RR(69, 59, 4, 6, 2, ink);
	D(50, 33, 2.6, ink);                                              /* (a round window in the roof) */
	D(14, 15, 9, g), D(18.5, 12, 8, ink);                            /* the moon */
	L(70, 27, 92, 22, 3.2, g);                                        /* the dragon: its body, */
	D(93.5, 21.5, 3.6, g);                                            /* head, */
	double snout[] = {95, 19, 100, 21, 95, 24};
	P(snout, 3, g);
	L(70, 27, 64, 31, 2.2, g), L(64, 31, 60, 28, 1.6, g);            /* tail, */
	double wing[] = {74, 25, 77, 7, 81, 16, 87, 4, 88, 23};            /* wing */
	P(wing, 5, g);
	icon_sparkle(ox, oy, sc, 31, 30, 8, g), icon_sparkle(ox, oy, sc, 8, 41, 5, g), icon_sparkle(ox, oy, sc, 89, 42, 6, g), icon_sparkle(ox, oy, sc, 25, 6, 4, g);
	for (int k = 0; k < 6; k++) {                                      /* the trail of magic out of the right page */
		double t = k / 5.0;
		D(89 - 5 * sin(t * 5), 72 - 26 * t, 1.6 - 0.15 * k, g);
	}
}

/* Bitchat: a speech bubble holding a three-node mesh */
void icon_bitchat(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	grid(cx, cy, s);
	RR(3, 8, 94, 68, 18, g);                                          /* the bubble */
	double tail[] = {18, 68, 40, 68, 10, 95};
	P(tail, 3, g);
	L(28, 56, 50, 26, 3.4, ink), L(50, 26, 72, 56, 3.4, ink), L(28, 56, 72, 56, 3.4, ink);   /* the mesh */
	D(28, 56, 7.5, ink), D(50, 26, 7.5, ink), D(72, 56, 7.5, ink);
}

void icon_whitenoise(double cx, double cy, double s, int g) {   /* a cloud of a speech bubble: shh */
	int ink = g == WHITE ? BLACK : WHITE;
	grid(cx, cy, s);
	D(28, 50, 17, g), D(46, 36, 20, g), D(68, 40, 17, g), D(82, 54, 13, g), D(40, 62, 15, g), D(64, 62, 15, g);
	RR(14, 46, 76, 26, 13, g);
	D(22, 80, 6.5, g), D(12, 91, 4, g);                  /* the tail: puffs */
	text_box(BOLD, s * 0.14, gx(16), gy(34), 72 * sc, 36 * sc, CENTRE, ink, "shh");
}

void icon_moon(double cx, double cy, double r, int g, int bg) {   /* a crescent (BG: the colour around it) */
	disc(cx, cy, r, g);
	disc(cx + r * 0.5, cy - r * 0.32, r * 0.86, bg);
}

/* Dark mode (Amazon's panel hardware-inverts framebuffer pixels): keep app tiles looking the same as in light mode
 * with a thin white outline against the dark background. Between tile_dark_begin and tile_dark_end, drawing proceeds
 * normally with panel_inverted suppressed; tile_dark_end then pre-inverts the tile square so the panel displays it
 * un-inverted, and draws a thin black border (which displays white). Dotted utility tiles (DOTS) pre-invert their dot
 * ring with the square and need no border. No-op in light mode. */
static int (*held_inverted)(void);
static int tile_dark;
void tile_dark_begin(void) {
	tile_dark = panel_inverted && panel_inverted();
	if (tile_dark) held_inverted = panel_inverted, panel_inverted = NULL;
}
void tile_dark_end(double cx, double cy, double s, int dots) {
	if (!tile_dark) return;
	panel_inverted = held_inverted, tile_dark = 0;
	double o = dots ? 3.5 : 0;   /* (the dots sit on the edge, 2.4 across: all of each inverted) */
	invert_round_gray(drect(cx - s / 2 - o, cy - s / 2 - o, s + 2 * o, s + 2 * o), s * 0.24 + o);
	if (!dots) round_frame(cx - s / 2, cy - s / 2, s, s, s * 0.24, 1.5, BLACK);
}

/* Dotted border around a utility tile's rounded square (inset outward by OUT), paired with a white tile and black glyph */
void dotted_frame(double cx, double cy, double s, double out) {
	double h = s / 2 + out, r = s * 0.24 + out, a = 2 * (h - r), per = 4 * a + 2 * M_PI * r, pitch = 11, dr = 2.4;
	int n = (int)(per / pitch);
	for (int k = 0; k < n; k++) {
		double d = per * k / n, x, y;
		int side = 0;   /* top, right, bottom, left: a straight run, then the corner after it */
		while (d >= a + M_PI * r / 2 && side < 3) d -= a + M_PI * r / 2, side++;
		double u, v;   /* along the side, out from the centre, before turning (the top's frame) */
		if (d < a) u = -a / 2 + d, v = -h;
		else {
			double t = (d - a) / r;   /* the corner's angle, from straight up toward the next side */
			u = a / 2 + r * sin(t), v = -(a / 2 + r * cos(t));
		}
		switch (side) {   /* (the top's (u, v) turned a quarter at a time, clockwise) */
		case 0: x = u, y = v; break;
		case 1: x = -v, y = u; break;
		case 2: x = -u, y = -v; break;
		default: x = v, y = -u; break;
		}
		disc(cx + x, cy + y, dr, BLACK);
	}
}
