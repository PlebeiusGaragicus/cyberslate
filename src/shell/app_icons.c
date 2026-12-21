/*
 * app_icons.c — built-in vector and bitmap tile icons for the Apps grid, folders, and settings pages.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "icons.h"
#include "apps_int.h"

/* ---- Built-in tile icons: drawn on a 0–100 grid in G on the tile; INK is the tile background (holes, lines) ----- */
static double gs_, gx_, gy_;
static void g0(double cx, double cy, double s) { gs_ = s / 100, gx_ = cx - s / 2, gy_ = cy - s / 2; }
#define GX(v) (gx_ + (v) * gs_)
#define GY(v) (gy_ + (v) * gs_)
#define GS(v) ((v) * gs_)
static void gL(double x0, double y0, double x1, double y1, double t, int g) { line(GX(x0), GY(y0), GX(x1), GY(y1), GS(t), g); }
static void gD(double x, double y, double r, int g) { disc(GX(x), GY(y), GS(r), g); }
static void gRR(double x, double y, double w, double h, double r, int g) { round_rect(GX(x), GY(y), GS(w), GS(h), GS(r), g); }
static void gP(const double *p, int n, int g) {
	double q[64];
	for (int i = 0; i < n && i < 32; i++) q[2 * i] = GX(p[2 * i]), q[2 * i + 1] = GY(p[2 * i + 1]);
	polygon(q, n, g);
}
static void sparkle(double x, double y, double r, int g) {   /* the "AI" twinkle: a four-pointed star, its sides curved in */
	double p[32];
	for (int k = 0; k < 16; k++) {
		double a = k * M_PI / 8, rr = k % 4 == 0 ? r : k % 2 ? r * 0.30 : r * 0.17;
		p[2 * k] = x + cos(a) * rr, p[2 * k + 1] = y + sin(a) * rr;
	}
	gP(p, 16, g);
}

/* Kindle: silhouette of a reader sitting against a tree trunk on a low hill, knees up, holding an e-reader under a
 * broad canopy of overlapping discs with gaps of sky */
void icon_kindle_kid(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	double hill[] = {0, 100, 0, 92, 10, 88, 22, 85, 34, 83.5, 46, 83, 58, 84, 70, 86.5, 82, 89.5, 100, 93, 100, 100};
	gP(hill, 11, g);
	double trunk[] = {16, 88, 36, 88, 32, 76, 31, 56, 36, 49, 25, 49, 25, 58, 24, 74};   /* wide at the root, a flared top */
	gP(trunk, 8, g);
	gL(31, 56, 46, 44, 4.5, g), gL(26, 57, 14, 46, 4, g);   /* two limbs into the leaves */
	static const double leaves[][3] = {{10, 44, 8}, {18, 34, 11}, {30, 25, 13}, {45, 19, 13}, {60, 22, 12}, {73, 29, 11},
					   {84, 38, 9}, {90, 46, 6}, {28, 42, 11}, {44, 36, 12}, {60, 37, 11}, {74, 42, 9}};
	for (int k = 0; k < 12; k++) gD(leaves[k][0], leaves[k][1], leaves[k][2], g);
	static const double sky[][3] = {{20, 30, 1.6}, {22, 31.5, 1.2}, {66, 27, 1.5}, {68, 26, 1.1}, {84, 41, 1.3}, {9, 45, 1.2}};
	for (int k = 0; k < 6; k++) gD(sky[k][0], sky[k][1], sky[k][2], ink);   /* gaps of sky near the edges */
	gD(52, 61, 5.8, g);                                     /* the head */
	double body[] = {43, 86, 46, 69, 56, 68, 59, 86};       /* the back against the trunk's side */
	gP(body, 4, g);
	gL(55, 83, 67, 71, 7, g), gL(67, 71, 73, 86, 5.5, g);   /* knees up */
	gL(53, 71, 62, 66, 3.6, g);                             /* an arm */
	double dev[] = {59, 58, 67, 55.5, 70, 64, 62, 66.5};    /* the e-reader, tilted towards the face */
	gP(dev, 4, g);
	double scr[] = {61, 59.3, 66, 57.6, 68, 63, 63, 64.8};
	gP(scr, 4, ink);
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
	gP(q, n / 2, 0x99);
	n = 0;
	for (int k = 0; k <= 11; k++) {   /* the page */
		double t = k / 11.0;
		q[n++] = 50 + side * 47 * t, q[n++] = BK_TOP(t);
	}
	for (int k = 11; k >= 0; k--) {
		double t = k / 11.0;
		q[n++] = 50 + side * 47 * t, q[n++] = BK_BOT(t);
	}
	gP(q, n / 2, g);
	for (int e = 1; e <= 2; e++)   /* the stacked pages' edges */
		for (int k = 0; k < 11; k++) {
			double t0 = k / 11.0, t1 = (k + 1) / 11.0;
			gL(50 + side * 47 * t0, BK_BOT(t0) - e * 1.6, 50 + side * 47 * t1, BK_BOT(t1) - e * 1.6, 0.6, 0x88);
		}
	for (int l = 0; l < 2; l++)   /* its text */
		for (int k = 1; k < 9; k++) {
			double t0 = k / 11.0, t1 = (k + 1) / 11.0;
			gL(50 + side * 47 * t0, BK_TOP(t0) + 6 + l * 4.5, 50 + side * 47 * t1, BK_TOP(t1) + 6 + l * 4.5, 1.0, ink);
		}
}
void icon_storytime(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	for (int side = -1; side <= 1; side += 2) book_page(side, g, ink);   /* the open book */
	gL(50, 77, 50, 98, 1.4, ink);                                      /* its spine */
	gRR(22, 52, 14, 28, 1, g), gRR(64, 52, 14, 28, 1, g);              /* the towers */
	for (int k = 0; k < 3; k++) gRR(22 + k * 5.5, 47, 3.2, 6, 0.5, g), gRR(64 + k * 5.5, 47, 3.2, 6, 0.5, g);
	gRR(36, 42, 28, 38, 1, g);                                         /* the keep */
	double roof[] = {33, 43, 50, 20, 67, 43};
	gP(roof, 3, g);
	gL(50, 21, 50, 9, 1.4, g);                                         /* its flag */
	double flag[] = {50, 9, 61, 12, 50, 15};
	gP(flag, 3, g);
	gRR(45, 64, 10, 16, 5, ink);                                       /* the door, windows */
	gRR(41, 50, 5, 7, 2.5, ink), gRR(54, 50, 5, 7, 2.5, ink), gRR(27, 59, 4, 6, 2, ink), gRR(69, 59, 4, 6, 2, ink);
	gD(50, 33, 2.6, ink);                                              /* (a round window in the roof) */
	gD(14, 15, 9, g), gD(18.5, 12, 8, ink);                            /* the moon */
	gL(70, 27, 92, 22, 3.2, g);                                        /* the dragon: its body, */
	gD(93.5, 21.5, 3.6, g);                                            /* head, */
	double snout[] = {95, 19, 100, 21, 95, 24};
	gP(snout, 3, g);
	gL(70, 27, 64, 31, 2.2, g), gL(64, 31, 60, 28, 1.6, g);            /* tail, */
	double wing[] = {74, 25, 77, 7, 81, 16, 87, 4, 88, 23};            /* wing */
	gP(wing, 5, g);
	sparkle(31, 30, 8, g), sparkle(8, 41, 5, g), sparkle(89, 42, 6, g), sparkle(25, 6, 4, g);
	for (int k = 0; k < 6; k++) {                                      /* the trail of magic out of the right page */
		double t = k / 5.0;
		gD(89 - 5 * sin(t * 5), 72 - 26 * t, 1.6 - 0.15 * k, g);
	}
}

