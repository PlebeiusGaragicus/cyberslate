/*
 * app_apps.c — Apps launcher, Settings folder, app registry (C_APPS + discovered Python apps),
 * per-app Settings page (hold a tile), Wordmark picker, and built-in tile icons.
 *
 * First page(s): first-party built-in apps (Experiments folder, then Settings, last).
 * Next page(s): Vibe code followed by vibe-coded apps (outline tiles, never on the first page).
 */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "agentopts.h"
#include "cfg.h"
#include "editor.h"
#include "icons.h"
#include "json.h"
#include "keyboard.h"
#include "player_ui.h"
#include "rossini.h"
#include "settings.h"

/* ---- the apps' own icons (the kapps style: drawn in G on the black tile) ---------------------------------------- */
/* ---- the Basic's own tile drawings (2026-11-07, the user: Kindle "the kid reading under the tree", Storytime "a large
 * open book, with the three ai twinkles and Aa", Read Along "increase the detail on the books", Messages "a speech
 * bubble that looks like a cloud and shh", Agent → "Bot", "an ASCII-shaded robot", Bitcoin "a large slanted B, no
 * circle"). On a 0–100 grid like kapps' icons.c; INK is the tile's colour (holes, page lines). kapps' own icons
 * (icon_kindle, icon_library, icon_bitcoin) stay as they are on the PW2 and the Oasis. ------------------------------ */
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

/* v1 (2026-11-07): a kid reading under a tree, in lines. Kept for going back (the user, 2026-11-11): put its name in
 * APPS_' "kindle" row */
__attribute__((unused)) static void icon_kindle_kid_v1(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gL(4, 91, 96, 91, 4, g);                            /* the ground */
	double trunk[] = {20, 91, 32, 91, 30, 46, 25, 46};
	gP(trunk, 4, g);
	gL(28, 56, 40, 46, 4, g);                           /* a branch */
	gD(26, 28, 19, g), gD(45, 20, 15, g), gD(10, 38, 10, g), gD(42, 38, 11, g), gD(60, 30, 11, g);   /* the leaves */
	gD(57, 61, 8.5, ink), gD(57, 61, 7, g);             /* the head */
	double body[] = {48, 70, 60, 70, 57, 88, 44, 88};
	gP(body, 4, g);
	gL(51, 87, 68, 76, 8, g), gL(68, 76, 76, 89, 7, g);   /* the legs: knees up */
	double bl[] = {58, 62, 69, 66, 69, 77, 58, 73}, br[] = {69, 66, 82, 60, 82, 71, 69, 77};   /* the book, on the knees */
	double bo[] = {56, 59, 69, 63, 84, 57, 85, 73, 69, 80, 55, 75};
	gP(bo, 6, ink), gP(bl, 4, g), gP(br, 4, g);
	gL(61, 67, 67, 69, 1.4, ink), gL(61, 70, 67, 72, 1.4, ink), gL(71, 69, 79, 66, 1.4, ink), gL(71, 72, 79, 69, 1.4, ink);
	gL(54, 74, 61, 72, 4.5, g);                         /* an arm, holding it */
}

/* v2 (2026-11-11, the user: closer to Amazon's mood, "I don't want to steal IP"): our own drawing, v1's layout as a
 * solid silhouette: a reader sitting against the trunk on a low hill, knees up, an e-reader in hand, under a broad
 * canopy of overlapping discs with a few gaps of sky */
static void icon_kindle_kid(double cx, double cy, double s, int g) {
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

/* Storytime (the user, 2026-11-11: "let's go crazy with the storytime app icon!"): a pop-up book: a castle rising out
 * of the open pages (a keep, its roof and flag, two crenellated towers, windows, a door), a dragon over it, a crescent
 * moon, stars, and a trail of sparkle from the pages. (Until then: an open book, "Aa", three twinkles.) */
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
	for (int side = -1; side <= 1; side += 2) book_page(side, g, ink);   /* the open book (the user: "drawn better") */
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

static void icon_readalong(double cx, double cy, double s, int g) {   /* a shelf of books with spines worth reading */
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gL(4, 88, 96, 88, 5, g);                                  /* the shelf */
	gRR(8, 30, 15, 56, 2.5, g);                               /* 1: bands top and bottom, a title plate */
	gL(10, 37, 21, 37, 1.6, ink), gL(10, 40, 21, 40, 1.6, ink), gL(10, 77, 21, 77, 1.6, ink), gL(10, 80, 21, 80, 1.6, ink);
	gRR(11, 48, 9, 16, 1, ink), gRR(12.5, 49.5, 6, 13, 1, g);
	gRR(26, 40, 12, 46, 2.5, g);                              /* 2: an emblem */
	gD(32, 56, 4, ink), gD(32, 56, 2, g);
	gL(28, 72, 36, 72, 1.4, ink), gL(28, 75, 36, 75, 1.4, ink);
	gRR(41, 24, 17, 62, 2.5, g);                              /* 3: tall, ribbed */
	for (int k = 0; k < 3; k++) gL(43, 32 + k * 3.5, 56, 32 + k * 3.5, 1.4, ink);
	gL(45, 46, 54, 46, 2.4, ink), gL(45, 51, 52, 51, 2.4, ink);   /* (its title) */
	for (int k = 0; k < 3; k++) gL(43, 73 + k * 3.5, 56, 73 + k * 3.5, 1.4, ink);
	gRR(61, 36, 11, 50, 2.5, g);                              /* 4: one band */
	gL(63, 44, 70, 44, 3, ink);
	double tilt[] = {74, 40, 85, 36, 97, 82, 86, 86};          /* 5: leaning */
	gP(tilt, 4, g);
	gL(79, 47, 87, 44, 1.6, ink), gL(88, 76, 95, 73.5, 1.6, ink);
	gRR(6, 20, 28, 8, 2, g), gL(9, 24, 31, 24, 1.2, ink);     /* a book lying on top of 1 and 2 */
}

/* Audiobooks: a cassette, "Audiobook" written on its label in marker (2026-11-08 17:33, the user: "update the
 * audiobooks icon to be a cassette as well", as the library's tapes; 17:43 "make it say Audiobook in small marker-like
 * writing"; headphones over an open book before) */
static void icon_audiobooks(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gRR(1, 18, 98, 66, 8, g);                                          /* the shell */
	gRR(8, 24, 84, 41, 4, ink), gRR(10.5, 26.5, 79, 36, 3, g);         /* the label, a line around it */
	{   /* as large as the label takes, rising a little: each letter upright on a sloped line (MARKER: text.c) */
		const char *w = "Audiobook";
		double pt = 12;
		while (pt > 2 && (text_w(MARKER, pt, w) > GS(68) || cap_h(MARKER, pt) > GS(11))) pt -= 0.25;
		double tw = text_w(MARKER, pt, w), x0 = GX(50) - tw / 2, top = GY(39.5) - ascent(MARKER, pt);
		char pre[16], one[2] = {0, 0};
		for (int i = 0; w[i]; i++) {
			memcpy(pre, w, (size_t)i), pre[i] = 0, one[0] = w[i];
			double dx = text_w(MARKER, pt, pre);
			text(MARKER, pt, x0 + dx, top - (dx - tw / 2) * 0.06, ink, one);
		}
	}
	gRR(26, 44, 48, 15, 4, ink);                                       /* the window */
	for (int k = 0; k < 2; k++) gD(k ? 63 : 37, 51.5, 5.6, g), gD(k ? 63 : 37, 51.5, 2.4, ink);   /* the reels' hubs */
	gL(21, 84, 27, 71, 2.6, ink), gL(27, 71, 73, 71, 2.6, ink), gL(73, 71, 79, 84, 2.6, ink);   /* the head opening */
	gD(38, 78, 2.6, ink), gD(62, 78, 2.6, ink);
	gD(6, 78, 1.8, ink), gD(94, 78, 1.8, ink);                         /* screws */
}

/* Podcasts: a person in headphones speaking into a studio microphone on a boom arm (2026-11-08 17:33, the user: "an
 * avatar of a human speaking into a professional mic"; 17:45 "make the person larger"; a microphone's head sending out
 * waves before) */
/* Podcasts (the user, 2026-11-11: "make the podcasts icon better too"; a person in headphones at a boom mic until
 * then): a studio condenser mic on the air: its capsule with a mesh grille and a band, in a yoke on a stand, two
 * waves going out each side */
static void icon_podcasts(double cx, double cy, double s, int g) {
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

/* Bitchat: a speech bubble holding a little mesh, three people in reach of each other (2026-11-08) */
void icon_bitchat(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gRR(3, 8, 94, 68, 18, g);                                          /* the bubble */
	double tail[] = {18, 68, 40, 68, 10, 95};
	gP(tail, 3, g);
	gL(28, 56, 50, 26, 3.4, ink), gL(50, 26, 72, 56, 3.4, ink), gL(28, 56, 72, 56, 3.4, ink);   /* the mesh */
	gD(28, 56, 7.5, ink), gD(50, 26, 7.5, ink), gD(72, 56, 7.5, ink);
}

/* Messages (2026-11-11: White Noise and Bitchat in one tile): two speech bubbles, one answering the other: "What's",
 * "up?" (the user, 2026-11-11; typing dots before), both words the same size, as big as "What's" fits, each bubble
 * sized to its word ("the size of both words to be the same so the bubbles fit them well") */
void icon_messages(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	const char *A = "What's", *B = "up?";
	double pt = 10, wa = text_w(BOLD, pt, A) / gs_, cap = cap_h(BOLD, pt) / gs_;
	double k = fmin(74 / wa, 21 / cap);   /* (icon units: the widest word in the tile, the cap at most 21) */
	pt *= k, wa *= k, cap *= k;
	double wb = text_w(BOLD, pt, B) / gs_, bh = cap + 19, r = bh / 2.4;
	double y1 = (100 - (2 * bh + 1 + 13)) / 2;                         /* (the pair, its tails too, centred) */
	double w1 = wa + 18, x1 = 1;                                       /* the first, top left */
	gRR(x1, y1, w1, bh, r, g);
	double t1[] = {x1 + 12, y1 + bh - 4, x1 + 28, y1 + bh - 4, x1 + 6, y1 + bh + 14};
	gP(t1, 3, g);
	double w2 = wb + 22, x2 = 99 - w2, y2 = y1 + bh + 1;               /* the answer, below right, a gap round it */
	gRR(x2 - 4, y2 - 4, w2 + 8, bh + 8, r + 4, ink), gRR(x2, y2, w2, bh, r, g);
	double t2[] = {x2 + w2 - 26, y2 + bh - 4, x2 + w2 - 10, y2 + bh - 4, x2 + w2 - 3, y2 + bh + 13};
	gP(t2, 3, g);
	text_box(BOLD, pt, GX(x1), GY(y1), GS(w1), GS(bh), CENTRE, ink, A);
	text_box(BOLD, pt, GX(x2), GY(y2), GS(w2), GS(bh), CENTRE, ink, B);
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

/* Journal v1: a page of handwriting and a pen (the user, 2026-11-07: "real scribbled cursive"; until 2026-11-11 drawn as
 * trochoid loops, then the words themselves in a script face). Since 2026-11-13 Journal's tile is app_journal.c's
 * icon_journal (a brain, magic dust, a slate); this one kept for going back: put its name in APPS_' "journal" row */
/* a pencil from its point (TX, TY) to its eraser's end (EX, EY), W wide, in icon units (the user, 2026-11-11: "make the
 * pencil look better"): graphite, the sharpened wood, a faceted body, the metal band, the eraser; outlined in INK so it
 * reads over the page and over the tile */
static void pencil(double tx, double ty, double ex, double ey, double w, int g, int ink) {
	double L = hypot(ex - tx, ey - ty), dx = (ex - tx) / L, dy = (ey - ty) / L, nx = -dy, ny = dx, h = w / 2, o = 1.8;
#define PU(u, v) tx + dx * (u) + nx * (v), ty + dy * (u) + ny * (v)
	double cone = L * 0.22, band0 = L * 0.78, band1 = L * 0.87;
	double out[] = {PU(-o * 1.4, 0), PU(cone, h + o), PU(L - 2, h + o), PU(L + o, h - 2), PU(L + o, -h + 2), PU(L - 2, -h - o),
			PU(cone, -h - o)};
	gP(out, 7, ink);                                                        /* the outline */
	double wood[] = {PU(0, 0), PU(cone, h), PU(cone, -h)};
	gP(wood, 3, 0xD8);                                                      /* the sharpened wood */
	double lead[] = {PU(0, 0), PU(cone * 0.38, h * 0.38), PU(cone * 0.38, -h * 0.38)};
	gP(lead, 3, ink);                                                       /* the graphite */
	double body[] = {PU(cone, h), PU(band0, h), PU(band0, -h), PU(cone, -h)};
	gP(body, 4, g);                                                         /* the body */
	for (int k = -1; k <= 1; k += 2)                                        /* its facets */
		gL(PU(cone + 2.5, k * h / 3), PU(band0, k * h / 3), 0.9, 0x88);
	for (int k = 0; k < 3; k++) {                                           /* the scalloped edge of the wood */
		double v0 = -h + k * w / 3, v1 = v0 + w / 3;
		double sc[] = {PU(cone, v0), PU(cone + 2.2, (v0 + v1) / 2), PU(cone, v1)};
		gP(sc, 3, g);
	}
	double band[] = {PU(band0, h), PU(band1, h), PU(band1, -h), PU(band0, -h)};
	gP(band, 4, 0xA8);                                                      /* the metal band, ridged */
	for (int k = 1; k <= 2; k++) gL(PU(band0 + k * (band1 - band0) / 3, h), PU(band0 + k * (band1 - band0) / 3, -h), 0.9, ink);
	double rub[] = {PU(band1, h), PU(L - 2, h), PU(L, h - 2), PU(L, -h + 2), PU(L - 2, -h), PU(band1, -h)};
	gP(rub, 6, 0xD0);                                                       /* the eraser */
#undef PU
}
__attribute__((unused)) static void icon_journal_v1(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	double pg[] = {8, 10, 78, 6, 84, 90, 14, 94};                   /* the page, a little askew */
	gP(pg, 4, g);
	for (int k = 0; k < 4; k++) gL(17, 34 + k * 20, 78, 31 + k * 20, 0.8, 0x88);   /* (its ruled lines, grey) */
	/* the writing: "Here's to the crazy ones..." in a small hand on the rules, more texture than text (the user,
	 * 2026-11-11: "in small cursive. I don't want it to be legible as much as there instead of our coarse scribbles";
	 * text.c's SCRIPT, Allura) */
	static const char *L[3] = {"Here's to", "the crazy", "ones..."};
	double wmax = 0;
	for (int k = 0; k < 3; k++) wmax = fmax(wmax, text_w(SCRIPT, 10, L[k]));
	double pt = wmax > 0 ? 10 * GS(54) / wmax : 10, a0 = ascent(SCRIPT, 10);
	if (a0 > 0 && 10 * GS(17) / a0 < pt) pt = 10 * GS(17) / a0;   /* (its tall letters under the line above) */
	int was = text_bold;
	text_bold = 3;   /* (bolder and darker: the user, 2026-11-11) */
	for (int k = 0; k < 3; k++) text(SCRIPT, pt, GX(19), GY(32.5 + k * 20) - ascent(SCRIPT, pt), ink, L[k]);
	text_bold = was;
	pencil(60, 84, 96, 30, 10, g, ink);   /* (writing: its point on the page) */
}

/* Journal v3, the CyberSlate's tile since 2026-11-14 (the user: "It looks great with the brain and the sprinkles.. but
 * let's make the tablet look like a paper, slanting to the left with small cursive writing on it "Here's to the crazy
 * ones" (will be too small to read) and a pen. The brain sprinkles are flowing onto the page"; then, of eight drawn:
 * the brain as big as before, a little right of the middle, the paper large and past the tile's bottom, the pen
 * standing up from its first line, "Option A … put a few more sparkles"). app_journal.c's icon_journal (the brain
 * over a slate) stays Bitchit's: its status panel draws it black on white, with no tile. */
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
	set_clip((Rect){0, 0, W, H});
	text(f, pt, (pad - OX) / U, (pad - OY) / U, WHITE, s);
	set_clip(was);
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
			unsigned char *p = fb + (size_t)yy * stride + xx;
			int d = inv_gray ? 255 - *p : *p, nv = al >= 255 ? col : d + ((col - d) * al + 127) / 255;
			*p = (unsigned char)(inv_gray ? 255 - nv : nv);
		}
	}
	free(m);
}
/* the page: a sheet turned DEG, W x H, a corner folded, faint rules and the words in Allura on them */
static void jpaper(double cx, double cy, double w, double h, double deg, int rules, int g, int ink) {
	pg0(cx, cy, deg);
	double hw = w / 2, hh = h / 2, ear = w * 0.16, o = 1.6;
	double out[] = {-hw - o, -hh - o, hw + o, -hh - o, hw + o, hh - ear, hw - ear, hh + o, -hw - o, hh + o};
	pgP(out, 5, ink);   /* (an edge in the tile's colour where it lies over the pen or the dust) */
	double pg[] = {-hw, -hh, hw, -hh, hw, hh - ear, hw - ear, hh, -hw, hh};
	pgP(pg, 5, g);
	double fold[] = {hw, hh - ear, hw - ear * 0.9, hh - ear * 0.9, hw - ear, hh};
	pgP(fold, 3, 0xA0);   /* the folded corner */
	static const char *L[4] = {"Here's to the crazy", "ones. The misfits.", "The rebels. The", "troublemakers..."};
	int n = h > w * 0.9 ? 4 : 3;
	double lh = (h - h * 0.24) / n, x0 = -hw + w * 0.1, top = -hh + h * 0.14;
	if (rules)
		for (int k = 0; k < n; k++) pgL(x0 - w * 0.03, top + lh * (k + 1), hw - w * 0.08, top + lh * (k + 1), 0.7, 0xA8);
	double wmax = 0;
	for (int k = 0; k < n; k++) wmax = fmax(wmax, text_w(SCRIPT, 10, L[k]));
	double pt = wmax > 0 ? 10 * GS(w * 0.8) / wmax : 10, a0 = ascent(SCRIPT, 10);
	if (a0 > 0 && 10 * GS(lh * 0.95) / a0 < pt) pt = 10 * GS(lh * 0.95) / a0;
	int was = text_bold;
	text_bold = 1;
	for (int k = 0; k < n; k++) pg_text(SCRIPT, pt, x0, top + lh * (k + 1) - ascent(SCRIPT, pt) / gs_ - 0.6, ink, L[k]);
	text_bold = was;
}
/* a fountain pen from its nib's point (TX, TY) to its end (EX, EY), W wide: the nib (its slit, its hole), the grip,
 * the barrel, a band, the clip; outlined in INK so it reads over the page and over the tile */
