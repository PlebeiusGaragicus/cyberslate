/* player_ui.c — the parts Audiobooks' player and the Reader's Listen share (player_ui.h). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "player_ui.h"
#include "apps.h"
#include "icons.h"
#include "settings.h"

const int PLAYER_SKIPS[PLAYER_SKIPS_N] = {10, 15, 30, 45, 60};
const double PLAYER_RATES[PLAYER_NRATES] = {0.6, 0.8, 1.0, 1.2, 1.4, 1.6, 1.8, 2.0, 2.2, 2.4, 2.6, 2.8, 3.0, 3.2, 3.4};

void fmt_clock(double ms, char *o, size_t n) {
	long t = (long)(ms / 1000 + 0.5);
	if (t >= 3600) snprintf(o, n, "%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60);
	else snprintf(o, n, "%ld:%02ld", t / 60, t % 60);
}

/* ---- glyphs ---------------------------------------------------------------------------------------------------------- */
void player_tri(double x, double cy, double h, int right, int g) {
	double p[] = {x, cy - h / 2, x, cy + h / 2, x + (right ? h * 0.85 : -h * 0.85), cy};
	polygon(p, 3, g);
}
void player_skip_icon(double cx, double cy, double r, int fwd, const char *secs) {
	double k = r / 30, a = 10 * k, b = 6 * k;   /* (the arrowhead and the figure scale with r) */
	arc(cx, cy, r, k < 1 ? 3.5 : 4, fwd ? 300 : 240, fwd ? 600 : 540, BLACK);
	double ax = cx + (fwd ? 1 : -1) * r * 0.5, ay = cy - r * 0.87;
	double p[] = {ax + (fwd ? a : -a), ay, ax - (fwd ? b : -b), ay - a, ax - (fwd ? b : -b), ay + a};
	polygon(p, 3, BLACK);
	text_box(SEMI, 9 * (k < 0.8 ? 0.8 : k), cx - r, cy - 20 * k, 2 * r, 40 * k, CENTRE, BLACK, secs);
}
void player_icon_headphones(double cx, double cy, double s, int g) {
	arc(cx, cy, s * 0.42, s * 0.09, 180, 360, g);
	round_rect(cx - s * 0.5, cy - s * 0.04, s * 0.24, s * 0.44, s * 0.08, g);
	round_rect(cx + s * 0.26, cy - s * 0.04, s * 0.24, s * 0.44, s * 0.08, g);
}
void player_light_icon(double cx, double cy, int lv) {
	icon_sun(cx, cy, 44, lv > 0 ? BLACK : GRAY);
	if (lv <= 0) line(cx - 22, cy + 22, cx + 22, cy - 22, 4, GRAY);   /* (off: struck through) */
}
void player_transport(double cy, int playing, int next_g, const PlayerHots *h) {
	double step = (DW - 2 * MARGIN) / 5;
	for (int k = 0; k < 5; k++) {
		double cx = MARGIN + step * (k + 0.5);
		if (k == 2) {
			disc(cx, cy, 62, BLACK);
			if (playing == 1) round_rect(cx - 22, cy - 26, 15, 52, 4, WHITE), round_rect(cx + 7, cy - 26, 15, 52, 4, WHITE);
			else player_tri(cx - 16, cy, 52, 1, WHITE);
			hot_shape(h->play, cx - 70, cy - 70, 140, 140, cx - 62, cy - 62, 124, 124, 62);   /* (the disc inverts: the rule) */
		} else if (k == 1 || k == 3) {
			char t[8];
			int s = k == 3 ? h->fwd_s : h->back_s;
			snprintf(t, sizeof(t), "%d", s > 0 ? s : 30);
			player_skip_icon(cx, cy, 34, k == 3, t);
			hot_shape(k == 1 ? h->back : h->fwd, cx - step / 2 + 4, cy - 60, step - 8, 120, cx - 50, cy - 50, 100, 100, 50);   /* (a circle round the glyph) */
		} else {
			int fwd = k == 4, g = fwd ? next_g : BLACK;
			player_tri(cx + (fwd ? -14 : 14), cy, 34, fwd, g);
			fill_rect(fwd ? cx + 16 : cx - 20, cy - 17, 5, 34, g);
			hot_shape(fwd ? h->next : h->prev, cx - step / 2 + 4, cy - 60, step - 8, 120, cx - 44, cy - 44, 88, 88, 44);
		}
	}
}
/* the small row (2026-12-05, Journal's memo: "move the play and skip buttons onto that same row" as the bar): BACK_S ⏯
 * FWD_S in thirds of X0…X1, centred on CY; the play disc R across */
/* ⟲ ⏯ ⟳ in a narrow band X0…X1 (kit.Player compact): ⏯ bigger and centred on CY, the two skips smaller and lower
 * (2026-12-05, the user: "allow the play pause button to be bigger and centered vertically in the row, but keep the
 * skip buttons smaller and have them sit lower on the row as they're dwarfed by the play button") */
