/*
 * app_screensaver.c — Screensaver (2026-11-07, the user: "an additional utilities app that allows us to select our
 * screensaver. Block clock, today screen, or currently read book"), in Apps › Settings. Choices as cards (below), saved
 * as KAPPS_HOME/config/screensaver.conf "mode=today|blockclock|book|photo|none" (the first offered when unset):
 *   Today       app_today.c: the date, the next 24 hours of the calendars, the to-dos;
 *   Block Clock app_blockclock.c in its sleep form (no ✕, no Refresh, no fetch): Bitcoin's last numbers;
 *   Book cover  Amazon's own sleep screen, left alone (its "show the book cover" setting: the book being read); choosing
 *               it removes our frame from Amazon's custom sleep images (sleepscreen_unsave);
 *   Photo       a picture chosen in Photos (its Info card: Use as sleep screen), config/sleep-photo.jpg (a copy: Photos'
 *               cache keeps only the newest 150), filling the screen: scaled to cover it, the overflow cropped, never
 *               bars (the user, 2026-11-11) (sleepphoto_screen).
 *   None        (2026-11-15, ticket #47, the user: "whatever screen we have open we just blur, and show that as the sleep
 *               screen. So when it's turned back on it's the same screen") the screen as it went to sleep (SLEEP_UNDER:
 *               sleepscreen.c grabs it), blurred as the popups' backdrop is (sleepblur_screen).
 * With ours, if Amazon's covers are on (BookCover.preference) a note says the cover shows first.
 * sleepscreen.c reads it each time the Kindle goes to sleep.
 * Bitchit offers three (screensaver_only "blockclock mempool book", the user 2026-11-13): no calendar for Today, no
 * Photos; Mempool (chit/src/app_mempool.c: fees, the next blocks, the difficulty) is its own.
 * UPDATES WHILE ASLEEP (2026-11-13): Off | Midnight | 4 a day (screensaver_updates): how often a sleep screen that
 * updates (sleepscreen.c sleep_wake_modes) wakes, joins Wi-Fi and fetches; until then Today's four a day, fixed. Under
 * the cards in Bitchit; the CyberSlate's is in Sync since 2026-11-15 (app_sync.c, screensaver_updates_here 0).
 * The cards: 2 across (Bitchit), 3 on the CyberSlate (2026-11-15, the user: "we'll be adding more screen-off
 * screensaver options"): screensaver_cols; as many rows as they need, at least two.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cfg.h"
#include "apps.h"
#include "icons.h"
#include "rossini.h"

/* the fixed ones, then the apps' own faces (2026-11-29: a Python app's `sleep=`, screensaver_faces: the CyberSlate's
 * pyapp.c; Bitchit has none), each card a capture of it (KAPPS_HOME/pyapps/ID.face.png, made when missing) */
