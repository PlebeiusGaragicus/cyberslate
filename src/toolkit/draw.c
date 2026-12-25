/*
 * draw.c — the framebuffer, scaling, and antialiased shapes.
 *
 * Shapes are drawn by signed distance: for each pixel near the shape, the
 * distance d (device px, negative inside) from the pixel centre to the edge
 * gives the coverage clamp(0.5 - d, 0, 1), which is blended towards the grey.
 * Rows are limited to the span the shape can touch, so a long thin line or a
 * big card costs little more than its edge pixels.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "qrcodegen.h"
#include "ui.h"

int W, H, stride;
double U = 1, OX, OY;
unsigned char *fb;
int inv_gray;   /* the fb stores 255 - grey (some Kindles) */
int fb_color;   /* 1 when running on a color e-ink panel (e.g. Kaleido 3) */
unsigned char *fb_rgb, *fb_rgb_tag, *fb_rgb_luma;
int fb_rgb_on;

static Rect clip;
static int tint_on, tint_mul, tint_r0, tint_g0, tint_b0, tint_r1, tint_g1, tint_b1;

static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
void draw_ramp_begin(int r0, int g0, int b0, int r1, int g1, int b1) {
	tint_mul = 0;
	if (fb_color && fb_rgb && fb_rgb_tag && fb_rgb_luma) {
		tint_on = 1;
		tint_r0 = clamp8(r0), tint_g0 = clamp8(g0), tint_b0 = clamp8(b0);
		tint_r1 = clamp8(r1), tint_g1 = clamp8(g1), tint_b1 = clamp8(b1);
	} else {
		tint_on = 0;
	}
}
void draw_tint_begin(int r, int g, int b) {
	int bg = (panel_inverted && panel_inverted()) ? 0 : 255;
	draw_ramp_begin(r, g, b, bg, bg, bg);
}
void draw_ink_begin(int r, int g, int b) { draw_ramp_begin(0, 0, 0, r, g, b); }
void draw_hl_begin(int r, int g, int b) {
	tint_mul = 1;
	tint_r0 = clamp8(r), tint_g0 = clamp8(g), tint_b0 = clamp8(b);
	tint_r1 = 255, tint_g1 = 255, tint_b1 = 255;
	tint_on = (fb_color && fb_rgb && fb_rgb_tag && fb_rgb_luma) ? 1 : 0;
}
void draw_tint_end(void) { tint_on = 0; tint_mul = 0; }
void draw_tint_reset(void) { tint_on = 0; tint_mul = 0; }
int draw_tint_active(void) { return tint_on; }
int draw_ramp_get(int *r0, int *g0, int *b0, int *r1, int *g1, int *b1) {
	if (!tint_on) return 0;
	if (r0) *r0 = tint_r0;
	if (g0) *g0 = tint_g0;
	if (b0) *b0 = tint_b0;
	if (r1) *r1 = tint_r1;
	if (g1) *g1 = tint_g1;
	if (b1) *b1 = tint_b1;
	return 1;
}

void draw_rgb_clear_rect(Rect r) {
	if (!fb_rgb_on || !fb_rgb_tag) return;
	r = rect_clamp(r);
	if (rect_empty(r)) return;
	if (r.x == 0 && r.y == 0 && r.w == W && r.h == H) {
		memset(fb_rgb_tag, 0, (size_t)W * (size_t)H);
		fb_rgb_on = 0;
		return;
	}
	for (int y = r.y; y < r.y + r.h; y++)
		memset(fb_rgb_tag + (size_t)y * (size_t)W + r.x, 0, (size_t)r.w);
}

double X(double x) { return OX + x * U; }
double Y(double y) { return OY + y * U; }
int px(double v) { return (int)lround(v * U); }
double ux(int devx) { return (devx - OX) / U; }
double uy(int devy) { return (devy - OY) / U; }

Rect drect(double x, double y, double w, double h) {
	int x0 = (int)lround(X(x)), y0 = (int)lround(Y(y));
	int x1 = (int)lround(X(x + w)), y1 = (int)lround(Y(y + h));
	return (Rect){x0, y0, x1 - x0, y1 - y0};
}
Rect rect_clamp(Rect r) {
	if (r.x < 0) r.w += r.x, r.x = 0;
	if (r.y < 0) r.h += r.y, r.y = 0;
	if (r.x + r.w > W) r.w = W - r.x;
	if (r.y + r.h > H) r.h = H - r.y;
	if (r.w < 0) r.w = 0;
	if (r.h < 0) r.h = 0;
	return r;
}
int rect_empty(Rect r) { return r.w <= 0 || r.h <= 0; }
Rect rect_union(Rect a, Rect b) {
	if (rect_empty(a)) return b;
	if (rect_empty(b)) return a;
	int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
	int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
	int y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
	return (Rect){x0, y0, x1 - x0, y1 - y0};
}
Rect full_screen(void) { return (Rect){0, 0, W, H}; }

void set_clip(Rect r) { clip = rect_clamp(r); }
void clear_clip(void) { clip = full_screen(); }
Rect current_clip(void) { return clip; }

/* ---- pixels ------------------------------------------------------------------ */
static inline unsigned char enc(int g) { return (unsigned char)(inv_gray ? 255 - g : g); }
static inline int dec(unsigned char v) { return inv_gray ? 255 - v : v; }

