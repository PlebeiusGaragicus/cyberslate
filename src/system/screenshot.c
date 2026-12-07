/*
 * screenshot.c — the power button's screenshot (2026-11-16, Apps › Utilities › Button: Screenshot; the user: "a single
 * press takes a screenshot, with option to make a journal entry (with optional scribbles on the screenshot) as well as
 * a vibe code ticket … We should see a markup option. We can save the screenshot to photos … It can also be used to
 * 'bookmark' the currently playing audio/book/podcast at the screenshotted time"). The CyberSlate's only.
 *
 * screenshot_take (powermenu.c, at the press) copies the screen as it is (the fb, W × H) and screenshot_screen opens:
 * the picture, and
 *   Markup     markup_screen: the picture whole, drawn on with a finger; Undo, Cancel, Done (the strokes go into it)
 *   Photos     Photos' Screenshots album (photos/screenshots/shot-YYYYMMDD-HHMMSS.png, app_photos.c)
 *   Journal    a new Journal entry with it (journal_quick_note_image), the keyboard up
 *   Vibe code  a new ticket with it (vibecode_from_pixels)
 *   Bookmark   only while something is open in a player: Listen's or the player's place now, a bookmark (in Journal,
 *              with this picture on it)
 * Photos and Bookmark stay (each says it's done); Journal and Vibe code go on to theirs. ‹, a swipe right or the power
 * button again: closed, nothing kept. Nothing is written until one of them is tapped.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <math.h>

#include "rossini.h"
#include "shell.h"

int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

static unsigned char *shot;   /* the screenshot, W × H (stride W), the markup in it once Done */
static int shot_w, shot_h;
static char done_photos[64], done_mark;   /* what's been done with it: said on its button */
static Gray preview;

int screenshot_take(void) {
	if (stack_has_secure()) {
		logm("screenshot: refused (secure screen)");
		return -1;
	}
	if (!fb || W <= 0 || H <= 0) return -1;
	if (shot_w != W || shot_h != H) free(shot), shot = NULL;
	if (!shot && !(shot = malloc((size_t)W * H))) return -1;
	shot_w = W, shot_h = H;
	for (int y = 0; y < H; y++) memcpy(shot + (size_t)y * W, fb + (size_t)y * stride, (size_t)W);
	done_photos[0] = done_mark = 0;
	gray_free(&preview);
	logm("screenshot: taken (%dx%d)", W, H);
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
static int write_png(const char *p) { return stbi_write_png(p, shot_w, shot_h, 1, shot, shot_w) ? 0 : -1; }
static Gray shrink(int maxw, int maxh) {   /* the screenshot fitted into MAXW × MAXH device px: each pixel a box's mean */
	Gray g = {0};
	double s = fmin((double)maxw / shot_w, (double)maxh / shot_h);
	if (s > 1) s = 1;
	g.w = (int)(shot_w * s), g.h = (int)(shot_h * s);
	if (g.w < 1 || g.h < 1 || !(g.px = malloc((size_t)g.w * g.h))) return (Gray){0};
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
				for (int xx = x0; xx < x1; xx += 2) sum += shot[(size_t)yy * shot_w + xx], k++;
			g.px[(size_t)y * g.w + x] = (unsigned char)(k ? sum / k : 255);
		}
	}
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
	button(HOT_MARKUP, MARGIN, y, hw, BTN_H, "Markup", 0);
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
	case HOT_MARKUP: push(&markup_screen); return;
	case HOT_PHOTOS:
		if (done_photos[0]) return;
		snprintf(p, sizeof(p), "%s/photos", kapps_home), mkdir(p, 0755);
		snprintf(p, sizeof(p), "%s/photos/screenshots", kapps_home), mkdir(p, 0755);
		shot_name("shot-", name, sizeof(name));
		snprintf(p, sizeof(p), "%s/photos/screenshots/%s.png", kapps_home, name);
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
		tickets_from_pixels(shot, shot_w, shot_h, shot_w);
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
	if (shot || !getenv("KAPPS_PREVIEW")) return;
	char p[600];
	snprintf(p, sizeof(p), "%s/icons/ss-today.png", kapps_dir);
	Gray g = image_load(p, W, H);
	if (!g.px || !(shot = malloc((size_t)W * H))) { gray_free(&g); return; }
	memset(shot, 255, (size_t)W * H), shot_w = W, shot_h = H;
	for (int y = 0; y < g.h && y < H; y++) memcpy(shot + (size_t)y * W, g.px + (size_t)y * g.w, (size_t)(g.w < W ? g.w : W));
	gray_free(&g);
}
static void ss_leave(void) { gray_free(&preview); }
static void ss_resume(void) { gray_free(&preview); }   /* (back from Markup: the strokes in it) */
Screen screenshot_screen = {.name = "screenshot", .enter = ss_enter, .draw = ss_draw, .event = ss_event, .leave = ss_leave, .resume = ss_resume};

/* ---- Markup: drawn on with a finger ------------------------------------------------------------------------------ */
/* The strokes are kept as points (design units; a pen-up between strokes) and drawn over the picture at each draw, so
 * Undo takes the last off; Done draws them into the screenshot. The toolbar floats at the foot */