#define MAXM 16
#define NFIXED 6
static struct { const char *id, *name; } MODES[MAXM] = {
	{"today", "Today"}, {"blockclock", "Block Clock"}, {"book", "Book cover"}, {"photo", "Photo"}, {"mempool", "Mempool"},
	{"none", "None"},
};
static int NMODES = NFIXED;
#define M_NONE 5
int (*screensaver_faces)(const char **ids, const char **names, int max);   /* (rossini.h) the program's extra faces */
static char face_ids[MAXM - NFIXED][32], face_names[MAXM - NFIXED][48];
static void modes_load(void) {   /* the apps' faces now (an app says so at each start: they come and go) */
	const char *ids[MAXM - NFIXED], *names[MAXM - NFIXED];
	int n = screensaver_faces ? screensaver_faces(ids, names, MAXM - NFIXED) : 0, k = NFIXED;
	for (int i = 0; i < n && k < MAXM; i++) {
		int dup = 0;
		for (int j = 0; j < NFIXED; j++) dup |= !strcmp(ids[i], MODES[j].id);
		if (dup) continue;
		snprintf(face_ids[k - NFIXED], sizeof(face_ids[0]), "%s", ids[i]);
		snprintf(face_names[k - NFIXED], sizeof(face_names[0]), "%s", names[i]);
		MODES[k].id = face_ids[k - NFIXED], MODES[k].name = face_names[k - NFIXED], k++;
	}
	NMODES = k;
}
#define SS_DEFAULT "today blockclock book photo none"   /* (screensaver_only NULL: the CyberSlate's; Mempool is Bitchit's) */
int screensaver_cols = 2, screensaver_updates_here = 1;   /* (rossini.h) */
static void conf_path(char *p, size_t n) { snprintf(p, n, "%s/config/screensaver.conf", kapps_home); }
void screensaver_photo_path(char *p, size_t n) { snprintf(p, n, "%s/config/sleep-photo.jpg", kapps_home); }
const char *screensaver_only;    /* (rossini.h) the ids offered, in order, the first the default (NULL: SS_DEFAULT) */
Screen *screensaver_photos;      /* (rossini.h) the CyberSlate's Photos (Bitchit has none) */
static int have_photo(void) {
	char p[600];
	struct stat st;
	screensaver_photo_path(p, sizeof(p));
	return !stat(p, &st) && st.st_size > 0;
}
static int order(int *o) {   /* the modes offered, as MODES indexes in screensaver_only's order (then the apps' faces): how
			      * many */
	const char *s = screensaver_only ? screensaver_only : SS_DEFAULT;
	int n = 0;
	while (*s && n < NMODES) {
		while (*s == ' ') s++;
		size_t l = strcspn(s, " ");
		for (int i = 0; i < NMODES && l; i++)
			if (strlen(MODES[i].id) == l && !strncmp(s, MODES[i].id, l)) o[n++] = i;
		s += l;
	}
	for (int i = NFIXED; i < NMODES && n < MAXM; i++) o[n++] = i;
	return n;
}
static int offered(int i) {
	int o[MAXM], n = order(o);
	for (int k = 0; k < n; k++) if (o[k] == i) return 1;
	return 0;
}
const char *screensaver_mode(void) {
	char p[600], m[64];
	conf_path(p, sizeof(p));
	modes_load();
	if (cfg_get(p, "mode", m, sizeof(m)))
		for (int i = 0; i < NMODES; i++)
			if (!strcmp(m, MODES[i].id) && offered(i)) return MODES[i].id;
	int o[MAXM];
	return order(o) ? MODES[o[0]].id : "today";   /* (none chosen yet: the first offered) */
}
/* (rossini.h) Updates while asleep (2026-11-13, the user: "how often it attempts to connect to wifi to update. Perhaps at
 * midnight (once a day) or at 06|12|18|24"): config/screensaver.conf update=off|midnight|4, the wakes a day for the
 * sleep screens that update (sleepscreen.c: sleep_wake_modes). 4 when unset: as Today did since 2026-11-09 */
int screensaver_updates(void) {
	char p[600], v[16] = "";
	conf_path(p, sizeof(p));
	cfg_get(p, "update", v, sizeof(v));
	return !strcmp(v, "off") ? 0 : !strcmp(v, "midnight") ? 1 : 4;
}
static const char *const UPD_ID[] = {"off", "midnight", "4"}, *const UPD_NAME[] = {"Off", "Midnight", "4 a day"};
static const char *const UPD_SAY[] = {
	"Never wakes to update: it shows what it had when it went to sleep.",
	"Wakes at midnight, joins Wi-Fi, updates, and sleeps again.",
	"Wakes at midnight, 6 AM, noon and 6 PM, joins Wi-Fi, updates, and sleeps again.",
};
static int upd_index(void) { int u = screensaver_updates(); return u == 0 ? 0 : u == 1 ? 1 : 2; }
enum { HOT_MODE0 = 10, HOT_UPD0 = 30 };
/* (rossini.h) Updates while asleep: its title, Off | Midnight | 4 a day, what it does under it (DARK: the PW4's fast
 * refreshes split GRAY), from Y; where it ends */
double screensaver_updates_draw(double uy) {
	double sw = DW - 2 * MARGIN, segw = sw / 3;
	int u = upd_index();
	text_box(SEMI, 9, MARGIN, uy, sw, 36, LEFT, DARK, "UPDATES WHILE ASLEEP");
	uy += 40;
	round_rect(MARGIN, uy, sw, 60, 14, WHITE);
	for (int k = 0; k < 3; k++) {
		double sx = MARGIN + k * segw;
		if (k == u) round_rect(sx + 5, uy + 5, segw - 10, 50, 10, BLACK);
		text_box(k == u ? SEMI : SANS, 10, sx, uy, segw, 60, CENTRE, k == u ? WHITE : BLACK, UPD_NAME[k]);
		hot(HOT_UPD0 + k, sx, uy, segw, 60, 12);
	}
	round_frame(MARGIN, uy, sw, 60, 14, 2.5, BLACK);
	text_wrap(SANS, 9, MARGIN, uy + 68, sw, 2, 0, LEFT, DARK, UPD_SAY[u]);
	return uy + 68 + 2 * 40;
}
int screensaver_updates_event(const Ev *e) {
	if (e->type != EV_TAP || e->hot < HOT_UPD0 || e->hot >= HOT_UPD0 + 3) return 0;
	char p[600];
	conf_path(p, sizeof(p));
	cfg_set(p, "update", UPD_ID[e->hot - HOT_UPD0]);
	logm("screensaver: updates while asleep: %s", UPD_ID[e->hot - HOT_UPD0]);
	redraw(RD_FAST);
	return 1;
}
void (*screensaver_chosen)(const char *id);   /* (rossini.h) the program's, when a choice is made (Bitchit: a fetch if
					       * it has no numbers yet) */
