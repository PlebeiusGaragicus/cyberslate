/*
 * app_hidden.c — Utilities › Hidden apps (2026-11-14, the user's vibe code ticket T-20261114-141359: "a new hidden apps
 * utility. it allows us to deactivate disable and therefore hide apps we won't use. for example, todo and calendar on
 * the oasis … also, the cashu wallet should be auto hidden, but available, if desired, to activate").
 *
 *   Every app with a tile on Apps, a switch each: on = shown (Settings' own tiles can't be hidden: ticket #121). A hidden app has no tile, and its
 *   background work (app_apps.c rapps_tick, rapps_online) doesn't run; its data stay, and a link to it (the command
 *   line, another app) still opens it. Kindle, the Utilities folder and Hidden apps itself can't be hidden.
 *   Per Kindle: config/hidden.conf, "ID=1" hidden, "ID=0" shown (the second overrides HIDE_DEFAULT).
 *
 * The Cashu tile (id "wallet") is a stub, hidden by default (the user, 2026-11-14: "I'm not asking you to put a cashu
 * wallet app on the 2024 basic kindle.. but you should stub it so we can test the feature. It's still in development
 * on our PW4"): its screen only says so. The wallet itself is Bitchit's (chit/src/app_chit.c), not in this build.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "icons.h"
#include "rossini.h"

static const char *const HIDE_DEFAULT[] = {"cashu"};   /* hidden until switched on (testnet Cashu) */

/* ---- hidden or not (asked by Apps' grid at each draw and by the ticks each second: remembered until a switch) ------- */
#define MEMO 128   /* (Apps' table: 96 rows at most) */
static struct { char id[24]; signed char h; } memo[MEMO];
static int nmemo;
static void conf(char *p, size_t n) { cfg_path(p, n, "hidden.conf"); }
int app_hideable(const char *id) {   /* an app with a tile on Apps; not Kindle, not Settings nor anything in it (the user,
				      * 2026-11-30, ticket #121: "I don't think that we should allow for the option of
				      * hiding or disabling settings or utility apps"): one hidden before then is shown again */
	const RApp *r = rapp(id);
	return strcmp(id, "kindle") && strcmp(id, "utilities") && strcmp(id, "experiments") && !(r && r->util == 1);
}
int app_hidden(const char *id) {
	for (int i = 0; i < nmemo; i++)
		if (!strcmp(memo[i].id, id)) return memo[i].h;
	int h = 0;
	if (app_hideable(id)) {
		char p[700], v[8];
		conf(p, sizeof(p));
		if (cfg_get(p, id, v, sizeof(v))) h = v[0] == '1';
		else
			for (size_t k = 0; k < sizeof(HIDE_DEFAULT) / sizeof(HIDE_DEFAULT[0]); k++)
				if (!strcmp(HIDE_DEFAULT[k], id)) h = 1;
	}
	if (nmemo < MEMO && strlen(id) < sizeof(memo[0].id)) snprintf(memo[nmemo].id, sizeof(memo[0].id), "%s", id), memo[nmemo++].h = (signed char)h;
	return h;
}
void app_set_hidden(const char *id, int h) {
	char p[700];
	if (!app_hideable(id)) return;
	conf(p, sizeof(p));
	if (cfg_set(p, id, h ? "1" : "0") != 0) logm("hidden apps: can't write %s", p);
	else logm("hidden apps: %s %s", id, h ? "hidden" : "shown");
	nmemo = 0;
}