void player_transport_small(double x0, double x1, double cy, int playing, const PlayerHots *h) {
	double w = x1 - x0, pw = w * 0.42, sw = (w - pw) / 2;   /* ⏯'s column, each skip's */
	double r = pw / 2 - 4 < 50 ? pw / 2 - 4 : 50, k = r / 62;
	double sr = sw / 2 - 4 < 26 ? sw / 2 - 4 : 26, sy = cy + r - sr - 4;   /* (a skip's bottom near ⏯'s) */
	double pcx = x0 + sw + pw / 2;
	disc(pcx, cy, r, BLACK);
	if (playing == 1) round_rect(pcx - 22 * k, cy - 26 * k, 15 * k, 52 * k, 4 * k, WHITE), round_rect(pcx + 7 * k, cy - 26 * k, 15 * k, 52 * k, 4 * k, WHITE);
	else player_tri(pcx - 16 * k, cy, 52 * k, 1, WHITE);
	hot_shape(h->play, pcx - pw / 2, cy - r - 8, pw, 2 * r + 16, pcx - r, cy - r, 2 * r, 2 * r, r);
	for (int i = 0; i < 2; i++) {
		double cx = i ? x1 - sw / 2 : x0 + sw / 2;
		char t[8];
		int sec = i ? h->fwd_s : h->back_s;
		snprintf(t, sizeof(t), "%d", sec > 0 ? sec : 30);
		player_skip_icon(cx, sy, sr, i, t);
		hot_shape(i ? h->fwd : h->back, cx - sw / 2, cy - r - 8, sw, 2 * r + 16, cx - sr * 1.35, sy - sr * 1.35, sr * 2.7, sr * 2.7, sr * 1.35);
	}
}
void player_contents_icon(double mx, double my, int id) {
	for (int k = -1; k <= 1; k++) round_rect(mx - 24, my + k * 16 - 3, 48, 6, 3, BLACK);
	hot(id, mx - 44, my - 44, 88, 88, 44);
}
void player_bookmark_icon(double mx, double my, int id) {
	double rib[] = {mx - 20, my - 32, mx + 20, my - 32, mx + 20, my + 32, mx, my + 16, mx - 20, my + 32};
	polygon(rib, 5, BLACK);
	hline(mx - 10, mx + 10, my - 9, 4, WHITE);
	line(mx, my - 19, mx, my + 1, 4, WHITE);
	hot(id, mx - 44, my - 44, 88, 88, 44);
}

/* ---- the bottom row's pills ------------------------------------------------------------------------------------------ */
#define VOL_BARS 10
/* − and + at a pill's ends, with the thin rules that set them off */
static void pill_ends(double x, double w, double ry, int down_g, int up_g) {
	line(x + PLAYER_VOL_SEG, ry - 18, x + PLAYER_VOL_SEG, ry + 18, 1.5, LIGHT);
	hline(x + 18, x + 40, ry, 4, down_g);
	double fx = x + w;
	line(fx - PLAYER_VOL_SEG, ry - 18, fx - PLAYER_VOL_SEG, ry + 18, 1.5, LIGHT);
	hline(fx - 40, fx - 18, ry, 4, up_g);
	line(fx - 29, ry - 11, fx - 29, ry + 11, 4, up_g);
}
Rect player_volume_area(double ry, double w) { return drect(PLAYER_VOL_X - 8, ry - 36, w + 16, 72); }
int player_vol_now(int own) { int h = headset_volume(); return h >= 0 ? h : own; }
float player_vol_gain(int own) { return headset_volume() >= 0 ? 1.0f : (float)(own * own) / 10000.0f; }
int player_vol_top(int own, int up) { int v = player_vol_now(own); return up ? v >= 100 : v <= 0; }
int player_vol_step(int *own, int dir) {
	if (headset_volume() >= 0) { headset_volume_step(dir); return 0; }
	int v = ((*own + 5) / 10 + (dir > 0 ? 1 : -1)) * 10;
	*own = v < 0 ? 0 : v > 100 ? 100 : v;
	return 1;
}
/* The pill follows the headset's own buttons (the user, 2026-11-30: "The players' volume pill doesn't update when you
 * use the headset's own buttons"): the screen that drew a player's pill last and the level it showed are kept, and
 * when the headset tells of a change (headset.c's headset_changed, wired in cyberslate.c) that screen, if it is still
 * on top and shows another level, is drawn again. Nothing else is: a book's page isn't redrawn for the headset. */
