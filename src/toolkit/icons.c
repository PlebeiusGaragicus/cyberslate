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

void icon_bitcoin(double cx, double cy, double s, int g) {   /* ₿ in a coin */
	grid(cx, cy, s);
	D(50, 50, 36, g);
	int ink = g == WHITE ? BLACK : WHITE;
	/* the B: a stem and two bowls (round-ended bars) */
	L(41, 30, 41, 70, 8, ink);
	L(41, 30, 54, 30, 8, ink);
	L(41, 49, 56, 49, 8, ink);
	L(41, 70, 57, 70, 8, ink);
	A(54, 39.5, 9.5, 8, -90, 90, ink);
	A(56, 59.5, 10.5, 8, -90, 90, ink);
	/* the two strokes through it */
	L(45, 22, 45, 30, 5, ink);
	L(53, 22, 53, 30, 5, ink);
	L(45, 70, 45, 78, 5, ink);
	L(53, 70, 53, 78, 5, ink);
}

void icon_library(double cx, double cy, double s, int g) {   /* books on a shelf */
	grid(cx, cy, s);
	RR(18, 26, 14, 52, 3, g);
	RR(36, 34, 14, 44, 3, g);
	RR(54, 22, 12, 56, 3, g);
	double tilt[] = {70, 31, 81, 28, 92, 74, 81, 77};
	P(tilt, 4, g);
	L(12, 82, 90, 82, 5, g);
}

void icon_terminal(double cx, double cy, double s, int g) {   /* >_ in a window */
	grid(cx, cy, s);
	RF(14, 22, 72, 56, 9, 5, g);
	L(27, 38, 39, 48, 6, g);
	L(39, 48, 27, 58, 6, g);
	L(46, 60, 64, 60, 6, g);
}

void icon_sysmon(double cx, double cy, double s, int g) {   /* a pulse */
	grid(cx, cy, s);
	double p[][2] = {{12, 54}, {30, 54}, {38, 34}, {50, 72}, {60, 42}, {68, 54}, {88, 54}};
	for (int i = 0; i < 6; i++) L(p[i][0], p[i][1], p[i + 1][0], p[i + 1][1], 6.5, g);
}

void icon_ssh(double cx, double cy, double s, int g) {   /* a key */
	grid(cx, cy, s);
	Rg(32, 50, 14, 7, g);
	L(45, 50, 86, 50, 7, g);
	L(72, 50, 72, 63, 7, g);
	L(83, 50, 83, 60, 7, g);
}

void icon_eink(double cx, double cy, double s, int g) {   /* grey steps */
	grid(cx, cy, s);
	int greys[4] = {WHITE, LIGHT, GRAY, DARK};
	if (g != WHITE) greys[0] = BLACK, greys[1] = DARK, greys[2] = GRAY, greys[3] = LIGHT;
	for (int i = 0; i < 4; i++) RR(16 + i * 17.5, 26, 15, 48, 2, greys[i]);
	RF(13, 23, 74, 54, 5, 3.5, g);
}

void icon_touch(double cx, double cy, double s, int g) {   /* a tap ripple */
	grid(cx, cy, s);
	D(50, 50, 9, g);
	Rg(50, 50, 21, 4.5, g);
	Rg(50, 50, 33, 3, g);
}

void icon_eye(double cx, double cy, double s, int g) {   /* an eye */
	grid(cx, cy, s);
	double pts[48];
	int n = 0;
	for (int i = 0; i <= 11; i++) {   /* upper lid */
		double t = i / 11.0, x = 10 + 80 * t;
		pts[2 * n] = x, pts[2 * n + 1] = 50 - 30 * sin(M_PI * t), n++;
	}
	for (int i = 10; i >= 1; i--) {   /* lower lid */
		double t = i / 11.0, x = 10 + 80 * t;
		pts[2 * n] = x, pts[2 * n + 1] = 50 + 30 * sin(M_PI * t), n++;
	}
	P(pts, n, g);
	int ink = g == WHITE ? BLACK : WHITE;
	D(50, 50, 16, ink);
	D(50, 50, 9, g);
	D(54, 46, 3, ink);
}