static void jpen(double tx, double ty, double ex, double ey, double w, int g, int ink) {
	double L = hypot(ex - tx, ey - ty), dx = (ex - tx) / L, dy = (ey - ty) / L, nx = -dy, ny = dx, h = w / 2, o = 1.6;
#define PU(u, v) tx + dx * (u) + nx * (v), ty + dy * (u) + ny * (v)
	double nib = L * 0.2, grip = L * 0.3;
	double out[] = {PU(-o * 1.5, 0), PU(nib, h * 0.75 + o), PU(grip, h * 0.8 + o), PU(grip + 1, h + o), PU(L - h, h + o),
			PU(L + o, 0), PU(L - h, -h - o), PU(grip + 1, -h - o), PU(grip, -h * 0.8 - o), PU(nib, -h * 0.75 - o)};
	gP(out, 10, ink);
	double nb[] = {PU(0, 0), PU(nib * 0.55, h * 0.5), PU(nib, h * 0.75), PU(nib, -h * 0.75), PU(nib * 0.55, -h * 0.5)};
	gP(nb, 5, g);                                                            /* the nib */
	gL(PU(0.5, 0), PU(nib * 0.7, 0), 0.8, ink);                              /* its slit */
	gD(PU(nib * 0.72, 0), w * 0.09, ink);                                    /* its hole */
	double gr[] = {PU(nib + 0.6, h * 0.75), PU(grip, h * 0.8), PU(grip, -h * 0.8), PU(nib + 0.6, -h * 0.75)};
	gP(gr, 4, 0x80);                                                         /* the grip */
	double br[] = {PU(grip + 1, h), PU(L - h, h), PU(L, 0), PU(L - h, -h), PU(grip + 1, -h)};
	gP(br, 5, g);                                                            /* the barrel */
	gL(PU(L * 0.62, h), PU(L * 0.62, -h), 1.1, ink);                         /* the cap's band */
	gL(PU(L * 0.68, -h * 0.35), PU(L * 0.93, -h * 0.35), w * 0.18, 0x80);    /* the clip */
#undef PU
}
/* the brain of icon_journal (app_journal.c), its middle at (X, Y), K its size there (1: 9–92 across) */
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
 * pen standing up from its first line (WHITE on Apps' black tile; anything else: app_journal.c's icon_journal) */
static void icon_journal_paper(double cx, double cy, double s, int g) {
	if (g != WHITE) { icon_journal(cx, cy, s, g); return; }
	int ink = BLACK;
	g0(cx, cy, s);
	jtile_begin();
	jbrain(58, 15, 0.92, g, ink);
	static const double D[][3] = {{44, 46, 1.4}, {36, 50, 5.4}, {52, 51, 1.2}, {26, 46, 1.3}, {60, 47, 2.6}, {18, 52, 2.8},
				      {30, 56, 1.2}, {46, 57, 2.2}, {12, 46, 1}, {22, 60, 1}, {68, 50, 1}, {40, 62, 1},
				      {8, 58, 2.4}, {28, 41, 2.2}, {53, 41, 1.2}, {16, 40, 1.1}, {54, 61, 1.2}, {33, 65, 1.1},
				      {5, 50, 1}, {42, 39, 1}, {24, 66, 2}, {62, 57, 1}};
	jdust(D, 22, g);
	jpaper(42, 95, 68, 64, -12, 1, g, ink);
	sparkle(PGX(-18, -24), PGY(-18, -24), 2.8, 0x90), sparkle(PGX(-2, -27), PGY(-2, -27), 1.9, 0x90);   /* (landed) */
	sparkle(PGX(-28, -27), PGY(-28, -27), 1.6, 0x90), jD_grey(PGX(-10, -27.5), PGY(-10, -27.5));
	jpen_at(68, 64, 1, 0.7, 95, 42, 8.5, g, ink);
	jtile_end();
}