static Screen *pill_screen;
static int pill_vol;
void player_volume(double ry, double w, int vol, int hot_down, int hot_up) {
	pill_screen = top(), pill_vol = vol;
	player_volume_at(PLAYER_VOL_X, ry, w, vol, hot_down, hot_up);
}
void player_vol_told(void) {   /* (player_ui.h) */
	int h = headset_volume();
	if (h >= 0 && pill_screen && top() == pill_screen && h != pill_vol) redraw(RD_FAST);
}
/* only − and + are tapped (the user, 2026-11-07: "the center … shouldn't be tappable"); the bars show the level */
void player_volume_at(double x, double ry, double w, int vol, int hot_down, int hot_up) {
	/* the bars fill the space between − and + (ticket #95, the user, 2026-12-05: "volume controls should cleanly expand
	 * to fill the space"; 150 wide at most, centred, till then) */
	double hh = PLAYER_ROW_H, mw = w - 2 * PLAYER_VOL_SEG, bw = mw - 28;
	/* a bar a step (a headset's own volume: sixteen, headset.c's VOL_STEP; the player's own gain: ten), thick, nearly
	 * touching (the user, 2026-12-05: "thicker so it's less sparse looking … more ticks for every step") */
	int nb = headset_volume() >= 0 ? 16 : VOL_BARS;
	double pitch = bw / nb, bx = x + PLAYER_VOL_SEG + (mw - bw) / 2;
	int lit = (int)(vol * nb / 100.0 + 0.5);
	fill_rect(x - 8, ry - 36, w + 16, 72, WHITE);
	round_frame(x, ry - hh / 2, w, hh, hh / 2, 2.5, BLACK);
	pill_ends(x, w, ry, vol > 0 ? BLACK : LIGHT, vol < 100 ? BLACK : LIGHT);
	for (int i = 0; i < nb; i++) {   /* rising bars, bottoms aligned, 3 apart */
		double bh = 10 + 26.0 * i / (nb - 1), b = pitch - 3;
		round_rect(bx + i * pitch + 1.5, ry + 15 - bh, b, bh, 2, i < lit ? BLACK : LIGHT);
	}
	/* (a press inverts the pill's own end, inside its frame: a square 16 taller than the pill until 2026-11-15) */
	hot_shape(hot_down, x - 8, ry - hh / 2 - 8, PLAYER_VOL_SEG + 8, hh + 16, x + 3, ry - hh / 2 + 3, PLAYER_VOL_SEG - 3, hh - 6, (hh - 6) / 2);
	hot_shape(hot_up, x + w - PLAYER_VOL_SEG, ry - hh / 2 - 8, PLAYER_VOL_SEG + 8, hh + 16, x + w - PLAYER_VOL_SEG, ry - hh / 2 + 3, PLAYER_VOL_SEG - 3, hh - 6, (hh - 6) / 2);
}
void player_speed(double sx, double ry, int rate, int hot_slower, int hot_faster) {
	double hh = PLAYER_ROW_H;
	char r[16];
	snprintf(r, sizeof(r), "%g×", PLAYER_RATES[rate]);
	round_frame(sx, ry - hh / 2, PLAYER_SPEED_W, hh, hh / 2, 2.5, BLACK);
	pill_ends(sx, PLAYER_SPEED_W, ry, rate > 0 ? BLACK : LIGHT, rate + 1 < PLAYER_NRATES ? BLACK : LIGHT);
	hot_shape(hot_slower, sx - 6, ry - hh / 2 - 8, 60, hh + 16, sx + 3, ry - hh / 2 + 3, PLAYER_VOL_SEG - 3, hh - 6, (hh - 6) / 2);
	text_box(SEMI, 10.5, sx + PLAYER_VOL_SEG, ry - 25, PLAYER_SPEED_W - 2 * PLAYER_VOL_SEG, 50, CENTRE, BLACK, r);
	hot_shape(hot_faster, sx + PLAYER_SPEED_W - 54, ry - hh / 2 - 8, 60, hh + 16, sx + PLAYER_SPEED_W - PLAYER_VOL_SEG, ry - hh / 2 + 3, PLAYER_VOL_SEG - 3, hh - 6, (hh - 6) / 2);
}

/* ---- the light -------------------------------------------------------------------------------------------------------- */
int player_light_get(void) { return lipc_get_int("com.lab126.powerd", "flIntensity", -1); }
void player_light_set(int v) {
	char b[12];
	snprintf(b, sizeof(b), "%d", v < 0 ? 0 : v);
	lipc_set_bg("com.lab126.powerd", "flIntensity", b);
}
/* (2026-11-13: dimmed slowly to 1, no longer off; back up slowly: statusrow.c's light_mode) */
extern Screen status_screen;   /* (the control center: status.c) */
static int *held;              /* the player's flag for the dim it asked for, and the screen it was on */
static Screen *held_base;
void player_light_hold(int dim, int *saved, const char *who) {
	if (stack_has(&status_screen)) dim = 0;   /* (never under the control center: a player's background tick asks too) */
	if (dim && *saved < 0) *saved = 1, held = saved, held_base = top_base(), light_mode(LIGHT_DIM, who);
	else if (!dim && *saved >= 0) *saved = -1, light_mode(LIGHT_NORMAL, who);
}
void player_light_front(void) {   /* (player_ui.h) */
	if (!held || *held < 0 || !light_is_dim()) return;   /* (not dimmed; or off, on a sleep screen: theirs) */
	if (!stack_has(&status_screen) && top_base() == held_base) return;
	*held = -1;
	light_mode(LIGHT_NORMAL, "the player isn't in front");
}