void icon_life(double cx, double cy, double s, int g) {   /* a glider on a 3x3 board */
	grid(cx, cy, s);
	static const int on[9] = {0, 1, 0, 0, 0, 1, 1, 1, 1};
	for (int i = 0; i < 9; i++) {
		double x = 19 + (i % 3) * 22, y = 19 + (i / 3) * 22;
		if (on[i]) RR(x, y, 18, 18, 3, g);
		else RF(x + 1, y + 1, 16, 16, 3, 2, g);
	}
}

void icon_ant(double cx, double cy, double s, int g) {   /* an ant seen from above: head, thorax, abdomen, six legs */
	grid(cx, cy, s);
	D(50, 22, 9, g);
	D(50, 43, 8, g);
	D(50, 70, 15, g);
	L(46, 15, 36, 4, 3, g);
	L(54, 15, 64, 4, 3, g);
	for (int k = -1; k <= 1; k += 2) {
		L(50, 40, 50 + k * 24, 30, 4, g), L(50 + k * 24, 30, 50 + k * 30, 20, 4, g);
		L(50, 44, 50 + k * 30, 46, 4, g);
		L(50, 47, 50 + k * 22, 60, 4, g), L(50 + k * 22, 60, 50 + k * 30, 76, 4, g);
	}
}

void icon_slime(double cx, double cy, double s, int g) {   /* a slime mold network: food spots joined by bent veins */
	grid(cx, cy, s);
	static const double node[][3] = {{20, 20, 9}, {80, 28, 7}, {46, 56, 6}, {16, 84, 7}, {84, 82, 9}};
	/* each vein: from, to, a bend point, thickness */
	static const double vein[][5] = {{0, 2, 26, 44, 6}, {1, 2, 66, 50, 4}, {2, 3, 36, 76, 4}, {2, 4, 70, 64, 6},
					 {0, 1, 52, 14, 2.5}, {3, 4, 50, 94, 2.5}, {1, 4, 90, 54, 2}};
	for (int i = 0; i < 7; i++) {
		const double *a = node[(int)vein[i][0]], *b = node[(int)vein[i][1]];
		L(a[0], a[1], vein[i][2], vein[i][3], vein[i][4], g);
		L(vein[i][2], vein[i][3], b[0], b[1], vein[i][4], g);
		D(vein[i][2], vein[i][3], vein[i][4] / 2, g);
	}
	for (int i = 0; i < 5; i++) D(node[i][0], node[i][1], node[i][2], g);
}

void icon_unblock(double cx, double cy, double s, int g) {   /* a framed board: blocks, the key block, the exit */
	grid(cx, cy, s);
	RF(10, 10, 80, 80, 8, 5, g);
	RR(20, 20, 16, 36, 4, g);        /* a block down */
	RR(42, 42, 38, 16, 4, g);        /* the key block, at the exit */
	RR(20, 64, 40, 16, 4, g);        /* a block across */
	RR(66, 20, 14, 18, 4, g);
	int ink = g == WHITE ? BLACK : WHITE;
	RR(86, 44, 8, 12, 0, ink);       /* the gap in the frame */
	L(50, 50, 72, 50, 3, ink);       /* an arrow on the key block */
	L(66, 46, 72, 50, 3, ink), L(66, 54, 72, 50, 3, ink);
}

void icon_ambient(double cx, double cy, double s, int g) {   /* a low sun over three rolling waves */
	grid(cx, cy, s);
	A(50, 46, 16, 5, 180, 360, g);
	L(30, 46, 70, 46, 4, g);
	for (int k = 0; k < 3; k++) {
		double y = 60 + k * 12;
		for (int i = 0; i < 4; i++) A(22 + i * 19 + (k & 1) * 9, y, 9.5, 4, 180, 360, g);
	}
}

