/*
 * app_screensaver.c — Settings › Screensaver: picks the sleep screen via preview cards, and Settings › Sync's Updates
 * while asleep (Off | Midnight | 4 a day). What is chosen is screensaver.c's.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "apps.h"
#include "cyberslate.h"
#include "icons.h"
#include "screensaver.h"

int screensaver_cols = 3;   /* (cyberslate.h) */
static const char *const UPD_ID[] = {"off", "midnight", "4"}, *const UPD_NAME[] = {"Off", "Midnight", "4 a day"};
static const char *const UPD_SAY[] = {
	"Never wakes to update: it shows what it had when it went to sleep.",
	"Wakes at midnight, joins Wi-Fi, updates, and sleeps again.",
	"Wakes at midnight, 6 AM, noon and 6 PM, joins Wi-Fi, updates, and sleeps again.",
};
static int upd_index(void) { int u = screensaver_updates(); return u == 0 ? 0 : u == 1 ? 1 : 2; }
enum { HOT_MODE0 = 10, HOT_UPD0 = 30 };
/* (cyberslate.h) Updates while asleep: its title, Off | Midnight | 4 a day, what it does under it (DARK: the PW4's fast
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
	screensaver_updates_set(UPD_ID[e->hot - HOT_UPD0]);
	redraw(RD_FAST);
	return 1;
}

/* a crescent moon and two stars */
void icon_screensaver(double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;
	icon_moon(cx - s * 0.08, cy + s * 0.04, s * 0.30, g, bg);
	disc(cx + s * 0.26, cy - s * 0.26, s * 0.05, g);
	disc(cx + s * 0.34, cy + s * 0.06, s * 0.035, g);
}

/* ---- preview cards: panel-proportioned thumbnails with name underneath, the active one framed in black with a ✓.
 * Today and Block Clock use static sample captures (CYBERSLATE_DIR/icons/ss-today.png with example events/to-dos, and
 * ss-blockclock.png, generated with `cyberslate sleepscreen MODE --png FILE`). Book cover shows the thumbnail of the
 * most recently opened book in cc.db (Amazon draws the real cover). Photo shows config/sleep-photo.jpg; tapping when
 * unset or already active opens Photos to pick one. */
static Gray thumbs[SS_MAX];
static void face_card(int i);
#define CARD_TOP (HEADER_H + 74)
#define GAP 22.0
#define LABEL_H 52.0
/* the cards' box: the Screensaver screen's (box_h < 0: the screen's width, CARD_TOP down, Updates under them), or the
 * power menu's (screensaver_cards_open: 2 across, fitted into it) */
static double box_x = MARGIN, box_y = CARD_TOP, box_w = -1, box_h = -1;
static int box_cols;
static int quick;   /* the power menu's cards (powermenu.c): no Photo unless one is chosen (Photos can't open from there) */
static int shown_modes(int *o);
static double cur_box_w(void) { return box_w > 0 ? box_w : DW - 2 * MARGIN; }
static int cols(void) { return box_cols ? box_cols : screensaver_cols > 1 ? screensaver_cols : 2; }
static double card_w(void) { return (cur_box_w() - (cols() - 1) * GAP) / cols(); }
static int rows(void) {   /* (as many as the cards need, at least two: the cards keep their size as more come) */
	int o[SS_MAX], n = shown_modes(o), r = (n + cols() - 1) / cols();
	return r < 2 ? 2 : r;
}
static double card_h(void) {   /* (as tall as its picture needs, the panel's shape at the card's width; less if the rows
				* don't fit then) */
	double fit = box_h >= 0 ? (box_h - (rows() - 1) * GAP) / rows()
				: (DH - CARD_TOP - 24 - (rows() - 1) * GAP) / rows();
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
	if (i != SS_PHOTO && i < SS_FIXED && thumbs[i].px) return;   /* static PNGs are decoded once per run */
	gray_free(&thumbs[i]);
	if (i == 0) snprintf(p, sizeof(p), "%s/icons/ss-today.png", cs_dir);
	else if (i == 1) snprintf(p, sizeof(p), "%s/icons/ss-blockclock.png", cs_dir);
	else if (i == SS_NONE) snprintf(p, sizeof(p), "%s/icons/ss-none.png", cs_dir);
	else if (i >= SS_FIXED) { face_card(i); return; }
	else screensaver_photo_path(p, sizeof(p));
	if (p[0] && exists(p)) thumbs[i] = i == SS_PHOTO ? cover_load(p, px(pw), px(ph)) : image_load(p, px(pw), px(ph));
}
/* an app's face as its card: CYBERSLATE_HOME/pyapps/ID.face.png, captured by `cyberslate sleepscreen ID --png` when there is
 * none or its face changed since (pyapps/ID.face, written at each sleep) */