void icon_books(double cx, double cy, double s, int g) {   /* a shelf of books with spines worth reading */
	int ink = g == WHITE ? BLACK : WHITE, col = fb_color && g == WHITE;
	g0(cx, cy, s);
	gL(4, 88, 96, 88, 5, g);                                  /* the shelf */
	if (col) draw_ink_begin(224, 58, 58);                     /* 1: crimson, bands top and bottom, a title plate */
	gRR(8, 30, 15, 56, 2.5, g);
	gL(10, 37, 21, 37, 1.6, ink), gL(10, 40, 21, 40, 1.6, ink), gL(10, 77, 21, 77, 1.6, ink), gL(10, 80, 21, 80, 1.6, ink);
	gRR(11, 48, 9, 16, 1, ink), gRR(12.5, 49.5, 6, 13, 1, g);
	if (col) draw_ink_begin(242, 178, 38);                    /* 2: amber gold, an emblem */
	gRR(26, 40, 12, 46, 2.5, g);
	gD(32, 56, 4, ink), gD(32, 56, 2, g);
	gL(28, 72, 36, 72, 1.4, ink), gL(28, 75, 36, 75, 1.4, ink);
	if (col) draw_ink_begin(42, 178, 96);                     /* 3: emerald, tall, ribbed */
	gRR(41, 24, 17, 62, 2.5, g);
	for (int k = 0; k < 3; k++) gL(43, 32 + k * 3.5, 56, 32 + k * 3.5, 1.4, ink);
	gL(45, 46, 54, 46, 2.4, ink), gL(45, 51, 52, 51, 2.4, ink);   /* (its title) */
	for (int k = 0; k < 3; k++) gL(43, 73 + k * 3.5, 56, 73 + k * 3.5, 1.4, ink);
	if (col) draw_ink_begin(62, 140, 236);                    /* 4: cobalt blue, one band */
	gRR(61, 36, 11, 50, 2.5, g);
	gL(63, 44, 70, 44, 3, ink);
	if (col) draw_ink_begin(238, 118, 42);                    /* 5: tangerine, leaning */
	double tilt[] = {74, 40, 85, 36, 97, 82, 86, 86};
	gP(tilt, 4, g);
	gL(79, 47, 87, 44, 1.6, ink), gL(88, 76, 95, 73.5, 1.6, ink);
	if (col) draw_ink_begin(174, 96, 220);                    /* a violet book lying on top of 1 and 2 */
	gRR(6, 20, 28, 8, 2, g), gL(9, 24, 31, 24, 1.2, ink);
	if (col) draw_tint_end();
}

/* Audio / Audiobooks: a cassette tape with "Audio" written on its label in marker */
void icon_audiobooks(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE, col = fb_color && g == WHITE;
	g0(cx, cy, s);
	if (col) draw_ink_begin(242, 238, 228);                            /* warm bone-ivory cassette shell */
	gRR(1, 18, 98, 66, 8, g);                                          /* the shell */
	if (col) draw_tint_end();
	gRR(8, 24, 84, 41, 4, ink);                                        /* the label's dark outline */
	if (col) draw_ink_begin(254, 246, 222);                            /* warm cream sticker label top */
	gRR(10.5, 26.5, 79, 36, 3, g);                                     /* the label, a line around it */
	if (col) {
		draw_ink_begin(246, 174, 38);                              /* retro amber-gold middle stripe */
		gRR(10.5, 42.5, 79, 10, 0, g);
		draw_ink_begin(228, 86, 36);                               /* retro tangerine-coral lower stripe */
		gRR(10.5, 51.5, 79, 6, 0, g);
		gRR(10.5, 51.5, 79, 11, 3, g);
		draw_tint_end();
	}
	{   /* as large as the label takes, rising a little: each letter upright on a sloped line (MARKER: text.c) */
		const char *w = "Audio";
		double pt = 12;
		while (pt > 2 && (text_w(MARKER, pt, w) > GS(62) || cap_h(MARKER, pt) > GS(11.5))) pt -= 0.25;
		double tw = text_w(MARKER, pt, w), x0 = GX(50) - tw / 2, top = GY(39.5) - ascent(MARKER, pt);
		char pre[16], one[2] = {0, 0};
		if (col) draw_ramp_begin(22, 34, 68, 254, 246, 222);       /* dark marker ink over warm cream label */
		for (int i = 0; w[i]; i++) {
			memcpy(pre, w, (size_t)i), pre[i] = 0, one[0] = w[i];
			double dx = text_w(MARKER, pt, pre);
			text(MARKER, pt, x0 + dx, top - (dx - tw / 2) * 0.05, ink, one);
		}
		if (col) draw_tint_end();
	}
	gRR(26, 44, 48, 15, 4, ink);                                       /* the window */
	if (col) {
		draw_ink_begin(136, 82, 48);                               /* magnetic tape spools inside window */
		gD(37, 51.5, 6.8, g), gD(63, 51.5, 6.8, g);
		draw_tint_end();
	}
	for (int k = 0; k < 2; k++) gD(k ? 63 : 37, 51.5, 5.4, g), gD(k ? 63 : 37, 51.5, 2.3, ink);   /* the reels' hubs */
	gL(21, 84, 27, 71, 2.6, ink), gL(27, 71, 73, 71, 2.6, ink), gL(73, 71, 79, 84, 2.6, ink);   /* the head opening */
	gD(38, 78, 2.6, ink), gD(62, 78, 2.6, ink);
	gD(6, 78, 1.8, ink), gD(94, 78, 1.8, ink);                         /* screws */
}

/* Podcasts: a studio condenser mic on the air — mesh-grille capsule with a band, in a yoke on a stand, with two
 * broadcast waves on each side */
void icon_podcasts(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	for (int i = 0; i < 2; i++) {                                      /* on the air */
		double r = 31 + i * 10, t = 4.2 - i * 0.6;
		arc(GX(50), GY(36), GS(r), GS(t), -33 + i * 5, 33 - i * 5, g), arc(GX(50), GY(36), GS(r), GS(t), 147 + i * 5, 213 - i * 5, g);
	}
	arc(GX(50), GY(39), GS(19.5), GS(3.4), 0, 180, g);                  /* the yoke, its pivots */
	gD(30.5, 39, 3.4, g), gD(69.5, 39, 3.4, g);
	gL(50, 58.5, 50, 82, 4.2, g);                                      /* the stand, its base */
	gRR(31, 80, 38, 8, 4, g);
	gRR(37, 5, 26, 56, 13, g);                                         /* the capsule */
	for (int k = 0; k < 6; k++) {                                      /* its grille: a mesh */
		double y = 11.5 + k * 5, in = k == 0 ? 6.5 : k == 1 ? 3 : 1.5;
		gL(40 + in, y, 60 - in, y, 1.1, ink);
	}
	for (int k = -1; k <= 1; k++) gL(50 + k * 6, 9.5 + (k ? 2 : 0), 50 + k * 6, 38, 1.1, ink);
	gL(37.5, 42, 62.5, 42, 2.6, ink), gL(37.5, 46.5, 62.5, 46.5, 1.1, ink);   /* the band */
	gD(50, 53, 2.2, ink);                                              /* (a badge) */
}

/* Bitchat: a speech bubble holding a three-node mesh */
void icon_bitchat(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gRR(3, 8, 94, 68, 18, g);                                          /* the bubble */
	double tail[] = {18, 68, 40, 68, 10, 95};
	gP(tail, 3, g);
	gL(28, 56, 50, 26, 3.4, ink), gL(50, 26, 72, 56, 3.4, ink), gL(28, 56, 72, 56, 3.4, ink);   /* the mesh */
	gD(28, 56, 7.5, ink), gD(50, 26, 7.5, ink), gD(72, 56, 7.5, ink);
}

/* Messages (White Noise and Bitchat in one tile): two speech bubbles, "What's" and "up?", both words at the same font
 * size (as large as "What's" fits), each bubble sized to its word */
