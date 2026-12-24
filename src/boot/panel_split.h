/*
 * panel_split.h — where a refresh has colour in it, and where it has none.
 *
 * The Kaleido 3 panel takes about 325 ms over a grey refresh and 650 to 710 over one in colour, however small the
 * coloured part is: three coloured icons made all of Home wait for them. It drives separate areas at the same time, so
 * a refresh with some colour goes out in parts: the grey ones first, usable in half the time, and the coloured ones,
 * which finish after them. Measured on the slate: three grey areas done at 370 to 390 ms, the colour beside them at 580.
 *
 * The parts cover the refresh exactly and never overlap: over an area still being driven the panel waits (grey over
 * all and then colour over one icon took 840 ms). They are few, since each more starts a little later.
 */
#ifndef PANEL_SPLIT_H
#define PANEL_SPLIT_H
#include <stdint.h>
#include <string.h>

#define PS_CELL 32        /* the grid colour is looked for by, in pixels */
#define PS_COLS 64
#define PS_ROWS 64
#define PS_MAXCOL 2       /* coloured parts at most (a third made ten grey ones on Home, the last of them 100 ms late) … */
#define PS_MAXGREY 16     /* … and grey ones */
#define PS_WORTH 60       /* more of it coloured than this (percent): one refresh in colour for all of it */
typedef struct { int x, y, w, h; } PsRect;
typedef struct { PsRect grey[PS_MAXGREY], col[PS_MAXCOL]; int ngrey, ncol; } PanelSplit;

static int ps_touch(const PsRect *a, const PsRect *b) {   /* they overlap, or lie within a cell of each other */
	return a->x <= b->x + b->w + 1 && b->x <= a->x + a->w + 1 && a->y <= b->y + b->h + 1 && b->y <= a->y + a->h + 1;
}
static PsRect ps_union(PsRect a, PsRect b) {
	int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w, y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
	PsRect r = {a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, 0, 0};
	r.w = x1 - r.x, r.h = y1 - r.y;
	return r;
}
static void ps_put(PsRect *v, int *n, PsRect r) {   /* R among V: joined with all it touches */
	for (int i = 0; i < *n;) {
		if (ps_touch(&v[i], &r)) r = ps_union(v[i], r), v[i] = v[--*n], i = 0;
		else i++;
	}
	v[(*n)++] = r;
}
/* the coloured cells of CELL (a grid from the screen's corner), in the region R (pixels), as parts. 1: *O is filled,
 * to be sent grey first; 0: not worth parting (no colour, or mostly colour) */
static int panel_split(unsigned char cell[PS_ROWS][PS_COLS], PsRect R, PanelSplit *o) {
	PsRect v[PS_COLS * 2];   /* (in cells) */
	int n = 0;
	memset(o, 0, sizeof(*o));
	int cx0 = R.x / PS_CELL, cy0 = R.y / PS_CELL, cx1 = (R.x + R.w - 1) / PS_CELL, cy1 = (R.y + R.h - 1) / PS_CELL;
	if (R.w <= 0 || R.h <= 0 || cx1 >= PS_COLS || cy1 >= PS_ROWS) return 0;
	for (int y = cy0; y <= cy1; y++)
		for (int x = cx0; x <= cx1; x++) {
			if (!cell[y][x]) continue;
			PsRect run = {x, y, 1, 1};
			while (x + 1 <= cx1 && cell[y][x + 1]) x++, run.w++;
			if (n >= PS_COLS * 2 - 1) return 0;
			ps_put(v, &n, run);
		}
	if (!n) return 0;
	while (n > PS_MAXCOL) {   /* too many: the two that cost the least joined are */
		int bi = 0, bj = 1, best = -1;
		for (int i = 0; i < n; i++)
			for (int j = i + 1; j < n; j++) {
				PsRect u = ps_union(v[i], v[j]);
				int cost = u.w * u.h - v[i].w * v[i].h - v[j].w * v[j].h;
				if (best < 0 || cost < best) best = cost, bi = i, bj = j;
			}
		PsRect u = ps_union(v[bi], v[bj]);
		v[bj] = v[--n], v[bi] = v[--n];   /* (bi < bj) */
		ps_put(v, &n, u);
	}
	long area = 0;
	for (int i = 0; i < n; i++) {   /* to pixels, inside R */
		int x0 = v[i].x * PS_CELL, y0 = v[i].y * PS_CELL, x1 = x0 + v[i].w * PS_CELL, y1 = y0 + v[i].h * PS_CELL;
		if (x0 < R.x) x0 = R.x;
		if (y0 < R.y) y0 = R.y;
		if (x1 > R.x + R.w) x1 = R.x + R.w;
		if (y1 > R.y + R.h) y1 = R.y + R.h;
		o->col[i] = (PsRect){x0, y0, x1 - x0, y1 - y0};
		area += (long)(x1 - x0) * (y1 - y0);
	}
	o->ncol = n;
	if (area * 100 > (long)R.w * R.h * PS_WORTH) return 0;
	int ys[2 * PS_MAXCOL + 2], ny = 0;   /* the slabs between the coloured parts' edges */
	ys[ny++] = R.y, ys[ny++] = R.y + R.h;
	for (int i = 0; i < n; i++) ys[ny++] = o->col[i].y, ys[ny++] = o->col[i].y + o->col[i].h;
	for (int i = 1; i < ny; i++)
		for (int j = i; j > 0 && ys[j - 1] > ys[j]; j--) { int t = ys[j]; ys[j] = ys[j - 1], ys[j - 1] = t; }
	for (int k = 0; k + 1 < ny; k++) {
		int y0 = ys[k], y1 = ys[k + 1], x = R.x;
		if (y1 <= y0) continue;
		while (x < R.x + R.w) {
			int e = R.x + R.w, skip = 0;   /* from x: to the next coloured part of this slab, or past the one here */
			for (int i = 0; i < n; i++) {
				const PsRect *c = &o->col[i];
				if (c->y >= y1 || c->y + c->h <= y0) continue;
				if (c->x <= x && x < c->x + c->w) skip = c->x + c->w;
				else if (c->x > x && c->x < e) e = c->x;
			}
			if (skip) { x = skip; continue; }
			int g = 0;   /* (the same span of the slab above it goes on) */
			while (g < o->ngrey && !(o->grey[g].x == x && o->grey[g].w == e - x && o->grey[g].y + o->grey[g].h == y0)) g++;
			if (g < o->ngrey) o->grey[g].h += y1 - y0;
			else if (o->ngrey < PS_MAXGREY) o->grey[o->ngrey++] = (PsRect){x, y0, e - x, y1 - y0};
			else return 0;
			x = e;
		}
	}
	for (int i = 1; i < o->ngrey; i++)   /* the largest first: it is most of what is read */
		for (int j = i; j > 0 && (long)o->grey[j].w * o->grey[j].h > (long)o->grey[j - 1].w * o->grey[j - 1].h; j--) {
			PsRect t = o->grey[j];
			o->grey[j] = o->grey[j - 1], o->grey[j - 1] = t;
		}
	return o->ngrey > 0;
}
#endif