void screensaver_set(const char *id) {
	char p[600];
	conf_path(p, sizeof(p));
	cfg_set(p, "mode", id);
	logm("screensaver: %s", id);
	if (screensaver_chosen) screensaver_chosen(id);
	if (!strcmp(id, "book")) sleepscreen_unsave();   /* (Amazon's own images again; ours come back at the next sleep) */
}

static int covers_on(void) {   /* Amazon's lock-screen covers (Settings): its preference file */
	char b[600] = "";
	return read_file("/var/local/java/prefs/BookCover.preference", b, sizeof(b)) > 0 && strstr(b, "BookCoversEnabled=true");
}

/* a crescent moon and two stars */
void icon_screensaver(double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;
	icon_moon(cx - s * 0.08, cy + s * 0.04, s * 0.30, g, bg);
	disc(cx + s * 0.26, cy - s * 0.26, s * 0.05, g);
	disc(cx + s * 0.34, cy + s * 0.06, s * 0.035, g);
}

/* ---- the cards (2026-11-11, the user: "remove the Preview button and instead show 4 cards: today, block clock, book
 * cover and selected photo"): 2 × 2, each a picture of that sleep screen in the panel's shape, its name under it, the
 * chosen one framed black with a ✓. Today and the Block Clock are fixed captures (KAPPS_DIR/icons/ss-today.png, made
 * with example events and to-dos: the user, "not what I currently have"; ss-blockclock.png: the Block Clock of
 * 2026-11-11, "a capture … use that for our card permanently": `rossini sleepscreen MODE --png FILE`). Book cover: the
 * thumbnail of the latest book opened that has one (cc.db; Amazon draws the real one). Photo: the one chosen in Photos
 * (Info › Use as sleep screen: config/sleep-photo.jpg); none yet, or tapped while chosen: Photos opens to pick one. */
int stbi_info(char const *filename, int *x, int *y, int *comp);
/* the picture scaled to COVER a W × H device-px box (the user, 2026-11-11: the sleep photo "must never have bands on
 * the top/bottom or left/right and must fit"): the box filled, the overflow cut off when it's drawn centred (clipped) */
static Gray load_cover(const char *path, int w, int h) {
	int iw, ih, n;
	Gray g = {0, 0, NULL};
	if (!stbi_info(path, &iw, &ih, &n) || iw < 1 || ih < 1) return g;
	double k = fmax((double)w / iw, (double)h / ih);
	return image_load(path, (int)ceil(iw * k), (int)ceil(ih * k));
}
static void draw_cover(const Gray *g, Rect box) {   /* centred on BOX, clipped to it */
	Rect was = current_clip();
	set_clip(box);
	image_draw(g, box.x + (box.w - g->w) / 2, box.y + (box.h - g->h) / 2);
	set_clip(was);
}
static Gray thumbs[MAXM];
static void face_card(int i);
static char book_thumb[400];
static int book_asked;
#define CARD_TOP (HEADER_H + 74)
#define GAP 22.0
#define LABEL_H 52.0
/* the cards' box: the Screensaver screen's (box_h < 0: the screen's width, CARD_TOP down, Updates under them), or the
 * power menu's (screensaver_cards_open: 2 across, fitted into it) */