void icon_messages(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE, col = fb_color && g == WHITE;
	g0(cx, cy, s);
	const char *A = "What's", *B = "up?";
	double pt = 10, wa = text_w(BOLD, pt, A) / gs_, cap = cap_h(BOLD, pt) / gs_;
	double k = fmin(74 / wa, 21 / cap);   /* (icon units: the widest word in the tile, the cap at most 21) */
	pt *= k, wa *= k, cap *= k;
	double wb = text_w(BOLD, pt, B) / gs_, bh = cap + 19, r = bh / 2.4;
	double y1 = (100 - (2 * bh + 1 + 13)) / 2;                         /* (the pair, its tails too, centred) */
	double w1 = wa + 18, x1 = 1;                                       /* the first, top left */
	if (col) draw_ink_begin(30, 158, 70);                              /* "What's": green bubble */
	gRR(x1, y1, w1, bh, r, g);
	double t1[] = {x1 + 12, y1 + bh - 4, x1 + 28, y1 + bh - 4, x1 + 6, y1 + bh + 14};
	gP(t1, 3, g);
	if (col) draw_tint_end();
	double w2 = wb + 22, x2 = 99 - w2, y2 = y1 + bh + 1;               /* the answer, below right, a gap round it */
	gRR(x2 - 4, y2 - 4, w2 + 8, bh + 8, r + 4, ink);
	if (col) draw_ink_begin(34, 120, 228);                             /* "up?": blue bubble */
	gRR(x2, y2, w2, bh, r, g);
	double t2[] = {x2 + w2 - 26, y2 + bh - 4, x2 + w2 - 10, y2 + bh - 4, x2 + w2 - 3, y2 + bh + 13};
	gP(t2, 3, g);
	if (col) draw_tint_end();
	text_box(BOLD, pt, GX(x1), GY(y1), GS(w1), GS(bh), CENTRE, col ? WHITE : ink, A);
	text_box(BOLD, pt, GX(x2), GY(y2), GS(w2), GS(bh), CENTRE, col ? WHITE : ink, B);
}

void icon_whitenoise(double cx, double cy, double s, int g) {   /* a cloud of a speech bubble: shh */
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gD(28, 50, 17, g), gD(46, 36, 20, g), gD(68, 40, 17, g), gD(82, 54, 13, g), gD(40, 62, 15, g), gD(64, 62, 15, g);
	gRR(14, 46, 76, 26, 13, g);
	gD(22, 80, 6.5, g), gD(12, 91, 4, g);                  /* the tail: puffs */
	text_box(BOLD, s * 0.14, GX(16), GY(34), GS(72), GS(36), CENTRE, ink, "shh");
}

void icon_robot(double cx, double cy, double s, int g) {   /* a robot's head: a face of big characters, shaded */
	static const char *SHADE[5] = {"@%#*+", "%  ##", "#*+*=", "*   =", "+=-:."};   /* (spaces: the eyes, the mouth) */
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gL(50, 3, 50, 16, 4.5, g), gD(50, 5, 5, g);                     /* the antenna */
	gRR(1, 38, 10, 24, 3, g), gRR(89, 38, 10, 24, 3, g);            /* the ears */
	gRR(11, 15, 78, 74, 14, g), gRR(15.5, 19.5, 69, 65, 10, ink);   /* the head: an outline, … */
	double cell = 13.0, pt = GS(cell) / line_h(MONO_BOLD, 1) * 1.25;   /* … its face in big shaded characters */
	for (int r = 0; r < 5; r++)
		for (int c = 0; c < 5; c++) {
			char t[2] = {SHADE[r][c], 0};
			if (t[0] != ' ') text_box(MONO_BOLD, pt, GX(17.5 + c * cell), GY(19.5 + r * cell), GS(cell), GS(cell), CENTRE, g, t);
		}
	gD(37, 39, 7, g), gD(63, 39, 7, g), gD(37, 39, 3, ink), gD(63, 39, 3, ink);   /* the eyes */
	gRR(32, 61, 36, 7, 3, g);                                       /* the mouth */
	gRR(30, 91, 40, 7, 3, g);                                       /* the neck */
}

/* Journal tile: a brain slightly right of center with sparkles and dust flowing onto a left-slanted ruled page of small
 * cursive extending past the tile bottom, and a fountain pen resting on its lines. When drawn non-white (e.g. black on
 * white without a tile), falls back to icon_journal (brain over a slate). */
static double pc_, ps_, pcx_, pcy_;   /* the page's frame: its centre, turned by an angle (negative: its top to the left) */
static void pg0(double cx, double cy, double deg) { pcx_ = cx, pcy_ = cy, pc_ = cos(deg * M_PI / 180), ps_ = sin(deg * M_PI / 180); }
#define PGX(u, v) (pcx_ + (u) * pc_ - (v) * ps_)
#define PGY(u, v) (pcy_ + (u) * ps_ + (v) * pc_)
static void pgP(const double *p, int n, int g) {   /* a polygon in the page's frame */
	double q[64];
	for (int i = 0; i < n && i < 32; i++) q[2 * i] = PGX(p[2 * i], p[2 * i + 1]), q[2 * i + 1] = PGY(p[2 * i], p[2 * i + 1]);
	gP(q, n, g);
}
static void pgL(double u0, double v0, double u1, double v1, double t, int g) { gL(PGX(u0, v0), PGY(u0, v0), PGX(u1, v1), PGY(u1, v1), t, g); }
/* one line of text turned with the page, its top-left at (U, V) in the page's frame: drawn level into a corner of the
 * framebuffer (kept and put back), read back as coverage, then laid down turned, bilinear */