/* blend pixel (x,y) towards g by coverage a (0..255); no clip check */
static inline void blend(int x, int y, int g, int a) {
	unsigned char *p = fb + (size_t)y * stride + x;
	if (tint_mul) {
		/* Translucent darken (min) highlighter: idempotent across overlapping segment caps while preserving dark ink underneath. */
		int d = dec(*p);
		int hl_l = (tint_r0 * 77 + tint_g0 * 150 + tint_b0 * 29) >> 8;
		if (hl_l < 160) hl_l = 160;
		if (hl_l > 224) hl_l = 224;
		int ml = d < hl_l ? d : hl_l;
		int nv = d + ((ml - d) * a + 127) / 255;
		if (tint_on) {
			size_t idx = (size_t)y * (size_t)W + (size_t)x;
			int or_, og_, ob_;
			if (fb_rgb_on && fb_rgb_tag[idx] && *p == fb_rgb_luma[idx]) {
				or_ = fb_rgb[idx * 3u], og_ = fb_rgb[idx * 3u + 1u], ob_ = fb_rgb[idx * 3u + 2u];
			} else {
				int bg = (panel_inverted && panel_inverted()) ? (255 - d) : d;
				or_ = og_ = ob_ = bg;
			}
			int mr = or_ < tint_r0 ? or_ : tint_r0;
			int mg = og_ < tint_g0 ? og_ : tint_g0;
			int mb = ob_ < tint_b0 ? ob_ : tint_b0;
			fb_rgb[idx * 3u] = (unsigned char)(or_ + ((mr - or_) * a + 127) / 255);
			fb_rgb[idx * 3u + 1u] = (unsigned char)(og_ + ((mg - og_) * a + 127) / 255);
			fb_rgb[idx * 3u + 2u] = (unsigned char)(ob_ + ((mb - ob_) * a + 127) / 255);
			*p = enc(nv);
			fb_rgb_tag[idx] = 1;
			fb_rgb_luma[idx] = *p;
			fb_rgb_on = 1;
		} else {
			*p = enc(nv);
		}
		return;
	}
	if (!tint_on) {
		size_t idx = (size_t)y * (size_t)W + (size_t)x;
		if (a >= 255) {
			if (fb_rgb_on && fb_rgb_tag) fb_rgb_tag[idx] = 0;
			*p = enc(g);
			return;
		}
		int d = dec(*p), nv = d + ((g - d) * a + 127) / 255;
		if (fb_rgb_on && fb_rgb_tag && fb_rgb_tag[idx] && *p == fb_rgb_luma[idx]) {
			int or_ = fb_rgb[idx * 3u], og_ = fb_rgb[idx * 3u + 1u], ob_ = fb_rgb[idx * 3u + 2u];
			fb_rgb[idx * 3u] = (unsigned char)(or_ + ((g - or_) * a + 127) / 255);
			fb_rgb[idx * 3u + 1u] = (unsigned char)(og_ + ((g - og_) * a + 127) / 255);
			fb_rgb[idx * 3u + 2u] = (unsigned char)(ob_ + ((g - ob_) * a + 127) / 255);
			*p = enc(nv);
			fb_rgb_luma[idx] = *p;
			return;
		}
		if (fb_rgb_on && fb_rgb_tag) fb_rgb_tag[idx] = 0;
		*p = enc(nv);
		return;
	}
	size_t idx = (size_t)y * (size_t)W + (size_t)x;
	int tr = tint_r0 + ((tint_r1 - tint_r0) * g + 127) / 255;
	int tg = tint_g0 + ((tint_g1 - tint_g0) * g + 127) / 255;
	int tb = tint_b0 + ((tint_b1 - tint_b0) * g + 127) / 255;
	int nr, ng, nb;
	if (a >= 255) {
		*p = enc(g);
		nr = tr, ng = tg, nb = tb;
	} else {
		int d = dec(*p), or_, og_, ob_;
		if (fb_rgb_on && fb_rgb_tag[idx] && *p == fb_rgb_luma[idx]) {
			or_ = fb_rgb[idx * 3u], og_ = fb_rgb[idx * 3u + 1u], ob_ = fb_rgb[idx * 3u + 2u];
		} else {
			int bg = (panel_inverted && panel_inverted()) ? (255 - d) : d;
			or_ = og_ = ob_ = bg;
		}
		nr = or_ + ((tr - or_) * a + 127) / 255;
		ng = og_ + ((tg - og_) * a + 127) / 255;
		nb = ob_ + ((tb - ob_) * a + 127) / 255;
		*p = enc(d + ((g - d) * a + 127) / 255);
	}
	fb_rgb[idx * 3u] = (unsigned char)nr;
	fb_rgb[idx * 3u + 1u] = (unsigned char)ng;
	fb_rgb[idx * 3u + 2u] = (unsigned char)nb;
	fb_rgb_tag[idx] = 1;
	fb_rgb_luma[idx] = *p;
	fb_rgb_on = 1;
}
void draw_blend_px(int x, int y, int g, int a) { blend(x, y, g, a); }
static void span(int y, int x0, int x1, int g) {   /* solid, [x0, x1) */
	if (y < clip.y || y >= clip.y + clip.h) return;
	if (x0 < clip.x) x0 = clip.x;
	if (x1 > clip.x + clip.w) x1 = clip.x + clip.w;
	if (x1 > x0) {
		unsigned char pv = enc(g);
		memset(fb + (size_t)y * stride + x0, pv, x1 - x0);
		if (tint_on) {
			unsigned char tr = (unsigned char)(tint_r0 + ((tint_r1 - tint_r0) * g + 127) / 255);
			unsigned char tg = (unsigned char)(tint_g0 + ((tint_g1 - tint_g0) * g + 127) / 255);
			unsigned char tb = (unsigned char)(tint_b0 + ((tint_b1 - tint_b0) * g + 127) / 255);
			size_t row = (size_t)y * (size_t)W + (size_t)x0;
			int n = x1 - x0;
			memset(fb_rgb_tag + row, 1, (size_t)n);
			memset(fb_rgb_luma + row, pv, (size_t)n);
			unsigned char *dst = fb_rgb + row * 3u;
			for (int i = 0; i < n; i++) dst[3 * i] = tr, dst[3 * i + 1] = tg, dst[3 * i + 2] = tb;
			fb_rgb_on = 1;
		} else if (fb_rgb_on && fb_rgb_tag) {
			memset(fb_rgb_tag + (size_t)y * (size_t)W + x0, 0, (size_t)(x1 - x0));
		}
	}
}

void clear_screen(int g) {
	for (int y = 0; y < H; y++) memset(fb + (size_t)y * stride, enc(g), W);
	if (fb_rgb_on && fb_rgb_tag) {
		memset(fb_rgb_tag, 0, (size_t)W * (size_t)H);
		fb_rgb_on = 0;
	}
}

void fill_rect(double x, double y, double w, double h, int g) {
	Rect r = drect(x, y, w, h);
	if (x <= 0 && y <= 0 && x + w >= DW && y + h >= DH) r = (Rect){0, 0, W, H};
	for (int j = r.y; j < r.y + r.h; j++) span(j, r.x, r.x + r.w, g);
}
void hline(double x0, double x1, double y, double t, int g) {
	int th = px(t);
	if (th < 1) th = 1;
	int yy = (int)lround(Y(y));
	for (int j = yy; j < yy + th; j++) span(j, (int)lround(X(x0)), (int)lround(X(x1)), g);
}

