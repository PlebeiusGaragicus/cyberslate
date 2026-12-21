/*
 * vglyph.h — shared microphone waveform dot-grid glyph (vglyph.c).
 * Used by dictation (dictate.c) and Python apps via d.vglyph() (pyapp.c/pyapp_media.c).
 */
#ifndef VGLYPH_H
#define VGLYPH_H
#include "ui.h"

#define VG_COLS 52                  /* columns of dots */
#define VG_P 12.0                   /* the dots' pitch (design units) */
#define VG_W (VG_COLS * VG_P)       /* the box's width */
typedef struct {
	double x, y;                    /* the box's top left: set it before the first draw */
	int rows;                       /* rows of dots above and below the middle line: 8 the big one, 3 a small row */
	int cols;                       /* columns drawn, from the left (0: VG_COLS; Voice mode's beside Send: fewer) */
	unsigned char lv[VG_COLS];      /* each column's height in half rows: to draw */
	unsigned char shown[VG_COLS];   /* … on the panel */
	double next;                    /* no frame before this (now_ms) */
} VGlyph;
double vglyph_h(const VGlyph *g);                  /* the box's height: (2 rows + 1) pitches */
double vglyph_w(const VGlyph *g);                  /* the box's width: cols pitches */
Rect vglyph_rect(const VGlyph *g);                 /* the box (a frame refreshes this, and nothing else) */
void vglyph_reset(VGlyph *g, double hold_ms);      /* at rest (a line of small dots); no frame for HOLD_MS (the screen's own refresh) */
void vglyph_wave(VGlyph *g, const char *line);     /* a `wave` line's numbers, "L B0 … B19" (mic_wave.h): the columns' heights */
void vglyph_draw(VGlyph *g);                       /* in a screen's draw: the box whole (white, the faint grid, the dots) */
void vglyph_draw_shown(VGlyph *g);                 /* restore currently inked dots into fb without advancing shown = lv */
/* A `wave` line came: the box drawn and refreshed alone, in A2, if a dot changed and a frame is due (none sooner than
 * 170 ms after the last, none with a redraw on its way; INK: none onto ink still wet in the box, for a screen that is
 * drawn again while it listens). 1: a frame went. Everything under the box must be white: a two-level frame turns a
 * grey it touches black or white. Its traces go with a flash when the listening ends (the caller's). */
int vglyph_frame(VGlyph *g, int ink);
#endif
