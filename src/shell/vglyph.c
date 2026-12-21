/*
 * vglyph.c — microphone waveform glyph rendered as a grid of halftone dots (vglyph.h).
 *
 * VG_COLS columns of dots VG_P apart, `rows` rows above and below a middle line that is always there. The columns are
 * lobes (LOBES: how many columns each), a lobe as tall as two of the voice's twenty bands are loud (BANDS: the loud
 * middle bands in the wide lobes), the whole line swelling a little with how loud the voice is. A dot is whole along
 * the middle and shrinks over a column's last rows. Under them a faint grid: squares of two pixels, all black (a
 * round dot that small is mostly grey edge, which a two-level frame would turn black or white).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "vglyph.h"

#define VG_R 5.5        /* the biggest dot's radius */
#define VG_PACE 170.0   /* a frame no sooner than this after the last (A2 inks ~120–160 ms) */
#define NLOBES 12
static const int LOBES[NLOBES] = {3, 5, 4, 6, 3, 5, 7, 4, 3, 5, 4, 3};
static const int BANDS[NLOBES][2] = {{0, 15}, {4, 13}, {17, 6}, {9, 10}, {2, 18}, {7, 12}, {8, 11}, {14, 5}, {19, 1}, {6, 9}, {3, 16}, {12, 2}};

static int nrows(const VGlyph *g) { return g->rows < 1 ? 1 : g->rows > 24 ? 24 : g->rows; }
static int ncols(const VGlyph *g) { return g->cols > 0 && g->cols < VG_COLS ? g->cols : VG_COLS; }
double vglyph_h(const VGlyph *g) { return (2 * nrows(g) + 1) * VG_P; }
double vglyph_w(const VGlyph *g) { return ncols(g) * VG_P; }
Rect vglyph_rect(const VGlyph *g) { return drect(g->x - 2, g->y - 2, vglyph_w(g) + 4, vglyph_h(g) + 4); }
void vglyph_reset(VGlyph *g, double hold_ms) {
	memset(g->lv, 0, sizeof(g->lv)), memset(g->shown, 0, sizeof(g->shown));
	g->next = now_ms() + hold_ms;
}
void vglyph_wave(VGlyph *g, const char *l) {
	char *e;
	int v[21], c = 0, nr = nrows(g);
	v[0] = (int)strtol(l, &e, 10);
	for (int b = 1; b < 21; b++) v[b] = (int)strtol(e, &e, 10);
	for (int b = 0; b < 21; b++) if (v[b] < 0 || v[b] > 99) v[b] = 0;
	for (int k = 0; k < NLOBES; k++) {
		double a = v[1 + BANDS[k][0]] / 99.0, b = v[1 + BANDS[k][1]] / 99.0, wd = LOBES[k];
		double pk = 0.7 * fmax(a, b) + 0.3 * fmin(a, b);
		for (int i = 0; i < LOBES[k]; i++, c++) {
			double tri = 1.0 - fabs(i + 0.5 - wd / 2) / (wd / 2 + 0.5);   /* (a lobe: tallest at its middle) */
			g->lv[c] = (unsigned char)(2 * nr * fmin(1.0, 0.16 * v[0] / 99.0 + 1.05 * pk * (0.3 + 0.7 * tri)) + 0.5);
		}
	}
}
static void vglyph_paint(VGlyph *g, const unsigned char *vals) {
	Rect was = current_clip();
	int nr = nrows(g);
	double cy = g->y + (nr + 0.5) * VG_P;
	set_clip(vglyph_rect(g));
	fill_rect(g->x - 4, g->y - 4, vglyph_w(g) + 8, vglyph_h(g) + 8, WHITE);
	for (int c = 0; c < ncols(g); c++) {
		double cx = g->x + (c + 0.5) * VG_P, a = vals[c] / 2.0;
		for (int r = 0; r <= 2 * nr; r++)
			if (r != nr) fill_rect(cx - 0.7, g->y + (r + 0.5) * VG_P - 0.7, 1.4, 1.4, BLACK);
		for (int j = 0; j <= nr && j <= (int)a + 1; j++) {
			double r = VG_R * fmin(1.0, (a + 1.0 - j) / 2.6);
			if (r < 1.5) break;
			disc(cx, cy - j * VG_P, r, BLACK);
			if (j) disc(cx, cy + j * VG_P, r, BLACK);
		}
	}
	set_clip(was);
}
void vglyph_draw(VGlyph *g) {
	vglyph_paint(g, g->lv);
	memcpy(g->shown, g->lv, sizeof(g->shown));
}
void vglyph_draw_shown(VGlyph *g) {
	vglyph_paint(g, g->shown);
}
int vglyph_frame(VGlyph *g, int ink) {
	if (redraw_pending() || now_ms() < g->next) return 0;
	if (!memcmp(g->lv, g->shown, (size_t)ncols(g))) return 0;   /* (no dot changed: a pause in the talk refreshes nothing) */
	if (ink && ink_busy(vglyph_rect(g))) return 0;
	vglyph_draw(g);
	update(vglyph_rect(g), WF_A2, 0);
	g->next = now_ms() + VG_PACE;
	return 1;
}