static void pg_text(int f, double pt, double u, double v, int col, const char *s) {
	double tw = text_w(f, pt, s), th = ascent(f, pt) * 1.7;
	int pad = 3, w = (int)ceil(tw * U) + 2 * pad, h = (int)ceil(th * U) + 2 * pad;
	if (w <= 0 || h <= 0 || w > W || h > H) return;
	unsigned char *keep = malloc((size_t)w * h), *m = malloc((size_t)w * h);
	if (!keep || !m) { free(keep), free(m); return; }
	for (int j = 0; j < h; j++) memcpy(keep + (size_t)j * w, fb + (size_t)j * stride, w);
	for (int j = 0; j < h; j++) memset(fb + (size_t)j * stride, inv_gray ? 255 : 0, w);
	Rect was = current_clip();
	int r0 = 0, g0_ = 0, b0 = 0, r1 = 255, g1_ = 255, b1 = 255, had_tint = draw_ramp_get(&r0, &g0_, &b0, &r1, &g1_, &b1);
	int was_rgb = fb_rgb_on;
	if (had_tint) draw_tint_end();
	fb_rgb_on = 0;   /* (scratch render into (0..w,0..h): never touch fb_rgb_tag under the header) */
	set_clip((Rect){0, 0, W, H});
	text(f, pt, (pad - OX) / U, (pad - OY) / U, WHITE, s);
	set_clip(was);
	fb_rgb_on = was_rgb;
	if (had_tint) draw_ramp_begin(r0, g0_, b0, r1, g1_, b1);
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) {
			int b = fb[(size_t)j * stride + i];
			m[(size_t)j * w + i] = (unsigned char)(inv_gray ? 255 - b : b);
		}
	for (int j = 0; j < h; j++) memcpy(fb + (size_t)j * stride, keep + (size_t)j * w, w);
	free(keep);
	double ox = X(GX(PGX(u, v))), oy = Y(GY(PGY(u, v)));   /* (the top-left, in device px; the frame's scale is even) */
	double cs = pc_, sn = ps_, cw[4][2] = {{0, 0}, {w, 0}, {w, h}, {0, h}};
	double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
	for (int k = 0; k < 4; k++) {
		double dx = cw[k][0] - pad, dy = cw[k][1] - pad, px = ox + dx * cs - dy * sn, py = oy + dx * sn + dy * cs;
		x0 = fmin(x0, px), y0 = fmin(y0, py), x1 = fmax(x1, px), y1 = fmax(y1, py);
	}
	Rect c = current_clip();
	for (int yy = (int)floor(y0); yy <= (int)ceil(y1); yy++) {
		if (yy < c.y || yy >= c.y + c.h) continue;
		for (int xx = (int)floor(x0); xx <= (int)ceil(x1); xx++) {
			if (xx < c.x || xx >= c.x + c.w) continue;
			double dx = xx + 0.5 - ox, dy = yy + 0.5 - oy, fi = dx * cs + dy * sn + pad - 0.5, fj = -dx * sn + dy * cs + pad - 0.5;
			int i = (int)floor(fi), j = (int)floor(fj);
			if (i < 0 || j < 0 || i + 1 >= w || j + 1 >= h) continue;
			double a = fi - i, b = fj - j;
			const unsigned char *r0 = m + (size_t)j * w + i, *r1 = r0 + w;
			int al = (int)lround((r0[0] * (1 - a) + r0[1] * a) * (1 - b) + (r1[0] * (1 - a) + r1[1] * a) * b);
			if (al <= 0) continue;
			if (fb_rgb_on || draw_tint_active()) {
				draw_blend_px(xx, yy, col, al);
			} else {
				unsigned char *p = fb + (size_t)yy * stride + xx;
				int d = inv_gray ? 255 - *p : *p, nv = al >= 255 ? col : d + ((col - d) * al + 127) / 255;
				*p = (unsigned char)(inv_gray ? 255 - nv : nv);
			}
		}
	}
	free(m);
}
/* the page: a sheet turned DEG, W x H, a corner folded, faint rules and the words in Allura on them */
static void jpaper(double cx, double cy, double w, double h, double deg, int rules, int g, int ink) {
	int col = fb_color && g == WHITE;
	pg0(cx, cy, deg);
	double hw = w / 2, hh = h / 2, ear = w * 0.16, o = 1.6;
	double out[] = {-hw - o, -hh - o, hw + o, -hh - o, hw + o, hh - ear, hw - ear, hh + o, -hw - o, hh + o};
	pgP(out, 5, ink);   /* (an edge in the tile's colour where it lies over the pen or the dust) */
	double pg[] = {-hw, -hh, hw, -hh, hw, hh - ear, hw - ear, hh, -hw, hh};
	if (col) draw_ink_begin(252, 228, 114);   /* warm legal-pad yellow paper */
	pgP(pg, 5, g);
	if (col) draw_ink_begin(216, 184, 64);    /* deeper gold folded corner */
	double fold[] = {hw, hh - ear, hw - ear * 0.9, hh - ear * 0.9, hw - ear, hh};
	pgP(fold, 3, col ? WHITE : 0xA0);   /* the folded corner */
	if (col) draw_tint_end();
	static const char *L[4] = {"Here's to the crazy", "ones. The misfits.", "The rebels. The", "troublemakers..."};
	int n = h > w * 0.9 ? 4 : 3;
	double lh = (h - h * 0.24) / n, x0 = -hw + w * 0.1, top = -hh + h * 0.14;
	if (rules) {
		if (col) draw_ramp_begin(52, 116, 178, 252, 228, 114);   /* soft legal-pad blue rules over yellow paper */
		for (int k = 0; k < n; k++) pgL(x0 - w * 0.03, top + lh * (k + 1), hw - w * 0.08, top + lh * (k + 1), 0.7, 0xA8);
		if (col) draw_tint_end();
	}
	double wmax = 0;
	for (int k = 0; k < n; k++) wmax = fmax(wmax, text_w(SCRIPT, 10, L[k]));
	double pt = wmax > 0 ? 10 * GS(w * 0.8) / wmax : 10, a0 = ascent(SCRIPT, 10);
	if (a0 > 0 && 10 * GS(lh * 0.95) / a0 < pt) pt = 10 * GS(lh * 0.95) / a0;
	int was = text_bold;
	text_bold = 1;
	if (col) draw_ramp_begin(24, 46, 108, 252, 228, 114);   /* fountain-pen blue-black ink over yellow paper */
	for (int k = 0; k < n; k++) pg_text(SCRIPT, pt, x0, top + lh * (k + 1) - ascent(SCRIPT, pt) / gs_ - 0.6, ink, L[k]);
	if (col) draw_tint_end();
	text_bold = was;
}
/* a fountain pen from its nib's point (TX, TY) to its end (EX, EY), W wide: the nib (its slit, its hole), the grip,
 * the barrel, a band, the clip; outlined in INK so it reads over the page and over the tile */
static void jpen(double tx, double ty, double ex, double ey, double w, int g, int ink) {
	int col = fb_color && g == WHITE;
	double L = hypot(ex - tx, ey - ty), dx = (ex - tx) / L, dy = (ey - ty) / L, nx = -dy, ny = dx, h = w / 2, o = 1.6;
#define PU(u, v) tx + dx * (u) + nx * (v), ty + dy * (u) + ny * (v)
	double nib = L * 0.2, grip = L * 0.3;
	double out[] = {PU(-o * 1.5, 0), PU(nib, h * 0.75 + o), PU(grip, h * 0.8 + o), PU(grip + 1, h + o), PU(L - h, h + o),
			PU(L + o, 0), PU(L - h, -h - o), PU(grip + 1, -h - o), PU(grip, -h * 0.8 - o), PU(nib, -h * 0.75 - o)};
	gP(out, 10, ink);
	if (col) draw_ink_begin(244, 192, 52);                                   /* gold nib */
	double nb[] = {PU(0, 0), PU(nib * 0.55, h * 0.5), PU(nib, h * 0.75), PU(nib, -h * 0.75), PU(nib * 0.55, -h * 0.5)};
	gP(nb, 5, g);                                                            /* the nib */
	gL(PU(0.5, 0), PU(nib * 0.7, 0), 0.8, ink);                              /* its slit */
	gD(PU(nib * 0.72, 0), w * 0.09, ink);                                    /* its hole */
	if (col) draw_tint_end();
	double gr[] = {PU(nib + 0.6, h * 0.75), PU(grip, h * 0.8), PU(grip, -h * 0.8), PU(nib + 0.6, -h * 0.75)};
	gP(gr, 4, 0x80);                                                         /* the grip */
	if (col) draw_ink_begin(52, 130, 232);                                   /* sapphire barrel */
	double br[] = {PU(grip + 1, h), PU(L - h, h), PU(L, 0), PU(L - h, -h), PU(grip + 1, -h)};
	gP(br, 5, g);                                                            /* the barrel */
	gL(PU(L * 0.62, h), PU(L * 0.62, -h), 1.1, ink);                         /* the cap's band */
	if (col) draw_ink_begin(244, 192, 52);                                   /* gold clip */
	gL(PU(L * 0.68, -h * 0.35), PU(L * 0.93, -h * 0.35), w * 0.18, col ? g : 0x80);    /* the clip */
	if (col) draw_tint_end();
#undef PU
}
/* the brain of icon_journal, centred at (X, Y), scaled by K (1: 9–92 across) */
static void jbrain(double x, double y, double k, int g, int ink) {
	static const double LOBE[][3] = {{21, 25, 12}, {31, 13, 12}, {46, 9, 12}, {61, 10, 12}, {75, 17, 12},
					 {80, 29, 10}, {66, 29, 12}, {50, 23, 14}, {33, 30, 11}};
	static const double F[][10] = {{14, 23, 21, 18, 26, 22, 23, 29}, {28, 8, 35, 13, 32, 19, 39, 23},
				       {44, 3, 46, 10, 53, 12, 50, 19, 56, 24}, {61, 4, 62, 12, 69, 13, 71, 20},
				       {76, 10, 82, 19, 77, 25, 84, 30}, {36, 33, 42, 28, 47, 33}, {57, 31, 62, 26, 68, 31, 73, 29}};
	static const int FN[] = {4, 4, 5, 4, 4, 3, 4};
#define BX(v) (x + ((v) - 50) * k)
#define BY(v) (y + ((v) - 19) * k)
	for (size_t i = 0; i < sizeof(LOBE) / sizeof(LOBE[0]); i++) gD(BX(LOBE[i][0]), BY(LOBE[i][1]), LOBE[i][2] * k, g);
	for (size_t i = 0; i < sizeof(FN) / sizeof(FN[0]); i++)
		for (int j = 0; j + 1 < FN[i]; j++) {
			gL(BX(F[i][2 * j]), BY(F[i][2 * j + 1]), BX(F[i][2 * j + 2]), BY(F[i][2 * j + 3]), 2.6 * k, ink);
			gD(BX(F[i][2 * j + 2]), BY(F[i][2 * j + 3]), 1.3 * k, ink);
		}
#undef BX
#undef BY
}
static void jD_grey(double x, double y) { gD(x, y, 1, 0x90); }
static void jdust(const double (*d)[3], int n, int g) {   /* specks (r < 2.2) and sparkles */
	for (int i = 0; i < n; i++) d[i][2] < 2.2 ? gD(d[i][0], d[i][1], d[i][2], g) : sparkle(d[i][0], d[i][1], d[i][2], g);
}
/* the drawing clipped to its tile, the page running past its bottom (Apps' tile(): the icon at 0.78 of it, so the
 * tile is -14…114 here, its corners' radius 0.24 of it) */