/* the Light card */
#define LP_W 440.0
#define LP_ROW 80.0
#define LP_X (DW - MARGIN - LP_W + 10)
enum { HOT_LP_DOWN = 1, HOT_LP_UP, HOT_LP_DARK, HOT_LP_NIGHT };
static int lp_night = -1;   /* Amazon's dark mode as the card opened: 1 on, 0 off, -1 none on this Kindle */
static double lp_h(const LightCard *c) { return 170.0 + ((c->off_while != NULL) + (lp_night >= 0)) * LP_ROW; }
static int light_max(void) {
	int mx = lipc_get_int("com.lab126.powerd", "flMaxIntensity", 24);
	return mx > 0 ? mx : 24;
}
void light_card_open(void) { lp_night = ui_dark_get(); usleep(120000); }   /* (the light just came back on: powerd takes a moment) */
Rect light_card_area(const LightCard *c) { return drect(LP_X - 8, c->y - 8, LP_W + 16, lp_h(c) + 16); }
void light_card_draw(const LightCard *c) {
	int lv = player_light_get(), mx = light_max();
	double y0 = c->y;
	card_frame(LP_X, y0, LP_W, lp_h(c));
	text_box(SEMI, 12, LP_X + 26, y0 + 12, 200, 50, LEFT, BLACK, "Light");
	char v[16];
	snprintf(v, sizeof(v), lv > 0 ? "%d" : "Off", lv);
	text_box(SANS, 11, LP_X + LP_W - 126, y0 + 12, 100, 50, RIGHT, DARK, v);
	double cy = y0 + 100, b = 60;
	round_frame(LP_X + 24, cy - b / 2, b, b, b / 2, 2.5, lv > 0 ? BLACK : LIGHT);
	hline(LP_X + 24 + 18, LP_X + 24 + b - 18, cy, 4, lv > 0 ? BLACK : LIGHT);
	hot(HOT_LP_DOWN, LP_X + 16, cy - b / 2 - 8, b + 16, b + 16, b / 2);
	double ux = LP_X + LP_W - 24 - b;
	round_frame(ux, cy - b / 2, b, b, b / 2, 2.5, lv < mx ? BLACK : LIGHT);
	hline(ux + 18, ux + b - 18, cy, 4, lv < mx ? BLACK : LIGHT);
	line(ux + b / 2, cy - 12, ux + b / 2, cy + 12, 4, lv < mx ? BLACK : LIGHT);
	hot(HOT_LP_UP, ux - 8, cy - b / 2 - 8, b + 16, b + 16, b / 2);
	double bx = LP_X + 24 + b + 20;
	progress_bar(bx, cy - 7, ux - 20 - bx, 14, (double)(lv < 0 ? 0 : lv) / mx);
	double ry = y0 + 160;
	for (int r = 0; r < 2; r++) {   /* the switches: Dim while listening (Off until 2026-11-13); Dark mode (where Amazon has it) */
		int show = r ? lp_night >= 0 : c->off_while != NULL, on = r ? lp_night == 1 : c->off_while && *c->off_while;
		if (!show) continue;
		hline(LP_X + 20, LP_X + LP_W - 20, ry, 1.5, LIGHT);
		text_box(SEMI, 10, LP_X + 26, ry + 12, LP_W - 160, 60, LEFT, BLACK, r ? "Dark mode" : "Dim while listening");
		double sw = 76, sh = 38, tx = LP_X + LP_W - 26 - sw, ty = ry + 23;
		round_rect(tx, ty, sw, sh, sh / 2, on ? BLACK : LIGHT);
		disc(on ? tx + sw - sh / 2 : tx + sh / 2, ty + sh / 2, sh / 2 - 6, WHITE);
		hot(r ? HOT_LP_NIGHT : HOT_LP_DARK, LP_X + 10, ry + 6, LP_W - 20, 72, 14);
		ry += LP_ROW;
	}
}
int light_card_event(const LightCard *c, const Ev *e) {
	if (e->type != EV_TAP) return 1;
	if (e->hot == HOT_LP_DOWN || e->hot == HOT_LP_UP) {
		int mx = light_max(), n = player_light_get() + (e->hot == HOT_LP_UP ? 2 : -2);
		player_light_set(n < 0 ? 0 : n > mx ? mx : n);
		if (c->saved) *c->saved = -1;   /* (set by hand: that is the level now) */
		light_forget();
		usleep(120000);                 /* (powerd takes a moment: the card shows the new level) */
		redraw(RD_FAST);
		return 1;
	}
	if (e->hot == HOT_LP_NIGHT) {   /* (Amazon's dark mode: everything, Amazon's UI and ours, the user 2026-11-07) */
		lp_night = !lp_night;
		ui_dark_set(lp_night);
		redraw(RD_FAST);   /* (the switch moves; the driver's inversion and Amazon's flash follow) */
		return 1;
	}
	if (e->hot == HOT_LP_DARK && c->off_while) {   /* (the light stays on while the card is open: the owner's sync as it goes) */
		*c->off_while = !*c->off_while;
		if (c->changed) c->changed();
		redraw(RD_FAST);
		return 1;
	}
	return 0;
}

