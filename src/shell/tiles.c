/*
 * tiles.c — shared launcher tile icons (Bitcoin ₿, Utilities/Settings, Experiments, Wi-Fi, Battery), dark-mode tile
 * un-inversion helpers, and the dotted utility tile frame.
 */
#include <math.h>

#include "icons.h"
#include "cyberslate.h"

/* (the 0–100 grid the ₿ outline is traced on: app_apps.c has the same for its own icons) */
static double gs_, gx_, gy_;
static void g0(double cx, double cy, double s) { gs_ = s / 100, gx_ = cx - s / 2, gy_ = cy - s / 2; }
#define GX(v) (gx_ + (v) * gs_)
#define GY(v) (gy_ + (v) * gs_)

/* Bitcoin ₿ glyph without the surrounding circle, traced onto the 0–100 grid (outer contour plus two interior counters) */
static const double BTC_O[] = {49.5, 93.5, 42.9, 91.6, 45.4, 80.6, 45.2, 79.4, 40.5, 78.0, 39.6, 78.3, 36.8, 89.2, 36.2, 90.0, 30.5, 88.8, 29.3, 88.2, 29.2, 87.8, 31.3, 79.7, 31.8, 75.9, 17.7, 72.2, 17.2, 71.6, 20.5, 63.8, 21.5, 63.6, 27.2, 64.8, 28.6, 64.3, 29.3, 63.5, 37.0, 33.6, 38.1, 28.4, 37.4, 26.0, 36.7, 25.3, 34.8, 24.4, 29.9, 23.2, 29.3, 22.7, 31.0, 15.6, 31.9, 15.2, 46.2, 18.6, 46.8, 17.5, 49.4, 7.0, 50.0, 6.5, 55.7, 7.8, 56.8, 8.4, 54.1, 19.8, 54.3, 20.3, 55.7, 20.8, 59.5, 21.6, 60.2, 21.3, 62.8, 10.8, 63.3, 10.0, 65.2, 10.2, 70.3, 11.8, 70.4, 12.2, 67.6, 23.6, 68.1, 24.2, 74.2, 26.9, 79.5, 30.8, 80.9, 32.7, 82.3, 35.5, 82.9, 39.8, 82.5, 43.1, 81.4, 46.0, 80.0, 48.3, 78.0, 50.3, 73.7, 52.6, 77.6, 55.7, 79.0, 57.4, 80.0, 58.8, 81.0, 61.6, 80.9, 67.8, 80.0, 71.1, 78.4, 74.5, 76.1, 77.5, 74.2, 79.3, 71.4, 80.8, 68.5, 81.7, 62.4, 82.2, 53.8, 81.2, 53.3, 81.4, 50.5, 92.5, 50.0, 93.5};
static const double BTC_C1[] = {59.3, 71.1, 62.8, 69.7, 64.3, 68.5, 65.0, 67.3, 65.8, 64.0, 64.9, 60.2, 61.9, 57.3, 58.6, 55.4, 52.9, 53.4, 46.7, 52.0, 46.1, 52.6, 45.5, 54.0, 42.2, 67.8, 42.3, 68.8, 45.7, 69.9, 52.4, 71.2};
static const double BTC_C2[] = {61.4, 46.4, 64.7, 45.6, 67.3, 43.1, 68.2, 39.8, 67.5, 36.5, 65.4, 34.1, 62.8, 32.4, 58.1, 30.6, 52.9, 29.4, 51.9, 29.5, 48.9, 40.7, 48.3, 43.6, 48.4, 44.5, 55.2, 46.3, 58.6, 46.6};
static void g_poly(const double *p, int n, int g) {   /* (gP for longer outlines) */
	double q[2 * 96];
	for (int i = 0; i < n && i < 96; i++) q[2 * i] = GX(p[2 * i]), q[2 * i + 1] = GY(p[2 * i + 1]);
	polygon(q, n < 96 ? n : 96, g);
}
void icon_bitcoin_b(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	g_poly(BTC_O, (int)(sizeof(BTC_O) / sizeof(BTC_O[0])) / 2, g);
	g_poly(BTC_C1, (int)(sizeof(BTC_C1) / sizeof(BTC_C1[0])) / 2, ink);
	g_poly(BTC_C2, (int)(sizeof(BTC_C2) / sizeof(BTC_C2[0])) / 2, ink);
}