/* ---- signed distance shapes ------------------------------------------------------ */
typedef double (*sdf_fn)(double x, double y, const double *k);

/* draw the shape whose sdf is f over device bbox [x0,x1)x[y0,y1); the optional
 * row function narrows each row to [*a, *b) */
typedef void (*row_fn)(int y, const double *k, double *a, double *b);
static void shade(int x0, int y0, int x1, int y1, sdf_fn f, row_fn rf, const double *k, int g) {
	if (x0 < clip.x) x0 = clip.x;
	if (y0 < clip.y) y0 = clip.y;
	if (x1 > clip.x + clip.w) x1 = clip.x + clip.w;
	if (y1 > clip.y + clip.h) y1 = clip.y + clip.h;
	for (int y = y0; y < y1; y++) {
		int a = x0, b = x1;
		if (rf) {
			double fa, fb_;
			rf(y, k, &fa, &fb_);
			if (fa > a) a = (int)floor(fa);
			if (fb_ < b) b = (int)ceil(fb_);
		}
		for (int x = a; x < b; x++) {
			double d = f(x + 0.5, y + 0.5, k);
			if (d >= 0.5) continue;
			if (d <= -0.5) {
				/* run of solid pixels: find its end cheaply by stepping */
				blend(x, y, g, 255);
				continue;
			}
			blend(x, y, g, (int)((0.5 - d) * 255 + 0.5));
		}
	}
}

/* rounded box: k = cx, cy, half w, half h, radius */
static double sdf_rbox(double x, double y, const double *k) {
	double qx = fabs(x - k[0]) - k[2] + k[4], qy = fabs(y - k[1]) - k[3] + k[4];
	double ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
	double in = qx > qy ? qx : qy;
	return hypot(ox, oy) + (in < 0 ? in : 0) - k[4];
}

static void rbox(double x0, double y0, double x1, double y1, double r, int g) {   /* device coords */
	double hw = (x1 - x0) / 2, hh = (y1 - y0) / 2;
	if (hw <= 0 || hh <= 0) return;
	if (r > hw) r = hw;
	if (r > hh) r = hh;
	if (r < 0) r = 0;
	double k[5] = {(x0 + x1) / 2, (y0 + y1) / 2, hw, hh, r};
	int iy0 = (int)floor(y0), iy1 = (int)ceil(y1), ix0 = (int)floor(x0), ix1 = (int)ceil(x1);
	/* middle rows (below the corners) are solid between the AA edges */
	int sy0 = (int)ceil(y0 + r + 1), sy1 = (int)floor(y1 - r - 1);
	int sx0 = (int)ceil(x0 + 1), sx1 = (int)floor(x1 - 1);
	for (int y = iy0; y < iy1; y++) {
		/* a row through the corners (pills and discs are nothing else): pixels at least 1.5 px inside the edge are
		 * solid, bounded by the corner circle, so only the edge spans run the SDF */
		if (r >= 2 && !(y >= sy0 && y < sy1 && sx1 > sx0)) {
			double qy = fabs(y + 0.5 - k[1]) - hh + r, in = r - 1.5;
			if (qy < 0) qy = 0;
			if (qy < in) {
				double ws = hw - r + sqrt(in * in - qy * qy) - 1.0;   /* half the solid run */
				int xa = (int)ceil(k[0] - ws - 0.5), xb = (int)floor(k[0] + ws - 0.5);   /* (pixel centres within it) */
				if (ws > 0 && xb >= xa) {
					shade(ix0, y, xa, y + 1, sdf_rbox, NULL, k, g);
					span(y, xa, xb + 1, g);
					shade(xb + 1, y, ix1, y + 1, sdf_rbox, NULL, k, g);
					continue;
				}
			}
		}
		if (y >= sy0 && y < sy1 && sx1 > sx0) {
			shade(ix0, y, sx0, y + 1, sdf_rbox, NULL, k, g);
			span(y, sx0, sx1, g);
			shade(sx1, y, ix1, y + 1, sdf_rbox, NULL, k, g);
		} else {
			shade(ix0, y, ix1, y + 1, sdf_rbox, NULL, k, g);
		}
	}
}

void round_rect(double x, double y, double w, double h, double r, int g) {
	rbox(X(x), Y(y), X(x + w), Y(y + h), r * U, g);
}

/* outline: k = outer box (5) + inner box (5) */
static double sdf_rframe(double x, double y, const double *k) {
	double o = sdf_rbox(x, y, k), i = sdf_rbox(x, y, k + 5);
	return o > -i ? o : -i;
}
void round_frame(double x, double y, double w, double h, double r, double t, int g) {
	double x0 = X(x), y0 = Y(y), x1 = X(x + w), y1 = Y(y + h), tt = t * U, rr = r * U;
	double hw = (x1 - x0) / 2, hh = (y1 - y0) / 2;
	if (hw <= 0 || hh <= 0) return;
	if (rr > hw) rr = hw;
	if (rr > hh) rr = hh;
	double ri = rr - tt;
	if (ri < 0) ri = 0;
	double k[10] = {(x0 + x1) / 2, (y0 + y1) / 2, hw, hh, rr, (x0 + x1) / 2, (y0 + y1) / 2, hw - tt, hh - tt, ri};
	int iy0 = (int)floor(y0), iy1 = (int)ceil(y1), ix0 = (int)floor(x0), ix1 = (int)ceil(x1);
	int sy0 = (int)ceil(y0 + rr + 1), sy1 = (int)floor(y1 - rr - 1);
	int ex = (int)ceil(tt + 2);
	/* between the corners (1 px inside them, for both boxes), the SDF is constant along a row in the top and bottom
	 * bands, so evaluate it once per row instead of per pixel */
	double hc = fmin(hw - rr, (hw - tt) - ri) - 1.0;
	int ca = (int)ceil(k[0] - hc - 0.5), cb = (int)floor(k[0] + hc - 0.5);
	for (int y = iy0; y < iy1; y++) {
		if (hc > 0 && cb >= ca && !(y >= sy0 && y < sy1 && ix1 - ix0 > 2 * ex)) {
			double qo = fabs(y + 0.5 - k[1]) - k[3] + k[4], qi = fabs(y + 0.5 - k[6]) - k[8] + k[9];
			int known = 0, a = 0;   /* a: the coverage there, 0–255 */
			if (qo > 0 && qi > 0) {   /* (as sdf_rbox with no x part: hypot(0, q) = q) */
				double o = qo - k[4], i = qi - k[9], d = o > -i ? o : -i;
				known = 1, a = d >= 0.5 ? 0 : d <= -0.5 ? 255 : (int)((0.5 - d) * 255 + 0.5);
			} else if (qi <= 0 && k[9] >= 0.5) known = 1, a = 0;   /* (inside the inner box: nothing) */
			if (known) {
				shade(ix0, y, ca, y + 1, sdf_rframe, NULL, k, g);
				if (a >= 255) span(y, ca, cb + 1, g);
				else if (a > 0 && y >= clip.y && y < clip.y + clip.h) {
					int xa = ca < clip.x ? clip.x : ca, xb = cb + 1 > clip.x + clip.w ? clip.x + clip.w : cb + 1;
					for (int x = xa; x < xb; x++) blend(x, y, g, a);
				}
				shade(cb + 1, y, ix1, y + 1, sdf_rframe, NULL, k, g);
				continue;
			}
		}
		if (y >= sy0 && y < sy1 && ix1 - ix0 > 2 * ex) {
			shade(ix0, y, ix0 + ex, y + 1, sdf_rframe, NULL, k, g);
			shade(ix1 - ex, y, ix1, y + 1, sdf_rframe, NULL, k, g);
		} else {
			shade(ix0, y, ix1, y + 1, sdf_rframe, NULL, k, g);
		}
	}
}