#define JT_HALF (50 / 0.78)
static Rect jt_was, jt_box;
static unsigned char *jt_keep;
static void jtile_begin(void) {   /* clip to the tile; keep its corners as they are (the tile's edge) */
	double r = GS(JT_HALF * 2 * 0.24) * U;
	jt_box = drect(GX(50 - JT_HALF), GY(50 - JT_HALF), GS(JT_HALF * 2), GS(JT_HALF * 2));
	jt_was = current_clip();
	Rect c = jt_box;
	int x0 = c.x > jt_was.x ? c.x : jt_was.x, y0 = c.y > jt_was.y ? c.y : jt_was.y;
	int x1 = c.x + c.w < jt_was.x + jt_was.w ? c.x + c.w : jt_was.x + jt_was.w, y1 = c.y + c.h < jt_was.y + jt_was.h ? c.y + c.h : jt_was.y + jt_was.h;
	set_clip((Rect){x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0});
	int rp = (int)ceil(r) + 1;
	jt_keep = malloc((size_t)jt_box.w * jt_box.h);
	if (!jt_keep) return;
	for (int j = 0; j < jt_box.h; j++) {
		int yy = jt_box.y + j;
		if (yy < 0 || yy >= H) continue;
		for (int i = 0; i < jt_box.w; i++) {
			int xx = jt_box.x + i;
			if (xx < 0 || xx >= W || ((i >= rp && i < jt_box.w - rp) || (j >= rp && j < jt_box.h - rp))) continue;
			jt_keep[(size_t)j * jt_box.w + i] = fb[(size_t)yy * stride + xx];
		}
	}
}
static void jtile_end(void) {   /* what was drawn over the corners, outside their arcs: faded into the page (white) */
	set_clip(jt_was);
	if (!jt_keep) return;
	double r = GS(JT_HALF * 2 * 0.24) * U;
	int rp = (int)ceil(r) + 1;
	for (int j = 0; j < jt_box.h; j++) {
		int yy = jt_box.y + j;
		if (yy < 0 || yy >= H || (j >= rp && j < jt_box.h - rp)) continue;
		for (int i = 0; i < jt_box.w; i++) {
			int xx = jt_box.x + i;
			if (xx < 0 || xx >= W || (i >= rp && i < jt_box.w - rp)) continue;
			unsigned char *p = fb + (size_t)yy * stride + xx;
			if (*p == jt_keep[(size_t)j * jt_box.w + i]) continue;   /* (untouched: the tile's own edge) */
			double ax = i < rp ? r : jt_box.w - r, ay = j < rp ? r : jt_box.h - r;
			double d = hypot(i + 0.5 - ax, j + 0.5 - ay), cov = r - d + 0.5;
			if ((i < rp ? i + 0.5 > ax : i + 0.5 < ax) || (j < rp ? j + 0.5 > ay : j + 0.5 < ay)) continue;   /* (not past the arc's middle) */
			if (cov >= 1) continue;
			if (cov < 0) cov = 0;
			int v = inv_gray ? 255 - *p : *p, nv = (int)lround(v * cov + 255 * (1 - cov));
			*p = (unsigned char)(inv_gray ? 255 - nv : nv);
			if (fb_rgb_on && fb_rgb_tag) fb_rgb_tag[(size_t)yy * (size_t)W + (size_t)xx] = 0;
		}
	}
	free(jt_keep), jt_keep = NULL;
}
/* the pen's nib at the end of the page's line K (0 the first), its end at (EX, EY) */
static void jpen_at(double w, double h, int k, double frac, double ex, double ey, double pw, int g, int ink) {
	double lh = (h - h * 0.24) / 4, v = -h / 2 + h * 0.14 + lh * (k + 1) - 0.8, u = -w / 2 + w * (0.1 + 0.8 * frac);
	jpen(PGX(u, v), PGY(u, v), ex, ey, pw, g, ink);
}
/* the tile: the brain a little right of the middle, its dust falling down and left onto a big page turned left, the
 * pen standing up from its first line (WHITE on Apps' black tile; anything else: icon_journal) */
void icon_journal_paper(double cx, double cy, double s, int g) {
	if (g != WHITE) { icon_journal(cx, cy, s, g); return; }
	int ink = BLACK, col = fb_color;
	g0(cx, cy, s);
	jtile_begin();
	if (col) draw_ink_begin(240, 140, 158);   /* coral-rose brain */
	jbrain(58, 15, 0.92, g, ink);
	if (col) draw_ink_begin(248, 198, 44);    /* warm gold sparkles & dust */
	static const double D[][3] = {{44, 46, 1.4}, {36, 50, 5.4}, {52, 51, 1.2}, {26, 46, 1.3}, {60, 47, 2.6}, {18, 52, 2.8},
				      {30, 56, 1.2}, {46, 57, 2.2}, {12, 46, 1}, {22, 60, 1}, {68, 50, 1}, {40, 62, 1},
				      {8, 58, 2.4}, {28, 41, 2.2}, {53, 41, 1.2}, {16, 40, 1.1}, {54, 61, 1.2}, {33, 65, 1.1},
				      {5, 50, 1}, {42, 39, 1}, {24, 66, 2}, {62, 57, 1}};
	jdust(D, 22, g);
	if (col) draw_tint_end();
	jpaper(42, 95, 68, 64, -12, 1, g, ink);
	if (col) draw_ramp_begin(204, 102, 12, 252, 228, 114);   /* warm amber-gold sparkles landed on the yellow page */
	sparkle(PGX(-18, -24), PGY(-18, -24), 2.8, col ? 0x20 : 0x90), sparkle(PGX(-2, -27), PGY(-2, -27), 1.9, col ? 0x20 : 0x90);   /* (landed) */
	sparkle(PGX(-28, -27), PGY(-28, -27), 1.6, col ? 0x20 : 0x90);
	if (col) gD(PGX(-10, -27.5), PGY(-10, -27.5), 1, 0x20), draw_tint_end();
	else jD_grey(PGX(-10, -27.5), PGY(-10, -27.5));
	jpen_at(68, 64, 1, 0.7, 95, 42, 8.5, g, ink);
	jtile_end();
}