/* Utilities: four small tiles in a square, the last one a gear's outline (a folder of tools) */
void icon_utilities(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE, col = fb_color && g == WHITE;
	static const int RGB[3][3] = {{56, 144, 238}, {42, 174, 126}, {240, 176, 44}};
	double m = s * 0.30, gap = s * 0.10, r = s * 0.08;
	for (int k = 0; k < 3; k++) {   /* Wi-Fi, Bluetooth, and SSH key mini-tiles */
		double x = cx + (k % 2 ? gap / 2 : -gap / 2 - m), y = cy + (k / 2 ? gap / 2 : -gap / 2 - m);
		if (col) draw_ink_begin(RGB[k][0], RGB[k][1], RGB[k][2]);
		round_rect(x, y, m, m, r, g);
		if (k == 0) icon_wifi(x + m / 2, y + m / 2 + m * 0.06, m * 0.82, 1, ink);
		else if (k == 1) icon_bluetooth(x + m / 2, y + m / 2, m * 0.80, ink);
		else icon_ssh(x + m / 2, y + m / 2, m * 0.95, ink);
		if (col) draw_tint_end();
	}
	double gx = cx + gap / 2 + m / 2, gy = cy + gap / 2 + m / 2;   /* the gear: teeth, a ring, a hole */
	if (col) draw_ink_begin(206, 216, 228);
	for (int k = 0; k < 8; k++) {
		double a = k * M_PI / 4;
		line(gx + cos(a) * m * 0.30, gy + sin(a) * m * 0.30, gx + cos(a) * m * 0.50, gy + sin(a) * m * 0.50, m * 0.16, g);
	}
	disc(gx, gy, m * 0.36, g);
	disc(gx, gy, m * 0.15, ink);
	if (col) draw_tint_end();
}
/* a flask, a third full, two bubbles over it (fallback when Experiments is empty, and in miniature in its 4th corner) */
static void icon_flask(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	double t = s * 0.06, nw = s * 0.16, top = cy - s * 0.30, neck = cy - s * 0.06, bot = cy + s * 0.30, bw = s * 0.30;
	double body[] = {cx - nw / 2, top, cx + nw / 2, top, cx + nw / 2, neck, cx + bw, bot, cx - bw, bot, cx - nw / 2, neck};
	polygon(body, 6, g);
	double in = t * 1.1, k = (bot - neck) / (bw - nw / 2), ly = cy + s * 0.08;   /* (the glass: the shape again, inside) */
	double lx = nw / 2 + (ly - neck) / k;
	double glass[] = {cx - nw / 2 + in, top, cx + nw / 2 - in, top, cx + nw / 2 - in, neck + in * 0.4, cx + lx - in * 0.6, ly,
			  cx - lx + in * 0.6, ly, cx - nw / 2 + in, neck + in * 0.4};
	polygon(glass, 6, ink);
	line(cx - nw / 2 - t * 0.8, top, cx + nw / 2 + t * 0.8, top, t, g);   /* (its lip) */
	disc(cx + s * 0.02, cy - s * 0.42, s * 0.035, g);
	disc(cx + s * 0.10, cy - s * 0.48, s * 0.025, g);
}
static void icon_flask_mini(double cx, double cy, double m, int g, int ink) {
	double t = m * 0.085, nw = m * 0.30, top = cy - m * 0.24, neck = cy - m * 0.04, bot = cy + m * 0.44, bw = m * 0.44;
	double body[] = {cx - nw / 2, top, cx + nw / 2, top, cx + nw / 2, neck, cx + bw, bot, cx - bw, bot, cx - nw / 2, neck};
	polygon(body, 6, g);
	double in = t * 0.95, k = (bot - neck) / (bw - nw / 2), ly = cy + m * 0.18;
	double lx = nw / 2 + (ly - neck) / k;
	double glass[] = {cx - nw / 2 + in, top, cx + nw / 2 - in, top, cx + nw / 2 - in, neck + in * 0.35, cx + lx - in * 0.55, ly,
			  cx - lx + in * 0.55, ly, cx - nw / 2 + in, neck + in * 0.35};
	polygon(glass, 6, ink);
	line(cx - nw / 2 - t * 0.7, top, cx + nw / 2 + t * 0.7, top, t, g);
	disc(cx + m * 0.02, cy - m * 0.39, m * 0.055, g);
	disc(cx + m * 0.15, cy - m * 0.47, m * 0.04, g);
}
/* Experiments folder preview: up to three visible apps as mini-tiles in a 2×2 square with a flask in the bottom-right
 * (mirroring Settings' gear), or a full-size flask alone when empty */
void icon_experiments(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	const RApp *shown[3];
	int n = 0;
	for (int i = 0; i < rapps_n() && n < 3; i++) {
		const RApp *a = rapp_at(i);
		if (a->util == 2 && !app_hidden(a->id)) shown[n++] = a;
	}
	if (!n) { icon_flask(cx, cy, s, g); return; }
	double m = s * 0.30, gap = s * 0.10, r = s * 0.08;
	for (int k = 0; k < n; k++) {
		double x = cx + (k % 2 ? gap / 2 : -gap / 2 - m), y = cy + (k / 2 ? gap / 2 : -gap / 2 - m);
		round_rect(x, y, m, m, r, g);
		rapp_icon(shown[k], x + m / 2, y + m / 2, m * 0.78, ink);
	}
	double fx = cx + gap / 2 + m / 2, fy = cy + gap / 2 + m / 2;
	icon_flask_mini(fx, fy, m, g, ink);
}
void icon_wifi_tile(double cx, double cy, double s, int g) { icon_wifi(cx, cy + s * 0.06, s, 1, g); }
void icon_battery_tile(double cx, double cy, double s, int g) {   /* battery icon, three quarters full */
	double w = s * 0.62, h = s * 0.34, x = cx - w / 2 - s * 0.03, y = cy - h / 2, t = s * 0.05;
	round_frame(x, y, w, h, s * 0.06, t, g);
	fill_rect(x + w + s * 0.015, cy - h * 0.22, s * 0.06, h * 0.44, g);
	round_rect(x + t * 1.8, y + t * 1.8, (w - t * 3.6) * 0.72, h - t * 3.6, s * 0.025, g);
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