#define MAXP 30000
#define PEN 5.0
static float *pts;   /* x, y pairs; x < 0: the next point starts a stroke */
static int np, drawing;
static Rect dirty;
enum { HOT_UNDO = 300, HOT_CANCEL, HOT_DONE };
#define TB_W 520.0
#define TB_H 84.0
#define TB_X ((DW - TB_W) / 2)
#define TB_Y (DH - TB_H - 24)
static int on_toolbar(double x, double y) { return x >= TB_X - 10 && x <= TB_X + TB_W + 10 && y >= TB_Y - 10; }
static void blit_shot(void) {
	if (!shot || shot_w != W || shot_h != H) return;
	for (int y = 0; y < H; y++) memcpy(fb + (size_t)y * stride, shot + (size_t)y * W, (size_t)W);
}
static void strokes_draw(void) {
	for (int i = 0; i < np; i++) {
		float x = pts[2 * i], y = pts[2 * i + 1];
		if (x < 0) continue;
		if (i == 0 || pts[2 * (i - 1)] < 0) disc(x, y, PEN / 2, BLACK);
		else line(pts[2 * (i - 1)], pts[2 * (i - 1) + 1], x, y, PEN, BLACK);
	}
}
static int strokes(void) {
	int n = 0;
	for (int i = 0; i < np; i++) n += pts[2 * i] < 0;
	return n;
}
static void toolbar(void) {
	round_rect(TB_X + 6, TB_Y + 6, TB_W, TB_H, TB_H / 2, BLACK);
	round_rect(TB_X, TB_Y, TB_W, TB_H, TB_H / 2, WHITE);
	round_frame(TB_X, TB_Y, TB_W, TB_H, TB_H / 2, 3, BLACK);
	double bw = (TB_W - 40) / 3, y = TB_Y + 10, h = TB_H - 20;
	button(HOT_CANCEL, TB_X + 10, y, bw, h, "Cancel", 0);
	button(HOT_UNDO, TB_X + 20 + bw, y, bw, h, "Undo", 0);
	button(HOT_DONE, TB_X + 30 + 2 * bw, y, bw, h, "Done", 1);
}
static void mk_draw(void) {
	clear_screen(WHITE);
	blit_shot();
	strokes_draw();
	toolbar();
}
static void dirty_add(double x0, double y0, double x1, double y1) {
	Rect r = drect(fmin(x0, x1) - PEN, fmin(y0, y1) - PEN, fabs(x1 - x0) + 2 * PEN, fabs(y1 - y0) + 2 * PEN);
	dirty = rect_empty(dirty) ? r : rect_union(dirty, r);
}
static void add_point(double x, double y) {
	if (np >= MAXP) return;
	pts[2 * np] = (float)x, pts[2 * np + 1] = (float)y, np++;
}
static void mk_event(const Ev *e) {
	if (e->type == EV_DOWN && !on_toolbar(e->x, e->y) && pts) {
		if (np) add_point(-1, -1);   /* (a pen-up first) */
		add_point(e->x, e->y);
		drawing = 1;
		disc(e->x, e->y, PEN / 2, BLACK);
		dirty_add(e->x, e->y, e->x, e->y);
		return;
	}
	if (e->type == EV_MOVE && drawing) {
		double x0 = pts[2 * (np - 1)], y0 = pts[2 * (np - 1) + 1];
		if (fabs(e->x - x0) + fabs(e->y - y0) < 2) return;
		add_point(e->x, e->y);
		line(x0, y0, e->x, e->y, PEN, BLACK);
		dirty_add(x0, y0, e->x, e->y);
		return;
	}
	if (e->type == EV_UP) { drawing = 0; return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_CANCEL) { np = 0; logm("screenshot: markup cancelled"); pop(); return; }
	if (e->hot == HOT_UNDO) {   /* the last stroke off */
		int i = np - 1;
		while (i > 0 && pts[2 * i] >= 0) i--;
		np = i > 0 ? i : 0;
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_DONE) {   /* the strokes into the screenshot */
		int n = strokes() + (np > 0);
		blit_shot(), strokes_draw();
		for (int y = 0; y < H && shot; y++) memcpy(shot + (size_t)y * W, fb + (size_t)y * stride, (size_t)W);
		logm("screenshot: markup done (%d stroke%s)", n, n == 1 ? "" : "s");
		np = 0;
		pop();
	}
}
static void mk_flush(void) {
	if (!rect_empty(dirty)) update(dirty, WF_DU, 0), dirty = (Rect){0, 0, 0, 0};
}
static void mk_enter(void) {
	if (!pts) pts = malloc(sizeof(float) * 2 * MAXP);
	np = drawing = 0, dirty = (Rect){0, 0, 0, 0};
}
Screen markup_screen = {.name = "markup", .enter = mk_enter, .draw = mk_draw, .event = mk_event, .flush = mk_flush, .moves = 1,
		       .no_home = 1};   /* (a stroke up from the bottom is ink, not Home) */