/* ---- No headphones ---------------------------------------------------------------------------------------------------- */
#define AC_W (DW - 2 * MARGIN)
#define AC_H 430.0
#define AC_X MARGIN
#define AC_Y ((DH - AC_H) / 2)
#define AC_WAIT_MS 25000.0   /* Connect: "Connecting…" this long, then "didn't connect" */
enum { HOT_AC_CONNECT = 1, HOT_AC_BT, HOT_AC_CLOSE };
static const char *ac_last(void) { return reader_bt_last && reader_bt_connect ? reader_bt_last() : ""; }
static int ac_connecting(const OutCard *c) { return *c->asked > 0 && now_ms() - *c->asked < AC_WAIT_MS; }
Rect out_card_area(void) { return drect(AC_X - 8, AC_Y - 8, AC_W + 16, AC_H + 16); }
int out_card_look(const OutCard *c) { return ac_connecting(c) * 2 + (*c->asked > 0); }
void out_card_draw(const OutCard *c) {
	card_frame(AC_X, AC_Y, AC_W, AC_H);
	player_icon_headphones(AC_X + 62, AC_Y + 66, 60, BLACK);
	text_box(SEMI, 14, AC_X + 112, AC_Y + 34, AC_W - 140, 64, LEFT, BLACK, *c->lost ? "Headphones disconnected" : "No headphones connected");
	const char *last = ac_last();
	char t[240];
	if (ac_connecting(c)) snprintf(t, sizeof(t), "Connecting to %s… If they're off, turn them on.", last);
	else if (*c->asked > 0) snprintf(t, sizeof(t), "%s didn't connect. Are they on and charged?", last);
	else snprintf(t, sizeof(t), "%s", *c->lost ? c->paused : c->waiting);
	text_wrap(SANS, 11, AC_X + 30, AC_Y + 118, AC_W - 60, 3, 0, LEFT, DARK, t);
	double bw = AC_W - 60, by = AC_Y + AC_H - 176, bh = 72;
	if (last[0]) {
		char b[96];
		snprintf(b, sizeof(b), "Connect %s", last);
		fit_text(b, sizeof(b), SEMI, 11, bw - 60);
		button(HOT_AC_CONNECT, AC_X + 30, by, bw, bh, b, !ac_connecting(c));
	}
	by += bh + 16;
	double hw = (bw - 16) / 2;
	if (reader_bt_open) button(HOT_AC_BT, AC_X + 30, by, hw, bh, "Bluetooth ›", !last[0]);
	button(HOT_AC_CLOSE, AC_X + 30 + hw + 16, by, hw, bh, "Not now", 0);
}
void out_card_event(const OutCard *c, const Ev *e) {
	if (e->type != EV_TAP) return;
	switch (e->hot) {
	case HOT_AC_CONNECT:
		if (ac_connecting(c) || !reader_bt_connect) return;
		logm("%s: no headphones: Connect %s", c->who, ac_last());
		*c->want = 1, *c->asked = now_ms();
		reader_bt_connect();
		redraw(RD_FAST);
		return;
	case HOT_AC_BT:
		*c->want = 1;
		if (reader_bt_open) reader_bt_open();
		return;
	default:   /* Not now, or a tap outside */
		*c->want = 0, *c->asked = 0;
		pop();
	}
}
void out_card_auto(const OutCard *c) {
	if (*c->asked > 0 || bt_state() != 1 || !headset_calls() || !reader_bt_connect || !ac_last()[0]) return;
	logm("%s: headphones on HFP (A2DP idle): auto-connecting %s", c->who, ac_last());
	*c->want = 1, *c->asked = now_ms();
	reader_bt_connect();
}

/* (the paused player's own sleep, player_idle_limit and its gap clock, went 2026-11-21: one sleep for everything,
 * awake.c's. player_sleep_kindle, the Kindle to sleep: lockscreen.c, which the credit chit's build has too) */

/* ---- the players' sleep screen (player_ui.h; 2026-11-13, from app_audiobooks.c) ------------------------------------- */
double player_doze_side(void) {
	double s = DH - PLAYER_DZ_TOP - PLAYER_DZ_LINES;
	return s < DW ? s : DW;
}
double player_doze_lines_y(void) { return PLAYER_DZ_TOP + player_doze_side(); }
/* the user, 2026-11-13: "rounded only on the top, black with white text, extends to the bottom of the screen. Similarly
 * to what iPhone does when you press the side buttons" (an outlined LOCK, and a V under a word, before) */
