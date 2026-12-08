/*
 * markup.c — drawing on a picture with a finger, as a marker would (2026-12-07; the screenshot's Markup since
 * 2026-11-16, in screenshot.c until then). The user: "I'd like the screenshot to be shrunk ever-so-slightly such that
 * we don't have UI hovering over the screenshot itself … it allows me to circle something that's right near the edge
 * of the screen. Also, I'd like to be able to markup a screenshot submitted as a ticket … the black and white
 * screenshot with a faintly-transparent red "marker" will make it easy for an agent to "see" what I mean."
 *
 *   markup_open    the screen: the picture a little smaller than the panel, framed, with room round it (a stroke can
 *                  start or end off it: only what is on it is kept), the toolbar under it (Cancel, Undo, Done).
 *                  On the e-ink the marker is a see-through dotted grey over what it covers (text still legible)
 *   markup_png     the picture with its marks as a PNG: the marks faintly red (RGB), none: grey as it was
 *   markup_gray    … as grey, as the e-ink shows it (a preview)
 *   markup_save / markup_load   the strokes as text (a ticket's ID.marks: marked up again later, its Undo still works)
 *
 * A stroke is points in the picture's own pixels (floats; off it too: a circle round something at its edge); x
 * MARKUP_UP is a pen-up between strokes. The marker is a round
 * pen MK_R picture pixels in radius; where strokes overlap it is no darker (a mask, not ink laid twice).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rossini.h"

int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

#define UP(x) ((x) <= MARKUP_UP / 2)
#define MK_R 9.0          /* the marker's radius, picture px (18 px: about 13 design units at full size) */
#define DARK_K 0.55       /* the e-ink's marker: what it covers × this */
#define RED_A 0.42        /* the PNG's: this much red laid over */

/* ---- the marks as a mask ---------------------------------------------------------------------------------------- */
/* the segment (x0, y0)–(x1, y1), radius R, set in MASK (W × H); all in its pixels */
static void stamp(unsigned char *mask, int w, int h, double x0, double y0, double x1, double y1, double r) {
	int bx0 = (int)floor(fmin(x0, x1) - r), bx1 = (int)ceil(fmax(x0, x1) + r);
	int by0 = (int)floor(fmin(y0, y1) - r), by1 = (int)ceil(fmax(y0, y1) + r);
	if (bx0 < 0) bx0 = 0;
	if (by0 < 0) by0 = 0;
	if (bx1 > w - 1) bx1 = w - 1;
	if (by1 > h - 1) by1 = h - 1;
	double dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy, r2 = r * r;
	for (int y = by0; y <= by1; y++)
		for (int x = bx0; x <= bx1; x++) {
			double px_ = x + 0.5 - x0, py_ = y + 0.5 - y0, t = l2 > 0 ? (px_ * dx + py_ * dy) / l2 : 0;
			t = t < 0 ? 0 : t > 1 ? 1 : t;
			double ex = px_ - t * dx, ey = py_ - t * dy;
			if (ex * ex + ey * ey <= r2) mask[(size_t)y * w + x] = 1;
		}
}
/* every stroke of PTS (NP points, picture px) into MASK (W × H), scaled by S */
static void stamp_all(unsigned char *mask, int w, int h, const float *pts, int np, double s, double r) {
	for (int i = 0; i < np; i++) {
		if (UP(pts[2 * i])) continue;
		int first = i == 0 || UP(pts[2 * (i - 1)]);
		int j = first ? i : i - 1;
		stamp(mask, w, h, pts[2 * j] * s, pts[2 * j + 1] * s, pts[2 * i] * s, pts[2 * i + 1] * s, r);
	}
}
static int any_stroke(const float *pts, int np) {
	for (int i = 0; i < np; i++)
		if (!UP(pts[2 * i])) return 1;
	return 0;
}

