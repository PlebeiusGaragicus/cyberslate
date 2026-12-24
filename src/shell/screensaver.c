/*
 * screensaver.c — what the slate shows while it sleeps: the mode chosen, and the two modes drawn here. Kept in
 * CYBERSLATE_HOME/config/screensaver.conf as `mode=today|blockclock|photo|none|<app-face>` (the first offered unless
 * set) and `update=off|midnight|4`. sleepscreen.c reads it at every sleep; Settings › Screensaver
 * (app_screensaver.c) and Settings › Sync choose.
 *   Today       the date, the next 24 hours of calendars, and to-dos;
 *   Block Clock the blockclock app's sleep face (no fetch): cached Bitcoin numbers;
 *   Photo       a picture chosen in Photos (Info › Use as sleep screen), copied to config/sleep-photo.jpg (Photos'
 *               cache keeps only the newest 150) and scaled to cover the screen with overflow cropped and no bars
 *               (sleepphoto_screen);
 *   None        the screen open when going to sleep (captured to SLEEP_UNDER by sleepscreen.c), blurred like a popup
 *               backdrop (sleepblur_screen).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "blur.h"
#include "cfg.h"
#include "cyberslate.h"
#include "screensaver.h"

/* Fixed sleep modes followed by app-provided sleep faces (Python apps with `sleep=`: screensaver_faces) */
SsMode ss_modes[SS_MAX] = {
	{"today", "Today"}, {"blockclock", "Block Clock"}, {"photo", "Photo"}, {"none", "None"},
};
int ss_nmodes = SS_FIXED;
static char face_ids[SS_MAX - SS_FIXED][32], face_names[SS_MAX - SS_FIXED][48];
void screensaver_modes_load(void) {   /* the apps' faces (an app says so at each start: they come and go) */
	const char *ids[SS_MAX - SS_FIXED], *names[SS_MAX - SS_FIXED];
	int n = screensaver_faces(ids, names, SS_MAX - SS_FIXED), k = SS_FIXED;
	for (int i = 0; i < n && k < SS_MAX; i++) {
		int dup = 0;
		for (int j = 0; j < SS_FIXED; j++) dup |= !strcmp(ids[i], ss_modes[j].id);
		if (dup) continue;
		snprintf(face_ids[k - SS_FIXED], sizeof(face_ids[0]), "%s", ids[i]);
		snprintf(face_names[k - SS_FIXED], sizeof(face_names[0]), "%s", names[i]);
		ss_modes[k].id = face_ids[k - SS_FIXED], ss_modes[k].name = face_names[k - SS_FIXED], k++;
	}
	ss_nmodes = k;
}
#define SS_DEFAULT "today blockclock photo none"
static void conf_path(char *p, size_t n) { cfg_path(p, n, "screensaver.conf"); }
void screensaver_photo_path(char *p, size_t n) { snprintf(p, n, "%s/config/sleep-photo.jpg", cs_home); }
int screensaver_have_photo(void) {
	char p[600];
	struct stat st;
	screensaver_photo_path(p, sizeof(p));
	return !stat(p, &st) && st.st_size > 0;
}
int screensaver_order(int *o) {   /* the modes offered, as ss_modes indexes in SS_DEFAULT order (then the apps' faces): how many */
	const char *s = SS_DEFAULT;
	int n = 0;
	while (*s && n < ss_nmodes) {
		while (*s == ' ') s++;
		size_t l = strcspn(s, " ");
		for (int i = 0; i < ss_nmodes && l; i++)
			if (strlen(ss_modes[i].id) == l && !strncmp(s, ss_modes[i].id, l)) o[n++] = i;
		s += l;
	}
	for (int i = SS_FIXED; i < ss_nmodes && n < SS_MAX; i++) o[n++] = i;
	return n;
}
int screensaver_offered(int i) {
	int o[SS_MAX], n = screensaver_order(o);
	for (int k = 0; k < n; k++) if (o[k] == i) return 1;
	return 0;
}
const char *screensaver_mode(void) {
	char p[600], m[64];
	conf_path(p, sizeof(p));
	screensaver_modes_load();
	if (cfg_get(p, "mode", m, sizeof(m)))
		for (int i = 0; i < ss_nmodes; i++)
			if (!strcmp(m, ss_modes[i].id) && screensaver_offered(i)) return ss_modes[i].id;
	int o[SS_MAX];
	return screensaver_order(o) ? ss_modes[o[0]].id : "today";   /* (none chosen yet: the first offered) */
}
/* Updates while asleep: config/screensaver.conf update=off|midnight|4, returning the daily wake count
 * (0, 1, or 4) for sleep screens that refresh while asleep (sleepscreen.c sleep_wake_modes). Defaults to 4. */
int screensaver_updates(void) {
	char p[600], v[16] = "";
	conf_path(p, sizeof(p));
	cfg_get(p, "update", v, sizeof(v));
	return !strcmp(v, "off") ? 0 : !strcmp(v, "midnight") ? 1 : 4;
}
void screensaver_updates_set(const char *id) {   /* off, midnight or 4 */
	char p[600];
	conf_path(p, sizeof(p));
	cfg_set(p, "update", id);
	logm("screensaver: updates while asleep: %s", id);
}
void screensaver_set(const char *id) {
	char p[600];
	conf_path(p, sizeof(p));
	cfg_set(p, "mode", id);
	logm("screensaver: %s", id);
	screensaver_chosen(id);
}

