/*
 * host_fbink.c — a stand-in for the few FBInk calls cyberslate makes, so the whole
 * UI builds and runs on the Mac for previews (tools/build.sh --host).
 * The "framebuffer" is memory; refreshes are counted, not shown.
 * CYBERSLATE_SCREEN=WxH@DPI picks the screen (default 758x1024@212, the design canvas).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "fbink.h"
#include "ui.h"

static unsigned char *mem;
static int w = 1024, h = 758, dpi = 212, str, host_rot = 0;

const char *fbink_version(void) { return "host"; }
int fbink_open(void) { return 3; }
int fbink_close(int fd) { (void)fd; return 0; }
static int host_alloc(void) {
	str = (w + 31) & ~31;
	free(mem);
	mem = malloc((size_t)str * h);
	if (!mem) return -1;
	memset(mem, 0xFF, (size_t)str * h);
	free(fb_rgb), free(fb_rgb_tag), free(fb_rgb_luma);
	fb_rgb = fb_rgb_tag = fb_rgb_luma = NULL;
	fb_rgb_on = 0;
	const char *col = getenv("CYBERSLATE_COLOR");
	if (col && !strcmp(col, "1")) {
		size_t npix = (size_t)w * (size_t)h;
		fb_rgb = malloc(npix * 3u);
		fb_rgb_tag = calloc(npix, 1);
		fb_rgb_luma = malloc(npix);
		if (!fb_rgb || !fb_rgb_tag || !fb_rgb_luma) {
			free(fb_rgb), free(fb_rgb_tag), free(fb_rgb_luma);
			fb_rgb = fb_rgb_tag = fb_rgb_luma = NULL;
		}
	}
	return 0;
}
int fbink_init(int fd, const FBInkConfig *c) {
	(void)fd, (void)c;
	const char *s = getenv("CYBERSLATE_SCREEN");
	if (s) sscanf(s, "%dx%d@%d", &w, &h, &dpi);
	host_rot = w >= h ? 0 : 1;
	return host_alloc();
}
int host_fbink_set_rotate(int rot) {
	int want_land = (rot == 0 || rot == 2);
	int cur_land = (w >= h);
	host_rot = rot & 3;
	if (want_land != cur_land) {
		int t = w;
		w = h, h = t;
		return host_alloc();
	}
	return 0;
}
int fbink_reinit(int fd, const FBInkConfig *c) { (void)fd, (void)c; return 0; }
void fbink_get_state(const FBInkConfig *c, FBInkState *s) {
	(void)c;
	memset(s, 0, sizeof(*s));
	s->screen_width = w, s->screen_height = h, s->scanline_stride = str, s->bpp = 8, s->screen_dpi = dpi;
	s->current_rota = (uint8_t)host_rot;
	s->has_color_panel = fb_rgb != NULL;
	snprintf(s->device_name, sizeof(s->device_name), "host");
	snprintf(s->device_codename, sizeof(s->device_codename), "preview");
}
unsigned char *fbink_get_fb_pointer(int fd, size_t *size) {
	(void)fd;
	*size = (size_t)str * h;
	return mem;
}
int host_save_pgm(const char *path);
/* CYBERSLATE_DUMP_DIR: save the screen at every refresh (NNN.pgm), and list the
 * refreshes in refreshes.txt — for scripted tests of the UI on the Mac */
/* CYBERSLATE_HOST_PANEL=FILE: simulates the Kindle Basic 2024 panel for testing ui.c's update_free(): each refresh gets
 * a marker and inks for its measured waveform duration (A2 120 ms, DU 213, GL16 298, GC16 366), delayed behind any
 * overlapping update still inking (starting 140 ms after that one ends); wait_for_complete sleeps until completion.
 * Every refresh sent onto an inking region is listed in FILE. */
#define PANEL 16384
static struct { uint32_t x, y, w, h; double end; } ink_panel[PANEL];
static uint32_t marker;
static double mono_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
static void panel_refresh(uint32_t t, uint32_t l, uint32_t ww, uint32_t hh, const FBInkConfig *c, const char *log) {
	double now = mono_ms(), start = now;
	uint32_t m = c->wfm_mode;
	double ms = m == WFM_A2 ? 120 : m == WFM_DU ? 213 : m == WFM_GL16 ? 298 : m == WFM_GC16 ? 366 : 400;
	int hit = 0, first = -1;
	for (int i = 0; i < PANEL; i++) {
		if (ink_panel[i].end <= now || !(l < ink_panel[i].x + ink_panel[i].w && ink_panel[i].x < l + ww && t < ink_panel[i].y + ink_panel[i].h && ink_panel[i].y < t + hh)) continue;
		if (!hit++) first = i;
		if (ink_panel[i].end + 140 > start) start = ink_panel[i].end + 140;
	}
	marker++;
	ink_panel[marker % PANEL].x = l, ink_panel[marker % PANEL].y = t, ink_panel[marker % PANEL].w = ww, ink_panel[marker % PANEL].h = hh;
	ink_panel[marker % PANEL].end = start + ms;
	if (hit || getenv("CYBERSLATE_HOST_PANEL_ALL")) {
		FILE *f = fopen(log, "a");
		if (f)
			fprintf(f, "%.1f #%u wfm %u %ux%u+%u+%u onto %d inking (first: %ux%u+%u+%u, %.0f ms left) ends in %.0f\n", now, marker, m, ww, hh, l, t,
				hit, first >= 0 ? ink_panel[first].w : 0, first >= 0 ? ink_panel[first].h : 0, first >= 0 ? ink_panel[first].x : 0,
				first >= 0 ? ink_panel[first].y : 0, first >= 0 ? ink_panel[first].end - now : 0, start + ms - now), fclose(f);
	}
}
int fbink_refresh(int fd, uint32_t t, uint32_t l, uint32_t ww, uint32_t hh, const FBInkConfig *c) {
	(void)fd;
	static int n;
	const char *pl = getenv("CYBERSLATE_HOST_PANEL");
	if (pl && *pl) panel_refresh(t, l, ww, hh, c, pl);
	const char *d = getenv("CYBERSLATE_DUMP_DIR");
	if (!d) return 0;
	char p[512];
	snprintf(p, sizeof(p), "%s/%03d.pgm", d, n);
	host_save_pgm(p);
	snprintf(p, sizeof(p), "%s/refreshes.txt", d);
	FILE *f = fopen(p, "a");
	if (f) {
		fprintf(f, "%03d %ux%u+%u+%u wfm %u%s\n", n, ww, hh, l, t, c->wfm_mode, c->is_flashing ? " flash" : "");
		fclose(f);
	}
	n++;
	return 0;
}
int fbink_wait_for_complete(int fd, uint32_t m) {
	(void)fd;
	if (!m || marker - m >= PANEL) return 0;
	double left = ink_panel[m % PANEL].end - mono_ms();
	if (left > 0) usleep((useconds_t)(left * 1000));
	return 0;
}
uint32_t fbink_get_last_marker(void) { return marker; }

/* screenshot of the memory framebuffer as a binary PGM */
int host_save_pgm(const char *path) {
	FILE *f = fopen(path, "wb");
	if (!f) return -1;
	fprintf(f, "P5\n%d %d\n255\n", w, h);
	for (int y = 0; y < h; y++) fwrite(mem + (size_t)y * str, 1, w, f);
	return fclose(f);
}