int markup_png(const char *path, const unsigned char *gray, int w, int h, int stride_, const float *pts, int np) {
	if (!any_stroke(pts, np)) return stbi_write_png(path, w, h, 1, gray, stride_) ? 0 : -1;
	unsigned char *mask = calloc((size_t)w * h, 1), *rgb = malloc((size_t)w * h * 3);
	int ok = 0;
	if (mask && rgb) {
		stamp_all(mask, w, h, pts, np, 1, MK_R);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				int g = gray[(size_t)y * stride_ + x];
				unsigned char *o = rgb + ((size_t)y * w + x) * 3;
				if (mask[(size_t)y * w + x]) {
					int k = (int)lround(g * (1 - RED_A));
					o[0] = (unsigned char)lround(k + 255 * RED_A), o[1] = o[2] = (unsigned char)k;
				} else o[0] = o[1] = o[2] = (unsigned char)g;
			}
		ok = stbi_write_png(path, w, h, 3, rgb, w * 3) != 0;
	}
	free(mask), free(rgb);
	return ok ? 0 : -1;
}
void markup_gray(unsigned char *dst, const unsigned char *gray, int w, int h, int stride_, const float *pts, int np) {
	for (int y = 0; y < h; y++) memcpy(dst + (size_t)y * w, gray + (size_t)y * stride_, (size_t)w);
	if (!any_stroke(pts, np)) return;
	unsigned char *mask = calloc((size_t)w * h, 1);
	if (!mask) return;
	stamp_all(mask, w, h, pts, np, 1, MK_R);
	for (size_t i = 0; i < (size_t)w * h; i++)
		if (mask[i]) dst[i] = (unsigned char)(dst[i] * DARK_K);
	free(mask);
}
int markup_save(const char *path, const float *pts, int np) {   /* a stroke a line: "x,y x,y …" */
	FILE *f = fopen(path, "w");
	if (!f) return -1;
	for (int i = 0; i < np; i++) {
		if (UP(pts[2 * i])) { fputc('\n', f); continue; }
		fprintf(f, "%s%.1f,%.1f", i == 0 || UP(pts[2 * (i - 1)]) ? "" : " ", pts[2 * i], pts[2 * i + 1]);
	}
	if (np) fputc('\n', f);
	return fclose(f) ? -1 : 0;
}
int markup_load(const char *path, float *pts, int max) {   /* the points read (0: none, or no file) */
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	int n = 0;
	static char line[1 << 16];
	while (fgets(line, sizeof(line), f)) {
		int start = n;
		for (char *s = line; *s && n < max - 1;) {
			float x, y;
			int used;
			if (sscanf(s, " %f,%f%n", &x, &y, &used) != 2) break;
			if (n == start && n > 0) pts[2 * n] = pts[2 * n + 1] = MARKUP_UP, n++;   /* (a pen-up before it) */
			pts[2 * n] = x, pts[2 * n + 1] = y, n++;
			s += used;
		}
	}
	fclose(f);
	return n;
}

/* ---- the screen ------------------------------------------------------------------------------------------------- */
#define TB_W 520.0
#define TB_H 76.0
#define TB_X ((DW - TB_W) / 2)
#define TB_Y (DH - TB_H - 14)
#define PIC_TOP 16.0
#define PIC_BOT (TB_Y - 16)   /* the picture: from PIC_TOP to here, centred, with room at the sides */
#define ROOM 26.0             /* … at least this much */
static const unsigned char *src;   /* the picture (the caller's, while the screen is up) */
static int sw, sh, sstride;
static float *out_pts, *pts;       /* the caller's strokes (written at Done), and the ones being drawn */
static int *out_np, out_max, np, drawing;
static void (*on_done)(void);
static Gray disp;                  /* the picture at the screen's size */
static unsigned char *dmask;       /* the marks at that size */
static int ox, oy;                 /* its top left (device px) */
static double sc;                  /* picture px → its px */
static Rect dirty;
enum { HOT_UNDO = 300, HOT_CANCEL, HOT_DONE };