static double box_x = MARGIN, box_y = CARD_TOP, box_w = DW - 2 * MARGIN, box_h = -1;
static int box_cols;
static int quick;   /* the power menu's cards (powermenu.c): no Photo unless one is chosen (Photos can't open from there) */
static int shown_modes(int *o);
static int cols(void) { return box_cols ? box_cols : screensaver_cols > 1 ? screensaver_cols : 2; }
static double card_w(void) { return (box_w - (cols() - 1) * GAP) / cols(); }
#define UPD_H 196.0   /* Updates while asleep, under the cards (screensaver_updates_here) */
static int rows(void) {   /* (as many as the cards need, at least two: the cards keep their size as more come) */
	int o[MAXM], n = shown_modes(o), r = (n + cols() - 1) / cols();
	return r < 2 ? 2 : r;
}
static double card_h(void) {   /* (as tall as its picture needs, the panel's shape at the card's width; less if the rows
				* don't fit then) */
	double fit = box_h >= 0 ? (box_h - (rows() - 1) * GAP) / rows()
				: (DH - CARD_TOP - 24 - (rows() - 1) * GAP - (screensaver_updates_here ? UPD_H : 0)) / rows();
	double need = (card_w() - 28) * DH / DW + LABEL_H + 28;
	return need < fit ? need : fit;
}
static void pic_box(double *pw, double *ph) {   /* the picture's box in a card: the panel's shape */
	double h = card_h() - LABEL_H - 28, w = h * DW / DH;
	if (w > card_w() - 28) w = card_w() - 28, h = w * DH / DW;
	*pw = w, *ph = h;
}
static void thumb_load(int i) {
	char p[700];
	double pw, ph;
	pic_box(&pw, &ph);
	if (i != 2 && i != 3 && i < NFIXED && thumbs[i].px) return;   /* (a fixed picture, decoded once a run: three full-panel PNGs at each
							  * opening until 2026-11-15) */
	gray_free(&thumbs[i]);
	if (i == 0) snprintf(p, sizeof(p), "%s/icons/ss-today.png", kapps_dir);
	else if (i == 1) snprintf(p, sizeof(p), "%s/icons/ss-blockclock.png", kapps_dir);
	else if (i == 2) snprintf(p, sizeof(p), "%s", book_thumb);
	else if (i == 4) snprintf(p, sizeof(p), "%s/icons/ss-mempool.png", kapps_dir);
	else if (i == M_NONE) snprintf(p, sizeof(p), "%s/icons/ss-none.png", kapps_dir);   /* (Apps blurred: `rossini sleepscreen none --png` with ROSSINI_SLEEP_UNDER a shot of Apps) */
	else if (i >= NFIXED) { face_card(i); return; }
	else screensaver_photo_path(p, sizeof(p));
	if (p[0] && exists(p)) thumbs[i] = i == 3 ? load_cover(p, px(pw), px(ph)) : image_load(p, px(pw), px(ph));   /* (Photo: as it sleeps) */
}
/* an app's face as its card: KAPPS_HOME/pyapps/ID.face.png, captured by `rossini sleepscreen ID --png` when there is
 * none or its face changed since (pyapps/ID.face, written at each sleep) */