/* Eyeball: a cybernetic eye with a ruler down its left side */
void icon_cyber_eye(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gRR(3, 8, 13, 84, 2, g);                                        /* the ruler, its ticks */
	for (int k = 0; k <= 16; k++) gL(3, 11 + k * 4.9, k % 4 == 0 ? 11 : 8, 11 + k * 4.9, 1.4, ink);
	double p[2 * 26];   /* the almond: two arcs */
	for (int k = 0; k < 13; k++) {
		double t = k / 12.0, x = 22 + t * 74, y = 50 - sin(t * M_PI) * 26;
		p[2 * k] = x, p[2 * k + 1] = y;
		p[2 * (25 - k)] = x, p[2 * (25 - k) + 1] = 50 + sin(t * M_PI) * 26;
	}
	gP(p, 26, g);
	gD(59, 50, 19, ink);                                            /* the iris: a dial */
	for (int k = 0; k < 16; k++) {
		double a = k * M_PI / 8, r0 = k % 2 ? 13.5 : 12, r1 = 17;
		gL(59 + cos(a) * r0, 50 + sin(a) * r0, 59 + cos(a) * r1, 50 + sin(a) * r1, 1.5, g);
	}
	gD(59, 50, 9, g), gD(59, 50, 4.5, ink);                         /* the lens, the pupil */
	gL(59, 38, 59, 43, 1.4, g), gL(59, 57, 59, 62, 1.4, g), gL(47, 50, 52, 50, 1.4, g), gL(66, 50, 71, 50, 1.4, g);
	gD(55, 46, 1.8, g);                                             /* (a glint) */
	gL(92, 50, 96, 50, 2, ink);                                     /* a circuit out of its corner */
	gL(80, 70, 88, 80, 2.5, g), gL(88, 80, 97, 80, 2.5, g), gD(97, 80, 3, g);
}

/* News: a pile of newspapers */
static void news_sheet(double x, double y, double w, double h, double tilt, int g, int ink) {
	double c = cos(tilt), sn = sin(tilt), mx = x + w / 2, my = y + h / 2;
	double q[8], o[8];
	double xs[4] = {-w / 2, w / 2, w / 2, -w / 2}, ys[4] = {-h / 2, -h / 2, h / 2, h / 2};
	for (int k = 0; k < 4; k++) {
		q[2 * k] = mx + xs[k] * c - ys[k] * sn, q[2 * k + 1] = my + xs[k] * sn + ys[k] * c;
		double ox = xs[k] + (xs[k] > 0 ? 2.5 : -2.5), oy = ys[k] + (ys[k] > 0 ? 2.5 : -2.5);
		o[2 * k] = mx + ox * c - oy * sn, o[2 * k + 1] = my + ox * sn + oy * c;
	}
	gP(o, 4, ink), gP(q, 4, g);
}
void icon_news_pile(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	news_sheet(10, 62, 78, 26, 0.10, g, ink);                       /* folded papers underneath, askew */
	news_sheet(14, 52, 76, 26, -0.08, g, ink);
	for (int k = 0; k < 3; k++) gL(18, 80 + k * 3, 84, 80 + k * 3, 1, ink);   /* (their stacked edges) */
	news_sheet(8, 12, 80, 60, 0.03, g, ink);                        /* the top one: */
	gL(16, 22, 80, 24, 6, ink);                                     /* the masthead, */
	gL(16, 31, 80, 33, 1.2, ink);
	gL(16, 39, 54, 40, 3.5, ink);                                   /* a headline, */
	gRR(58, 37, 22, 18, 1.5, ink);                                  /* a picture, */
	for (int k = 0; k < 4; k++) gL(16, 47 + k * 5.5, 52, 48 + k * 5.5, 1.4, ink);   /* columns */
	for (int k = 0; k < 2; k++) gL(58, 60 + k * 5, 80, 60.5 + k * 5, 1.4, ink);
}


/* Papers: a detailed arXiv paper with a second sheet behind it */
void icon_papers(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE, col = fb_color && g == WHITE;
	g0(cx, cy, s);
	if (col) draw_ink_begin(228, 222, 210);                         /* warm ivory sheet behind */
	double back[] = {24, 4, 90, 8, 86, 90, 20, 86};                 /* the one behind, askew */
	gP(back, 4, g);
	if (col) draw_tint_end();
	double bo[] = {11, 9, 69, 9, 82, 22, 82, 97, 11, 97};           /* the front: an outline, */
	gP(bo, 5, ink);
	double fr[] = {14, 12, 67, 12, 79, 24, 79, 94, 14, 94};
	gP(fr, 5, g);
	if (col) draw_tint_begin(186, 36, 48);                          /* arXiv crimson dog-ear & title bar */
	double ear[] = {67, 12, 67, 24, 79, 24};                        /* its corner turned down */
	gP(ear, 3, ink);
	gL(26, 20, 58, 20, 3.2, ink);                                   /* the title, */
	if (col) draw_tint_end();
	gL(32, 26, 52, 26, 1.4, ink);                                   /* the authors, */
	for (int k = 0; k < 2; k++) gL(22, 32 + k * 3.5, 71, 32 + k * 3.5, 1.1, ink);   /* the abstract */
	for (int k = 0; k < 7; k++) gL(19, 44 + k * 4.5, 44, 44 + k * 4.5, 1.2, ink);   /* the left column */
	if (col) draw_tint_begin(26, 86, 178);                          /* cobalt integral equation */
	text_box(SERIF_I, s * 0.07, GX(19), GY(74), GS(26), GS(12), CENTRE, ink, "∫ f(x)dx");   /* an equation */
	if (col) draw_tint_end();
	for (int k = 0; k < 2; k++) gL(19, 87 + k * 3.5, 44, 87 + k * 3.5, 1.2, ink);
	gL(50, 43, 50, 64, 1.2, ink), gL(50, 64, 75, 64, 1.2, ink);     /* the right column: a figure, */
	double bars[] = {54, 58, 60, 52, 66, 55, 72, 47};
	if (col) draw_tint_begin(34, 110, 206);                         /* cobalt bars */
	for (int k = 0; k < 4; k++) gL(bars[2 * k], 63, bars[2 * k], bars[2 * k + 1], 3.2, ink);
	if (col) draw_tint_begin(218, 58, 36);                          /* crimson trend line */
	gL(52, 56, 58, 50, 1.2, ink), gL(58, 50, 64, 52, 1.2, ink), gL(64, 52, 74, 44, 1.2, ink);
	if (col) draw_tint_end();
	for (int k = 0; k < 5; k++) gL(50, 70 + k * 4.5, 75, 70 + k * 4.5, 1.2, ink);   /* and text */
}

/* Calendar: a desk calendar, its days (this month's, laid out from its first weekday), today ringed, its last page curling up */
void icon_calendar_page(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE, col = fb_color && g == WHITE;
	g0(cx, cy, s);
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	double page[] = {8, 14, 92, 14, 92, 80, 78, 94, 8, 94};        /* the page, its bottom-right corner turned */
	gP(page, 5, g);
	gRR(8, 14, 84, 22, 6, g);
	if (col) draw_ink_begin(208, 36, 40);                          /* red header band where the month goes */
	gRR(12, 18, 76, 16, 4, col ? WHITE : 0x88);                    /* the header band (blank, no month label) */
	if (col) draw_tint_end();
	for (int k = 0; k < 2; k++) {                                   /* the binder rings, clear of the month */
		double x = k ? 30 : 70;
		gRR(x - 4, 4, 8, 18, 4, ink), gRR(x - 2.5, 5.5, 5, 15, 2.5, g);
	}
	int today = tm.tm_mday, first = (tm.tm_wday - (tm.tm_mday - 1) % 7 + 7) % 7;   /* (weekday of the 1st: column 0 is
		Sunday, so the weeks begin on Sunday) */
	struct tm end = tm;
	end.tm_mon++, end.tm_mday = 0, end.tm_hour = 12, end.tm_isdst = -1;   /* (day 0 of next month: this month's last) */
	mktime(&end);
	for (int d = 1; d <= end.tm_mday; d++) {                        /* the month's days: 7 across, 5 rows */
		int slot = first + d - 1, r = slot / 7, c = slot % 7;
		if (r > 4) break;
		double x = 15 + c * 11.5, y = 45 + r * 10;
		if (x > 72 && y > 78) continue;                             /* (under the curl) */
		if (d == today) {
			if (col) draw_tint_begin(200, 34, 38);
			gD(x, y, 5, ink), gD(x, y, 2.4, g);
			if (col) draw_tint_end();
		} else gRR(x - 3, y - 2.5, 6, 5, 1, ink);
	}
	double curl[] = {92, 80, 78, 94, 80, 82};                       /* the curl */
	gP(curl, 3, ink);
	double fold[] = {78, 94, 80, 82, 92, 80, 84, 86};
	gP(fold, 4, 0x88);
}