static int on_toolbar(double x, double y) { return x >= TB_X - 10 && x <= TB_X + TB_W + 10 && y >= TB_Y - 10; }
static void layout(void) {
	gray_free(&disp), free(dmask), dmask = NULL;
	double aw = px(DW - 2 * ROOM), ah = px(PIC_BOT - PIC_TOP);
	sc = fmin(aw / sw, ah / sh);
	if (sc > 1) sc = 1;
	disp.w = (int)(sw * sc), disp.h = (int)(sh * sc);
	if (disp.w < 1 || disp.h < 1 || !(disp.px = malloc((size_t)disp.w * disp.h)) || !(dmask = calloc((size_t)disp.w * disp.h, 1))) {
		gray_free(&disp);
		return;
	}
	for (int y = 0; y < disp.h; y++) {   /* each pixel a box's mean */
		int y0 = (int)(y / sc), y1 = (int)((y + 1) / sc);
		if (y1 <= y0) y1 = y0 + 1;
		if (y1 > sh) y1 = sh;
		for (int x = 0; x < disp.w; x++) {
			int x0 = (int)(x / sc), x1 = (int)((x + 1) / sc);
			if (x1 <= x0) x1 = x0 + 1;
			if (x1 > sw) x1 = sw;
			unsigned sum = 0, k = 0;
			for (int yy = y0; yy < y1; yy++)
				for (int xx = x0; xx < x1; xx++) sum += src[(size_t)yy * sstride + xx], k++;
			disp.px[(size_t)y * disp.w + x] = (unsigned char)(k ? sum / k : 255);
		}
	}
	ox = (int)lround(X(DW / 2)) - disp.w / 2, oy = (int)lround(Y((PIC_TOP + PIC_BOT) / 2)) - disp.h / 2;
}
static void restamp(void) {
	if (!dmask) return;
	memset(dmask, 0, (size_t)disp.w * disp.h);
	stamp_all(dmask, disp.w, disp.h, pts, np, sc, MK_R * sc);
}
/* The marker on the panel is dithered, black or white dots (a 4 × 4 Bayer pattern) as dark as the highlighter's grey
 * would be: a stroke is drawn with DU as the finger moves, and DU shows only black and white. A true grey (as first
 * built, 2026-12-07) came out white under DU, so nothing showed while drawing, and the GL16 sent at the lift didn't
 * show it either (on the Basic, sent while the DU was still inking): the user saw nothing, then ghosts when it closed */