/* ---- the screen ----------------------------------------------------------------------------------------------------- */
#define ROW 78.0
#define PER 9
#define LIST_Y (HEADER_H + 4)
enum { HOT_ROW0 = 100 };
static int pg;
static int rows(int *out) {   /* the hideable apps with a tile, in Apps' order */
	int n = 0;
	for (int i = 0; i < rapps_n(); i++) {
		const RApp *a = rapp_at(i);
		if ((a->util == 0 || a->util == 2) && (a->icon || a->py) && app_hideable(a->id)) out[n++] = i;
	}
	return n;
}
static int pages(int n) { return n ? (n + PER - 1) / PER : 1; }
static void hidden_draw(void) {
	int ix[128], n = rows(ix), np = pages(n);
	if (pg >= np) pg = np - 1;
	clear_screen(WHITE);
	header("Hidden apps", NULL, 0);
	double y = LIST_Y;
	for (int k = pg * PER; k < n && k < (pg + 1) * PER; k++, y += ROW) {
		const RApp *a = rapp_at(ix[k]);
		int shown = !app_hidden(a->id);
		double cx = MARGIN + 30, cy = y + ROW / 2, s = 56;
		tile_dark_begin();   /* (dark mode: as in light, tiles.c) */
		if (a->util == 1) dotted_frame(cx, cy, s, 0), rapp_icon(a, cx, cy, s * 0.78, shown ? BLACK : GRAY);   /* (as in the grid) */
		else if (shown) icon_tile(cx, cy, s), rapp_icon(a, cx, cy, s * 0.78, WHITE);
		else round_frame(cx - s / 2, cy - s / 2, s, s, s * 0.24, 2, GRAY), rapp_icon(a, cx, cy, s * 0.78, GRAY);
		tile_dark_end(cx, cy, s, a->util == 1 || !shown);
		double tx = MARGIN + 80, tw = DW - MARGIN - SWITCH_W - 20 - tx;
		text_box(SEMI, 10.5, tx, y + 4, tw, 40, LEFT, shown ? BLACK : GRAY, a->name);
		char sub[120];
		snprintf(sub, sizeof(sub), "%s%s", shown ? "" : a->vibe ? "Archived \xc2\xb7 " : "Hidden \xc2\xb7 ", a->util ? "Settings" : a->what);
		fit_text(sub, sizeof(sub), SANS, 8.5, tw);
		text_box(SANS, 8.5, tx, y + 40, tw, 32, LEFT, GRAY, sub);
		switch_pill(DW - MARGIN - SWITCH_W, y + (ROW - SWITCH_H) / 2, shown, BLACK);
		hot_shape(HOT_ROW0 + k, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, ROW - 6, DW - MARGIN - SWITCH_W, y + (ROW - SWITCH_H) / 2, SWITCH_W, SWITCH_H, SWITCH_H / 2);   /* (the row taps; the switch inverts) */
		hline(MARGIN, DW - MARGIN, y + ROW, 1.5, LIGHT);
	}
	text_wrap(SANS, 8.5, MARGIN, y + 14, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
		  "A hidden app has no tile and does nothing in the background. What it keeps stays on this Kindle; switch it "
		  "on to have it back as it was.");
	if (np > 1) pager(DH - 76, pg, np);
}
static void hidden_event(const Ev *e) {
	int ix[128], n = rows(ix);
	if (pager_event(e, &pg, pages(n), PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot >= HOT_ROW0 && e->hot < HOT_ROW0 + n) {
		const char *id = rapp_at(ix[e->hot - HOT_ROW0])->id;
		app_set_hidden(id, !app_hidden(id));
		redraw(RD_FAST);
	}
}
static void hidden_enter(void) { pg = 0; }
Screen hidden_screen = {.name = "hidden", .enter = hidden_enter, .draw = hidden_draw, .event = hidden_event};

/* the tile: an eye, struck through */
void icon_hidden(double cx, double cy, double s, int g) {
	double hw = s * 0.36, h = s * 0.19, t = s * 0.06, R = (hw * hw + h * h) / (2 * h);
	double th = asin(hw / R) * 180 / M_PI;
	arc(cx, cy - h + R, R, t, 270 - th, 270 + th, g);   /* the lids */
	arc(cx, cy + h - R, R, t, 90 - th, 90 + th, g);
	disc(cx, cy, s * 0.10, g);
	int bg = g == WHITE ? BLACK : WHITE;
	line(cx - s * 0.30, cy + s * 0.30, cx + s * 0.30, cy - s * 0.30, t * 2.6, bg);   /* (a gap each side of the stroke) */
	line(cx - s * 0.30, cy + s * 0.30, cx + s * 0.30, cy - s * 0.30, t, g);
}

/* ---- Cashu: a stub (see the top) --------------------------------------------------------------------------------- */
/* Cashu's nut (the user, 2026-11-13: "add the cashu icon as well - no gradient on the background, just isolate the nut
 * itself"): its pixel art on a 28 × 32 grid of half its pixels (the sunglasses need them), sampled from cashu.me's logo
 * and the glasses placed by hand. Its tans as greys that read on e-ink (a: the darkest edge … i: the lightest), # black,
 * W white, . nothing; a thin dark line where the nut meets nothing, so it holds on white. S: its height */
static const char *const NUT[32] = {
	"....bbbbhhhhhhhhhh..........",
	"....bbbbhhhhhhhhhh..........",
	"..aaddddffffffffffhh........",
	"..aaddddffffffffffhh........",
	"aaddddffffffffffffhh........",
	"aaddddffffffffffffhh........",
	"aaddddffffffffffffhh........",
	"aaddddffffffffffgg..........",
	"aaddddffffffffffhh..........",
	"####################........",
	"#W#W#####ff#W#W#####........",
	"a##W#W###ff##W#W###.........",
	"aa######dffc######..........",
	"aaddddffffffffhh............",
	"aaddddffffffffhh............",
	"aaddddffffffffffhh..........",
	"aaddddffffffffffhh..........",
	"aaddddddffffffffhh..........",
	"aaddddddffffffffhh..........",
	"aaddddddffffffffffhhhhhh....",
	"aaddddddffffffffffhhhhhh....",
	"aaddddddddddffffffffWWWWhh..",
	"aabbddddddddeeffffffiiiigg..",
	"..aaddddddddddffffffffffffhh",
	"..aaddddddddddeeffffffffffhh",
	"..aaddddddddddddffffffffffhh",
	"....aaddddddddddddddddddddhh",
	"....aaddddddddddddddddddddhh",
	"......aaddddddddddddddddbb..",
	"......aaddddddddddddddddbb..",
	"........aaaabbbbbbbbbbbb....",
	"........aaaabbbbbbbbbbbb....",
};
static int nut_grey(char c) {
	switch (c) {
	case 'a': return 0x55; case 'b': return 0x66; case 'c': return 0x77; case 'd': return 0x88; case 'e': return 0x99;
	case 'f': return 0xaa; case 'g': return 0xbb; case 'h': return 0xc4; case 'i': return 0xdd; case 'W': return WHITE;
	case '#': return BLACK; default: return -1;
	}
}
/* Cashu's tile: the nut, as Bitchit drew it (chit/src/app_chit.c's icon_cashu_o, copied here 2026-11-30: the user,
 * "Change cashu icon to the peanut icon used in bitchit"; Bitchit's file isn't in this build). G: its edge (the
 * glyph's colour: white on Apps' black tile) */
void icon_wallet_stub(double cx, double cy, double s, int g) {
	double c = s / 32, x0 = cx - 14 * c, y0 = cy - 16 * c, t = c * 0.45 > 1.2 ? c * 0.45 : 1.2;
	for (int j = 0; j < 32; j++)
		for (int i = 0; i < 28; i++) {
			int v = nut_grey(NUT[j][i]);
			if (v >= 0) fill_rect(x0 + i * c, y0 + j * c, c + 0.4, c + 0.4, v);   /* (+0.4: no seams) */
		}
	for (int j = 0; j < 32; j++)   /* the outline */
		for (int i = 0; i < 28; i++) {
			if (NUT[j][i] == '.') continue;
			double x = x0 + i * c, y = y0 + j * c;
			if (j == 0 || NUT[j - 1][i] == '.') fill_rect(x, y - t / 2, c, t, g);
			if (j == 31 || NUT[j + 1][i] == '.') fill_rect(x, y + c - t / 2, c, t, g);
			if (i == 0 || NUT[j][i - 1] == '.') fill_rect(x - t / 2, y, t, c, g);
			if (i == 27 || NUT[j][i + 1] == '.') fill_rect(x + c - t / 2, y, t, c, g);
		}
}
static void wallet_draw(void) {
	clear_screen(WHITE);
	header("Cashu", NULL, 0);
	tile_dark_begin(), icon_tile(DW / 2, 330, 160), icon_wallet_stub(DW / 2, 330, 160 * 0.78, WHITE), tile_dark_end(DW / 2, 330, 160, 0);
	text_box(SEMI, 14, MARGIN, 450, DW - 2 * MARGIN, 60, CENTRE, BLACK, "Not here yet");
	text_wrap(SANS, 10, MARGIN + 40, 530, DW - 2 * MARGIN - 80, 6, 0, CENTRE, DARK,
		  "The Cashu wallet is still being built on the Bitchit (the Paperwhite 4). This tile only stands in for it. "
		  "Hide it again in Settings \xe2\x80\xba Hidden apps.");
}
static void wallet_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
}
Screen wallet_stub_screen = {.name = "wallet", .draw = wallet_draw, .event = wallet_event};
