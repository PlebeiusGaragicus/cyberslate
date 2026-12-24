/*
 * app_nightshift.c — Settings › Night Shift: when the night is (Off, Sunset to sunrise for a place tapped on the world
 * map or typed, Custom in 30-minute steps), its warmth, and dark mode in it. The night itself is nightshift.c's.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "cyberslate.h"
#include "nightshift.h"
#include "settings.h"

#define RAD (M_PI / 180)
static const struct { const char *name, *what; } NS_MODES[] = {
	{"Off", "No night hours."},
	{"Sunset to sunrise", "Night from sunset to sunrise where you are."},
	{"Custom", "Night between two times you choose."},
};

/* ---- Settings › Night Shift ----------------------------------------------------------------------------------------- */
enum { HOT_NS0 = 10, HOT_LOC = 20, HOT_FROM_DN, HOT_FROM_UP, HOT_TO_DN, HOT_TO_UP, HOT_MAP, HOT_W_DN = 40, HOT_W_UP, HOT_DARK };
#define NS_CARD_Y (HEADER_H + 90)
#define NS_CARD_H 104.0
#define NS_GAP 16.0

/* World map for location picking: icons/world.png (tools/make-world.py: Natural Earth land, equirectangular, 75° N
 * to 58° S), with the current night side shaded, a grid line every 15° (one hour of longitude), and the selected
 * point marked with a dot. Tapping sets the location (a finger's width is a few degrees, or a few minutes of sunset). */