void player_power_tab(const char *what) {
	double cx = DW * PLAYER_POWER_X, w = 92, h = 36, r = 12;
	if (dev_turns()) {   /* (the Oasis 3: its power button is on a side that turns to the top or the bottom, so a tab
		can't point at it; the user, 2026-11-14: "just leave a note saying 'Press power to wake'", then the same for LOCK) */
		char t[40];
		snprintf(t, sizeof(t), "Press power to %s", !strcmp(what, "WAKE") ? "wake" : !strcmp(what, "LOCK") ? "lock" : what);
		text_box(SANS, 9, cx - 150, DH - h - 4, 300, h, CENTRE, DARK, t);
		return;
	}
	round_rect(cx - w / 2, DH - h, w, h + r + 4, r, BLACK);   /* (its lower corners past the edge: square there) */
	text_box(BOLD, 8, cx - w / 2, DH - h, w, h - 2, CENTRE, WHITE, what);
}
void player_doze_buttons(int playing, int hot_back, int back_s, int fwd_s) {   /* back · ⏯ · on: small, along the top */
	double y = PLAYER_DZ_BY, cy = y + PLAYER_DZ_BH / 2;
	fill_rect(0, 0, DW, PLAYER_DZ_TOP, WHITE);
	/* the skips in from the edges, as far from them as from ⏯ (the user, 2026-11-13: "harder to tap accidentally by
	 * carrying the device"; at the margins before) */
	double g = ((DW - PLAYER_DZ_PLAY_W) / 2 - PLAYER_DZ_SKIP_W) / 2;
	for (int k = 0; k < 3; k++) {
		double w = k == 1 ? PLAYER_DZ_PLAY_W : PLAYER_DZ_SKIP_W, x = k == 0 ? g : k == 1 ? (DW - w) / 2 : DW - g - w, cx = x + w / 2;
		if (k == 1) {
			round_rect(x, y, w, PLAYER_DZ_BH, 18, BLACK);
			if (playing) round_rect(cx - 14, cy - 15, 10, 30, 2, WHITE), round_rect(cx + 4, cy - 15, 10, 30, 2, WHITE);
			else player_tri(cx - 10, cy, 30, 1, WHITE);
		} else {
			round_frame(x, y, w, PLAYER_DZ_BH, 18, 3, BLACK);
			char t[8];
			snprintf(t, sizeof(t), "%d", k == 2 ? fwd_s : back_s);
			player_skip_icon(cx, cy + 3, 20, k == 2, t);
		}
		hot(hot_back + k, x - 4, y - 4, w + 8, PLAYER_DZ_BH + 8, 18);
	}
}
int player_marks_drop(const char *path, const char *prefix) {   /* (player_ui.h) the newest line starting with PREFIX gone */
	static char b[65536];
	int n = read_file(path, b, sizeof(b));
	if (n <= 0) return 0;
	size_t pl = strlen(prefix);
	char *last = NULL;
	for (char *l = b; *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : l + strlen(l))
		if (!strncmp(l, prefix, pl)) last = l;
	if (!last) return 0;
	char *e = strchr(last, '\n');
	memmove(last, e ? e + 1 : last + strlen(last), strlen(e ? e + 1 : last + strlen(last)) + 1);
	return write_file(path, b) == 0;
}
int player_mark_fields(char *line, char **f, int max) {   /* (player_ui.h) */
	int n = 0;
	line[strcspn(line, "\r\n")] = 0;
	for (char *s = line; n < max; n++) {
		f[n] = s;
		char *t = strchr(s, '\t');
		if (!t) { n++; break; }
		*t = 0, s = t + 1;
	}
	return n;
}
int player_marks_field(const char *path, const char *prefix, int field, const char *text) {   /* (player_ui.h) */
	static char b[65536], o[66000];
	int n = read_file(path, b, sizeof(b));
	if (n <= 0 || field < 0 || field > 15) return 0;
	size_t pl = strlen(prefix), ol = 0;
	char *last = NULL;
	for (char *l = b; *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : l + strlen(l))
		if (!strncmp(l, prefix, pl)) last = l;
	if (!last) return 0;
	char line[1200], *f[16], clean[400];
	size_t ll = strcspn(last, "\n");
	snprintf(line, sizeof(line), "%.*s", (int)ll, last);
	int nf = player_mark_fields(line, f, 16);
	snprintf(clean, sizeof(clean), "%s", text ? text : "");
	for (char *c = clean; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
	memcpy(o, b, (size_t)(last - b)), ol = (size_t)(last - b);
	for (int i = 0; i < (nf > field + 1 ? nf : field + 1); i++)
		ol += (size_t)snprintf(o + ol, sizeof(o) - ol, "%s%s", i ? "\t" : "", i == field ? clean : i < nf ? f[i] : "");
	ol += (size_t)snprintf(o + ol, sizeof(o) - ol, "\n%s", last[ll] ? last + ll + 1 : "");
	return ol < sizeof(o) && write_file(path, o) == 0;
}

/* ---- the bookmark's card (the user, 2026-11-13: "if I'm on the awake play screen and tap bookmark+ … a popup should
 * appear asking if I want to add a note to the bookmark.. if so playback pauses as I type in an input box, then save
 * returns and resumes"; on the sleep screen a bookmark asks nothing). The bookmark is made before the card shows; the
 * card only adds its note. Under the field while the note is typed; the field closed (Save or ‹), it closes too and
 * the player plays on if it was playing. A tap outside the card: Done. ------------------------------------------------ */
static struct {
	char when[200];
	int paused, typing;
	int (*state)(void);
	void (*toggle)(void), (*undo)(void), (*note)(const char *text);
} mc;
void apps_note_field(const char *title, const char *hint, const char *text, void (*done)(const char *));   /* (rossini.h: field.c) */
enum { HOT_MC_NOTE = 1, HOT_MC_DONE, HOT_MC_DEL };
#define MC_W (DW - 2 * MARGIN + 28)
#define MC_H 250.0
#define MC_X (MARGIN - 14)   /* (wider than the progress bar under it: none of it peeks out) */
#define MC_Y (DH - MC_H - 150)
/* (the player blurred behind it: .blur, the toolkit's; the user, 2026-11-13: "screen blurring behind the bookmark add
 * popup") */
static Rect mc_area(void) { return drect(MC_X - 6, MC_Y - 6, MC_W + 18, MC_H + 18); }
static void mc_draw(void) {
	card_frame(MC_X, MC_Y, MC_W, MC_H);
	player_bookmark_icon(MC_X + 60, MC_Y + 70, -1);
	char t[240];
	snprintf(t, sizeof(t), "Bookmarked at %s", mc.when[0] ? mc.when : "12:34");   /* (12:34: previews) */
	fit_text(t, sizeof(t), SEMI, 13, MC_W - 270);
	text_box(SEMI, 13, MC_X + 110, MC_Y + 40, MC_W - 270, 60, LEFT, BLACK, t);
	double dx = MC_X + MC_W - 40, dy = MC_Y + 70;
	round_frame(dx - 60, dy - 30, 60, 60, 30, 2.5, DARK);
	icon_trash(dx - 30, dy, 34, DARK);
	hot_shape(HOT_MC_DEL, dx - 74, dy - 44, 88, 88, dx - 60, dy - 30, 60, 60, 30);
	double bw = (MC_W - 3 * 30) / 2;
	button(HOT_MC_NOTE, MC_X + 30, MC_Y + MC_H - 100, bw, 74, "Add a note", 1);
	button(HOT_MC_DONE, MC_X + 60 + bw, MC_Y + MC_H - 100, bw, 74, "Done", 0);
}
static void mc_del_yes(void *ctx) {
	(void)ctx;
	if (mc.undo) mc.undo();
	logm("bookmark: deleted from its card");
	pop();
}
static void mc_saved(const char *note) {
	if (!note || !note[0] || !mc.note) return;
	mc.note(note);
	logm("bookmark: a note added (%d characters)", (int)strlen(note));
}
static void mc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_MC_DEL) {
		ui_confirm(e->y, "Delete this bookmark?", "Its note is removed with it.", "Delete", mc_del_yes, NULL);
		return;
	}
	if (e->hot == HOT_MC_NOTE) {
		mc.paused = mc.state && mc.toggle && mc.state() == 1;
		if (mc.paused) mc.toggle();   /* (paused while it's typed) */
		mc.typing = 1;
		logm("bookmark: a note%s", mc.paused ? " (paused while it's typed)" : "");
		apps_note_field("Note", "Your note on this bookmark.", "", mc_saved);
		return;
	}
	pop();   /* (Done, or a tap outside the card) */
}
static void mc_resume(void) {   /* (the field closed: Save, or ‹) */
	if (!mc.typing) return;
	mc.typing = 0;
	if (mc.paused && mc.state && mc.toggle && mc.state() != 1) mc.toggle();   /* (plays on) */
	mc.paused = 0;
	pop();   /* (the card too: the player again; its own pop's redraw follows) */
}
static void mc_leave(void) { mc.typing = mc.paused = 0; }
Screen player_mark_screen = {.name = "player_mark", .draw = mc_draw, .event = mc_event, .resume = mc_resume, .leave = mc_leave,
			     .overlay = 1, .area = mc_area, .blur = 1};