static void face_png(int i, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.face.png", kapps_home, MODES[i].id); }
static int capturing[MAXM];
static void face_captured(int st, const char *out, void *ctx) {
	(void)out;
	int i = (int)(intptr_t)ctx;
	capturing[i] = 0;
	if (st != 0 || i >= NMODES) { logm("screensaver: %s's card couldn't be made (%d)", i < NMODES ? MODES[i].id : "?", st); return; }
	gray_free(&thumbs[i]);
	face_card(i);
	if (top() == &screensaver_screen) redraw(RD_FAST);
}
static void face_card(int i) {
	char p[700], f[700], cmd[1600], q[720];
	double pw, ph;
	pic_box(&pw, &ph);
	face_png(i, p, sizeof(p));
	snprintf(f, sizeof(f), "%s/pyapps/%s.face", kapps_home, MODES[i].id);
	struct stat sp, sf;
	int have = !stat(p, &sp), stale = have && !stat(f, &sf) && sf.st_mtime > sp.st_mtime;
	if (have && !thumbs[i].px) thumbs[i] = image_load(p, px(pw), px(ph));
	if ((have && !stale) || capturing[i]) return;
	sh_quote(q, sizeof(q), p);
	snprintf(cmd, sizeof(cmd), "'%s' sleepscreen %s --png %s >/dev/null 2>&1", self_exe, MODES[i].id, q);
	capturing[i] = 1;
	spawn(cmd, face_captured, (void *)(intptr_t)i);
}
static void book_found(int st, const char *out, void *ctx) {
	(void)ctx;
	snprintf(book_thumb, sizeof(book_thumb), "%s", st == 0 && out ? out : "");
	book_thumb[strcspn(book_thumb, "\r\n")] = 0;
	thumb_load(2);
	if (thumbs[2].px && top() == &screensaver_screen) redraw(RD_FAST);
}
static double thumbs_pw;   /* the picture width the thumbnails were made at (the menu's are smaller) */
static void ss_enter(void) {
	double pw, ph;
	pic_box(&pw, &ph);
	if (fabs(pw - thumbs_pw) > 0.5)
		for (int i = 0; i < NMODES; i++) gray_free(&thumbs[i]);
	thumbs_pw = pw;
	modes_load();
	for (int i = 0; i < NMODES; i++) if (i != 2 && offered(i)) thumb_load(i);
	if (!book_asked) {   /* (once a run: the latest book opened with a cover thumbnail) */
		book_asked = 1;
		spawn("sqlite3 /var/local/cc.db \"SELECT p_thumbnail FROM Entries WHERE ifnull(p_thumbnail, '') != '' "
		      "AND p_lastAccess > 0 ORDER BY p_lastAccess DESC LIMIT 1\" 2>/dev/null", book_found, NULL);
	} else thumb_load(2);
}
static void ss_leave(void) { gray_free(&thumbs[2]), gray_free(&thumbs[3]); }   /* (the book's and the photo's: they change) */
static void book_glyph(double cx, double cy, double s) {   /* no thumbnail: a closed book */
	round_rect(cx - s * 0.32, cy - s * 0.42, s * 0.64, s * 0.84, 6, BLACK);
	fill_rect(cx - s * 0.32 + 12, cy - s * 0.42, 4, s * 0.84, WHITE);
	hline(cx - s * 0.12, cx + s * 0.2, cy - s * 0.2, 3, WHITE), hline(cx - s * 0.12, cx + s * 0.12, cy - s * 0.1, 3, WHITE);
}
static int shown_modes(int *o) {   /* the cards on screen, in order */
	int n = order(o), k = 0;
	for (int j = 0; j < n; j++)
		if (!(quick && o[j] == 3 && !have_photo())) o[k++] = o[j];
	return k;
}
static void cards_draw(void) {
	const char *cur = screensaver_mode();
	double cw = card_w(), ch = card_h(), pw, ph;
	pic_box(&pw, &ph);
	int ord[MAXM], nord = shown_modes(ord);
	for (int j = 0; j < nord; j++) {
		int i = ord[j];
		double x = box_x + (j % cols()) * (cw + GAP), y = box_y + (j / cols()) * (ch + GAP);
		int on = !strcmp(cur, MODES[i].id);
		double px0 = x + (cw - pw) / 2, py0 = y + 14;
		const Gray *g = &thumbs[i];
		if (g->px && i == 3) {
			Rect b = drect(px0, py0, pw, ph);
			draw_cover(g, b);
			round_frame(px0 - 1, py0 - 1, pw + 2, ph + 2, 2, 1.5, GRAY);
		} else if (g->px) {
			image_draw(g, (int)(X(px0 + (pw - g->w / U) / 2) + 0.5), (int)(Y(py0 + (ph - g->h / U) / 2) + 0.5));
			round_frame(px0 + (pw - g->w / U) / 2 - 1, py0 + (ph - g->h / U) / 2 - 1, g->w / U + 2, g->h / U + 2, 2, 1.5, GRAY);
		} else {
			round_rect(px0, py0, pw, ph, 8, PALE);
			if (i == 2) book_glyph(x + cw / 2, py0 + ph / 2, pw * 0.7);
			else if (i == 3)
				text_wrap(SANS, 9, px0 + 14, py0 + ph / 2 - 40, pw - 28, 3, 0, CENTRE, DARK, "Tap to choose one in Photos");
		}
		const char *name = MODES[i].name;
		double fs = cols() > 2 ? 10 : 11;   /* (3 across: "✓ Block Clock" in a narrower card) */
		double nw = text_w(on ? SEMI : SANS, fs, name) + (on ? 40 : 0), nx = x + (cw - nw) / 2, ly = y + ch - LABEL_H - 4;
		if (on) {   /* ✓ in a disc before the name */
			disc(nx + 14, ly + LABEL_H / 2, 14, BLACK);
			line(nx + 7, ly + LABEL_H / 2, nx + 12, ly + LABEL_H / 2 + 5, 3, WHITE);
			line(nx + 12, ly + LABEL_H / 2 + 5, nx + 21, ly + LABEL_H / 2 - 5, 3, WHITE);
		}
		text_box(on ? SEMI : SANS, fs, nx + (on ? 40 : 0), ly, nw - (on ? 40 : 0), LABEL_H, LEFT, BLACK, name);
		round_frame(x, y, cw, ch, 20, on ? 4.5 : 2, on ? BLACK : LIGHT);
		hot(HOT_MODE0 + i, x, y, cw, ch, 20);
	}
}
static void ss_draw(void) {
	clear_screen(WHITE);
	header("Screensaver", NULL, 0);
	text_wrap(SANS, 9.5, MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
		  strcmp(screensaver_mode(), "book") && covers_on() ? "Amazon's \"Show covers on lock screen\" is on, so a book's "
								      "cover shows for a moment first (Settings › Device Options)."
								    : "What the Kindle shows while it sleeps");
	cards_draw();
	if (screensaver_updates_here) screensaver_updates_draw(CARD_TOP + rows() * (card_h() + GAP) - GAP + 24);
}
static void ss_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (screensaver_updates_here && screensaver_updates_event(e)) return;
	if (e->hot < HOT_MODE0 || e->hot >= HOT_MODE0 + NMODES || !offered(e->hot - HOT_MODE0)) return;
	const char *id = MODES[e->hot - HOT_MODE0].id;
	if (!strcmp(id, "photo") && screensaver_photos && (!have_photo() || !strcmp(screensaver_mode(), "photo"))) {
		push(screensaver_photos);
		return;
	}
	screensaver_set(id), redraw(RD_FAST);
}
static void ss_resume(void) { thumb_load(3), redraw(RD_FAST); }   /* (back from Photos: the photo chosen there) */
static void ss_enter_full(void) {
	quick = 0, box_x = MARGIN, box_y = CARD_TOP, box_w = DW - 2 * MARGIN, box_h = -1, box_cols = 0;
	ss_enter();
}
Screen screensaver_screen = {.name = "screensaver", .enter = ss_enter_full, .draw = ss_draw, .event = ss_event,
			     .resume = ss_resume, .leave = ss_leave};