static void face_png(int i, char *p, size_t n) { snprintf(p, n, "%s/pyapps/%s.face.png", cs_home, ss_modes[i].id); }
static int capturing[SS_MAX];
static void face_captured(int st, const char *out, void *ctx) {
	(void)out;
	int i = (int)(intptr_t)ctx;
	capturing[i] = 0;
	if (st != 0 || i >= ss_nmodes) { logm("screensaver: %s's card couldn't be made (%d)", i < ss_nmodes ? ss_modes[i].id : "?", st); return; }
	gray_free(&thumbs[i]);
	face_card(i);
	if (top() == &screensaver_screen) redraw(RD_FAST);
}
static void face_card(int i) {
	char p[700], f[700], cmd[1600], q[720];
	double pw, ph;
	pic_box(&pw, &ph);
	face_png(i, p, sizeof(p));
	snprintf(f, sizeof(f), "%s/pyapps/%s.face", cs_home, ss_modes[i].id);
	struct stat sp, sf;
	int have = !stat(p, &sp), stale = have && !stat(f, &sf) && sf.st_mtime > sp.st_mtime;
	if (have && !thumbs[i].px) thumbs[i] = image_load(p, px(pw), px(ph));
	if ((have && !stale) || capturing[i]) return;
	sh_quote(q, sizeof(q), p);
	snprintf(cmd, sizeof(cmd), "'%s' sleepscreen %s --png %s >/dev/null 2>&1", self_exe, ss_modes[i].id, q);
	capturing[i] = 1;
	spawn(cmd, face_captured, (void *)(intptr_t)i);
}
static double thumbs_pw;   /* the picture width the thumbnails were made at (the menu's are smaller) */
static void ss_enter(void) {
	double pw, ph;
	pic_box(&pw, &ph);
	if (fabs(pw - thumbs_pw) > 0.5)
		for (int i = 0; i < ss_nmodes; i++) gray_free(&thumbs[i]);
	thumbs_pw = pw;
	screensaver_modes_load();
	for (int i = 0; i < ss_nmodes; i++) if (screensaver_offered(i)) thumb_load(i);
}
static void ss_leave(void) { gray_free(&thumbs[SS_PHOTO]); }
static int shown_modes(int *o) {   /* the cards on screen, in order */
	int n = screensaver_order(o), k = 0;
	for (int j = 0; j < n; j++)
		if (!(quick && o[j] == SS_PHOTO && !screensaver_have_photo())) o[k++] = o[j];
	return k;
}
static void cards_draw(void) {
	const char *cur = screensaver_mode();
	double cw = card_w(), ch = card_h(), pw, ph;
	pic_box(&pw, &ph);
	int ord[SS_MAX], nord = shown_modes(ord);
	for (int j = 0; j < nord; j++) {
		int i = ord[j];
		double x = box_x + (j % cols()) * (cw + GAP), y = box_y + (j / cols()) * (ch + GAP);
		int on = !strcmp(cur, ss_modes[i].id);
		double px0 = x + (cw - pw) / 2, py0 = y + 14;
		const Gray *g = &thumbs[i];
		if (g->px && i == SS_PHOTO) {
			Rect b = drect(px0, py0, pw, ph);
			cover_draw(g, b);
			round_frame(px0 - 1, py0 - 1, pw + 2, ph + 2, 2, 1.5, GRAY);
		} else if (g->px) {
			image_draw(g, (int)(X(px0 + (pw - g->w / U) / 2) + 0.5), (int)(Y(py0 + (ph - g->h / U) / 2) + 0.5));
			round_frame(px0 + (pw - g->w / U) / 2 - 1, py0 + (ph - g->h / U) / 2 - 1, g->w / U + 2, g->h / U + 2, 2, 1.5, GRAY);
		} else {
			round_rect(px0, py0, pw, ph, 8, PALE);
			if (i == SS_PHOTO)
				text_wrap(SANS, 9, px0 + 14, py0 + ph / 2 - 40, pw - 28, 3, 0, CENTRE, DARK, "Tap to choose one in Photos");
		}
		const char *name = ss_modes[i].name;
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
		  "What the slate shows while it sleeps");
	cards_draw();
}
static void ss_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot < HOT_MODE0 || e->hot >= HOT_MODE0 + ss_nmodes || !screensaver_offered(e->hot - HOT_MODE0)) return;
	const char *id = ss_modes[e->hot - HOT_MODE0].id;
	const char *img = pyapp_role(PA_ROLE_IMAGE_INBOX);
	if (!strcmp(id, "photo") && (!screensaver_have_photo() || !strcmp(screensaver_mode(), "photo")) && img && os_app_open(img, ""))
		return;   /* (one is picked in the image app, where it is installed) */
	screensaver_set(id), redraw(RD_FAST);
}
static void ss_resume(void) { thumb_load(SS_PHOTO), redraw(RD_FAST); }
static void ss_enter_full(void) {
	quick = 0, box_x = MARGIN, box_y = CARD_TOP, box_w = DW - 2 * MARGIN, box_h = -1, box_cols = 0;
	ss_enter();
}
Screen screensaver_screen = {.name = "screensaver", .enter = ss_enter_full, .draw = ss_draw, .event = ss_event,
			     .resume = ss_resume, .leave = ss_leave};