void player_mark_card(const char *when, int (*state)(void), void (*toggle)(void), void (*undo)(void), void (*note)(const char *text)) {   /* (player_ui.h) */
	snprintf(mc.when, sizeof(mc.when), "%s", when ? when : "");
	mc.state = state, mc.toggle = toggle, mc.undo = undo, mc.note = note, mc.paused = mc.typing = 0;
	push(&player_mark_screen);
}
static void lastplay_path(char *p, size_t n) { snprintf(p, n, "%s/config/lastplay", kapps_home); }
static void no_tabs(char *d, size_t n, const char *s) {
	snprintf(d, n, "%s", s ? s : "");
	for (char *c = d; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
}
void player_now_playing(const char *app, const char *id, const char *title, const char *sub, const char *cover) {   /* (player_ui.h) */
	PlayerLast l, was;
	no_tabs(l.app, sizeof(l.app), app), no_tabs(l.id, sizeof(l.id), id), no_tabs(l.title, sizeof(l.title), title);
	no_tabs(l.sub, sizeof(l.sub), sub), no_tabs(l.cover, sizeof(l.cover), cover);
	if (player_last(&was) && !strcmp(was.app, l.app) && !strcmp(was.id, l.id) && !strcmp(was.title, l.title)) return;   /* (as it is) */
	char p[1200], b[1600], d[1200];
	snprintf(d, sizeof(d), "%s/config", kapps_home);
	mkdir(d, 0755);
	lastplay_path(p, sizeof(p));
	snprintf(b, sizeof(b), "%s\t%s\t%s\t%s\t%s\n", l.app, l.id, l.title, l.sub, l.cover);
	write_file(p, b);
	logm("last played: %s %s (%s)", l.app, l.id, l.title);
}
/* (player_ui.h) the end of a book or an episode (the user, 2026-11-13: "when something ends … we **never** advance to the
 * next one - playback stops and the last played row in control center is removed"): the row goes, the headphones'
 * Play has nothing to resume */
void player_last_clear(const char *app, const char *id) {
	PlayerLast l;
	if (!player_last(&l) || strcmp(l.app, app) || strcmp(l.id, id)) return;
	char p[1200];
	lastplay_path(p, sizeof(p));
	unlink(p);
	logm("last played: none (%s %s played to its end)", app, id);
}
int player_last(PlayerLast *l) {   /* (player_ui.h) */
	char p[1200], b[1600];
	memset(l, 0, sizeof(*l));
	lastplay_path(p, sizeof(p));
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	b[strcspn(b, "\n")] = 0;
	char *f[5] = {0}, *s = b;
	for (int i = 0; i < 5 && s; i++) { f[i] = s; s = strchr(s, '\t'); if (s) *s++ = 0; }
	if (!f[1] || !f[0][0] || !f[1][0]) return 0;
	snprintf(l->app, sizeof(l->app), "%s", f[0]), snprintf(l->id, sizeof(l->id), "%s", f[1]);
	snprintf(l->title, sizeof(l->title), "%s", f[2] ? f[2] : ""), snprintf(l->sub, sizeof(l->sub), "%s", f[3] ? f[3] : "");
	snprintf(l->cover, sizeof(l->cover), "%s", f[4] ? f[4] : "");
	return 1;
}
static char dz_note[160];
static double dz_note_until;
void player_doze_note(const char *s) { snprintf(dz_note, sizeof(dz_note), "%s", s), dz_note_until = now_ms() + 3000; }
int player_doze_noting(void) { return dz_note_until > 0 && now_ms() < dz_note_until; }
/* (Bookmark on the sleep screen, its two taps and 30 s rest, 2026-11-13 → 11-21: removed, the user: "Also remove the
 * bookmark button from the pseudo-sleep screen". The player's own + and the headphones' bookmark stay.) */
/* (the user, 2026-11-13: no "N min left · then the Kindle sleeps" line; then "only show the episode name title") */
void player_doze_lines(const char *over, const char *title) {
	double s = player_doze_lines_y(), tw = DW - 2 * MARGIN, room = DH - 36 - s;   /* (to the tab's top) */
	if (player_doze_noting()) over = dz_note;   /* (a bookmark just saved: what, for 3 s) */
	fill_rect(0, s, DW, DH - s, WHITE);
	if (over && over[0]) {
		char o[400];
		snprintf(o, sizeof(o), "%s", over);
		fit_text(o, sizeof(o), SANS, 9.5, tw);
		text_box(SANS, 9.5, MARGIN, s + 14, tw, 32, CENTRE, DARK, o);
		text_wrap(BOLD, 11.5, MARGIN, s + 48, tw, 2, 0, CENTRE, BLACK, title);
	} else {
		double h = (text_lines(BOLD, 11.5, tw, title) > 1 ? 2 : 1) * line_h(BOLD, 11.5);
		text_wrap(BOLD, 11.5, MARGIN, s + (room - h) / 2, tw, 2, 0, CENTRE, BLACK, title);
	}
	player_power_tab("WAKE");   /* (power there: always back to the player, playing or paused) */
}

double player_dim_button(int on, int hot_id) { return header_toggle(on, "Playback", "Dimming", hot_id, header_right_x() - 12); }   /* (player_ui.h) */
double player_auto_button(int hot_id, double right) {   /* (player_ui.h) */
	return header_toggle(awake_listen_doze(), "Auto", "Sleep", hot_id, right - 10);
}
void player_auto_tap(void) {   /* (player_ui.h) */
	awake_set_listen_doze(!awake_listen_doze());
	redraw(RD_FAST);
}
void player_header_title(const char *t, double right) {   /* (player_ui.h) */
	double w = right - 76 - 16, fs = 15;
	while (fs > 9.5 && text_w(SEMI, fs, t) > w) fs -= 0.5;
	text_box(SEMI, fs, 76, 0, w, HEADER_H, LEFT, BLACK, t);
}

/* ---- Apps › hold Podcasts / Audiobooks: the skips (RApp.settings; in the launcher's own file until 2026-11-15) -------- */
enum { HOT_SET_SKIPB0 = SETTING_HOT0, HOT_SET_SKIPF0 = SETTING_HOT0 + 10 };
static double skip_settings(double y, const char *conf) {
	static const char *const L[PLAYER_SKIPS_N] = {"10 s", "15 s", "30 s", "45 s", "60 s"};
	int b, f, bi = 2, fi = 2;
	player_skips(conf, &b, &f);
	for (int k = 0; k < PLAYER_SKIPS_N; k++) bi = PLAYER_SKIPS[k] == b ? k : bi, fi = PLAYER_SKIPS[k] == f ? k : fi;
	y = setting_section(y, "SKIP BUTTONS");
	y = setting_choice(y, "Back", L, PLAYER_SKIPS_N, bi, HOT_SET_SKIPB0);
	y = setting_choice(y, "Forward", L, PLAYER_SKIPS_N, fi, HOT_SET_SKIPF0);
	text_wrap(SANS, 8.5, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
		  "The player's buttons, the sleep screen's and your headphones' Previous and Next.");
	return y;
}
static int skip_settings_tap(const Ev *e, const char *conf) {
	if (e->hot >= HOT_SET_SKIPB0 && e->hot < HOT_SET_SKIPB0 + PLAYER_SKIPS_N) player_set_skip(conf, 0, PLAYER_SKIPS[e->hot - HOT_SET_SKIPB0]);
	else if (e->hot >= HOT_SET_SKIPF0 && e->hot < HOT_SET_SKIPF0 + PLAYER_SKIPS_N) player_set_skip(conf, 1, PLAYER_SKIPS[e->hot - HOT_SET_SKIPF0]);
	else return 0;
	redraw(RD_FAST);
	return 1;
}
double podcasts_settings(double y) { return skip_settings(y, "podcasts"); }
int podcasts_settings_tap(const Ev *e) { return skip_settings_tap(e, "podcasts"); }
double audiobooks_settings(double y) { return skip_settings(y, "audiobooks"); }
int audiobooks_settings_tap(const Ev *e) { return skip_settings_tap(e, "audiobooks"); }
