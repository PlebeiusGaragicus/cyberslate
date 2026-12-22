/*
 * screenshot.c — screenshot capture and post-capture action screen (opened from the power-button Shortcuts menu).
 *
 * screenshot_take (powermenu.c) copies the current framebuffer (W × H) and screenshot_screen shows the preview with:
 *   Markup     markup.c: scaled-down image with finger marker drawing (Undo, Cancel, Done); strokes export as a
 *              faintly red overlay in PNGs (Photos, Journal, Ticket) and are also stored alongside tickets for re-editing
 *   Photos     saves to Photos' Screenshots album (photos/screenshots/shot-YYYYMMDD-HHMMSS.png)
 *   Journal    creates a new Journal entry with the screenshot (journal_quick_note_image)
 *   Ticket     creates a new Vibe code ticket with the screenshot and marks (tickets_from_pixels)
 *   Bookmark   shown only while media is open in a player; bookmarks the current playback position
 * Photos and Bookmark stay on this screen (marking themselves done); Journal and Ticket navigate onward. ‹, swipe
 * right, or pressing the power button again closes without saving. Nothing is written until an action is tapped.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <math.h>

#include "cyberslate.h"
#include "shell.h"

static unsigned char *shot;   /* the screenshot, W × H (stride W) */
static int shot_w, shot_h;
static unsigned char *staged; /* pixels captured when the power button opened Shortcuts, before overlays change */
static int staged_w, staged_h;
static float *marks;          /* its markup (markup.c's strokes; MARKUP_MAX points) */
static int nmarks;
static char done_photos[64], done_mark;   /* what's been done with it: said on its button */
static Gray preview;

void screenshot_discard(void) { free(staged), staged = NULL, staged_w = staged_h = 0; }
void screenshot_stage(void) {
	if (stack_has_secure()) { screenshot_discard(); return; }
	if (!fb || W <= 0 || H <= 0) return;
	if (redraw_pending() && !ui_hold_draw) ui_draw_now();
	if (staged_w != W || staged_h != H) screenshot_discard();
	if (!staged && !(staged = malloc((size_t)W * H))) return;
	staged_w = W, staged_h = H;
	for (int y = 0; y < H; y++) memcpy(staged + (size_t)y * W, fb + (size_t)y * stride, (size_t)W);
}
int screenshot_take(void) {
	if (stack_has_secure()) {
		screenshot_discard();
		logm("screenshot: refused (secure screen)");
		return -1;
	}
	if (staged && staged_w == W && staged_h == H) {
		free(shot);
		shot = staged, shot_w = staged_w, shot_h = staged_h;
		staged = NULL, staged_w = staged_h = 0;
	} else {
		screenshot_discard();
		if (!fb || W <= 0 || H <= 0) return -1;
		if (shot_w != W || shot_h != H) free(shot), shot = NULL;
		if (!shot && !(shot = malloc((size_t)W * H))) return -1;
		shot_w = W, shot_h = H;
		for (int y = 0; y < H; y++) memcpy(shot + (size_t)y * W, fb + (size_t)y * stride, (size_t)W);
	}
	done_photos[0] = done_mark = 0, nmarks = 0;
	gray_free(&preview);
	logm("screenshot: taken (%dx%d)", shot_w, shot_h);
	return 0;
}
static void shot_name(const char *prefix, char *o, size_t n) {
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char s[40];
	strftime(s, sizeof(s), "%Y%m%d-%H%M%S", &tm);
	snprintf(o, n, "%s%s", prefix, s);
}
static int write_png(const char *p) { return markup_png(p, shot, shot_w, shot_h, shot_w, marks, nmarks); }
static Gray shrink(int maxw, int maxh) {   /* the screenshot (its marks on it) fitted into MAXW × MAXH device px: each pixel a box's mean */
	Gray g = {0};
	unsigned char *src = nmarks ? malloc((size_t)shot_w * shot_h) : NULL;
	if (src) markup_gray(src, shot, shot_w, shot_h, shot_w, marks, nmarks);
	const unsigned char *pic = src ? src : shot;
	double s = fmin((double)maxw / shot_w, (double)maxh / shot_h);
	if (s > 1) s = 1;
	g.w = (int)(shot_w * s), g.h = (int)(shot_h * s);
	if (g.w < 1 || g.h < 1 || !(g.px = malloc((size_t)g.w * g.h))) { free(src); return (Gray){0}; }
	for (int y = 0; y < g.h; y++) {
		int y0 = (int)(y / s), y1 = (int)((y + 1) / s);
		if (y1 <= y0) y1 = y0 + 1;
		if (y1 > shot_h) y1 = shot_h;
		for (int x = 0; x < g.w; x++) {
			int x0 = (int)(x / s), x1 = (int)((x + 1) / s);
			if (x1 <= x0) x1 = x0 + 1;
			if (x1 > shot_w) x1 = shot_w;
			unsigned sum = 0, k = 0;
			for (int yy = y0; yy < y1; yy += 2)
				for (int xx = x0; xx < x1; xx += 2) sum += pic[(size_t)yy * shot_w + xx], k++;
			g.px[(size_t)y * g.w + x] = (unsigned char)(k ? sum / k : 255);
		}
	}
	free(src);
	return g;
}