static const unsigned char BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
static unsigned char marked_px(int v, int x, int y) { return v * DARK_K > BAYER[y & 3][x & 3] * 16 + 8 ? WHITE : BLACK; }
/* the picture with its marks, display px X0..X1 × Y0..Y1, into the framebuffer */
static void paint(int x0, int y0, int x1, int y1) {
	if (!disp.px) return;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > disp.w) x1 = disp.w;
	if (y1 > disp.h) y1 = disp.h;
	for (int y = y0; y < y1; y++) {
		unsigned char *o = fb + (size_t)(oy + y) * stride + ox;
		const unsigned char *s = disp.px + (size_t)y * disp.w, *m = dmask + (size_t)y * disp.w;
		for (int x = x0; x < x1; x++) o[x] = m[x] ? marked_px(s[x], ox + x, oy + y) : s[x];
	}
}
static void toolbar(void) {
	round_rect(TB_X + 5, TB_Y + 5, TB_W, TB_H, TB_H / 2, BLACK);
	round_rect(TB_X, TB_Y, TB_W, TB_H, TB_H / 2, WHITE);
	round_frame(TB_X, TB_Y, TB_W, TB_H, TB_H / 2, 3, BLACK);
	double bw = (TB_W - 40) / 3, y = TB_Y + 9, h = TB_H - 18;
	button(HOT_CANCEL, TB_X + 10, y, bw, h, "Cancel", 0);
	button(HOT_UNDO, TB_X + 20 + bw, y, bw, h, "Undo", 0);
	button(HOT_DONE, TB_X + 30 + 2 * bw, y, bw, h, "Done", 1);
}
static void mk_draw(void) {
	clear_screen(WHITE);
	if (!disp.px) layout(), restamp();
	if (disp.px) {
		double x = ux(ox), y = uy(oy), w = disp.w / U, h = disp.h / U;
		round_frame(x - 3, y - 3, w + 6, h + 6, 3, 2, BLACK);
		paint(0, 0, disp.w, disp.h);
	}
	toolbar();
}
static void add_point(double x, double y) {   /* (picture px) */
	if (np >= MARKUP_MAX) return;
	pts[2 * np] = (float)x, pts[2 * np + 1] = (float)y, np++;
}
/* the newest segment (or dot) into the mask and onto the screen */
static void show_last(void) {
	if (!dmask || !np || UP(pts[2 * (np - 1)])) return;
	int i = np - 1, j = i > 0 && !UP(pts[2 * (i - 1)]) ? i - 1 : i;
	double x0 = pts[2 * j] * sc, y0 = pts[2 * j + 1] * sc, x1 = pts[2 * i] * sc, y1 = pts[2 * i + 1] * sc, r = MK_R * sc;
	stamp(dmask, disp.w, disp.h, x0, y0, x1, y1, r);
	int bx0 = (int)floor(fmin(x0, x1) - r) - 1, by0 = (int)floor(fmin(y0, y1) - r) - 1;
	int bx1 = (int)ceil(fmax(x0, x1) + r) + 2, by1 = (int)ceil(fmax(y0, y1) + r) + 2;
	paint(bx0, by0, bx1, by1);
	if (bx0 < 0) bx0 = 0;
	if (by0 < 0) by0 = 0;
	if (bx1 > disp.w) bx1 = disp.w;
	if (by1 > disp.h) by1 = disp.h;
	if (bx1 <= bx0 || by1 <= by0) return;
	Rect rr = {ox + bx0, oy + by0, bx1 - bx0, by1 - by0};
	dirty = rect_empty(dirty) ? rr : rect_union(dirty, rr);
}
static double pic_x(double x) { return (X(x) - ox) / sc; }
static double pic_y(double y) { return (Y(y) - oy) / sc; }
static void mk_event(const Ev *e) {
	if (e->type == EV_DOWN && !on_toolbar(e->x, e->y) && pts && disp.px) {
		if (np) add_point(MARKUP_UP, MARKUP_UP);   /* (a pen-up first) */
		add_point(pic_x(e->x), pic_y(e->y));
		drawing = 1;
		show_last();
		return;
	}
	if (e->type == EV_MOVE && drawing) {
		double x = pic_x(e->x), y = pic_y(e->y), x0 = pts[2 * (np - 1)], y0 = pts[2 * (np - 1) + 1];
		if (fabs(x - x0) + fabs(y - y0) < 3) return;
		add_point(x, y);
		show_last();
		return;
	}
	if (e->type == EV_UP && drawing) { drawing = 0; return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_CANCEL) { logm("markup: cancelled"); pop(); return; }
	if (e->hot == HOT_UNDO) {   /* the last stroke off */
		int i = np - 1;
		while (i > 0 && !UP(pts[2 * i])) i--;
		np = i > 0 ? i : 0;
		restamp();
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_DONE) {
		int n = np < out_max ? np : out_max, k = 0;
		memcpy(out_pts, pts, sizeof(float) * 2 * (size_t)n), *out_np = n;
		for (int i = 0; i < n; i++) k += !UP(pts[2 * i]) && (i == 0 || UP(pts[2 * (i - 1)]));
		logm("markup: done (%d stroke%s)", k, k == 1 ? "" : "s");
		void (*cb)(void) = on_done;
		pop();
		if (cb) cb();
	}
}
static void mk_flush(void) {
	if (!rect_empty(dirty)) update(dirty, WF_DU, 0), dirty = (Rect){0, 0, 0, 0};
}
static void mk_leave(void) { gray_free(&disp), free(dmask), dmask = NULL; }
static void mk_enter(void) {   /* (the Mac's shots open it bare: the screenshot's stand-in, a stroke on it) */
	static Gray g;
	static float demo[8];
	static int dn;
	if (src || !getenv("KAPPS_PREVIEW")) return;
	char p[600];
	snprintf(p, sizeof(p), "%s/icons/ss-today.png", kapps_dir);
	if (!g.px) g = image_load(p, W, H);
	if (!g.px) return;
	src = g.px, sw = g.w, sh = g.h, sstride = g.w;
	float d[] = {(float)(g.w * 0.08), (float)(g.h * 0.30), (float)(g.w * 0.45), (float)(g.h * 0.30)};
	memcpy(demo, d, sizeof(d)), dn = 2;
	if (!pts) pts = malloc(sizeof(float) * 2 * MARKUP_MAX);
	if (pts) memcpy(pts, demo, sizeof(d)), np = 2;
	out_pts = demo, out_np = &dn, out_max = 4, on_done = NULL;
}
Screen markup_screen = {.name = "markup", .enter = mk_enter, .draw = mk_draw, .event = mk_event, .flush = mk_flush, .leave = mk_leave, .moves = 1,
		       .no_home = 1};   /* (a stroke up from the bottom is ink, not Home) */

void markup_open(const unsigned char *gray, int w, int h, int stride_, float *p, int *n, int max, void (*done)(void)) {
	if (!gray || w < 1 || h < 1) return;
	if (!pts) pts = malloc(sizeof(float) * 2 * MARKUP_MAX);
	if (!pts) return;
	src = gray, sw = w, sh = h, sstride = stride_;
	out_pts = p, out_np = n, out_max = max < MARKUP_MAX ? max : MARKUP_MAX, on_done = done;
	np = *n < out_max ? *n : out_max, drawing = 0;
	memcpy(pts, p, sizeof(float) * 2 * (size_t)np);   /* (the marks it has: Undo takes them off too) */
	dirty = (Rect){0, 0, 0, 0};
	gray_free(&disp);
	push(&markup_screen);
}