/* capsule: k = ax, ay, bx, by, radius */
static double sdf_capsule(double x, double y, const double *k) {
	double pax = x - k[0], pay = y - k[1], bax = k[2] - k[0], bay = k[3] - k[1];
	double l2 = bax * bax + bay * bay;
	double h = l2 > 0 ? (pax * bax + pay * bay) / l2 : 0;
	if (h < 0) h = 0;
	if (h > 1) h = 1;
	return hypot(pax - bax * h, pay - bay * h) - k[4];
}
/* the row's x-range within reach of the (infinite) line */
static void row_capsule(int y, const double *k, double *a, double *b) {
	double dx = k[2] - k[0], dy = k[3] - k[1], L = hypot(dx, dy), R = k[4] + 1.5;
	if (fabs(dy) < 1e-6 || L == 0) { *a = -1e9, *b = 1e9; return; }
	double yc = y + 0.5;
	double xa = k[0] + ((yc - k[1]) * dx - R * L) / dy, xb = k[0] + ((yc - k[1]) * dx + R * L) / dy;
	if (xa > xb) { double t = xa; xa = xb; xb = t; }
	*a = xa - 1, *b = xb + 2;
}
static void capsule_dev(double ax, double ay, double bx, double by, double r, int g) {
	double k[5] = {ax, ay, bx, by, r};
	int x0 = (int)floor(fmin(ax, bx) - r - 1), x1 = (int)ceil(fmax(ax, bx) + r + 1);
	int y0 = (int)floor(fmin(ay, by) - r - 1), y1 = (int)ceil(fmax(ay, by) + r + 1);
	shade(x0, y0, x1, y1, sdf_capsule, row_capsule, k, g);
}
void line(double x0, double y0, double x1, double y1, double t, int g) {
	capsule_dev(X(x0), Y(y0), X(x1), Y(y1), t * U / 2, g);
}
/* Fast antialiased variable-radius tapered capsule (squared-distance rejection + solid interior fast path). */
void stroke_seg(double x0, double y0, double r0, double x1, double y1, double r1, int g) {
	double ax = X(x0), ay = Y(y0), bx = X(x1), by = Y(y1);
	double ra = r0 * U, rb = r1 * U;
	if (ra < 0.45) ra = 0.45;
	if (rb < 0.45) rb = 0.45;
	double rmax = ra > rb ? ra : rb;
	double bax = bx - ax, bay = by - ay;
	double l2 = bax * bax + bay * bay;
	double inv_l2 = l2 > 1e-6 ? 1.0 / l2 : 0.0;
	double dr = rb - ra;

	int iy0 = (int)floor(fmin(ay, by) - rmax - 1.0);
	int iy1 = (int)ceil(fmax(ay, by) + rmax + 1.0);
	int ix0 = (int)floor(fmin(ax, bx) - rmax - 1.0);
	int ix1 = (int)ceil(fmax(ax, bx) + rmax + 1.0);
	if (iy0 < clip.y) iy0 = clip.y;
	if (iy1 > clip.y + clip.h) iy1 = clip.y + clip.h;
	if (ix0 < clip.x) ix0 = clip.x;
	if (ix1 > clip.x + clip.w) ix1 = clip.x + clip.w;
	if (ix0 >= ix1 || iy0 >= iy1) return;

	double L = l2 > 1e-6 ? sqrt(l2) : 0.0;
	double Rrow = rmax + 1.5;
	int use_row = fabs(bay) > 1e-4 && L > 0.0;

	for (int y = iy0; y < iy1; y++) {
		double yc = y + 0.5;
		int xa = ix0, xb = ix1;
		if (use_row) {
			double a = ax + ((yc - ay) * bax - Rrow * L) / bay;
			double b = ax + ((yc - ay) * bax + Rrow * L) / bay;
			if (a > b) { double t = a; a = b; b = t; }
			int ia = (int)floor(a - 1.0), ib = (int)ceil(b + 2.0);
			if (ia > xa) xa = ia;
			if (ib < xb) xb = ib;
		}
		double pay = yc - ay;
		for (int x = xa; x < xb; x++) {
			double pax = (x + 0.5) - ax;
			double h = inv_l2 > 0.0 ? (pax * bax + pay * bay) * inv_l2 : 0.0;
			if (h < 0.0) h = 0.0;
			else if (h > 1.0) h = 1.0;
			double dx = pax - bax * h, dy = pay - bay * h;
			double d2 = dx * dx + dy * dy;
			double r = ra + dr * h;
			double ro = r + 0.5;
			if (d2 >= ro * ro) continue;
			double ri = r - 0.5;
			if (ri > 0.0 && d2 <= ri * ri) {
				blend(x, y, g, 255);
			} else {
				double dist = sqrt(d2) - r;
				int a = (int)((0.5 - dist) * 255.0 + 0.5);
				if (a > 0) blend(x, y, g, a > 255 ? 255 : a);
			}
		}
	}
}