/* ---- the screenshot: what to do with it -------------------------------------------------------------------------- */
enum { HOT_MARKUP = 200, HOT_PHOTOS, HOT_JOURNAL, HOT_VIBE, HOT_BOOKMARK };
#define BTN_H 92.0
#define BTN_GAP 16.0
static int can_bookmark(void) { return reader_bookmark_now(1) || audiobooks_bookmark_now(1); }
static int nrows(void) { return can_bookmark() ? 3 : 2; }
static double btn_top(void) { return DH - 24 - nrows() * BTN_H - (nrows() - 1) * BTN_GAP; }
static void ss_draw(void) {
	clear_screen(WHITE);
	/* its own header: ‹ and the title (no status slot: the control center would open over it) */
	hot(HOT_BACK, 12, 12, 64, HEADER_H - 24, 32);
	line(52, 28, 34, 44, 5, BLACK), line(34, 44, 52, 60, 5, BLACK);
	text_box(SEMI, 15, 76, 0, DW - 76 - MARGIN, HEADER_H, LEFT, BLACK, "Screenshot");
	text_box(SANS, 9, 76, 0, DW - 76 - MARGIN, HEADER_H, RIGHT, DARK, "Press again to close");
	hline(0, DW, HEADER_H - 2, 2, BLACK);
	double top = HEADER_H + 18, bh = btn_top() - 18 - top, bw = DW - 2 * MARGIN;
	if (!preview.px && shot) preview = shrink(px(bw), px(bh));
	if (preview.px) {
		double w = preview.w / U, h = preview.h / U, x = (DW - w) / 2;
		image_draw(&preview, (int)lround(X(x)), (int)lround(Y(top)));
		round_frame(x - 2, top - 2, w + 4, h + 4, 3, 2, BLACK);
	}
	double y = btn_top(), hw = (DW - 2 * MARGIN - BTN_GAP) / 2, x2 = MARGIN + hw + BTN_GAP;
	button(HOT_MARKUP, MARGIN, y, hw, BTN_H, nmarks ? "\xe2\x9c\x93 Marked up" : "Markup", 0);
	button(HOT_PHOTOS, x2, y, hw, BTN_H, done_photos[0] ? "\xe2\x9c\x93 In Photos" : "Save to Photos", 0);
	y += BTN_H + BTN_GAP;
	button(HOT_JOURNAL, MARGIN, y, hw, BTN_H, "Journal entry", 0);
	button(HOT_VIBE, x2, y, hw, BTN_H, "Ticket", 0);
	if (can_bookmark()) {
		y += BTN_H + BTN_GAP;
		button(HOT_BOOKMARK, MARGIN, y, DW - 2 * MARGIN, BTN_H, done_mark ? "\xe2\x9c\x93 Bookmarked" : "Bookmark what's playing", 0);
	}
}
static void ss_event(const Ev *e) {
	if (e->type != EV_TAP || !shot) return;
	char p[700], name[64];
	switch (e->hot) {
	case HOT_BACK: pop(); return;
	case HOT_MARKUP:
		if (!marks && !(marks = malloc(sizeof(float) * 2 * MARKUP_MAX))) return;
		markup_open(shot, shot_w, shot_h, shot_w, marks, &nmarks, MARKUP_MAX, NULL);   /* (back here: ss_resume) */
		return;
	case HOT_PHOTOS:
		if (done_photos[0]) return;
		snprintf(p, sizeof(p), "%s/photos", cs_home), mkdir(p, 0755);
		snprintf(p, sizeof(p), "%s/photos/screenshots", cs_home), mkdir(p, 0755);
		shot_name("shot-", name, sizeof(name));
		snprintf(p, sizeof(p), "%s/photos/screenshots/%s.png", cs_home, name);
		if (write_png(p) == 0) snprintf(done_photos, sizeof(done_photos), "%s", name), logm("screenshot: in Photos (%s)", name);
		else logm("screenshot: not saved (%s)", p);
		redraw(RD_FAST);
		return;
	case HOT_JOURNAL:
		journal_image_path(p, sizeof(p));
		if (write_png(p) != 0) { logm("screenshot: not saved for Journal (%s)", p); return; }
		logm("screenshot: a Journal entry");
		pop();
		journal_quick_note_image(p);
		return;
	case HOT_VIBE:
		logm("screenshot: a vibe code ticket");
		pop();
		tickets_from_pixels(shot, shot_w, shot_h, shot_w, marks, nmarks);
		return;
	case HOT_BOOKMARK:
		if (done_mark || !can_bookmark()) return;
		if (!reader_bookmark_now(0) && !audiobooks_bookmark_now(0)) return;
		done_mark = 1;   /* (in its player's Bookmarks; the picture stays here for the other buttons) */
		logm("screenshot: what's playing bookmarked");
		redraw(RD_FAST);
		return;
	}
}
static void ss_enter(void) {   /* (the Mac's shots: no press, so a picture of the panel's shape stands in) */
	if (shot || !getenv("CYBERSLATE_PREVIEW")) return;
	char p[600];
	snprintf(p, sizeof(p), "%s/icons/ss-today.png", cs_dir);
	Gray g = image_load(p, W, H);
	if (!g.px || !(shot = malloc((size_t)W * H))) { gray_free(&g); return; }
	memset(shot, 255, (size_t)W * H), shot_w = W, shot_h = H;
	for (int y = 0; y < g.h && y < H; y++) memcpy(shot + (size_t)y * W, g.px + (size_t)y * g.w, (size_t)(g.w < W ? g.w : W));
	gray_free(&g);
}
static void ss_leave(void) { gray_free(&preview); }
static void ss_resume(void) { gray_free(&preview), done_photos[0] = 0; }   /* (back from Markup: the marks on it, to save anew) */
Screen screenshot_screen = {.name = "screenshot", .enter = ss_enter, .draw = ss_draw, .event = ss_event, .leave = ss_leave, .resume = ss_resume};

/* In standby no card can be answered: the screenshot is taken and kept in Images' screenshots at once. 0: kept. */
int screenshot_keep(void) {
	char name[64], p[1200];
	if (screenshot_take() != 0) return -1;
	shot_name("shot-", name, sizeof(name));
	snprintf(p, sizeof(p), "%s/photos", cs_home), mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/photos/screenshots", cs_home), mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/photos/screenshots/%s.png", cs_home, name);
	if (write_png(p) != 0) { logm("screenshot: not saved (%s)", p); return -1; }
	logm("screenshot: in Photos (%s)", name);
	return 0;
}
