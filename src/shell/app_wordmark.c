/*
 * app_wordmark.c — CYBERSLATE wordmark font scanner, top-bar renderer, and Settings › Wordmark picker.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "apps_int.h"

/* The CYBERSLATE wordmark over Apps. Fonts live in CYBERSLATE_DIR/fonts/cyber/ (.ttf, .otf; device-only personal-use demos
 * unpacked by the outer repo's kindle/tools/cyber-fonts.sh), sorted by name. A double tap on the wordmark advances to
 * the next font; the chosen face persists in config/wordmark.conf ("font=NAME") across wakes, app switches, and
 * restarts. Falls back to Audiowide (text.c's CYBER), then Plex Mono Bold. Each face is scaled to fit and clipped to the bar. */
#define CY_MAX 64
static char cy_name[CY_MAX][80];
static int cy_n = -1, cy_i = -1;
static int cy_cmp(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }
static void cy_scan(void) {
	char p[700], conf[700], b[160] = "";
	cy_n = 0;
	snprintf(p, sizeof(p), "%s/fonts/cyber", cs_dir);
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
void apps_wordmark_load(void) { cy_load(); }
static void cy_keep(void) {   /* the face shown, remembered */
	char conf[700];
	cfg_path(conf, sizeof(conf), "wordmark.conf");
	cfg_set(conf, "font", cy_name[cy_i]);
}
static int cy_swap(int i) {   /* face I into CYBER: 0, or -1 (as it was) */
	char p[800];
	snprintf(p, sizeof(p), "%s/fonts/cyber/%s", cs_dir, cy_name[i]);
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

void apps_wm_draw(double wm_l, double wm_w) {   /* fitted to its room: at most 40 DU of cap height, wm_w - 12 wide; centred */
	static const char *NAME = "CYBERSLATE";
	double w0 = text_w(CYBER, 20, NAME), c0 = cap_h(CYBER, 20);
	double pt = 20 * (wm_w - 12) / (w0 > 1 ? w0 : 1);
	if (c0 > 0.5 && 20 * 40 / c0 < pt) pt = 20 * 40 / c0;
	double cap = cap_h(CYBER, pt), y = (HEADER_H - cap) / 2 - (ascent(CYBER, pt) - cap);
	Rect was = current_clip();
	set_clip(drect(wm_l - 8, 0, wm_w + 16, HEADER_H - 4));   /* (a swash or a descender stays in its room) */
	text(CYBER, pt, (DW - text_w(CYBER, pt, NAME)) / 2, y, BLACK, NAME);
	set_clip(was);
	hot_plain(HOT_WORDMARK, wm_l - 8, 0, wm_w + 16, HEADER_H);
}
/* the next face (a double tap); DRAW: the bar alone redrawn now (GC16: no ghost of the last one) */
void apps_wordmark_next(int draw) {
	if (top() != &apps_screen) return;
	cy_load();
	cy_step();
	if (!draw || redraw_pending()) return;   /* (a full redraw on its way draws it anyway) */
	double wm_l = apps_wm_side(), wm_w = DW - 2 * wm_l;
	fill_rect(wm_l - 8, 0, wm_w + 16, HEADER_H - 4, WHITE);
	apps_wm_draw(wm_l, wm_w);
	update(drect(wm_l - 8, 0, wm_w + 16, HEADER_H - 4), WF_GC16, 0);
	logm("apps: wordmark: %s", cy_n > 0 ? cy_name[cy_i] : "Audiowide");
}
/* ---- Wordmark (Settings): lists every face in fonts/cyber/ rendering "CYBERSLATE" on a card, WF_PER per page, with
 * the active face selected; tapping picks it and saves to config/wordmark.conf. Each card swaps its face into CYBER to
 * draw (~8 file reads per page), then restores the active face. */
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
static int wf_key_turned;
static void wf_draw(void) {
	wf_key_turned = 0;
	clear_screen(WHITE);
	header("Wordmark", NULL, 0);
	cy_load();
	if (cy_n <= 0) {
		text_wrap(SANS, 10, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 4, 0, CENTRE, DARK,
			  "No fonts in fonts/cyber/ on the Kindle: CYBERSLATE is in Audiowide.");
		return;
	}
	if (wf_page < 0 || wf_page >= wf_pages()) wf_page = cy_i >= 0 ? cy_i / WF_PER : 0;
	int two = DW > 900;
	double gap_x = 18.0, w = two ? (DW - 2 * MARGIN - gap_x) / 2.0 : (DW - 2 * MARGIN);
	double h = two ? 124.0 : WF_H, gap_y = two ? 14.0 : WF_GAP, y0 = two ? HEADER_H + 22.0 : WF_Y;
	for (int k = 0; k < WF_PER; k++) {
		int i = wf_page * WF_PER + k;
		if (i >= cy_n) break;
		double x = MARGIN + (two ? (k % 2) * (w + gap_x) : 0);
		double y = y0 + (two ? (k / 2) : k) * (h + gap_y);
		int on = i == cy_i;
		round_frame(x, y, w, h, 16, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 34, y + h / 2, 14, 3, BLACK);
		if (on) disc(x + 34, y + h / 2, 8, BLACK);
		char nm[96];
		snprintf(nm, sizeof(nm), "%d  %s", i + 1, cy_name[i]);
		char *dot = strrchr(nm, '.');
		if (dot) *dot = 0;
		text_box(SANS, 7, x + 66, y + 6, w - 84, 24, LEFT, GRAY, nm);
		if (cy_swap(i) == 0) {
			double tw = w - 88, w0 = text_w(CYBER, 20, "CYBERSLATE"), c0 = cap_h(CYBER, 20);
			double pt = 20 * tw / (w0 > 1 ? w0 : 1);
			if (c0 > 0.5 && 20 * WF_CAP / c0 < pt) pt = 20 * WF_CAP / c0;
			double cap = cap_h(CYBER, pt), top = y + 28 + (h - 36 - cap) / 2;
			Rect was = current_clip();
			set_clip(drect(x + 62, y + 4, w - 72, h - 8));
			text(CYBER, pt, x + 66, top - (ascent(CYBER, pt) - cap), BLACK, "CYBERSLATE");
			set_clip(was);
		} else {
			text_box(SANS, 9, x + 66, y + 32, w - 84, 50, LEFT, GRAY, "won't load");
		}
		hot(HOT_WF0 + i, x, y, w, h, 16);
	}
	if (cy_i >= 0) cy_swap(cy_i);   /* (the face shown, back in CYBER) */
	pager(DH - 76, wf_page, wf_pages());
}
static void wf_event(const Ev *e) {
	if (e->type == EV_SWIPE && (e->dir == 'l' || e->dir == 'r')) {
		int p = wf_page + (e->dir == 'l' ? 1 : -1);
		if (p >= 0 && p < wf_pages()) wf_page = p, redraw(RD_FAST);
		return;
	}
	if (e->type == EV_KEY) {
		int n = wf_pages();
		if (n < 2 || (n == 2 && wf_key_turned)) return;
		wf_page = (wf_page + (!strcmp(e->key, "pageup") ? -1 : 1) + n) % n;
		wf_key_turned = 1;
		redraw(RD_FAST);
		return;
	}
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