/* World-space-locked 64x64 seamless 2-octave paper tooth for realistic graphite & colored pencil shading. */
static unsigned char pencil_tooth[64][64];
static int pencil_tooth_ready;
static void pencil_tooth_init(void) {
	if (pencil_tooth_ready) return;
	unsigned char coarse[8][8], mid[16][16];
	uint32_t s = 0x51A7E2B1u;
	for (int y = 0; y < 8; y++)
		for (int x = 0; x < 8; x++) { s = s * 1664525u + 1013904223u; coarse[y][x] = (unsigned char)(s >> 24); }
	for (int y = 0; y < 16; y++)
		for (int x = 0; x < 16; x++) { s = s * 1664525u + 1013904223u; mid[y][x] = (unsigned char)(s >> 24); }
	for (int y = 0; y < 64; y++) {
		int cy0 = (y >> 3) & 7, cy1 = (cy0 + 1) & 7;
		double fy = (y & 7) / 8.0;
		int my0 = (y >> 2) & 15, my1 = (my0 + 1) & 15;
		double gfy = (y & 3) / 4.0;
		for (int x = 0; x < 64; x++) {
			int cx0 = (x >> 3) & 7, cx1 = (cx0 + 1) & 7;
			double fx = (x & 7) / 8.0;
			double c0 = coarse[cy0][cx0] * (1.0 - fx) + coarse[cy0][cx1] * fx;
			double c1 = coarse[cy1][cx0] * (1.0 - fx) + coarse[cy1][cx1] * fx;
			double v_coarse = c0 * (1.0 - fy) + c1 * fy;

			int mx0 = (x >> 2) & 15, mx1 = (mx0 + 1) & 15;
			double gfx = (x & 3) / 4.0;
			double m0 = mid[my0][mx0] * (1.0 - gfx) + mid[my0][mx1] * gfx;
			double m1 = mid[my1][mx0] * (1.0 - gfx) + mid[my1][mx1] * gfx;
			double v_mid = m0 * (1.0 - gfy) + m1 * gfy;

			uint32_t h = (uint32_t)(x * 374761393u + y * 668265263u) ^ 0x9E3779B9u;
			h = (h ^ (h >> 13)) * 1274126177u;
			double v_fine = (double)((h >> 24) & 0xFFu);

			double tooth = 0.34 * v_coarse + 0.36 * v_mid + 0.30 * v_fine;
			int iv = (int)(tooth + 0.5);
			pencil_tooth[y][x] = (unsigned char)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
		}
	}
	pencil_tooth_ready = 1;
}

void stroke_seg_pencil(double x0, double y0, double r0, double x1, double y1, double r1, int g, double density) {
	pencil_tooth_init();
	double ax = X(x0), ay = Y(y0), bx = X(x1), by = Y(y1);
	double ra = r0 * U, rb = r1 * U;
	if (ra < 0.8) ra = 0.8;
	if (rb < 0.8) rb = 0.8;
	if (density < 0.18) density = 0.18;
	if (density > 1.0) density = 1.0;
	double rmax = ra > rb ? ra : rb;
	double bax = bx - ax, bay = by - ay;
	double l2 = bax * bax + bay * bay;
	double inv_l2 = l2 > 1e-6 ? 1.0 / l2 : 0.0;
	double dr = rb - ra;

	int iy0 = (int)floor(fmin(ay, by) - rmax - 1.5);
	int iy1 = (int)ceil(fmax(ay, by) + rmax + 1.5);
	int ix0 = (int)floor(fmin(ax, bx) - rmax - 1.5);
	int ix1 = (int)ceil(fmax(ax, bx) + rmax + 1.5);
	if (iy0 < clip.y) iy0 = clip.y;
	if (iy1 > clip.y + clip.h) iy1 = clip.y + clip.h;
	if (ix0 < clip.x) ix0 = clip.x;
	if (ix1 > clip.x + clip.w) ix1 = clip.x + clip.w;
	if (ix0 >= ix1 || iy0 >= iy1) return;

	double L = l2 > 1e-6 ? sqrt(l2) : 0.0;
	double Rrow = rmax + 2.0;
	int use_row = fabs(bay) > 1e-4 && L > 0.0;

	for (int y = iy0; y < iy1; y++) {
		double yc = y + 0.5;
		int xa = ix0, xb = ix1;
		if (use_row) {
			double a = ax + ((yc - ay) * bax - Rrow * L) / bay;
			double b = ax + ((yc - ay) * bax + Rrow * L) / bay;
			if (a > b) { double t = a; a = b; b = t; }
			int ia = (int)floor(a - 1.5), ib = (int)ceil(b + 2.5);
			if (ia > xa) xa = ia;
			if (ib < xb) xb = ib;
		}
		const unsigned char *trow = pencil_tooth[y & 63];
		double pay = yc - ay;
		for (int x = xa; x < xb; x++) {
			double pax = (x + 0.5) - ax;
			double h = inv_l2 > 0.0 ? (pax * bax + pay * bay) * inv_l2 : 0.0;
			if (h < 0.0) h = 0.0;
			else if (h > 1.0) h = 1.0;
			double dx = pax - bax * h, dy = pay - bay * h;
			double d2 = dx * dx + dy * dy;
			double r = ra + dr * h;
			double ro = r + 0.8;
			if (d2 >= ro * ro) continue;
			double d = sqrt(d2);
			double rad = 1.0 - d / ro;
			if (rad <= 0.0) continue;
			/* Soft feathered cross-section + world-space paper tooth catch:
			 * peaks of the paper tooth grab pigment first; firmer pressure fills the valleys. */
			double tooth = trow[x & 63] / 255.0;
			double profile = sqrt(rad);
			double cov = (profile * density - (1.0 - tooth) * 0.58) * 1.95;
			if (cov <= 0.0) continue;
			if (cov > 0.88) cov = 0.88;
			int a = (int)(cov * 255.0 + 0.5);
			if (a > 0) blend(x, y, g, a > 255 ? 255 : a);
		}
	}
}
void dashed_line(double x0, double y0, double x1, double y1, double t, double dash, int g) {
	double L = hypot(x1 - x0, y1 - y0);
	if (!(L > 0) || !(dash > 0) || !isfinite(L) || !isfinite(dash)) return;
	double ux_ = (x1 - x0) / L, uy_ = (y1 - y0) / L;
	int steps = 0;
	for (double s = 0; s < L && steps < 4096; s += 2 * dash, steps++) {
		double e = s + dash > L ? L : s + dash;
		line(x0 + ux_ * s, y0 + uy_ * s, x0 + ux_ * e, y0 + uy_ * e, t, g);
	}
}