/* ---- the tile: two study cards, the front one with a question mark ------------------------------------------------ */
void icon_quizme(double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;
	double w = s * 0.56, h = s * 0.40, r = s * 0.05, t = s * 0.045;
	double bx = cx - w / 2 + s * 0.10, by = cy - h / 2 - s * 0.12;   /* the one behind, up and to the right */
	round_rect(bx, by, w, h, r, g);
	double fx = cx - w / 2 - s * 0.06, fy = cy - h / 2 + s * 0.06;
	round_rect(fx - t, fy - t, w + 2 * t, h + 2 * t, r + t, bg);   /* (a gap around the front one) */
	round_frame(fx, fy, w, h, r, t, g);
	text_box(BOLD, s * 0.22, fx, fy, w, h, CENTRE, g, "?");
}
/* ---- Journal icons (Journal itself is Python; its tile and Dream catcher are drawn in C) ------------------------ */
/* (cyberslate.h) Dream catcher (control center's quick note): a hoop with a star web strung across it and three hanging
 * feathered strands, S across */
void icon_dreamcatcher(double cx, double cy, double s, int g) {
	double r = s * 0.27, hy = cy - s * 0.17, t = s > 40 ? 2.6 : 2;
	disc(cx, hy, r, g);
	disc(cx, hy, r - t, g == BLACK ? WHITE : BLACK);
	double px_[8], py_[8];   /* (eight points round the hoop; each strung to the third on: a star) */
	for (int k = 0; k < 8; k++) px_[k] = cx + (r - t) * cos(k * M_PI / 4 + M_PI / 8), py_[k] = hy + (r - t) * sin(k * M_PI / 4 + M_PI / 8);
	for (int k = 0; k < 8; k++) line(px_[k], py_[k], px_[(k + 3) % 8], py_[(k + 3) % 8], t * 0.55, g);
	disc(cx, hy, r * 0.16, g);
	for (int k = -1; k <= 1; k++) {   /* the strands, the middle one longest, and their feathers */
		double sx = cx + k * r * 0.62, sy = hy + r * (k ? 0.78 : 1) - 1, ey = sy + s * (k ? 0.2 : 0.27);
		line(sx, sy, sx, ey, t * 0.6, g);
		double fw = s * 0.055, fh = s * 0.17;
		double f[] = {sx, ey - 1, sx + fw, ey + fh * 0.45, sx, ey + fh, sx - fw, ey + fh * 0.45};
		polygon(f, 4, g);
	}
}

/* (cyberslate.h) Journal icon (non-tile / light-background variant): a brain at the top with sparkles and dust falling
 * onto a slate whose screen turns them into lines. Drawn on a 0–100 grid; G is the foreground, INK is the background. */
static double js_, jx_, jy_;
#define JX(v) (jx_ + (v) * js_)
#define JY(v) (jy_ + (v) * js_)
static void jD(double x, double y, double r, int g) { disc(JX(x), JY(y), r * js_, g); }
static void jL(double x0, double y0, double x1, double y1, double t, int g) { line(JX(x0), JY(y0), JX(x1), JY(y1), t * js_, g); }
static void jRR(double x, double y, double w, double h, double r, int g) { round_rect(JX(x), JY(y), w * js_, h * js_, r * js_, g); }
static void jSparkle(double x, double y, double r, int g) {   /* a four-pointed star, its sides curved in (Apps' twinkle) */
	double p[32];
	for (int k = 0; k < 16; k++) {
		double a = k * M_PI / 8, rr = k % 4 == 0 ? r : k % 2 ? r * 0.30 : r * 0.17;
		p[2 * k] = JX(x + cos(a) * rr), p[2 * k + 1] = JY(y + sin(a) * rr);
	}
	polygon(p, 16, g);
}
static void jPath(const double *p, int n, double t, int g) {   /* a fold: a line through N points */
	for (int k = 0; k + 1 < n; k++) jL(p[2 * k], p[2 * k + 1], p[2 * k + 2], p[2 * k + 3], t, g), jD(p[2 * k + 2], p[2 * k + 3], t / 2, g);
}
void icon_journal(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	js_ = s / 100, jx_ = cx - s / 2, jy_ = cy - s / 2;
	/* the brain: lobes, then its folds cut in ink */
	static const double LOBE[][3] = {{21, 25, 12}, {31, 13, 12}, {46, 9, 12}, {61, 10, 12}, {75, 17, 12},
					 {80, 29, 10}, {66, 29, 12}, {50, 23, 14}, {33, 30, 11}};
	for (size_t k = 0; k < sizeof(LOBE) / sizeof(LOBE[0]); k++) jD(LOBE[k][0], LOBE[k][1], LOBE[k][2], g);
	static const double F1[] = {14, 23, 21, 18, 26, 22, 23, 29}, F2[] = {28, 8, 35, 13, 32, 19, 39, 23},
			    F3[] = {44, 3, 46, 10, 53, 12, 50, 19, 56, 24}, F4[] = {61, 4, 62, 12, 69, 13, 71, 20},
			    F5[] = {76, 10, 82, 19, 77, 25, 84, 30}, F6[] = {36, 33, 42, 28, 47, 33},
			    F7[] = {57, 31, 62, 26, 68, 31, 73, 29};
	jPath(F1, 4, 2.6, ink), jPath(F2, 4, 2.6, ink), jPath(F3, 5, 2.6, ink), jPath(F4, 4, 2.6, ink);
	jPath(F5, 4, 2.6, ink), jPath(F6, 3, 2.6, ink), jPath(F7, 4, 2.6, ink);
	/* the dust: sparkles and specks falling from it, gathering toward the slate */
	jSparkle(29, 48, 7.5, g), jSparkle(64, 46, 6, g), jSparkle(47, 43, 4.2, g), jSparkle(80, 47, 3.6, g), jSparkle(16, 42, 3, g);
	static const double DUST[][3] = {{22, 40, 1.4}, {39, 47, 1.3}, {55, 41, 1.4}, {73, 41, 1.2}, {86, 40, 1.1},
					 {37, 54, 1.2}, {52, 51, 1.5}, {70, 53, 1.2}, {45, 56, 1}, {60, 56, 1}};
	for (size_t k = 0; k < sizeof(DUST) / sizeof(DUST[0]); k++) jD(DUST[k][0], DUST[k][1], DUST[k][2], g);
	/* the slate: an e-reader, its screen dark; the dust settles on it as a few lines of writing */
	jRR(22, 60, 56, 40, 7, g);
	jRR(28, 65, 44, 30, 2.5, ink);
	jD(40, 69, 1.3, g), jD(51, 68, 1.5, g), jD(60, 70, 1.1, g);   /* (still falling in) */
	jSparkle(65, 72, 3, g);
	static const double LINE[] = {58, 64, 61, 50};   /* (each line's right end: lines from x 33) */
	for (int k = 0; k < 4; k++) jL(33, 76 + k * 5, LINE[k], 76 + k * 5, 1.8, g);
}
/* To-do: three rows, a ticked box and a line each (the last box empty) */
void icon_todo(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	for (int k = 0; k < 3; k++) {
		double y = cy + (k - 1) * s * 0.28, bx = cx - s * 0.34, b = s * 0.18;
		round_rect(bx - b / 2, y - b / 2, b, b, s * 0.03, g);
		if (k < 2) {
			round_rect(bx - b / 2 + s * 0.03, y - b / 2 + s * 0.03, b - s * 0.06, b - s * 0.06, s * 0.02, ink);
			line(bx - b * 0.28, y, bx - b * 0.05, y + b * 0.22, s * 0.035, g);
			line(bx - b * 0.05, y + b * 0.22, bx + b * 0.32, y - b * 0.25, s * 0.035, g);
		} else round_rect(bx - b / 2 + s * 0.03, y - b / 2 + s * 0.03, b - s * 0.06, b - s * 0.06, s * 0.02, ink);
		round_rect(cx - s * 0.14, y - s * 0.035, s * 0.52, s * 0.07, s * 0.035, g);
	}
}
void icon_hotspot(double cx, double cy, double s, int g) {   /* a compass: a ring and a needle */
	ring(cx, cy, s * 0.34, s * 0.05, g);
	double a = 40 * 3.14159265358979 / 180, ux = sin(a), uy = -cos(a), L = s * 0.25, W = s * 0.085;
	double n[] = {cx + ux * L, cy + uy * L, cx - uy * W, cy + ux * W, cx - ux * L, cy - uy * L, cx + uy * W, cy - ux * W};
	polygon(n, 4, g);
	disc(cx, cy, s * 0.035, g == WHITE ? BLACK : WHITE);
}