/* ---- the power menu's cards (powermenu.c, 2026-11-16, tickets #72, #73): the same cards in a box of that screen; a
 * tap chooses (✓), the menu's slide sleeps */
void screensaver_cards_open(double x, double y, double w, double h, int ncols) {
	quick = 1, box_x = x, box_y = y, box_w = w, box_h = h, box_cols = ncols > 0 ? ncols : 2;
	ss_enter();
}
void screensaver_cards_draw(void) { cards_draw(); }
int screensaver_cards_tap(int id) {
	int ord[MAXM], n = shown_modes(ord), i = id - HOT_MODE0;
	for (int k = 0; k < n; k++)
		if (ord[k] == i) {
			logm("screensaver: %s (the power menu)", MODES[i].id);
			screensaver_set(MODES[i].id);
			return 1;
		}
	return 0;
}
void screensaver_cards_close(void) { ss_leave(); }
const char *screensaver_mode_name(void) {   /* (rossini.h) the chosen one's name: "Today", "Block Clock", … */
	const char *m = screensaver_mode();
	for (int i = 0; i < NMODES; i++)
		if (!strcmp(m, MODES[i].id)) return MODES[i].name;
	return m;
}

/* ---- the Photo sleep screen (`rossini sleepscreen photo`): the chosen picture filling the screen (cropped, no bars) - */
static Gray sp_img;
static void sp_enter(void) {
	char p[600];
	screensaver_photo_path(p, sizeof(p));
	gray_free(&sp_img);
	sp_img = load_cover(p, W, H);
}
static void sp_draw(void) {
	clear_screen(WHITE);
	if (sp_img.px) draw_cover(&sp_img, (Rect){0, 0, W, H});   /* (the whole panel, to its last pixel) */
}
static void sp_leave(void) { gray_free(&sp_img); }
Screen sleepphoto_screen = {.name = "sleepphoto", .enter = sp_enter, .draw = sp_draw, .leave = sp_leave};

/* ---- None's sleep screen (`rossini sleepscreen none`, ticket #47): the screen it went to sleep on (SLEEP_UNDER, or
 * ROSSINI_SLEEP_UNDER: a .png there is a picture, for the card's capture), blurred and washed as the popups' backdrop
 * (blur_backdrop). A grab of the panel turned the other way (the Oasis: its accelerometer) is turned to this one */
#define UNDER_WASH 40   /* (lighter than the popups' 70: it's the whole screen, nothing over it) */
static unsigned char *sb_px;   /* W × H fb bytes, blurred */
const char *sleep_under_path(void) { return env_or("ROSSINI_SLEEP_UNDER", SLEEP_UNDER); }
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