static double sdf_disc(double x, double y, const double *k) { return hypot(x - k[0], y - k[1]) - k[2]; }
void disc(double cx, double cy, double r, int g) {
	double k[3] = {X(cx), Y(cy), r * U};
	rbox(k[0] - k[2], k[1] - k[2], k[0] + k[2], k[1] + k[2], k[2], g);
	(void)sdf_disc;
}
static double sdf_ring(double x, double y, const double *k) {
	return fabs(hypot(x - k[0], y - k[1]) - k[2]) - k[3];
}
/* shade a ring or arc one row at a time, visiting only pixels within 1.5 px of the stroke (skipping the inner hole
 * and outer corners to avoid needless hypot/atan2 calls) */
static void shade_band(double cx, double cy, double rr, double half, sdf_fn f, const double *k, int g) {
	if (!isfinite(cx) || !isfinite(cy) || !isfinite(rr) || !isfinite(half) || rr < 0 || half < 0) return;
	double ro = rr + half + 1.5, ri = rr - half - 1.5;
	int y0 = (int)floor(fmax(cy - ro, (double)clip.y));
	int y1 = (int)ceil(fmin(cy + ro, (double)(clip.y + clip.h)));
	for (int y = y0; y < y1; y++) {
		double dy = fabs(y + 0.5 - cy);
		if (dy >= ro) continue;
		double xo = sqrt(ro * ro - dy * dy);
		if (ri > 0 && dy < ri) {
			double xi = sqrt(ri * ri - dy * dy);
			shade((int)floor(fmax(cx - xo - 1, (double)clip.x)), y, (int)ceil(fmin(cx - xi + 1, (double)(clip.x + clip.w))), y + 1, f, NULL, k, g);
			shade((int)floor(fmax(cx + xi - 1, (double)clip.x)), y, (int)ceil(fmin(cx + xo + 1, (double)(clip.x + clip.w))), y + 1, f, NULL, k, g);
		} else shade((int)floor(fmax(cx - xo - 1, (double)clip.x)), y, (int)ceil(fmin(cx + xo + 1, (double)(clip.x + clip.w))), y + 1, f, NULL, k, g);
	}
}
void ring(double cx, double cy, double r, double t, int g) {
	double k[4] = {X(cx), Y(cy), r * U, t * U / 2};
	shade_band(k[0], k[1], k[2], k[3], sdf_ring, k, g);
}
/* arc: k = cx, cy, r, half t, a0, a1 (radians, a0 in [-pi, pi], a0 <= a1), endpoints */
static double sdf_arc(double x, double y, const double *k) {
	double a = atan2(y - k[1], x - k[0]);
	if (a < k[4]) a += 2 * M_PI;
	if (a <= k[5]) return fabs(hypot(x - k[0], y - k[1]) - k[2]) - k[3];
	double d0 = hypot(x - k[6], y - k[7]), d1 = hypot(x - k[8], y - k[9]);
	return (d0 < d1 ? d0 : d1) - k[3];
}
void arc(double cx, double cy, double r, double t, double a0, double a1, int g) {
	if (!isfinite(cx) || !isfinite(cy) || !isfinite(r) || !isfinite(t) || !isfinite(a0) || !isfinite(a1) || r < 0 || t <= 0) return;
	double ddeg = a1 - a0;
	if (ddeg >= 360.0) { ring(cx, cy, r, t, g); return; }
	double A0 = fmod(a0, 360.0) * M_PI / 180.0;
	if (A0 < -M_PI) A0 += 2 * M_PI;
	else if (A0 > M_PI) A0 -= 2 * M_PI;
	double span = fmod(ddeg, 360.0) * M_PI / 180.0;
	if (span < 0) span += 2 * M_PI;
	double A1 = A0 + span;
	double c = X(cx), d = Y(cy), rr = r * U;
	double k[10] = {c, d, rr, t * U / 2, A0, A1, c + rr * cos(A0), d + rr * sin(A0), c + rr * cos(A1),
			d + rr * sin(A1)};
	shade_band(c, d, rr, k[3], sdf_arc, k, g);
}

/* ---- polygons: scanline with 5 sub-rows, exact horizontal coverage -------------------- */
#define SUB 5
void polygon(const double *xy, int n, int g) {
	if (n < 3) return;
	double *p = malloc(sizeof(double) * 2 * n);
	if (!p) return;
	double minx = 1e9, maxx = -1e9, miny = 1e9, maxy = -1e9;
	for (int i = 0; i < n; i++) {
		p[2 * i] = X(xy[2 * i]), p[2 * i + 1] = Y(xy[2 * i + 1]);
		minx = fmin(minx, p[2 * i]), maxx = fmax(maxx, p[2 * i]);
		miny = fmin(miny, p[2 * i + 1]), maxy = fmax(maxy, p[2 * i + 1]);
	}
	int x0 = (int)floor(minx), x1 = (int)ceil(maxx), y0 = (int)floor(miny), y1 = (int)ceil(maxy);
	if (x0 < clip.x) x0 = clip.x;
	if (x1 > clip.x + clip.w) x1 = clip.x + clip.w;
	if (y0 < clip.y) y0 = clip.y;
	if (y1 > clip.y + clip.h) y1 = clip.y + clip.h;
	int w = x1 - x0;
	if (w <= 0 || y1 <= y0) { free(p); return; }
	float *cov = calloc(w + 2, sizeof(float));
	double *xs = malloc(sizeof(double) * n);
	for (int y = y0; y < y1; y++) {
		memset(cov, 0, sizeof(float) * (w + 2));
		for (int s = 0; s < SUB; s++) {
			double sy = y + (s + 0.5) / SUB;
			int k = 0;
			for (int i = 0, j = n - 1; i < n; j = i++) {
				double ya = p[2 * j + 1], yb = p[2 * i + 1];
				if ((ya <= sy && yb > sy) || (yb <= sy && ya > sy)) {
					double xa = p[2 * j], xb = p[2 * i];
					xs[k++] = xa + (sy - ya) * (xb - xa) / (yb - ya);
				}
			}
			for (int i = 1; i < k; i++)   /* insertion sort: k is tiny */
				for (int j = i; j > 0 && xs[j - 1] > xs[j]; j--) { double t = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = t; }
			for (int i = 0; i + 1 < k; i += 2) {
				double a = xs[i] - x0, b = xs[i + 1] - x0;
				if (a < 0) a = 0;
				if (b > w) b = w;
				if (b <= a) continue;
				int ia = (int)a, ib = (int)b;
				if (ia == ib) { cov[ia] += (float)(b - a); continue; }
				cov[ia] += (float)(ia + 1 - a);
				for (int q = ia + 1; q < ib; q++) cov[q] += 1;
				if (ib < w) cov[ib] += (float)(b - ib);
			}
		}
		for (int i = 0; i < w; i++) {
			float c = cov[i] / SUB;
			if (c <= 0.002f) continue;
			blend(x0 + i, y, g, c >= 0.998f ? 255 : (int)(c * 255 + 0.5f));
		}
	}
	free(cov);
	free(xs);
	free(p);
}