const char *screensaver_mode_name(void) {   /* the chosen one's name: "Today", "Block Clock", … */
	const char *m = screensaver_mode();
	for (int i = 0; i < ss_nmodes; i++)
		if (!strcmp(m, ss_modes[i].id)) return ss_modes[i].name;
	return m;
}

int stbi_info(char const *filename, int *x, int *y, int *comp);
/* Scale image to cover a W × H device-px box without letterboxing; overflow is clipped when drawn centred. */
Gray cover_load(const char *path, int w, int h) {
	int iw, ih, n;
	Gray g = {0, 0, NULL, NULL};
	if (!stbi_info(path, &iw, &ih, &n) || iw < 1 || ih < 1) return g;
	double k = fmax((double)w / iw, (double)h / ih);
	return image_load(path, (int)ceil(iw * k), (int)ceil(ih * k));
}
void cover_draw(const Gray *g, Rect box) {   /* centred on BOX, clipped to it */
	Rect was = current_clip();
	set_clip(box);
	image_draw(g, box.x + (box.w - g->w) / 2, box.y + (box.h - g->h) / 2);
	set_clip(was);
}

/* ---- the Photo sleep screen (`cyberslate sleepscreen photo`): the chosen picture filling the screen (cropped, no bars) - */
static Gray sp_img;
static void sp_enter(void) {
	char p[600];
	screensaver_photo_path(p, sizeof(p));
	gray_free(&sp_img);
	sp_img = cover_load(p, W, H);
}
static void sp_draw(void) {
	clear_screen(WHITE);
	if (sp_img.px) cover_draw(&sp_img, (Rect){0, 0, W, H});   /* (the whole panel, to its last pixel) */
}
static void sp_leave(void) { gray_free(&sp_img); }
Screen sleepphoto_screen = {.name = "sleepphoto", .enter = sp_enter, .draw = sp_draw, .leave = sp_leave};

/* ---- None sleep screen (`cyberslate sleepscreen none`): blurs and washes the captured pre-sleep screen (SLEEP_UNDER, or
 * CYBERSLATE_SLEEP_UNDER .png for card capture) via blur_backdrop. Rotates the capture if the panel orientation changed
 * (e.g. Oasis accelerometer). */
#define UNDER_WASH 40   /* (lighter than the popups' 70: it's the whole screen, nothing over it) */
static unsigned char *sb_px;   /* W × H fb bytes, blurred */
const char *sleep_under_path(void) { return env_or("CYBERSLATE_SLEEP_UNDER", SLEEP_UNDER); }
static unsigned char *under_load(int *inv) {   /* the grab as W × H fb bytes (stride W), turned to the panel's way */
	const char *path = sleep_under_path();
	size_t pl = strlen(path);
	*inv = inv_gray;
	if (pl > 4 && !strcmp(path + pl - 4, ".png")) {
		Gray g = image_load(path, W, H);
		*inv = 0;
		if (!g.px || g.w != W || g.h != H) { gray_free(&g); return NULL; }
		return g.px;
	}
	FILE *f = fopen(path, "rb");
	int32_t hd[5];
	if (!f) return NULL;
	if (fread(hd, sizeof(hd), 1, f) != 1 || hd[0] != 0x31555352 || hd[1] < 1 || hd[2] < 1 || hd[3] < hd[1] || hd[3] > 1 << 14 ||
	    hd[2] > 1 << 14) { fclose(f); return NULL; }
	int gw = hd[1], gh = hd[2], gs = hd[3], k = (hd[4] - fb_rotate) & 3;
	unsigned char *g = malloc((size_t)gs * gh), *out = NULL;
	if (g && fread(g, (size_t)gs * gh, 1, f) == 1) {
		int same = gw == W && gh == H, swap = gw == H && gh == W;
		if (fb_rotate < 0 || !(k & 1)) k = same ? (fb_rotate < 0 ? 0 : k) : -1;
		else if (!swap) k = -1;
		if (k >= 0 && (out = malloc((size_t)W * H)))
			for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++) {   /* (k quarter turns clockwise) */
					int sx = k == 0 ? x : k == 1 ? y : k == 2 ? gw - 1 - x : gw - 1 - y;
					int sy = k == 0 ? y : k == 1 ? gh - 1 - x : k == 2 ? gh - 1 - y : x;
					out[(size_t)y * W + x] = g[(size_t)sy * gs + sx];
				}
		if (k < 0) logm("sleepscreen: none: the grab is %dx%d, the panel %dx%d: not drawn", gw, gh, W, H);
		else if (k) logm("sleepscreen: none: the grab turned %d quarter%s (rotate %d, now %d)", k, k == 1 ? "" : "s", hd[4], fb_rotate);
	}
	free(g);
	fclose(f);
	return out;
}
static void sb_enter(void) {
	int inv;
	unsigned char *u = under_load(&inv);
	free(sb_px);
	sb_px = u ? blur_backdrop(u, (size_t)W, inv, UNDER_WASH) : NULL;
	free(u);
}
static void sb_draw(void) {
	if (!sb_px) { clear_screen(WHITE); return; }
	for (int y = 0; y < H; y++) memcpy(fb + (size_t)y * stride, sb_px + (size_t)y * W, (size_t)W);
}
static void sb_leave(void) { free(sb_px), sb_px = NULL; }
Screen sleepblur_screen = {.name = "sleepblur", .enter = sb_enter, .draw = sb_draw, .leave = sb_leave};