void icon_zen(double cx, double cy, double s, int g) {   /* a stone with ripple rings in raked lines */
	grid(cx, cy, s);
	D(40, 44, 10, g);
	Rg(40, 44, 17, 3, g);
	Rg(40, 44, 24, 3, g);
	for (int k = 0; k < 4; k++) {   /* straight rake lines, stopping short of the rings */
		double y = 18 + k * 9;
		L(70, y + 50, 90, y + 50, 3, g);
	}
	L(70, 18, 90, 18, 3, g), L(72, 27, 90, 27, 3, g), L(70, 36, 90, 36, 3, g);
	L(10, 82, 90, 82, 3, g), L(10, 90, 90, 90, 3, g);
}

void icon_photo(double cx, double cy, double s, int g) {   /* a framed picture: sun over hills */
	grid(cx, cy, s);
	RF(14, 22, 72, 56, 6, 5, g);
	D(66, 38, 7, g);
	double hills[] = {19, 73, 40, 46, 52, 60, 62, 50, 81, 73};
	P(hills, 5, g);
}

void icon_notes(double cx, double cy, double s, int g) {   /* a page with lines and a pencil */
	grid(cx, cy, s);
	RF(18, 14, 52, 70, 6, 5, g);
	L(28, 32, 58, 32, 4, g);
	L(28, 46, 58, 46, 4, g);
	L(28, 60, 46, 60, 4, g);
	double pencil[] = {84, 30, 92, 38, 62, 72, 52, 76, 54, 64};
	int ink = g == WHITE ? BLACK : WHITE;
	double halo[] = {84, 24, 98, 38, 64, 78, 46, 82, 50, 62};
	P(halo, 5, ink);
	P(pencil, 5, g);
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

/* the Reader's Read Along: a head in profile, facing right, speaking */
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

void icon_tree(double cx, double cy, double s, int g) {   /* a process tree */
	grid(cx, cy, s);
	RR(38, 14, 24, 20, 4, g);
	L(50, 34, 50, 46, 5, g);
	L(26, 46, 74, 46, 5, g);
	L(26, 46, 26, 58, 5, g);
	L(74, 46, 74, 58, 5, g);
	RR(14, 58, 24, 20, 4, g);
	RR(62, 58, 24, 20, 4, g);
}

void icon_backup(double cx, double cy, double s, int g) {   /* arrow into a tray */
	grid(cx, cy, s);
	L(50, 16, 50, 58, 7, g);
	L(34, 43, 50, 59, 7, g);
	L(66, 43, 50, 59, 7, g);
	L(18, 58, 18, 80, 7, g);
	L(18, 80, 82, 80, 7, g);
	L(82, 80, 82, 58, 7, g);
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

void icon_battery(double x, double y, double w, double h, int pct, int charging, int g) {
	double t = 2.5, cap = w * 0.08;
	round_frame(x, y, w - cap, h, 4, t, g);
	round_rect(x + w - cap, y + h * 0.3, cap, h * 0.4, 2, g);
	double iw = (w - cap - 4 * t) * (pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100.0;
	if (iw > 0.5) round_rect(x + 2 * t, y + 2 * t, iw, h - 4 * t, 2, g);
	if (charging) {   /* a bolt over it, outlined so it reads on any fill */
		double bx = x + (w - cap) / 2, by = y + h / 2, k = h / 26;
		double pts[] = {bx + 2 * k, by - 12 * k, bx - 7 * k, by + 2 * k, bx - 1 * k, by + 2 * k,
				bx - 3 * k, by + 12 * k, bx + 7 * k, by - 2 * k, bx + 1 * k, by - 2 * k};
		polygon(pts, 6, WHITE);
		double in[] = {bx + 1.2 * k, by - 8 * k, bx - 4.5 * k, by + 0.8 * k, bx + 0.6 * k, by + 0.8 * k,
			       bx - 1.4 * k, by + 8 * k, bx + 4.5 * k, by - 0.8 * k, bx - 0.6 * k, by - 0.8 * k};
		polygon(in, 6, BLACK);
	}
}

void icon_calendar(double cx, double cy, double s, int g) {   /* a wall calendar, today marked */
	grid(cx, cy, s);
	int ink = g == WHITE ? BLACK : WHITE;
	RR(14, 20, 72, 66, 10, g);   /* the page */
	RR(19, 38, 62, 43, 5, ink);  /* below the binding band */
	L(33, 12, 33, 27, 7, g);     /* the rings */
	L(67, 12, 67, 27, 7, g);
	for (int r = 0; r < 3; r++)  /* days */
		for (int c = 0; c < 4; c++) {
			if (r == 2 && c == 3) continue;
			double x = 25 + c * 13.5, y = 44 + r * 12;
			if (r == 1 && c == 2) RR(x - 2, y - 2, 13, 12, 2.5, g);
			else RR(x, y, 9, 8, 1.5, g);
		}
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

void icon_nostr(double cx, double cy, double s, int g) {   /* the Nostr ostrich, walking right */
	grid(cx, cy, s);
	int ink = g == WHITE ? BLACK : WHITE;
	/* body: an egg, tail end raised */
	double b[2 * 30];
	for (int k = 0; k < 30; k++) {
		double a = 2 * M_PI * k / 30, ex = 26 * cos(a), ey = 16 * sin(a), r = -12 * M_PI / 180;
		b[2 * k] = 40 + ex * cos(r) - ey * sin(r), b[2 * k + 1] = 56 + ex * sin(r) + ey * cos(r);
	}
	P(b, 30, g);
	/* the tail plume: three round feathers sweeping up and back */
	D(15, 48, 8, g);
	D(10, 57, 6.5, g);
	D(19, 41, 6, g);
	/* neck (thick at the base) and head */
	L(57, 50, 63, 32, 10, g);
	L(63, 32, 66, 18, 7, g);
	D(68, 15, 7.5, g);
	double beak[] = {72, 10, 86, 15, 72, 20};
	P(beak, 3, g);
	D(68.5, 13.5, 2, ink);
	/* a wing feather line */
	A(38, 50, 13, 3, 195, 320, ink);
	/* legs: one stepping forward, one pushing back */
	L(48, 67, 56, 80, 6, g);
	L(56, 80, 55, 93, 5, g);
	L(55, 93, 64, 93, 4.5, g);
	L(35, 68, 31, 81, 6, g);
	L(31, 81, 24, 92, 5, g);
	L(24, 92, 32, 93, 4.5, g);
}
/* a brain seen from above (the Agent's thinking indicator): outline built from paired lobe discs punched out in white,
 * with a fold down the middle and side curls. Drawn on white. */
void icon_brain(double cx, double cy, double s, int g) {
	static const double L[][3] = {{0.19, -0.17, 0.19}, {0.27, 0.06, 0.19}, {0.16, 0.22, 0.17}, {0.06, -0.25, 0.15}};
	double t = s * 0.085 > 2 ? s * 0.085 : 2;
	for (int k = 0; k < 4; k++)
		for (int side = -1; side <= 1; side += 2) disc(cx + side * L[k][0] * s, cy + L[k][1] * s, L[k][2] * s, g);
	for (int k = 0; k < 4; k++)   /* (the inside white: each lobe less its edge, and the middle between them) */
		for (int side = -1; side <= 1; side += 2) disc(cx + side * L[k][0] * s, cy + L[k][1] * s, L[k][2] * s - t, WHITE);
	disc(cx, cy + s * 0.01, s * 0.27, WHITE);
	for (int side = -1; side <= 1; side += 2) disc(cx + side * s * 0.13, cy - s * 0.02, s * 0.2, WHITE);
	line(cx, cy - s * 0.33, cx, cy + s * 0.36, t, g);
	for (int side = -1; side <= 1; side += 2) {
		line(cx + side * s * 0.1, cy - s * 0.06, cx + side * s * 0.24, cy - s * 0.1, t * 0.85, g);
		line(cx + side * s * 0.1, cy + s * 0.15, cx + side * s * 0.2, cy + s * 0.2, t * 0.85, g);
	}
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