/* ---- press feedback: invert inside a rounded rect ------------------------------------- */
static void invert_round_impl(Rect r, double radius, int skip_rgb) {
	r = rect_clamp(r);
	double k[5] = {r.x + r.w / 2.0, r.y + r.h / 2.0, r.w / 2.0, r.h / 2.0, radius * U};
	if (k[4] > k[2]) k[4] = k[2];
	if (k[4] > k[3]) k[4] = k[3];
	int chk_rgb = skip_rgb && fb_rgb_on && fb_rgb_tag && fb_rgb_luma;
	for (int y = r.y; y < r.y + r.h; y++) {
		unsigned char *row = fb + (size_t)y * stride;
		const unsigned char *tag = chk_rgb ? fb_rgb_tag + (size_t)y * (size_t)W : NULL;
		const unsigned char *lum = chk_rgb ? fb_rgb_luma + (size_t)y * (size_t)W : NULL;
		/* the run of the row wholly inside (square corners: all of it; round corners: inside the corner circle) is
		 * inverted directly without evaluating the SDF, keeping tap highlights fast */
		int xa = r.x + r.w, xb = r.x - 1;   /* (none) */
		if (k[4] == 0) xa = r.x, xb = r.x + r.w - 1;
		else if (k[4] >= 2) {
			double qy = fabs(y + 0.5 - k[1]) - k[3] + k[4], in = k[4] - 1.5;
			if (qy < 0) qy = 0;
			if (qy < in) {
				double ws = k[2] - k[4] + sqrt(in * in - qy * qy) - 1.0;
				if (ws > 0) xa = (int)ceil(k[0] - ws - 0.5), xb = (int)floor(k[0] + ws - 0.5);
			}
		}
		for (int x = r.x; x < r.x + r.w; x++) {
			if (tag && tag[x] && row[x] == lum[x]) continue;
			if (x >= xa && x <= xb) { row[x] = enc(255 - dec(row[x])); continue; }
			double d = sdf_rbox(x + 0.5, y + 0.5, k);
			if (d >= 0.5) continue;
			int v = dec(row[x]), nv = 255 - v;
			if (d <= -0.5) row[x] = enc(nv);
			else {
				int a = (int)((0.5 - d) * 255);
				row[x] = enc(v + ((nv - v) * a) / 255);
			}
		}
	}
}
void invert_round(Rect r, double radius) { invert_round_impl(r, radius, 0); }
void invert_round_gray(Rect r, double radius) { invert_round_impl(r, radius, 1); }

Saved save_rect(Rect r) {
	Saved s = {rect_clamp(r), NULL};
	if (rect_empty(s.r)) return s;
	s.px = malloc((size_t)s.r.w * s.r.h);
	if (!s.px) return s;
	for (int y = 0; y < s.r.h; y++) memcpy(s.px + (size_t)y * s.r.w, fb + (size_t)(s.r.y + y) * stride + s.r.x, s.r.w);
	return s;
}
void restore_rect(Saved *s) {
	if (s->px)
		for (int y = 0; y < s->r.h; y++)
			memcpy(fb + (size_t)(s->r.y + y) * stride + s->r.x, s->px + (size_t)y * s->r.w, s->r.w);
	free_saved(s);
}
void free_saved(Saved *s) {
	free(s->px);
	s->px = NULL;
}

/* ---- images: ordered dither to the panel's 16 levels ---------------------------------- */
static const unsigned char bayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

/* soften what is already in R (for popup backdrops): two box-blur passes of radius RAD device px (approximating a
 * Gaussian), washed toward white by FADE (0–255), then dithered back to the panel's 16 levels */
static void box_pass(const unsigned char *src, unsigned char *dst, int n, int step, int rad) {
	int sum = 0, cnt = 0;
	for (int i = 0; i <= rad && i < n; i++) sum += src[i * step], cnt++;
	for (int i = 0; i < n; i++) {
		dst[i * step] = (unsigned char)(sum / cnt);
		int add = i + rad + 1, rem = i - rad;
		if (add < n) sum += src[add * step], cnt++;
		if (rem >= 0) sum -= src[rem * step], cnt--;
	}
}
void blur_rect(Rect r, int rad, int fade) {
	r = rect_clamp(r);
	if (rect_empty(r) || rad < 1) return;
	int w = r.w, h = r.h;
	unsigned char *a = malloc((size_t)w * h), *b = malloc((size_t)w * h);
	if (!a || !b) { free(a), free(b); return; }
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) a[(size_t)y * w + x] = (unsigned char)dec(fb[(size_t)(r.y + y) * stride + r.x + x]);
	for (int k = 0; k < 2; k++) {
		for (int y = 0; y < h; y++) box_pass(a + (size_t)y * w, b + (size_t)y * w, w, 1, rad);
		for (int x = 0; x < w; x++) box_pass(b + x, a + x, h, w, rad);
	}
	for (int y = 0; y < h; y++) {
		unsigned char *row = fb + (size_t)(r.y + y) * stride + r.x;
		for (int x = 0; x < w; x++) {
			int g = a[(size_t)y * w + x];
			g += (255 - g) * fade / 255;
			int v = g * 15, q = v / 255, f = v % 255;   /* (the level below, and how far to the next) */
			if (q < 15 && f * 16 > (bayer4[((r.y + y) & 3) * 4 + ((r.x + x) & 3)] * 2 + 1) * 255 / 2) q++;
			row[x] = enc(q * 17);
		}
	}
	free(a), free(b);
	draw_rgb_clear_rect(r);
}
/* non-NULL when the panel inverts its output (Amazon dark mode on the Basic 2024): pictures (book covers, photos)
 * are pre-inverted so they appear with normal polarity */