#define MAP_N 75.0
#define MAP_S -58.0
#define MAP_X MARGIN
static double map_w(void) { return DW > 900 ? 548.0 : (DW - 2 * MARGIN); }
static double map_h(void) { return map_w() * (MAP_N - MAP_S) / 360.0; }
static double map_y(void) { return DW > 900 ? (HEADER_H + 56 + 136 + 20) : (NS_CARD_Y + 3 * (NS_CARD_H + NS_GAP) + 4); }
static Gray world, map_shaded;
static time_t map_min = -1;
static void subsolar(time_t t, double *dec, double *lon) {   /* where the sun is overhead at T (degrees) */
	double n = t / 86400.0 + 2440587.5 - 2451545.0, m = fmod(357.5291 + 0.98560028 * n, 360);
	double c = 1.9148 * sin(m * RAD) + 0.02 * sin(2 * m * RAD), l = fmod(m + c + 180 + 102.9372, 360);
	*dec = asin(sin(l * RAD) * sin(23.4397 * RAD)) / RAD;
	double b = 360.0 / 365 * (fmod(n, 365.2422) - 80) * RAD;   /* (the equation of time, in minutes) */
	double eot = 9.87 * sin(2 * b) - 7.53 * cos(b) - 1.5 * sin(b), utc = fmod(t, 86400) / 3600.0;
	*lon = -15 * (utc - 12) - eot / 4;
}
static void map_draw(void) {
	double mw = map_w(), mh = map_h(), my = map_y();
	if (world.px && world.w != px(mw)) gray_free(&world);
	if (!world.px) {
		char p[600];
		snprintf(p, sizeof(p), "%s/icons/world.png", env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate"));
		world = image_load(p, px(mw), px(mh));
		if (!world.px) { text_box(SANS, 10, MAP_X, my, mw, mh, CENTRE, GRAY, "No map (icons/world.png)"); return; }
	}
	time_t now = time(NULL), cur_min = now / 60;
	if (!map_shaded.px || map_shaded.w != world.w || map_shaded.h != world.h || map_min != cur_min) {
		if (!map_shaded.px || map_shaded.w != world.w || map_shaded.h != world.h) {
			free(map_shaded.px);
			map_shaded = (Gray){world.w, world.h, malloc((size_t)world.w * (size_t)world.h), NULL};
		}
		double *cos_x = map_shaded.px ? malloc(sizeof(double) * (size_t)world.w) : NULL;
		if (!map_shaded.px || !cos_x) { free(cos_x); return; }
		double dec, slon;
		subsolar(now, &dec, &slon);
		double sd = sin(dec * RAD), cd = cos(dec * RAD);
		for (int x = 0; x < map_shaded.w; x++) {
			double lon = (x + 0.5) / map_shaded.w * 360 - 180;
			cos_x[x] = cos((lon - slon) * RAD);
		}
		for (int y = 0; y < map_shaded.h; y++) {   /* night: the sun under the horizon, the map a shade darker */
			double lat = (MAP_N - (y + 0.5) / map_shaded.h * (MAP_N - MAP_S)) * RAD, a = sin(lat) * sd, b = cos(lat) * cd;
			const unsigned char *src = world.px + (size_t)y * (size_t)world.w;
			unsigned char *dst = map_shaded.px + (size_t)y * (size_t)map_shaded.w;
			for (int x = 0; x < map_shaded.w; x++)
				dst[x] = a + b * cos_x[x] < 0 ? (unsigned char)(src[x] * 0.74) : src[x];
		}
		free(cos_x);
		map_min = cur_min;
	}
	image_draw(&map_shaded, (int)lround(X(MAP_X)), (int)lround(Y(my)));
	for (int k = 1; k < 24; k++) {   /* the hours of time zone */
		double x = MAP_X + mw * k / 24.0;
		fill_rect(x, my, 1, mh, k == 12 ? GRAY : LIGHT);
	}
	round_frame(MAP_X - 1, my - 1, mw + 2, mh + 2, 6, 2, GRAY);
	double lat, lon;
	if (ns_loc(&lat, &lon) && lat <= MAP_N && lat >= MAP_S) {   /* here */
		double x = MAP_X + (lon + 180) / 360 * mw, y = my + (MAP_N - lat) / (MAP_N - MAP_S) * mh;
		disc(x, y, 13, WHITE), disc(x, y, 9, BLACK);
	}
	hot_plain(HOT_MAP, MAP_X, my, mw, mh);
}
static void hm(int m, char *o, size_t n) {   /* "9:30 PM" */
	snprintf(o, n, "%d:%02d %s", (m / 60) % 12 ? (m / 60) % 12 : 12, m % 60, m < 720 ? "AM" : "PM");
}
static void t_hm(time_t t, char *o, size_t n) {
	struct tm tm;
	localtime_r(&t, &tm);
	hm(tm.tm_hour * 60 + tm.tm_min, o, n);
}
static double stepper(double y, const char *label, int m, int hot_dn) {   /* label   (−) 9:00 PM (+) */
	char t[24];
	hm(m, t, sizeof(t));
	text_box(SEMI, 11, MARGIN, y, 260, 90, LEFT, BLACK, label);
	double b = 64, rx = DW - MARGIN - b, lx = rx - 230 - b, cy = y + 45;
	for (int k = 0; k < 2; k++) {
		double bx = k ? rx : lx;
		round_frame(bx, cy - b / 2, b, b, b / 2, 2.5, BLACK);
		hline(bx + 20, bx + b - 20, cy, 4, BLACK);
		if (k) line(bx + b / 2, cy - 12, bx + b / 2, cy + 12, 4, BLACK);
		hot_shape(hot_dn + k, bx - 8, cy - b / 2 - 8, b + 16, b + 16, bx, cy - b / 2, b, b, b / 2);
	}
	text_box(SEMI, 12, lx + b, y, rx - lx - b, 90, CENTRE, BLACK, t);
	hline(MARGIN, DW - MARGIN, y + 92, 1.5, LIGHT);
	return y + 94;
}
static void ns_draw(void) {
	clear_screen(WHITE);
	header("Night Shift", NULL, 0);
	int cur = ns_mode(), wide = DW > 900;
	text_box(SANS, 10.5, MARGIN, HEADER_H + 10, DW - 2 * MARGIN, 42, LEFT, DARK, "At night the light is never under 1, and the warmth can be its own");
	double cy0 = wide ? (HEADER_H + 56) : NS_CARD_Y, ch = wide ? 136.0 : NS_CARD_H;
	double cw = wide ? (DW - 2 * MARGIN - 2 * NS_GAP) / 3.0 : (DW - 2 * MARGIN);
	for (int i = 0; i < 3; i++) {
		double x = MARGIN + (wide ? i * (cw + NS_GAP) : 0);
		double y = cy0 + (wide ? 0 : i * (ch + NS_GAP));
		int on = cur == i;
		round_frame(x, y, cw, ch, 20, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 28, y + 34, 13.5, 3, BLACK);
		if (on) disc(x + 28, y + 34, 7.2, BLACK);
		text_box(SEMI, wide ? 9.8 : 13, x + 50, y + 6, cw - 58, 52, LEFT, BLACK, NS_MODES[i].name);
		text_wrap(SANS, 8.8, x + (wide ? 22 : 84), y + (wide ? 64 : 54), cw - (wide ? 40 : 110), wide ? 2 : 1, 0, LEFT, DARK, NS_MODES[i].what);
		hot(HOT_NS0 + i, x, y, cw, ch, 20);
	}
	double y = wide ? (cy0 + ch + 20) : (NS_CARD_Y + 3 * (NS_CARD_H + NS_GAP) + 10);
	char t[160];
	if (cur == NS_SUN) {
		double lat, lon;
		int has = ns_loc(&lat, &lon);
		map_draw();
		double rx = wide ? (MAP_X + map_w() + 24.0) : MARGIN;
		double rw = wide ? (DW - MARGIN - rx) : (DW - 2 * MARGIN);
		y = wide ? map_y() : (map_y() + map_h() + 8);
		if (has) snprintf(t, sizeof(t), "%.2f, %.2f", lat, lon);
		round_frame(rx, y, rw, 64, 16, 2, LIGHT);
		text_box(SEMI, 10.5, rx + 18, y, rw - 54, 64, LEFT, BLACK, has ? "Location" : "Tap map or type");
		text_box(SANS, 9.5, rx + 18, y, rw - 48, 64, RIGHT, has ? DARK : GRAY, has ? t : "Type");
		text_box(SEMI, 12, rx, y, rw - 16, 64, RIGHT, BLACK, "\xe2\x80\xba");
		hot(HOT_LOC, rx, y, rw, 64, 16);
		y += 80;
		time_t r, s, now = time(NULL);
		char a[24], b[24];
		if (!has) snprintf(t, sizeof(t), "Tap the world map where you are, or type latitude and longitude. Roughly is fine.");
		else if (ns_sun(now, lat, lon, &r, &s)) t_hm(s, a, sizeof(a)), t_hm(r, b, sizeof(b)),
			snprintf(t, sizeof(t), "Today: the sun rose at %s and sets at %s.", b, a);
		else snprintf(t, sizeof(t), "No sunset or sunrise there today.");
		text_wrap(SANS, 9.8, rx, y, rw, 4, 0, LEFT, DARK, t);
	} else if (cur == NS_TIME) {
		y = stepper(y, "Night from", ns_from(), HOT_FROM_DN);
		y = stepper(y, "Day from", ns_to(), HOT_TO_DN);
		y += 8;
	}
	if (cur == NS_OFF) return;
	if (cur == NS_SUN) y = map_y() + map_h() + 14;   /* (under the map, the screen's width) */
	char wv[24];
	int w = ns_warmth();
	if (w < 0) snprintf(wv, sizeof(wv), "Day's");
	else snprintf(wv, sizeof(wv), "%d", w);
	y = setting_stepper(y, HOT_W_DN, HOT_W_UP, "Warmth at night", wv);
	setting_switch(y, HOT_DARK, "Dark mode at night", "White on black in those hours; switched by hand, it stays to the next", ns_dark());
}
static void loc_done(const char *v) {
	double lat, lon;
	if (sscanf(v, "%lf ,%lf", &lat, &lon) != 2 && sscanf(v, "%lf %lf", &lat, &lon) != 2) { logm("night shift: no location in \"%s\"", v); return; }
	if (fabs(lat) > 90 || fabs(lon) > 180) return;
	ns_loc_set(lat, lon);
}
static void ns_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot >= HOT_NS0 && e->hot < HOT_NS0 + 3) {
		ns_mode_set(e->hot - HOT_NS0);
		redraw(RD_FAST);
	} else if (e->hot == HOT_MAP) {   /* the place tapped */
		double lat = MAP_N - (e->y - map_y()) / map_h() * (MAP_N - MAP_S), lon = (e->x - MAP_X) / map_w() * 360 - 180;
		char b[48];
		snprintf(b, sizeof(b), "%.2f, %.2f", lat, lon);
		logm("night shift: the map's %s", b);
		loc_done(b);
		redraw(RD_FAST);
	} else if (e->hot == HOT_LOC) {
		char cur[64] = "";
		double lat, lon;
		if (ns_loc(&lat, &lon)) snprintf(cur, sizeof(cur), "%.4f, %.4f", lat, lon);
		apps_field("Location", "Latitude, then longitude, in degrees (south and west negative): 51.5, -0.13 is London. "
			   "A city's is close enough for the sun's times.", cur, loc_done);
	} else if (e->hot == HOT_FROM_DN || e->hot == HOT_FROM_UP) ns_from_set(ns_from() + (e->hot == HOT_FROM_UP ? 30 : -30)), redraw(RD_FAST);
	else if (e->hot == HOT_TO_DN || e->hot == HOT_TO_UP) ns_to_set(ns_to() + (e->hot == HOT_TO_UP ? 30 : -30)), redraw(RD_FAST);
	else if (e->hot == HOT_W_DN || e->hot == HOT_W_UP) ns_warmth_set(ns_warmth() + (e->hot == HOT_W_UP ? 1 : -1)), redraw(RD_FAST);
	else if (e->hot == HOT_DARK) ns_dark_set(!ns_dark()), redraw(RD_FAST);
}
static void ns_resume(void) { redraw(RD_FAST); }   /* (back from the location's field) */
static void ns_leave(void) { gray_free(&world); }   /* (360 KB) */
Screen nightshift_screen = {.name = "nightshift", .draw = ns_draw, .event = ns_event, .resume = ns_resume, .leave = ns_leave};

/* the tile: the sun setting, half of it over the horizon, its rays (not Screensaver's moon) */
void icon_nightshift(double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;
	double r = s * 0.20, hy = cy + s * 0.12, t = s * 0.05;
	disc(cx, hy, r, g);
	fill_rect(cx - r - 2, hy + t / 2, 2 * r + 4, r + 4, bg);   /* (under the horizon: gone) */
	for (int k = 0; k <= 4; k++) {   /* the rays, fanned over it */
		double a = M_PI * (0.1 + 0.2 * k);
		line(cx + cos(a) * r * 1.35, hy - sin(a) * r * 1.35, cx + cos(a) * r * 1.85, hy - sin(a) * r * 1.85, t, g);
	}
	line(cx - s * 0.36, hy + t / 2, cx + s * 0.36, hy + t / 2, t, g);   /* the horizon */
	line(cx - s * 0.22, hy + s * 0.15, cx + s * 0.22, hy + s * 0.15, t * 0.8, g);   /* the water's lines */
	line(cx - s * 0.12, hy + s * 0.25, cx + s * 0.12, hy + s * 0.25, t * 0.8, g);
}