/* Eyeball: a cybernetic eye, a ruler down its left side (the user, 2026-11-07) */
static void icon_cyber_eye(double cx, double cy, double s, int g) {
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

/* News: a pile of newspapers (the user, 2026-11-07) */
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
static void icon_news_pile(double cx, double cy, double s, int g) {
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


/* Papers: an arXiv paper, a second behind it (the user, 2026-11-07: "a bit more detailed") */
static void icon_papers(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	double back[] = {24, 4, 90, 8, 86, 90, 20, 86};                 /* the one behind, askew */
	gP(back, 4, g);
	double bo[] = {11, 9, 69, 9, 82, 22, 82, 97, 11, 97};           /* the front: an outline, */
	gP(bo, 5, ink);
	double fr[] = {14, 12, 67, 12, 79, 24, 79, 94, 14, 94};
	gP(fr, 5, g);
	double ear[] = {67, 12, 67, 24, 79, 24};                        /* its corner turned down */
	gP(ear, 3, ink);
	gL(26, 20, 58, 20, 3.2, ink);                                   /* the title, the authors, */
	gL(32, 26, 52, 26, 1.4, ink);
	for (int k = 0; k < 2; k++) gL(22, 32 + k * 3.5, 71, 32 + k * 3.5, 1.1, ink);   /* the abstract */
	for (int k = 0; k < 7; k++) gL(19, 44 + k * 4.5, 44, 44 + k * 4.5, 1.2, ink);   /* the left column */
	text_box(SERIF_I, s * 0.07, GX(19), GY(74), GS(26), GS(12), CENTRE, ink, "∫ f(x)dx");   /* an equation */
	for (int k = 0; k < 2; k++) gL(19, 87 + k * 3.5, 44, 87 + k * 3.5, 1.2, ink);
	gL(50, 43, 50, 64, 1.2, ink), gL(50, 64, 75, 64, 1.2, ink);     /* the right column: a figure, */
	double bars[] = {54, 58, 60, 52, 66, 55, 72, 47};
	for (int k = 0; k < 4; k++) gL(bars[2 * k], 63, bars[2 * k], bars[2 * k + 1], 3.2, ink);
	gL(52, 56, 58, 50, 1.2, ink), gL(58, 50, 64, 52, 1.2, ink), gL(64, 52, 74, 44, 1.2, ink);
	for (int k = 0; k < 5; k++) gL(50, 70 + k * 4.5, 75, 70 + k * 4.5, 1.2, ink);   /* and text */
}

/* Calendar: a desk calendar, its days (this month's, laid out from its first weekday), today ringed, its last page curling up */
static void icon_calendar_page(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	double page[] = {8, 14, 92, 14, 92, 80, 78, 94, 8, 94};        /* the page, its bottom-right corner turned */
	gP(page, 5, g);
	gRR(8, 14, 84, 22, 6, g);
	gRR(12, 18, 76, 16, 4, 0x88);                                   /* the header band (no month: the user) */
	for (int k = 0; k < 2; k++) {                                   /* the binder rings, clear of the month */
		double x = k ? 30 : 70;
		gRR(x - 4, 4, 8, 18, 4, ink), gRR(x - 2.5, 5.5, 5, 15, 2.5, g);
	}
	int today = tm.tm_mday, first = (tm.tm_wday - (tm.tm_mday - 1) % 7 + 7) % 7;   /* (weekday of the 1st: column 0 is
		Sunday, so the weeks begin on Sunday) */
	struct tm end = tm;
	end.tm_mon++, end.tm_mday = 0, end.tm_hour = 12, end.tm_isdst = -1;   /* (day 0 of next month: this month's last) */
	mktime(&end);
	for (int d = 1; d <= end.tm_mday; d++) {                        /* the month's days: 7 across, 5 rows (it drew 31 in
									 * every month until 2026-11-30, ticket #119's picture) */
		int slot = first + d - 1, r = slot / 7, c = slot % 7;
		if (r > 4) break;
		double x = 15 + c * 11.5, y = 45 + r * 10;
		if (x > 72 && y > 78) continue;                             /* (under the curl) */
		if (d == today) gD(x, y, 5, ink), gD(x, y, 2.4, g);
		else gRR(x - 3, y - 2.5, 6, 5, 1, ink);
	}
	double curl[] = {92, 80, 78, 94, 80, 82};                       /* the curl */
	gP(curl, 3, ink);
	double fold[] = {78, 94, 80, 82, 92, 80, 84, 86};
	gP(fold, 4, 0x88);
}

/* To-do: three rows, a ticked box and a line each (the last box empty) */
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
/* ---- the Journal's drawings (journal_store.c's until 2026-11-29: Journal is Python, its tile and Dream catcher C's) */
/* (rossini.h) Dream catcher (the control center's quick note; the user, 2026-11-12: "A mind filter you pull thru the
 * waters of your mind. A net"): a hoop, a web strung across it, three strands hanging with a feather each. S across */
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

/* (rossini.h) Journal's tile (2026-11-13, the user: "something a little more magical, perhaps some kind of brain image
 * with magic flowing onto a journal/slate - no pencil, perhaps looks more like a magical kindle that filters the magic
 * dust coming off the brain"; a page of handwriting and a pencil before, app_apps.c icon_journal_v1): a brain at the
 * top, sparkles and dust falling from it into a slate whose screen turns them into lines. On a 0–100 grid as Apps'
 * tiles; G the drawing, INK the tile's colour (holes, the screen) */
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
	/* the slate: a Kindle, its screen dark; the dust settles on it as a few lines of writing */
	jRR(22, 60, 56, 40, 7, g);
	jRR(28, 65, 44, 30, 2.5, ink);
	jD(40, 69, 1.3, g), jD(51, 68, 1.5, g), jD(60, 70, 1.1, g);   /* (still falling in) */
	jSparkle(65, 72, 3, g);
	static const double LINE[] = {58, 64, 61, 50};   /* (each line's right end: lines from x 33) */
	for (int k = 0; k < 4; k++) jL(33, 76 + k * 5, LINE[k], 76 + k * 5, 1.8, g);
}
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
static void icon_hotspot(double cx, double cy, double s, int g) {   /* (2026-11-10) a compass: a ring, a needle */
	ring(cx, cy, s * 0.34, s * 0.05, g);
	double a = 40 * 3.14159265358979 / 180, ux = sin(a), uy = -cos(a), L = s * 0.25, W = s * 0.085;
	double n[] = {cx + ux * L, cy + uy * L, cx - uy * W, cy + ux * W, cx - ux * L, cy - uy * L, cx + uy * W, cy - ux * W};
	polygon(n, 4, g);
	disc(cx, cy, s * 0.035, g == WHITE ? BLACK : WHITE);
}

/* Photos (the user, 2026-11-11: "a famous painting … something iconic like an oil painting depicting greek or roman
 * government"; Maccari's Cicero until 17:30, then from twelve Greek/Roman candidates, rossini/icons/candidates/: "I like
 * 6 but if it's more focused and zoomed on the person"): David's The Death of Socrates (1787; the Met's photo, CC0,
 * Wikimedia Commons), Socrates himself, finger raised, head and shoulders: KAPPS_DIR/icons/socrates.png
 * (rossini/icons/, 124x124 grey = the tile on this panel, contrast raised for its 16 greys): the painting IS the tile,
 * full bleed, its corners the tile's (with a black edge round it the shape looked off). Since 2026-11-14 (vibe code
 * ticket #19: "socratese's background is flat black instead of the textured rock") Socrates alone, cut out of the wall
 * (by colour: the wall is one grey-green), on black: the tile's own black, as the other apps' tiles.
 * Missing: the print below (a mountain, the sun over it, 2026-11-09). */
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
/* a tile that is a picture (KAPPS_DIR/icons/FILE, kept as slot K): drawn full bleed with the tile's corners, 1; no
 * such file: 0. Socrates is Debate's since 2026-11-30 (the user: "We'll use the app icon currently used for 'Photos'
 * and make a new photos app icon"); Photos' is icons/photos.png (Hokusai's Great Wave as a tilted polaroid, once the
 * user has picked one of tools/make-photos-icon.py's candidates), the drawn print until then */
static int tile_picture(int k, const char *file, double cx, double cy, double s, int g) {
	static Gray pics[3];
	static int tried_ws[3];
	static long tried_mts[3];   /* (the file's time: a new one, deployed while we run, is loaded again) */
#define pic pics[k]
#define tried_w tried_ws[k]
#define tried_mt tried_mts[k]
	double tile = s / 0.78, side = tile;
	char p[600];
	struct stat st;
	snprintf(p, sizeof(p), "%s/icons/%s", kapps_dir, file);
	long mt = stat(p, &st) == 0 ? (long)st.st_mtime : 0;
	if (tried_w != px(side) || tried_mt != mt) {
		gray_free(&pic);
		pic = image_load(p, px(side), px(side));
		tried_w = px(side), tried_mt = mt;
	}
	if (pic.px) {
		int bg = g == WHITE ? BLACK : WHITE;   /* (the tile's colour) */
		image_draw(&pic, px(cx) - pic.w / 2, px(cy) - pic.h / 2);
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
void icon_academy(double cx, double cy, double s, int g) {   /* the Academy's (Plato's app): Raphael's Plato, finger
	raised (The School of Athens; the user, 2026-12-08: "a new image for the Academy app … a famous depiction"), or (no
	file) a pediment on three columns */
	if (tile_picture(2, "academy.png", cx, cy, s, g)) return;
	double w = s * 0.70, x = cx - w / 2, top = cy - s * 0.30, t = s * 0.05;
	double ped[] = {x - t, top + s * 0.16, cx, top, x + w + t, top + s * 0.16};
	polygon(ped, 3, g);
	for (int c = 0; c < 3; c++) fill_rect(x + t + c * (w - 3 * t) / 2, top + s * 0.20, t * 1.4, s * 0.34, g);
	fill_rect(x - t, cy + s * 0.26, w + 2 * t, t * 1.2, g);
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

/* the C apps: in Apps (util 0) in this order, then the Utilities folder's (util 1; Experiments' are util 2). The Python apps have no row here:
 * each is found in its folder and put among these by its app.json (apps_build, below). The order is the user's
 * (2026-12-08, four to a row; 2026-12-09 from Papers): Kindle · Agent · Calendar · Journal / Read Along · Storytime ·
 * Podcasts · Audiobooks / Papers · Debate · Academy · Logic / Math · Images · Messages · Experiments / Settings (Logic
 * added 2026-12-11, a 17th tile: Settings alone on the fifth row until the user orders them anew; the Python
 * ones: their app.json's "after", a chain: Debate after Papers … Logic after Academy, Math after Logic, Images after Math; Experiments a folder, util 2: Cashu, Talk, Pray, Music, the user, 2026-12-08, moved before Settings 2026-12-10). Those are
 * the first-party apps, built in, which the slate can't change: Apps' first page(s). The Vibe code app and the
 * vibe-coded apps after it start a page of their own (apps_slots; the user, 2026-12-02). */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"   /* (most rows have no tick or online: NULL) */
static const RApp C_APPS[] = {
	{"kindle", "Kindle", "Kindle", icon_kindle_kid, 0, NULL, 0},
	{"chat", "Agent", "Ask anything", icon_agent, 0, &agent_home_screen, 1, NULL, agent_online_changed, .settings = agent_settings, .settings_tap = agent_settings_tap},
	{"reader", "Read Along", "Books read to you", icon_readalong, 0, &books_screen, 0},
	{"storytime", "Storytime", "Endless new adventures", icon_storytime, 0, &storytime_screen, 1, .settings = storytime_settings, .settings_tap = storytime_settings_tap},
	{"podcasts", "Podcasts", "Listen to the world", icon_podcasts, 0, &podcasts_screen, 0, podcasts_bg_tick, .settings = podcasts_settings, .settings_tap = podcasts_settings_tap},
	{"audiobooks", "Audiobooks", "Remember cassette tapes?", icon_audiobooks, 0, &audiobooks_screen, 0, .settings = audiobooks_settings, .settings_tap = audiobooks_settings_tap},
	{"papers", "Papers", "the latest arXiv papers", icon_papers, 0, &papers_screen, 1, .settings = papers_settings, .settings_tap = papers_settings_tap},
	{"messages", "Messages", "White Noise or Bitchat", icon_messages, 0, &messages_pick_screen, 0, .settings = messages_settings, .settings_tap = messages_settings_tap},
	{"butler", "Voice mode", "Talk with the Agent", icon_agent_call, -1, &agent_call_screen, 1},
	{"experiments", "Experiments", "Cashu, Talk, Pray, Music", icon_experiments, 0, NULL, 0},   /* (a folder: util 2; the user, 2026-12-08; before Settings, 2026-12-10) */
	{"utilities", "Settings", "Wi-Fi, SSH and more!", icon_utilities, 0, NULL, 0},
	/* Vibe-coded C apps placed after Settings on page 2 until ported to Python */
	{"pinknoise", "Pink Noise", "Rain, fire, waves… mixed", icon_pinknoise, 0, &pinknoise_screen, 0, pinknoise_tick, .vibe = 1},
	{"hotspot", "Hotspot Hunt", "Which way is the router?", icon_hotspot, 0, &hotspot_screen, 0, .vibe = 1},
	/* Settings folder (util = 1) */
	{"wifi", "Wi-Fi", "Networks, on and off", icon_wifi_tile, 1, &wifinets_screen, 0},
	{"ssh", "SSH", "Log in remotely", icon_ssh, 1, &ssh_screen, 0},
	{"bluetooth", "Bluetooth", "Headphones or keyboards", icon_bluetooth, 1, &bluetooth_screen, 0, .settings = voice_settings, .settings_tap = voice_settings_tap},
	{"screensaver", "Screensaver", "Kindle's sleep mode", icon_screensaver, 1, &screensaver_screen, 0},
	{"sync", "Sync", "Updates while asleep", icon_sync, 1, &sync_screen, 0},
	{"startup", "Start up", "Turn on into Apps or Kindle", icon_startup, 1, &startup_screen, 0},
	{"button", "Button", "What the power button does", icon_button, 1, &button_screen, 0},
	{"power", "Power", "Sleep, Boondocking, radios", icon_power, 1, &power_screen, 0},
	{"battery", "Battery", "Track use over time", icon_battery_tile, 1, &battery_screen, 0},
	{"keyboard", "Keyboard", "Key style, swipe typing", icon_keyboard_tile, 1, &keyboard_screen, 0},
	{"unlock", "Unlock", "Slide, pattern or none", icon_unlock, 1, &unlock_screen, 0},
	{"nightshift", "Night Shift", "Dark mode at night", icon_nightshift, 1, &nightshift_screen, 0},
	{"vibecode", "Tickets", "Tell the agent what to change", icon_tickets, 1, &tickets_screen, 0},
	{"webconfig", "Web Config", "direct-connect to config", icon_webconfig, 1, &webconfig_screen, 0},
	{"providers", "Providers", "Your AI server", icon_providers, 1, &providers_screen, 0},
	{"piggyback", "Piggyback", "Your phone's internet, no hotspot", icon_piggyback, 1, &piggyback_screen, 0},
	{"localsend", "LocalSend", "Files from your phone, no cable", icon_localsend, 1, &localsend_app_screen, 0},
	{"wordmark", "Wordmark", "CYBERSLATE's lettering", icon_wordmark, 1, &wordmark_screen, 0},
	{"hidden", "Hidden apps", "Apps you don't use, off", icon_hidden, 1, &hidden_screen, 0},
	{"about", "About", "This build and this Kindle", icon_about, 1, &about_screen, 0},
	{"cover", "Cover", "A sleep cover, or none", icon_cover, 1, &cover_screen, 0},
	/* Tileless routes (opened by CLI, deep link, or another app) */
	{"apps", "Apps", "", NULL, -1, &apps_screen, 0},
	{"whitenoise", "White Noise", "", NULL, -1, &whitenoise_screen, 1},
	{"bitchat", "Bitchat", "", NULL, -1, &bitchat_screen, 0},
	{"news", "News", "", NULL, -1, &news_screen, 0},
	{"day", "", "", NULL, -1, NULL, 1},
	{"tomorrow", "", "", NULL, -1, NULL, 1},
	{"example", "Tally", "The example app", icon_example, -1, &example_screen, 0, .settings = example_settings, .settings_tap = example_settings_tap},
};
#pragma GCC diagnostic pop
#define NC_APPS (int)(sizeof(C_APPS) / sizeof(C_APPS[0]))

/* ---- the table Apps works from: the C rows, and a row for each Python app found (pyapp.c: its folder, its app.json) --
 * A Python app's tile goes after the app its manifest names ("after": a C app or another Python one, of its own kind:
 * a vibe-coded app is never among the core ones, nor a core one among those), else at the end of its kind: a core app
 * before Cashu's stub and Settings, a vibe-coded one the last of all. "last": 1 (the Vibe code app): just after
 * Settings, the first of the vibe-coded apps' page. A C row of the same id stands instead (the To-do: Calendar's tab).
 * Built at the first ask and again when Apps comes to the front (apps_refresh): a folder copied to the Kindle is an app
 * at the next look at Apps, with no build */
#define APPS_MAX 96   /* (their hots: HOT_APP0 + the row) */
static RApp APPS_[APPS_MAX];
static int napps, apps_built = -1;   /* (pyapp_scans() as the table was built) */
/* the system's glyphs an app.json may name ("icon": "book"); its own shapes: icon_ops_draw */
static const struct { const char *name; void (*fn)(double cx, double cy, double s, int g); } GLYPHS[] = {
	{"cards", icon_quizme}, {"journal", icon_journal_paper}, {"picture", icon_photos}, {"socrates", icon_socrates}, {"academy", icon_academy}, {"bitcoin", icon_bitcoin_b},
	{"eye", icon_cyber_eye}, {"checklist", icon_todo}, {"book", icon_readalong}, {"robot", icon_robot}, {"agent", icon_agent},
	{"calendar", icon_calendar_page}, {"newspapers", icon_news_pile}, {"papers", icon_papers}, {"podcast", icon_podcasts},
	{"cassette", icon_audiobooks}, {"storybook", icon_storytime}, {"dreamcatcher", icon_dreamcatcher}, {"compass", icon_hotspot},
	{"cashu", icon_wallet_stub},
};
static int apps_find(const char *id) {
	for (int i = 0; i < napps; i++)
		if (!strcmp(APPS_[i].id, id)) return i;
	return -1;
}
static void apps_insert(int at, const PyRow *r) {
	if (napps == APPS_MAX) return;
	memmove(&APPS_[at + 1], &APPS_[at], (size_t)(napps - at) * sizeof(RApp));
	RApp a = {.id = r->id, .name = r->name, .what = r->what, .util = r->tile ? (r->util == 2 ? 2 : r->util ? 1 : 0) : -1, .screen = r->screen, .net = r->net,
		  .py_settings = r->settings, .py = 1, .icon_ops = r->icon_ops, .vibe = r->vibe, .icon_svg = r->icon_svg,
		  .making = r->making, .unmade = r->unmade};
	for (size_t i = 0; i < sizeof(GLYPHS) / sizeof(GLYPHS[0]); i++)
		if (!strcmp(GLYPHS[i].name, r->icon)) a.icon = GLYPHS[i].fn, a.icon_ops = NULL, a.icon_svg = NULL;
	APPS_[at] = a, napps++;
}
static void apps_build(void) {
	PyRow py[40];
	int placed[40] = {0}, n = pyapp_rows(py, 40), moved = 1;
	apps_built = pyapp_scans();
	napps = 0;
	for (int i = 0; i < NC_APPS; i++) APPS_[napps++] = C_APPS[i];
	for (int i = 0; i < n; i++) placed[i] = apps_find(py[i].id) >= 0;   /* (a C row of that id: it stands) */
	while (moved) {   /* those that name an app that is there (a chain: until no more find theirs), of their own kind:
			   * a vibe-coded app that names a core one goes with the rest of the vibe-coded (below), so none is
			   * on the first-party pages (the user, 2026-12-02; across kinds from 2026-11-30 until then) */
		moved = 0;
		for (int i = 0; i < n; i++) {
			int at = placed[i] || !py[i].tile || !py[i].after[0] || py[i].last ? -1 : apps_find(py[i].after);
			if (at >= 0 && !APPS_[at].vibe == !py[i].vibe) apps_insert(at + 1, &py[i]), placed[i] = moved = 1;
		}
	}
	for (int i = 0; i < n; i++) {   /* the rest, in the order found: the last of the apps; no tile: the table's end */
		if (placed[i] || py[i].last) continue;
		int at = !py[i].tile ? napps : py[i].util == 2 ? apps_find("utilities") : apps_find("experiments");
		if (py[i].tile && py[i].vibe) {   /* (a vibe-coded app: the last of those, after Settings) */
			at = apps_find("utilities") + 1;
			while (at < napps && (APPS_[at].util == 0 || APPS_[at].util == 2)) at++;   /* (past any apps before Settings' own) */
		} else if (at < 0) at = apps_find("utilities");
		apps_insert(at < 0 ? napps : at, &py[i]), placed[i] = 1;
	}
	for (int i = 0; i < n; i++) {   /* "last": 1 (the Vibe code app): the tile just after Settings, before every vibe-coded
					 * app: the first of their page (before Settings until 2026-12-02) */
		if (placed[i]) continue;
		int at = apps_find("utilities");
		if (at >= 0) for (at++; at < napps && (APPS_[at].util == 0 || APPS_[at].util == 2) && !APPS_[at].vibe; at++) {}   /* (after
			   * any core rows that follow Settings) */
		apps_insert(at < 0 || !py[i].tile ? napps : at, &py[i]);
	}
}
static int apps_n(void) {
	if (apps_built != pyapp_scans()) apps_build();
	return napps;
}
#define NAPPS apps_n()
static void apps_refresh(void) {   /* (Apps comes to the front) a new app's folder, or a manifest changed: the table again */
	pyapp_rescan();
	apps_n();
}
/* an app's own glyph (its app.json's "icon": [[shape…], …]): shapes in a box 100 across centred on (0, 0), y down, each
 * one's last number its ink (1 the glyph's colour, 0 the tile's, between: a grey):
 *   ["disc", x, y, r, c]  ["ring", x, y, r, t, c]  ["rect", x, y, w, h, r, c]  ["frame", x, y, w, h, r, t, c]
 *   ["line", x0, y0, x1, y1, t, c]  ["arc", x, y, r, t, a0, a1, c]  ["polygon", [x, y, …], c]
 *   ["text", "Aa", pt, x, y, c] (bold, centred on x, y) */
static void icon_ops_draw(const char *ops, double cx, double cy, double s, int g) {
	static jtok t[2048];
	int nt = json_parse(ops, strlen(ops), t, 2048), bg = g == WHITE ? BLACK : WHITE;
	double k = s / 100;
	if (nt < 1 || t[0].type != J_ARR) return;
	for (int i = 0; i < t[0].size; i++) {
		int o = json_at(t, 0, i);
		if (o < 0 || t[o].type != J_ARR || t[o].size < 2) continue;
		char op[12] = "", str[24] = "";
		double v[8] = {0}, pts[128];
		int nv = 0, np = 0;
		json_str(ops, t, json_at(t, o, 0), op, sizeof(op));
		for (int j = 1; j < t[o].size; j++) {
			int e = json_at(t, o, j);
			if (e < 0) break;
			if (t[e].type == J_STR) json_str(ops, t, e, str, sizeof(str));
			else if (t[e].type == J_ARR)
				for (int q = 0; q < t[e].size && np < 128; q++) {
					int pe = json_at(t, e, q);
					if (pe >= 0) pts[np] = (np % 2 ? cy : cx) + strtod(ops + t[pe].start, NULL) * k, np++;
				}
			else if (nv < 8) v[nv++] = strtod(ops + t[e].start, NULL);
		}
		if (!nv) continue;
		double c = v[nv - 1] < 0 ? 0 : v[nv - 1] > 1 ? 1 : v[nv - 1];
		int col = (int)lround(bg + (g - bg) * c);
#define PX(i) (cx + v[i] * k)
#define PY(i) (cy + v[i] * k)
		if (!strcmp(op, "disc") && nv == 4) disc(PX(0), PY(1), v[2] * k, col);
		else if (!strcmp(op, "ring") && nv == 5) ring(PX(0), PY(1), v[2] * k, v[3] * k, col);
		else if (!strcmp(op, "rect") && nv == 6) round_rect(PX(0), PY(1), v[2] * k, v[3] * k, v[4] * k, col);
		else if (!strcmp(op, "frame") && nv == 7) round_frame(PX(0), PY(1), v[2] * k, v[3] * k, v[4] * k, v[5] * k, col);
		else if (!strcmp(op, "line") && nv == 6) line(PX(0), PY(1), PX(2), PY(3), v[4] * k, col);
		else if (!strcmp(op, "arc") && nv == 7) arc(PX(0), PY(1), v[2] * k, v[3] * k, v[4], v[5], col);
		else if (!strcmp(op, "polygon") && nv == 1 && np >= 6) polygon(pts, np / 2, col);
		else if (!strcmp(op, "text") && nv == 4 && str[0])
			text_box(BOLD, v[0] * k, PX(1) - s / 2, PY(2) - v[0] * k, s, 2 * v[0] * k, CENTRE, col, str);
#undef PX
#undef PY
	}
}
void rapp_icon(const RApp *a, double cx, double cy, double s, int g) {   /* (rossini.h) */
	if (a->icon) a->icon(cx, cy, s, g);
	else if (a->icon_svg && svg_icon(a->icon_svg, cx, cy, s, g)) {}   /* (its icon.svg; one that can't be drawn: its initial) */
	else if (a->icon_ops) icon_ops_draw(a->icon_ops, cx, cy, s, g);
	else if (a->py) {   /* (none named, none drawn: its initial) */
		char l[8] = "";
		int n = 1;
		while (((unsigned char)a->name[n] & 0xC0) == 0x80 && n < 4) n++;   /* (a whole UTF-8 letter) */
		snprintf(l, sizeof(l), "%.*s", n, a->name);
		text_box(BOLD, s * 0.5, cx - s / 2, cy - s / 2, s, s, CENTRE, g, l);
	}
}
const RApp *rapp(const char *id) {
	size_t n = strcspn(id, ":");   /* ("todo:3": todo's) */
	for (int i = 0; i < NAPPS; i++)
		if (strlen(APPS_[i].id) == n && !strncmp(APPS_[i].id, id, n)) return &APPS_[i];
	return NULL;
}
void rapps_tick(void) {
	pyapp_tick();   /* (the Python apps: one tick for them all, whatever is hidden) */
	for (int i = 0; i < NAPPS; i++)
		if (APPS_[i].tick && !app_hidden(APPS_[i].id)) APPS_[i].tick();
}
void rapps_online(void) {
	for (int i = 0; i < NAPPS; i++)
		if (APPS_[i].online && !app_hidden(APPS_[i].id)) APPS_[i].online();
}
int rapps_n(void) { return NAPPS; }
const RApp *rapp_at(int i) { return &APPS_[i]; }
int rapp_list(char *out, size_t n) {
	size_t k = 0;
	if (n) out[0] = 0;
	for (int i = 0; i < NAPPS && k + 40 < n; i++)
		if (APPS_[i].screen) k += (size_t)snprintf(out + k, n - k, "%s%s", k ? "|" : "", APPS_[i].id);
	return (int)k;
}

/* ---- the grid (Apps, and the Utilities folder) ------------------------------------------------------------------ */
#define GRID_Y (HEADER_H + 4)            /* (Apps, under its top bar; under a header in Utilities) */
#define COLS 4
#define CELL_W ((DW - 2 * MARGIN) / COLS)
#define CELL_H 176.0   /* (a name under each tile; its line on the app's page since 2026-11-14, ticket #18). Utilities: the
		       * same rows and names as Apps (ticket #58, 2026-11-16: its own 186 and a lower name were "slightly
		       * misaligned") */
#define TILE 88.0
enum { HOT_APP0 = 100, HOT_WORDMARK = 90 };
int apps_depth;   /* where Apps is on the stack (its apps' ✕ come back to it: main.c), 0 when it isn't */
static int wn_unread = -1;

static void tile(int i, double cx, double cy, double s) {
	icon_tile(cx, cy, s);
	rapp_icon(&APPS_[i], cx, cy, s * 0.78, WHITE);
}
/* an app's tile as Apps shows it, S across at (CX, CY): a utility white in its ring of dots, a vibe-coded app an outline
 * (white, its glyph black; a picture framed), one being written grey with its ring, the rest black; in dark mode as in
 * light (tiles.c tile_dark_*). Apps' grid, the Settings folder and an app's page (the user, 2026-12-05: "vibe coded
 * apps' settings page need to have their white-background style") */
static void making_ring(double cx, double cy, double r, double p);
static void app_tile(int i, double cx, double cy, double s) {
	const RApp *a = &APPS_[i];
	int util = a->util == 1, waits = a->py && a->making >= 0 && a->unmade;
	double k = s / TILE;
	tile_dark_begin();
	if (waits) {   /* an app being written, no code yet (the user, 2026-11-30: "needs to appear on the app home screen
		but pending.. like an iPhone app as it's being downloaded"): its tile and glyph grey, a ring that fills */
		round_rect(cx - s / 2, cy - s / 2, s, s, s * 0.24, WHITE);
		if (a->icon || a->icon_svg || a->icon_ops) rapp_icon(a, cx, cy, s * 0.78, LIGHT);   /* (its glyph, once it has one) */
		round_frame(cx - s / 2, cy - s / 2, s, s, s * 0.24, 4 * k, GRAY);
		making_ring(cx, cy, 24 * k, a->making);
	} else if (util) dotted_frame(cx, cy, s, 0), rapp_icon(a, cx, cy, s * 0.78, BLACK);   /* (a utility, inverted: a black
		glyph on white in a ring of dots, no line under its name; the user, 2026-11-13) */
	else if (a->vibe) {   /* a vibe-coded app: an outline, the glyph in black (a picture: framed). The Vibe code app,
				* the first of their page, is core: a black tile as the first page's */
		if (a->icon == icon_socrates || a->icon == icon_academy) rapp_icon(a, cx, cy, s * 0.78, WHITE);
		else round_rect(cx - s / 2, cy - s / 2, s, s, s * 0.24, WHITE), rapp_icon(a, cx, cy, s * 0.78, BLACK);
		round_frame(cx - s / 2, cy - s / 2, s, s, s * 0.24, 4 * k, BLACK);
	} else tile(i, cx, cy, s);
	tile_dark_end(cx, cy, s, util && !waits);
}
static void unread_badge(double cx, double cy) {   /* Messages: White Noise's unread count, on the tile's corner */
	char u[8];
	snprintf(u, sizeof(u), wn_unread > 99 ? "99+" : "%d", wn_unread);
	double w = fmax(40, text_w(SEMI, 9, u) + 22), bx = cx + TILE / 2 - w / 2 + 6, by = cy - TILE / 2 - 14;
	round_rect(bx - 4, by - 4, w + 8, 40, 20, WHITE);
	round_rect(bx, by, w, 32, 16, BLACK);
	text_box(SEMI, 9, bx, by, w, 32, CENTRE, WHITE, u);
}
/* Apps in pages (the user, 2026-11-30: "since we will soon be able to vibe code our own apps, we should allow for the
 * app home screen to scroll left and right.. don't add the < > buttons to the bottom.. just have a dot(s) to signify
 * which app page we're on"): PAGE_ROWS rows of four a page, a swipe left or right turns it (on release, no slide: the
 * e-ink rule), a dot a page at the foot, the one shown filled. Utilities is one page.
 * Two parts (the user, 2026-12-02: "The first page is for 'first party' apps which are built-in and cannot be
 * modified"; the Vibe code app the first of the second page, "all vibe coded apps follow it and are never shown on the
 * first page"): the core tiles (ending with Experiments, then Settings) fill the first page (more than a page
 * of them: the next ones), and the Vibe code app and the vibe-coded apps start on a new page however much room the one
 * before has left. No vibe-coded tile shown: no page for it. */
#define PAGE_ROWS 5
static int apps_page = -1;   /* (-1: not looked at yet: the first, or KAPPS_APPS_PAGE's, counted from 1: a picture of another) */
static int page_size(void) {   /* (KAPPS_APPS_ROWS: the tests' small pages) */
	const char *e = getenv("KAPPS_APPS_ROWS");
	int r = e ? atoi(e) : 0;
	return (r >= 1 && r <= PAGE_ROWS ? r : PAGE_ROWS) * COLS;
}
static int apps_slots(int *slot) {   /* the pages; SLOT[row] (if asked): its page * page_size() + its place there, -1 no tile in Apps */
	int ps = page_size(), n = 0, second = 0;
	for (int i = 0; i < NAPPS; i++) {
		if (slot) slot[i] = -1;
		if (APPS_[i].util != 0) continue;
		int vibe = APPS_[i].vibe || !strcmp(APPS_[i].id, "vibecoder");   /* (hidden or not: the second part's first) */
		if (app_hidden(APPS_[i].id)) continue;   /* (Utilities › Hidden apps) */
		if (vibe && !second) second = 1, n = (n + ps - 1) / ps * ps;   /* (the second part: from the top of a page) */
		if (slot) slot[i] = n;
		n++;
	}
	return n ? (n + ps - 1) / ps : 1;
}
static int apps_pages(void) { return apps_slots(NULL); }
static void apps_page_fit(void) {   /* the page shown is one there is */
	if (apps_page < 0) {
		const char *e = getenv("KAPPS_APPS_PAGE");
		apps_page = e ? atoi(e) - 1 : 0;
	}
	int n = apps_pages();
	apps_page = apps_page >= n ? n - 1 : apps_page < 0 ? 0 : apps_page;
}
static void page_dots(void) {
	int n = apps_pages();
	apps_page_fit();
	double gap = 34, x0 = DW / 2 - (n - 1) * gap / 2, y = DH - 36;
	for (int i = 0; i < n; i++) {
		if (i == apps_page) disc(x0 + i * gap, y, 7, BLACK);
		else ring(x0 + i * gap, y, 7, 2.5, GRAY);
	}
}
static void making_ring(double cx, double cy, double r, double p) {   /* how far an app's writing is: a ring, black from the top */
	ring(cx, cy, r, 5, LIGHT);
	if (p > 0.01) arc(cx, cy, r, 5, -90, -90 + 360 * (p > 0.999 ? 0.999 : p), BLACK);
}
static int util_page, folder = 1;   /* (folder: 1 Settings, 2 Experiments) */
/* the Settings folder's page shown (more than a page of tiles since 2026-12-05: Providers) */
static int util_count(void) {
	int n = 0;
	for (int i = 0; i < NAPPS; i++) n += APPS_[i].util == folder && !app_hidden(APPS_[i].id);
	return n;
}
static int util_pages(void) { int n = util_count(), ps = page_size(); return n ? (n + ps - 1) / ps : 1; }
static void grid(int util, double y0) {   /* the apps of a group, 4 across from Y0; Apps: the page shown; the folder: its page */
	int slot[APPS_MAX], first = 0, k = 0;
	if (!util) apps_slots(slot), apps_page_fit(), first = apps_page * page_size();
	for (int i = 0; i < NAPPS; i++) {
		int at;
		if (util) {
			if (APPS_[i].util != util || app_hidden(APPS_[i].id)) continue;   /* (Utilities › Hidden apps) */
			at = k++ - util_page * page_size();
			if (at < 0 || at >= page_size()) continue;
		} else if ((at = slot[i] - first) < 0 || slot[i] < 0 || at >= page_size()) continue;
		double ch = CELL_H;
		double x = MARGIN + (at % COLS) * CELL_W, cx = x + CELL_W / 2, cy = y0 + (at / COLS) * ch + 12 + TILE / 2;
		int making = APPS_[i].py && APPS_[i].making >= 0, waits = making && APPS_[i].unmade;
		app_tile(i, cx, cy, TILE);
		double pt = 10.5;   /* (a little smaller for a long name: Screensaver) */
		while (pt > 9 && text_w(SEMI, pt, APPS_[i].name) > CELL_W - 4) pt -= 0.5;
		text_box(SEMI, pt, x + 2, cy + TILE / 2 + 6, CELL_W - 4, 40, CENTRE, waits ? GRAY : BLACK, APPS_[i].name);
		if (!strcmp(APPS_[i].id, "messages") && wn_unread > 0) unread_badge(cx, cy);
		if (making && !waits) {   /* (an app being changed: it opens as it is; the ring on its corner) */
			disc(cx + TILE / 2 - 4, cy - TILE / 2 + 4, 19, WHITE);
			making_ring(cx + TILE / 2 - 4, cy - TILE / 2 + 4, 13, APPS_[i].making);
		}
		/* (a tap anywhere in the cell; the press inverts the tile, not the cell: the rule) */
		hot_shape(HOT_APP0 + i, x + 4, cy - TILE / 2 - 8, CELL_W - 8, ch - 12, cx - TILE / 2, cy - TILE / 2, TILE, TILE, TILE * 0.24);
	}
}
static int info_app;
/* app I's page: this file's (app_info_screen), or for a Python app that draws its own (app.json "settings": NAME) that
 * screen of the app's, alone ("ID:!NAME": slate opens it and no other; its ✕ closes back to Apps) */
static void info_open(int i) {
	const RApp *a = &APPS_[i];
	if (a->py_settings) {
		char link[96];
		const char *c = strchr(a->py_settings, ':');
		snprintf(link, sizeof(link), "%.*s:!%s", c ? (int)(c - a->py_settings) : 0, a->py_settings, c ? c + 1 : "");
		rossini_open(link);
		return;
	}
	info_app = i, push(&app_info_screen);
}
int apps_info(const char *id) {   /* app ID's page (the deep link apps:info:ID, for screenshots); 0 = no such app */
	for (int i = 0; i < NAPPS; i++)
		if (!strcmp(APPS_[i].id, id)) { info_open(i); return 1; }
	return 0;
}
static int app_event(const Ev *e) {   /* a tap or a hold on an app: 1 if it was one */
	if (e->hot < HOT_APP0 || e->hot >= HOT_APP0 + NAPPS) return 0;
	const RApp *a = &APPS_[e->hot - HOT_APP0];
	int special = !strcmp(a->id, "kindle") || !strcmp(a->id, "utilities") || !strcmp(a->id, "experiments");
	if (a->py && a->making >= 0 && a->unmade && (e->type == EV_TAP || e->type == EV_HOLD)) {   /* (being written: how it goes) */
		char link[96];
		snprintf(link, sizeof(link), "vibecoder:build:%s", a->id);
		rossini_open(link);
		return 1;
	}
	if (e->type == EV_HOLD) {   /* its page and settings */
		if (!special) info_open(e->hot - HOT_APP0);
		return 1;
	}
	if (e->type != EV_TAP) return 0;
	if (!strcmp(a->id, "kindle")) { logm("apps: return to Kindle"); quit = 1; }   /* (no delay: a 2.5 s guard was tried and
						removed the same evening, the user: "not having it return … a poor choice") */
	else if (!strcmp(a->id, "utilities")) push(&settings_screen);
	else if (!strcmp(a->id, "experiments")) push(&experiments_screen);
	else rossini_open(a->id);
	return 1;
}

/* the CyberSlate's name over Apps (the user, 2026-11-11: the Basic renamed, "in cyberpunk lettering"; then "use the fonts
 * here … I'd like them to cycle through. Also, a tap should cycle them"). The fonts are KAPPS_DIR/fonts/cyber/ (.ttf, .otf)
 * (DEVICE ONLY: most are personal-use demos; tools/cyber-fonts.sh unpacks them from fonts-cyberpunk/), in name order;
 * the next one at a DOUBLE tap on the name, and only then (the user, 2026-11-11: "require a double tap on the cyberslate
 * to cycle … retain the currently displayed font for each wake … double tap to move to our favorite font and know that
 * it will stay put"; until then it stepped at every sleep, open and app closed, and at a single tap). The one shown is
 * remembered (config/wordmark.conf "font=NAME"): a wake, an app closing and a restart all keep it.
 * No fonts there: Audiowide (text.c's CYBER), else Plex Mono Bold. Each is sized to fit the bar, clipped to it. */
#define CY_MAX 64
static char cy_name[CY_MAX][80];
static int cy_n = -1, cy_i = -1;
static int cy_cmp(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }
static void cy_scan(void) {
	char p[700], conf[700], b[160] = "";
	cy_n = 0;
	snprintf(p, sizeof(p), "%s/fonts/cyber", kapps_dir);
	DIR *d = opendir(p);
	struct dirent *e;
	while (d && (e = readdir(d)) && cy_n < CY_MAX) {
		size_t l = strlen(e->d_name);
		if (e->d_name[0] == '.' || l < 5 || l >= sizeof(cy_name[0])) continue;
		if (strcasecmp(e->d_name + l - 4, ".ttf") && strcasecmp(e->d_name + l - 4, ".otf")) continue;
		snprintf(cy_name[cy_n++], sizeof(cy_name[0]), "%s", e->d_name);
	}
	if (d) closedir(d);
	qsort(cy_name, (size_t)cy_n, sizeof(cy_name[0]), cy_cmp);
	cfg_path(conf, sizeof(conf), "wordmark.conf");
	if (cfg_get(conf, "font", b, sizeof(b)))
		for (int i = 0; i < cy_n; i++)
			if (!strcmp(cy_name[i], b)) cy_i = i;
}
static int cy_loaded;   /* CYBER holds the remembered face (once per run: nothing else swaps it) */
static void cy_step(void);
static int cy_swap(int i);
static void cy_load(void) {   /* the remembered face (none, or it won't load: the next that does) */
	if (cy_loaded) return;
	cy_loaded = 1;
	if (cy_n < 0) cy_scan();
	if (cy_i >= 0 && cy_swap(cy_i) == 0) return;
	if (cy_n > 0) cy_step();
}
static void cy_keep(void) {   /* the face shown, remembered */
	char conf[700];
	cfg_path(conf, sizeof(conf), "wordmark.conf");
	cfg_set(conf, "font", cy_name[cy_i]);
}
static int cy_swap(int i) {   /* face I into CYBER: 0, or -1 (as it was) */
	char p[800];
	snprintf(p, sizeof(p), "%s/fonts/cyber/%s", kapps_dir, cy_name[i]);
	return font_swap(CYBER, p);
}
static void cy_step(void) {   /* the next font in CYBER (one that won't load is skipped) */
	if (cy_n < 0) cy_scan();
	for (int k = 0; k < cy_n; k++) {
		cy_i = (cy_i + 1) % cy_n;
		if (cy_swap(cy_i) == 0) { cy_keep(); return; }
		logm("apps: wordmark: %s won't load", cy_name[cy_i]);
	}
}
/* The bar (the user, 2026-11-11: "center the Cyberslate and place a mono-font clock on the top left"): the clock at
 * the left (24-hour without a colon, "1405", in Vollazee, as big as the wordmark: the user, 2026-11-11, after tries of
 * "12:34 PM" and "14:05" in Plex Mono Bold; text.c's CLOCK = fonts/clock.ttf, Plex Mono Bold without it), the
 * indicator at the right (64 wide), the wordmark centred on the screen between them: each side keeps the wider of
 * the two (+ a gap), so it is centred and clear of both. */
#define CK_CAP 40.0
#define IND_W STATUS_W
static double ck_pt(void) { double c = cap_h(CLOCK, 20); return c > 0.5 ? 20 * CK_CAP / c : 20; }
static double ck_w(void) { return text_w(CLOCK, ck_pt(), "0000"); }
static double wm_side(void) { double c = ck_w(); return MARGIN + (c > IND_W ? c : IND_W) + 16; }
#define WM_L wm_side()
#define WM_W (DW - 2 * wm_side())
static Rect ck_rect(void) { return drect(MARGIN - 4, 8, ck_w() + 8, HEADER_H - 16); }
static int ck_shown = -1;   /* the minute drawn (hour * 60 + minute) */
static void clock_draw(void) {
	time_t now = time(NULL);
	struct tm tm;
	char t[8];
	localtime_r(&now, &tm);
	strftime(t, sizeof(t), "%H%M", &tm);
	ck_shown = tm.tm_hour * 60 + tm.tm_min;
	double pt = ck_pt(), cap = cap_h(CLOCK, pt);
	text(CLOCK, pt, MARGIN, (HEADER_H - cap) / 2 - (ascent(CLOCK, pt) - cap), BLACK, t);
}
static void wordmark(void) {   /* fitted to its room: at most 40 DU of cap height, WM_W - 12 wide; centred */
	static const char *NAME = "CYBERSLATE";
	double w0 = text_w(CYBER, 20, NAME), c0 = cap_h(CYBER, 20);
	double pt = 20 * (WM_W - 12) / (w0 > 1 ? w0 : 1);
	if (c0 > 0.5 && 20 * 40 / c0 < pt) pt = 20 * 40 / c0;
	double cap = cap_h(CYBER, pt), y = (HEADER_H - cap) / 2 - (ascent(CYBER, pt) - cap);
	Rect was = current_clip();
	set_clip(drect(WM_L - 8, 0, WM_W + 16, HEADER_H - 4));   /* (a swash or a descender stays in its room) */
	text(CYBER, pt, (DW - text_w(CYBER, pt, NAME)) / 2, y, BLACK, NAME);
	set_clip(was);
	hot_plain(HOT_WORDMARK, WM_L - 8, 0, WM_W + 16, HEADER_H);
}
/* the next face (a double tap); DRAW: the bar alone redrawn now (GC16: no ghost of the last one) */
void apps_wordmark_next(int draw) {
	if (top() != &apps_screen) return;
	cy_load();
	cy_step();
	if (!draw || redraw_pending()) return;   /* (a full redraw on its way draws it anyway) */
	fill_rect(WM_L - 8, 0, WM_W + 16, HEADER_H - 4, WHITE);
	wordmark();
	update(drect(WM_L - 8, 0, WM_W + 16, HEADER_H - 4), WF_GC16, 0);
	logm("apps: wordmark: %s", cy_n > 0 ? cy_name[cy_i] : "Audiowide");
}
/* ---- Wordmark (Utilities, the user, 2026-11-11: "a new utility in which we can see each font option and select it for
 * our Cyberslate"): every face of fonts/cyber/ as CYBERSLATE on a card, WF_PER a page, the one shown ringed; a tap picks
 * it (kept in config/wordmark.conf, as a double tap on the name). Each card swaps its face into CYBER to draw it (a
 * file read: ~8 a page), and the chosen face goes back in after. */
#define WF_PER 8
#define WF_Y (HEADER_H + 16)
#define WF_H 92.0
#define WF_GAP 10.0
#define WF_CAP 34.0
enum { HOT_WF0 = 200 };
static int wf_page = -1;
void icon_wordmark(double cx, double cy, double s, int g) {   /* "CS" in the face shown */
	cy_load();
	double c = cap_h(CYBER, 20), pt = c > 0.5 ? 20 * s * 0.34 / c : 20;
	double w = text_w(CYBER, pt, "CS");
	if (w > s * 0.9) pt *= s * 0.9 / w, w = s * 0.9;
	double cap = cap_h(CYBER, pt);
	text(CYBER, pt, cx - w / 2, cy - cap / 2 - (ascent(CYBER, pt) - cap), g, "CS");
}
static int wf_pages(void) { return cy_n > 0 ? (cy_n + WF_PER - 1) / WF_PER : 1; }
static void wf_draw(void) {
	clear_screen(WHITE);
	header("Wordmark", NULL, 0);
	cy_load();
	if (cy_n <= 0) {
		text_wrap(SANS, 10, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 4, 0, CENTRE, DARK,
			  "No fonts in fonts/cyber/ on the Kindle: CYBERSLATE is in Audiowide.");
		return;
	}
	if (wf_page < 0 || wf_page >= wf_pages()) wf_page = cy_i >= 0 ? cy_i / WF_PER : 0;
	double x = MARGIN, w = DW - 2 * MARGIN;
	for (int k = 0; k < WF_PER; k++) {
		int i = wf_page * WF_PER + k;
		if (i >= cy_n) break;
		double y = WF_Y + k * (WF_H + WF_GAP);
		int on = i == cy_i;
		round_frame(x, y, w, WF_H, 16, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 36, y + WF_H / 2, 14, 3, BLACK);
		if (on) disc(x + 36, y + WF_H / 2, 8, BLACK);
		char nm[96];
		snprintf(nm, sizeof(nm), "%d  %s", i + 1, cy_name[i]);
		char *dot = strrchr(nm, '.');
		if (dot) *dot = 0;
		text_box(SANS, 7, x + 70, y + 4, w - 90, 24, LEFT, GRAY, nm);
		if (cy_swap(i) == 0) {
			double tw = w - 100, w0 = text_w(CYBER, 20, "CYBERSLATE"), c0 = cap_h(CYBER, 20);
			double pt = 20 * tw / (w0 > 1 ? w0 : 1);
			if (c0 > 0.5 && 20 * WF_CAP / c0 < pt) pt = 20 * WF_CAP / c0;
			double cap = cap_h(CYBER, pt), top = y + 28 + (WF_H - 36 - cap) / 2;
			Rect was = current_clip();
			set_clip(drect(x + 66, y + 4, w - 76, WF_H - 8));
			text(CYBER, pt, x + 70, top - (ascent(CYBER, pt) - cap), BLACK, "CYBERSLATE");
			set_clip(was);
		} else {
			text_box(SANS, 9, x + 70, y + 30, w - 90, 50, LEFT, GRAY, "won't load");
		}
		hot(HOT_WF0 + i, x, y, w, WF_H, WF_GAP / 2);
	}
	if (cy_i >= 0) cy_swap(cy_i);   /* (the face shown, back in CYBER) */
	pager(DH - 76, wf_page, wf_pages());
}
static void wf_event(const Ev *e) {
	if (e->type == EV_SWIPE && e->dir == 'l' && wf_page + 1 < wf_pages()) { wf_page++, redraw(RD_FAST); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot == HOT_PREV && wf_page > 0) wf_page--, redraw(RD_FAST);
	else if (e->hot == HOT_NEXT && wf_page + 1 < wf_pages()) wf_page++, redraw(RD_FAST);
	else if (e->hot >= HOT_WF0 && e->hot < HOT_WF0 + cy_n && e->hot - HOT_WF0 != cy_i) {
		int was = cy_i;
		cy_i = e->hot - HOT_WF0;
		if (cy_swap(cy_i) == 0) cy_keep(), logm("apps: wordmark: %s (picked)", cy_name[cy_i]);
		else cy_i = was;
		redraw(RD_FAST);
	}
}
static void wf_enter(void) { wf_page = -1; }   /* (opens on the page of the face shown) */
Screen wordmark_screen = {.name = "wordmark", .enter = wf_enter, .draw = wf_draw, .event = wf_event};

static void apps_draw(void) {   /* a header without ‹ or ✕ (header() always draws one): the title and the indicator */
	clear_screen(WHITE);
	clock_draw();
	wordmark();
	status_slot(DW - MARGIN - IND_W, 8, IND_W, HEADER_H - 16);
	/* (ui.c sends it to status_open) its tap: all the bar right of the wordmark's room, which mirrors the clock's side
	 * so it is ~190 wide whatever the face (each face is fitted inside its room: none reaches here); the user,
	 * 2026-11-13: "widen control center button" (the 64-wide slot until then) */
	hot_shape(HOT_HEADER_EXTRA, DW - wm_side() + 8, 0, wm_side() - 8, HEADER_H - 2, DW - MARGIN - IND_W, 4, MARGIN + IND_W - 3, HEADER_H - 14, 18);
	hline(0, DW, HEADER_H - 2, 2, BLACK);
	grid(0, GRID_Y);
	page_dots();
}
static void apps_enter(void) {
	apps_refresh();
	cy_load();   /* (the face shown last: it stays until a double tap) */
	apps_depth = depth();
	wn_unread = wn_unread_count();
	srow_enter();
}
static void apps_leave(void) { apps_depth = 0; }
static void apps_resume(void) {   /* an app (or a page) opened from here closed */
	apps_refresh();
	rossini_app_closed();
	wn_unread = wn_unread_count();
	srow_resume();
}
#define WM_DOUBLE_MS 600
static void apps_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_WORDMARK) {   /* (a double tap: the second within WM_DOUBLE_MS) */
		static double last;
		if (last && now_ms() - last <= WM_DOUBLE_MS) last = 0, apps_wordmark_next(1);
		else last = now_ms();
		return;
	}
	if (e->type == EV_SWIPE && (e->dir == 'l' || e->dir == 'r')) {   /* the next page of apps, the one before */
		apps_page_fit();
		int p = apps_page + (e->dir == 'l' ? 1 : -1);
		if (p < 0 || p >= apps_pages()) return;
		apps_page = p;
		logm("apps: page %d of %d", p + 1, apps_pages());
		redraw(RD_FAST);
		return;
	}
	app_event(e);   /* (no swipe back to the Kindle since 2026-11-07, the user: Return to Kindle) */
}
static void apps_tick(void) {
	int u = wn_unread_count();
	if (u != wn_unread) wn_unread = u, redraw(RD_FAST);
	/* the clock's minute: its rect alone (GL16), only while Apps is on top and the Kindle awake (drawn under the sleep
	 * screen it would show through it: the direct way paints the fb itself; the wake's repaint brings it up to date) */
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	if (tm.tm_hour * 60 + tm.tm_min == ck_shown || top() != &apps_screen || !rossini_awake() || redraw_pending()) return;
	Rect r = ck_rect();
	fill_rect(MARGIN - 4, 8, ck_w() + 8, HEADER_H - 16, WHITE);
	clock_draw();
	update(r, WF_GL16, 0);
}
Screen apps_screen = {.name = "apps", .enter = apps_enter, .draw = apps_draw, .event = apps_event, .tick = apps_tick,
		      .resume = apps_resume, .leave = apps_leave, .moves = 1};   /* (moves: holds) */

/* Utilities: the folder (the user, 2026-11-07: Wi-Fi, SSH and Bluetooth "in a utilities grouping … that can be
 * opened", and Screensaver) */
static void util_draw(void) {
	clear_screen(WHITE);
	header(folder == 2 ? "Experiments" : "Settings", NULL, 0);
	int n = util_pages();
	if (util_page >= n) util_page = n - 1;
	grid(folder, GRID_Y);   /* (where Apps' grid is: HEADER_H + 30 until 2026-11-11, the user: "not aligned perfectly with the app picker") */
	double gap = 34, x0 = DW / 2 - (n - 1) * gap / 2;   /* (its pages' dots, as Apps': only when there are two) */
	for (int i = 0; n > 1 && i < n; i++) {
		if (i == util_page) disc(x0 + i * gap, DH - 36, 7, BLACK);
		else ring(x0 + i * gap, DH - 36, 7, 2.5, GRAY);
	}
}
static void util_event(const Ev *e) {
	if (app_event(e)) return;
	if (e->type == EV_SWIPE && (e->dir == 'l' || (e->dir == 'r' && util_page > 0))) {   /* (a page on, a page back; on the
		first, a swipe right goes back to Apps) */
		int p = util_page + (e->dir == 'l' ? 1 : -1);
		if (p < 0 || p >= util_pages()) return;
		util_page = p;
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
}
static void util_enter(void) { util_page = 0, folder = 1; }
static void exp_enter(void) { util_page = 0, folder = 2; }
static void util_resume(void) { rossini_app_closed(); }
Screen settings_screen = {.name = "utilities", .enter = util_enter, .draw = util_draw, .event = util_event, .resume = util_resume, .moves = 1};
/* Experiments: the same folder, its apps the ones not yet settled (the user, 2026-12-08; before Settings 2026-12-10):
 * app.json "util": 2 */
Screen experiments_screen = {.name = "experiments", .enter = exp_enter, .draw = util_draw, .event = util_event, .resume = util_resume, .moves = 1};

/* (the field, one line typed in: apps_field, field.c since 2026-11-13, shared with Bitchit) */

/* ---- an app's page: Settings ------------------------------------------------------------------------------------ */
/* The rows under the tile are the app's own (RApp.settings draws them, .settings_tap takes their taps: each in its
 * app's file, with toolkit/settings.h's rows). Until 2026-11-15 this file drew every app's by a chain of strcmp()s. */
/* The page (the user, 2026-11-30: "I do not want a nested settings on that screen. I just want them displayed on the
 * screen (we can enable scrolling) and remove the Open button. Or, make it small and move it near the top in the same
 * row as the app icon"): the tile, the name and a small Open in one row; under it the app's settings, all of them, in
 * a band that scrolls by a swipe up or down when they are more than fit (on the lift, no slide: the e-ink rule). A
 * Python app's are the ones its code declares (kit.Settings: pyapp_setting) and its app.json's switches. One whose
 * settings need more than rows (Calendar: a list of calendars, addresses typed in) draws this page itself: holding
 * its tile opens its own settings screen (app.json "settings": NAME), which begins with the same top row
 * (apps_page_head: slate's d.app_head) and goes on with its rows. No row here opens a further settings screen (the
 * user, 2026-11-30, ticket #122: "we don't want a drill down for settings because long pressing an app icon should
 * bring us to the settings"). */
enum { HOT_OPEN = 1, HOT_ARCHIVE = 2, HOT_CHANGE = 3, HOT_PYSW = SETTING_HOT0 + 91, HOT_PYF = SETTING_HOT0 + 120 };   /* (HOT_PYSW + I:
	its switch I; HOT_PYF + 20 * I + K: its declared setting I, choice K) */
#define INFO_TOP (HEADER_H + 30 + 150)   /* the band of settings: from here to the foot */
static double info_off, info_h;          /* how far it is scrolled; how tall the rows were at the last draw */
static const char *info_py(const RApp *a) { return a->py ? a->id : NULL; }
static void info_enter(void) {
	info_off = 0;
	if (info_py(&APPS_[info_app])) pyapp_settings_want(info_py(&APPS_[info_app]));
}
/* the page's top row: the tile, the name and its line, a small Open (hot HOT_OPEN_) at the right; a rule under it.
 * (rossini.h: a Python app that draws its own page asks for it by id, slate's d.app_head) */
static void page_head(int i, int hot_open) {
	const RApp *a = &APPS_[i];
	double y = HEADER_H + 24, bw = 150;
	app_tile(i, MARGIN + 50, y + 50, 100);
	text_box(BOLD, 14, MARGIN + 124, y, DW - 2 * MARGIN - 124 - bw - 16, 54, LEFT, BLACK, a->name);
	text_wrap(SANS, 9.5, MARGIN + 124, y + 52, DW - 2 * MARGIN - 124 - bw - 16, 2, 0, LEFT, DARK, a->what);
	button(hot_open, DW - MARGIN - bw, y + 18, bw, 64, "Open", 1);
	hline(MARGIN, DW - MARGIN, INFO_TOP - 6, 1.5, LIGHT);
}
void apps_page_head(const char *id, int hot_open) {
	int i = apps_find(id);
	if (NAPPS && i >= 0) page_head(i, hot_open);
}
static double info_rows(const RApp *a, double y) {
	const char *nm, *sub;
	int on;
	PySetting s;
	const char *pid = info_py(a);
	if (!a->py && a->settings) y = a->settings(y);   /* (a C app's own rows first; the Python app's it also shows under them) */
	for (int i = 0; pid && i < 8 && pyapp_setting(pid, i, &s); i++) {   /* (what its code declares) */
		const char *labs[PYSET_MAX];
		for (int k = 0; k < s.n; k++) labs[k] = s.names[k];
		if (s.heading[0]) {
			for (char *c = s.heading; *c; c++) *c = (char)toupper((unsigned char)*c);
			y = setting_section(y, s.heading);
		}
		if (s.kind == 's') { y = setting_switch(y, HOT_PYF + 20 * i, s.label, s.note, s.cur); continue; }
		if (s.kind == 'd' || s.kind == 'n' || s.kind == 't') {   /* (a date, a number, a line of text: a row, a note under it) */
			char v[200] = "Not set";
			if (s.kind == 'd' && s.value[0]) date_label(s.value, v, sizeof(v));
			else if (s.value[0]) snprintf(v, sizeof(v), "%s", s.value);
			if (s.kind == 'n') y = setting_stepper(y, HOT_PYF + 20 * i, HOT_PYF + 20 * i + 1, s.label, v);
			else y = setting_row(y, HOT_PYF + 20 * i, s.label, v);
			if (s.note[0]) text_box(SANS, 9, MARGIN, y - 2, DW - 2 * MARGIN, 36, LEFT, GRAY, s.note), y += 38;
			continue;
		}
		if (s.kind == 'c') y = setting_choice(y, s.label, labs, s.n, s.cur, HOT_PYF + 20 * i);
		else {   /* (a model or a voice: the Agent's pill, a card of them: 2026-12-07) */
			if (s.kind == 'v') studio_voices_fetch();   /* (once a minute at most; the page is drawn again when it changed) */
			y = opt_caption(y + 8, s.label[0] ? s.label : s.kind == 'v' ? "Voice" : "Model");
			y = pick_pill(y, "Studio", s.cur >= 0 ? s.names[s.cur] : NULL, HOT_PYF + 20 * i) + 24;
		}
		if (s.note[0]) text_box(SANS, 9, MARGIN, y - 10, DW - 2 * MARGIN, 36, LEFT, GRAY, s.note), y += 34;
	}
	for (int i = 0; a->py && pyapp_switch(a->id, i, &nm, &sub, &on); i++) y = setting_switch(y, HOT_PYSW + i, nm, sub, on);   /* (its
		app.json's switches: rows here, as the C apps' are) */
	if (a->py && a->settings) y = a->settings(y);
	return y;
}
/* A vibe-coded app is never deleted: archived, it has no tile, and Settings › Hidden apps has it. The button is the
 * page's last thing, pinned at its foot under the rows with Change beside it, on every vibe-coded app's page: nothing
 * of either is the app's to write. A tap asks first, on a card that says how to get the app back (the user, 2026-11-30: "a button that doesn't
 * require a double press, but should bring up a popup that explains with how to get it back, with a cancel button and
 * 'Archive' button. This should all be boilerplate … every vibe coded app 'just gets it'") */
#define ARCHIVE_H 104.0
enum { HOT_AR_YES = 1, HOT_AR_NO };
#define AR_H 420.0
#define AR_X (MARGIN + 10)
#define AR_W (DW - 2 * AR_X)
#define AR_Y ((DH - AR_H) / 2)
extern Screen archive_card;
static Rect ar_area(void) { return drect(AR_X - 4, AR_Y - 4, AR_W + 12, AR_H + 14); }
static void ar_draw(void) {
	const RApp *a = &APPS_[info_app];
	char t[120];
	double x = AR_X + 36, w = AR_W - 72;
	card_frame(AR_X, AR_Y, AR_W, AR_H);
	snprintf(t, sizeof(t), "Archive %s?", a->name);
	text_box(BOLD, 14, x, AR_Y + 24, w, 60, CENTRE, BLACK, t);
	text_wrap(SANS, 10, x, AR_Y + 96, w, 4, 0, CENTRE, DARK,
		  "Its tile leaves Apps. Nothing is deleted: the app and everything it keeps stay on this Kindle. "
		  "To get it back: Settings \xe2\x80\xba Hidden apps, and switch it on.");
	button(HOT_AR_NO, x, AR_Y + AR_H - 116, w / 2 - 10, 84, "Cancel", 0);
	button(HOT_AR_YES, x + w / 2 + 10, AR_Y + AR_H - 116, w / 2 - 10, 84, "Archive", 1);
}
static void ar_event(const Ev *e) {
	const RApp *a = &APPS_[info_app];
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_AR_YES) {
		logm("apps: %s archived", a->id);
		app_set_hidden(a->id, 1);
		pop();   /* the card, */
		pop();   /* … and the page: Apps, without its tile */
		toast("Archived");
	} else if (e->hot == HOT_AR_NO) pop();
}
Screen archive_card = {.name = "archive_card", .draw = ar_draw, .event = ar_event, .overlay = 1, .area = ar_area, .blur = 1};
static void info_draw(void) {
	const RApp *a = &APPS_[info_app];
	clear_screen(WHITE);
	header(a->name, NULL, 0);
	double band = DH - INFO_TOP - (a->vibe ? ARCHIVE_H : 0);
	page_head(info_app, HOT_OPEN);
	if (a->vibe) {   /* (pinned: Archive, and Change beside it: the Vibe code app, opened on this app) */
		double bw = (DW - 2 * MARGIN - 20) / 2;
		button(HOT_ARCHIVE, MARGIN, DH - ARCHIVE_H + 6, bw, 76, "Archive", 0);
		button(HOT_CHANGE, MARGIN + bw + 20, DH - ARCHIVE_H + 6, bw, 76, "Change", 0);
	}
	double max = info_h > band ? info_h - band : 0;
	if (info_off > max) info_off = max;
	Rect old = current_clip();
	set_clip(drect(0, INFO_TOP, DW, band));
	hots_band(INFO_TOP, band);
	info_h = info_rows(a, INFO_TOP - info_off) - (INFO_TOP - info_off) + 24;
	hots_band(0, 0);
	set_clip(old);
	if (info_h > band) {   /* more than fits: a thin bar at the right, where the band is in it */
		double bh = band * band / info_h, by = INFO_TOP + (band - bh) * info_off / (info_h - band);
		round_rect(DW - 10, by, 5, bh, 2.5, DARK);
	}
}
static char set_date[11], set_was[11];   /* a declared date being picked (its row tapped), and what it was */
static int set_i, set_dating;
static void set_text_done(const char *text) {   /* a declared line of text, typed and saved */
	pyapp_setting_set(info_py(&APPS_[info_app]), set_i, text);
	redraw(RD_FAST);
}
static void info_resume(void) {
	if (set_dating && strcmp(set_date, set_was)) pyapp_setting_set(info_py(&APPS_[info_app]), set_i, set_date);
	set_dating = 0;
}
static void pick_card_picked(const char *k) {   /* (a row of the card: its index) */
	pyapp_setting_pick(info_py(&APPS_[info_app]), set_i, atoi(k));
}
static void pick_card(const PySetting *s) {   /* a model's or a voice's card: its rows are the setting's choices by index */
	static char ks[PYSET_MAX][8];
	const char *ids[PYSET_MAX], *names[PYSET_MAX];
	for (int k = 0; k < s->n; k++) snprintf(ks[k], sizeof(ks[k]), "%d", k), ids[k] = ks[k], names[k] = s->names[k];
	model_card_open(s->kind == 'v' ? "Voices" : "Your Studio",
			s->kind == 'v' ? "Your Studio's voices, yours first. Heard through headphones." : "Answered by your ABVStudio.",
			ids, names, s->n, s->cur >= 0 ? ks[s->cur] : "", pick_card_picked);
}
static void info_event(const Ev *e) {
	const RApp *a = &APPS_[info_app];
	double band = DH - INFO_TOP - (a->vibe ? ARCHIVE_H : 0), max = info_h > band ? info_h - band : 0;
	if (e->type == EV_SWIPE && (e->dir == 'u' || e->dir == 'd') && max > 0) {   /* the rows, most of a band at a time */
		double to = info_off + (e->dir == 'u' ? 1 : -1) * band * 0.7;
		to = to < 0 ? 0 : to > max ? max : to;
		if (to != info_off) info_off = to, redraw(RD_FAST);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_OPEN) { pop(); rossini_open(a->id); return; }
	if (e->hot == HOT_ARCHIVE && a->vibe) { push(&archive_card); return; }
	if (e->hot == HOT_CHANGE && a->vibe) {   /* the Vibe code app, on this app ("vibecoder:change:ID": the user, 2026-11-30:
						 * "a 'Modify' button next to 'Archive' where we are able to tell the agent how to
						 * change the app") */
		char link[96];
		snprintf(link, sizeof(link), "vibecoder:change:%s", a->id);
		pop();
		rossini_open(link);
		return;
	}
	if (a->py && e->hot >= HOT_PYSW && e->hot < HOT_PYSW + 8) { pyapp_switch_flip(a->id, e->hot - HOT_PYSW); redraw(RD_FAST); return; }
	if (info_py(a) && e->hot >= HOT_PYF && e->hot < HOT_PYF + 20 * 8) {
		PySetting s;
		int i = (e->hot - HOT_PYF) / 20;
		if (pyapp_setting(info_py(a), i, &s) && s.kind == 'd') {   /* (the month over the page, with years; kept at the resume) */
			snprintf(set_date, sizeof(set_date), "%s", s.value), snprintf(set_was, sizeof(set_was), "%s", s.value);
			set_i = i, set_dating = 1;
			date_pick_years(set_date, 1);
			return;
		}
		if (s.kind == 't') {
			set_i = i;
			apps_note_field(s.label, s.note, s.value, set_text_done);
			return;
		}
		if (s.kind == 'm' || s.kind == 'v') { set_i = i, pick_card(&s); return; }
		pyapp_setting_pick(info_py(a), i, (e->hot - HOT_PYF) % 20);
		redraw(RD_FAST);
		return;
	}
	if (a->settings_tap) a->settings_tap(e);
}
Screen app_info_screen = {.name = "app_info", .draw = info_draw, .event = info_event, .enter = info_enter, .resume = info_resume};

/* ---- News: a stub (the user, 2026-11-04: "we used to have a news app but had never built it out") ------------- */
static void news_draw(void) {
	clear_screen(WHITE);
	header("News", NULL, 0);
	tile_dark_begin(), icon_tile(DW / 2, 360, 160);
	icon_news_pile(DW / 2, 360, 160 * 0.78, WHITE), tile_dark_end(DW / 2, 360, 160, 0);
	text_box(SEMI, 14, MARGIN, 480, DW - 2 * MARGIN, 60, CENTRE, BLACK, "Not built yet");
	text_wrap(SANS, 10, MARGIN + 60, 560, DW - 2 * MARGIN - 120, 3, 0, CENTRE, DARK,
		  "A place for the news and newsletters, someday. Papers has arXiv's new papers in the meantime.");
}
static void news_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
}
Screen news_screen = {.name = "news", .draw = news_draw, .event = news_event};