int (*panel_inverted)(void);
void image_draw(const Gray *g, int devx, int devy) {
	if (!g || !g->px) return;
	int flip = panel_inverted && panel_inverted();
	int use_rgb = g->rgb && fb_rgb && fb_rgb_tag && fb_rgb_luma;
	int use_tint = !use_rgb && tint_on && fb_rgb && fb_rgb_tag && fb_rgb_luma;
	if (use_rgb || use_tint) fb_rgb_on = 1;
	for (int y = 0; y < g->h; y++) {
		int yy = devy + y;
		if (yy < clip.y || yy >= clip.y + clip.h) continue;
		unsigned char *row = fb + (size_t)yy * stride;
		const unsigned char *src = g->px + (size_t)y * g->w;
		const unsigned char *srgb = use_rgb ? g->rgb + (size_t)y * (size_t)g->w * 3u : NULL;
		for (int x = 0; x < g->w; x++) {
			int xx = devx + x;
			if (xx < clip.x || xx >= clip.x + clip.w) continue;
			int v = src[x] + (bayer4[(y & 3) * 4 + (x & 3)] - 7) * 17 / 16;
			v = (v + 8) / 17 * 17;
			v = v < 0 ? 0 : v > 255 ? 255 : v;
			unsigned char pxv = enc(flip ? 255 - v : v);
			row[xx] = pxv;
			if (use_rgb) {
				size_t idx = (size_t)yy * (size_t)W + (size_t)xx;
				fb_rgb[idx * 3u] = srgb[(size_t)x * 3u];
				fb_rgb[idx * 3u + 1u] = srgb[(size_t)x * 3u + 1u];
				fb_rgb[idx * 3u + 2u] = srgb[(size_t)x * 3u + 2u];
				fb_rgb_tag[idx] = 1;
				fb_rgb_luma[idx] = pxv;
			} else if (use_tint) {
				size_t idx = (size_t)yy * (size_t)W + (size_t)xx;
				int sv = src[x];
				fb_rgb[idx * 3u] = (unsigned char)(tint_r0 + ((tint_r1 - tint_r0) * sv + 127) / 255);
				fb_rgb[idx * 3u + 1u] = (unsigned char)(tint_g0 + ((tint_g1 - tint_g0) * sv + 127) / 255);
				fb_rgb[idx * 3u + 2u] = (unsigned char)(tint_b0 + ((tint_b1 - tint_b0) * sv + 127) / 255);
				fb_rgb_tag[idx] = 1;
				fb_rgb_luma[idx] = pxv;
			} else if (fb_rgb_on && fb_rgb_tag) {
				fb_rgb_tag[(size_t)yy * (size_t)W + (size_t)xx] = 0;
			}
		}
	}
}

int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);
int draw_write_png(const char *path) {
	if (!(fb_color && fb_rgb_on && fb_rgb && fb_rgb_tag && fb_rgb_luma))
		return stbi_write_png(path, W, H, 1, fb, stride);
	unsigned char *out = malloc((size_t)W * (size_t)H * 3u);
	if (!out) return stbi_write_png(path, W, H, 1, fb, stride);
	for (int y = 0; y < H; y++) {
		const unsigned char *src = fb + (size_t)y * (size_t)stride;
		size_t row = (size_t)y * (size_t)W;
		const unsigned char *tag = fb_rgb_tag + row;
		const unsigned char *lum = fb_rgb_luma + row;
		const unsigned char *rgb = fb_rgb + row * 3u;
		unsigned char *dst = out + row * 3u;
		for (int x = 0; x < W; x++) {
			if (tag[x] && src[x] == lum[x]) {
				dst[3 * x] = rgb[3 * x];
				dst[3 * x + 1] = rgb[3 * x + 1];
				dst[3 * x + 2] = rgb[3 * x + 2];
			} else {
				unsigned char g = (unsigned char)dec(src[x]);
				dst[3 * x] = dst[3 * x + 1] = dst[3 * x + 2] = g;
			}
		}
	}
	int ok = stbi_write_png(path, W, H, 3, out, W * 3);
	free(out);
	return ok;
}

int qr_draw_ex(const char *text, double cx, double y, double box, int ecc, int max_ver, int invert, int fill_bg) {
	if (!text || !*text || box < 40) return -1;
	enum qrcodegen_Ecc e = ecc == 0 ? qrcodegen_Ecc_LOW : ecc == 2 ? qrcodegen_Ecc_QUARTILE
			     : ecc == 3 ? qrcodegen_Ecc_HIGH : qrcodegen_Ecc_MEDIUM;
	int mv = max_ver > 0 && max_ver <= qrcodegen_VERSION_MAX ? max_ver : qrcodegen_VERSION_MAX;
	uint8_t qr[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
	if (!qrcodegen_encodeText(text, tmp, qr, e, qrcodegen_VERSION_MIN, mv, qrcodegen_Mask_AUTO, true)) {
		memset(qr, 0, sizeof(qr)), memset(tmp, 0, sizeof(tmp));
		return -1;
	}
	int n = qrcodegen_getSize(qr), quiet = 4, m = px(box) / (n + 2 * quiet);
	if (m < 1) {
		memset(qr, 0, sizeof(qr)), memset(tmp, 0, sizeof(tmp));
		return -2;
	}
	int side = m * n, dx = (int)(X(cx) - side / 2.0), dy = (int)(Y(y + box / 2.0) - side / 2.0);
	double d = m / U;
	int bg = invert ? BLACK : WHITE, fg = invert ? WHITE : BLACK;
	if (fill_bg) {
		double q = quiet * m / U;
		fill_rect(ux(dx) - q, uy(dy) - q, side / U + 2 * q, side / U + 2 * q, bg);
	}
	for (int r = 0; r < n; r++)
		for (int c = 0; c < n; c++)
			if (qrcodegen_getModule(qr, c, r)) fill_rect(ux(dx + c * m), uy(dy + r * m), d, d, fg);
	memset(qr, 0, sizeof(qr)), memset(tmp, 0, sizeof(tmp));
	return 0;
}
void qr_draw(const char *text, double cx, double y, double box) {
	qr_draw_ex(text, cx, y, box, 1, 10, 0, 0);
}