/* Full-bleed bitmap tile icons loaded from CYBERSLATE_DIR/icons/ (e.g. socrates.png for Debate — David's The Death of
 * Socrates, CC0/Met, cut out onto tile black — academy.png for the Academy, aristotle.png for Logic — Raphael's Plato
 * and Aristotle from The School of Athens, PD — photos.png for Photos). Rendered full bleed and masked to the tile's
 * rounded corners; each icon_* wrapper draws a vector fallback if its PNG is missing. */
/* paint G outside a quarter circle of radius R in the corner (KX, KY) of a square, SX/SY = ±1 its direction out */
static void corner_mask(double kx, double ky, int sx, int sy, double r, int g) {
	double ox = kx - sx * r, oy = ky - sy * r, q[2 * 12];
	int n = 0;   /* (just past the edge, along the arc, past the other edge, the corner) */
	q[n++] = kx + sx, q[n++] = oy;
	for (int k = 0; k <= 8; k++) {
		double a = k * M_PI / 16;
		q[n++] = ox + sx * r * cos(a), q[n++] = oy + sy * r * sin(a);
	}
	q[n++] = ox, q[n++] = ky + sy;
	q[n++] = kx + sx, q[n++] = ky + sy;
	polygon(q, n / 2, g);
}
/* Draw CYBERSLATE_DIR/icons/FILE (cached in slot K) full bleed with the tile's rounded corners; returns 1 if drawn, 0 if
 * missing. Reloads automatically if the file's mtime or tile pixel size changes. */
static int tile_picture(int k, const char *file, double cx, double cy, double s, int g) {
	static Gray pics[4];
	static int tried_ws[4];
	static long tried_mts[4];   /* (the file's time: a new one, deployed while we run, is loaded again) */
#define pic pics[k]
#define tried_w tried_ws[k]
#define tried_mt tried_mts[k]
	double tile = s / 0.78, side = tile;
	char p[600];
	struct stat st;
	if (fb_color) {   /* optional color variant <stem>-color.png beside <stem>.png on color panels */
		size_t fl = strlen(file);
		if (fl > 4 && !strcmp(file + fl - 4, ".png")) {
			snprintf(p, sizeof(p), "%s/icons/%.*s-color.png", cs_dir, (int)(fl - 4), file);
			if (stat(p, &st) != 0) snprintf(p, sizeof(p), "%s/icons/%s", cs_dir, file);
		} else snprintf(p, sizeof(p), "%s/icons/%s", cs_dir, file);
	} else snprintf(p, sizeof(p), "%s/icons/%s", cs_dir, file);
	long mt = stat(p, &st) == 0 ? (long)st.st_mtime : 0;
	if (tried_w != px(side) || tried_mt != mt) {
		gray_free(&pic);
		pic = image_load(p, px(side), px(side));
		tried_w = px(side), tried_mt = mt;
	}
	if (pic.px) {
		int bg = g == WHITE ? BLACK : WHITE;   /* (the tile's colour) */
		image_draw(&pic, (int)lround(X(cx)) - pic.w / 2, (int)lround(Y(cy)) - pic.h / 2);
		for (int c = 0; c < 4; c++) {   /* the tile's rounded corners: the screen's white outside them */
			int sx = c & 1 ? 1 : -1, sy = c & 2 ? 1 : -1;
			corner_mask(cx + sx * tile / 2, cy + sy * tile / 2, sx, sy, tile * 0.24, bg == BLACK ? WHITE : BLACK);
		}
		return 1;
	}
	return 0;
#undef pic
#undef tried_w
#undef tried_mt
}
void icon_socrates(double cx, double cy, double s, int g) {   /* Debate's: Socrates, or (no file) a speech bubble with a ? */
	if (tile_picture(0, "socrates.png", cx, cy, s, g)) return;
	round_frame(cx - s * 0.36, cy - s * 0.30, s * 0.72, s * 0.50, s * 0.12, s * 0.05, g);
	double tl[] = {cx - s * 0.16, cy + s * 0.18, cx - s * 0.26, cy + s * 0.36, cx + s * 0.02, cy + s * 0.18};
	polygon(tl, 3, g);
}
void icon_academy(double cx, double cy, double s, int g) {   /* the Academy: Raphael's Plato with finger raised
	(The School of Athens), or a pediment on three columns if academy.png is missing */
	if (tile_picture(2, "academy.png", cx, cy, s, g)) return;
	double w = s * 0.70, x = cx - w / 2, top = cy - s * 0.30, t = s * 0.05;
	double ped[] = {x - t, top + s * 0.16, cx, top, x + w + t, top + s * 0.16};
	polygon(ped, 3, g);
	for (int c = 0; c < 3; c++) fill_rect(x + t + c * (w - 3 * t) / 2, top + s * 0.20, t * 1.4, s * 0.34, g);
	fill_rect(x - t, cy + s * 0.26, w + 2 * t, t * 1.2, g);
}
void icon_aristotle(double cx, double cy, double s, int g) {   /* Logic: Raphael's Aristotle with hand outstretched
	(The School of Athens), or the three-dot therefore (∴) if aristotle.png is missing */
	if (tile_picture(3, "aristotle.png", cx, cy, s, g)) return;
	disc(cx, cy - s * 0.25, s * 0.13, g);
	disc(cx - s * 0.26, cy + s * 0.22, s * 0.13, g);
	disc(cx + s * 0.26, cy + s * 0.22, s * 0.13, g);
}
void icon_photos(double cx, double cy, double s, int g) {
	if (tile_picture(1, "photos.png", cx, cy, s, g)) return;
	double w = s * 0.74, h = s * 0.58, x = cx - w / 2, y = cy - h / 2, t = s * 0.05;
	round_frame(x, y, w, h, s * 0.05, t, g);
	double b = y + h - t * 1.6;   /* (the ground, inside the frame) */
	double m1[] = {x + t * 1.6, b, x + w * 0.38, y + h * 0.34, x + w * 0.62, b};
	double m2[] = {x + w * 0.44, b, x + w * 0.68, y + h * 0.5, x + w - t * 1.6, b};
	polygon(m1, 3, g), polygon(m2, 3, g);
	disc(x + w * 0.74, y + h * 0.3, s * 0.07, g);
}
