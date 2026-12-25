/*
 * status.c — single-row header status pill (Light · BLE · Wi-Fi · Battery) and top-edge Control Center.
 *
 * Pull down from the top-right corner anywhere in the OS (or tap the status pill) to open Control Center:
 *   Right edge:  Vertical Brightness pillar (far right) & Vertical Warmth pillar (beside it) — continuing a
 *                top-right pull-down swipe seamlessly engages the vertical Brightness (or Warmth) slider!
 *   Left Row 1:  Bluetooth (toggle + ›) · Wi-Fi (toggle + ›) · Battery (colored gauge + ›)
 *   Left Row 2:  Sync · Dark mode · ⏻ (Restart / Turn off) · Sleep
 *   Row 3 (opt): Now Playing + Headset battery/volume/ANC controls when Bluetooth audio is connected.
 */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "btstate.h"
#include "blur.h"
#include "cyberslate.h"
#include "icons.h"

Screen *wifi_app_screen = &wifinets_screen;

static int cap = -1, chg;
static long read_min;
static double lx, ly, lw, lh;
static Screen *owner;

int battery_now(int *c, int *charging) {
	if (powerd_battery(c, charging) == 0) return 1;
	char b[32], p[300];
	const char *d = batt_dir();
	snprintf(p, sizeof(p), "%s/capacity", d);
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	*c = atoi(b);
	snprintf(p, sizeof(p), "%s/status", d);
	*charging = 0;
	if (read_file(p, b, sizeof(b)) > 0) *charging = !strncmp(b, "Charging", 8) ? 1 : !strncmp(b, "Full", 4) ? 2 : 0;
	return 1;
}
static void battery_rgb(int lv, int *r, int *g, int *b) {
	if (lv < 0) lv = 0;
	if (lv > 100) lv = 100;
	if (lv >= 50) {
		int t = lv - 50;
		*r = 206 + ((24 - 206) * t + 25) / 50;
		*g = 138 + ((152 - 138) * t + 25) / 50;
		*b = 12 + ((62 - 12) * t + 25) / 50;
	} else {
		int t = lv;
		*r = 204 + ((206 - 204) * t + 25) / 50;
		*g = 28 + ((138 - 28) * t + 25) / 50;
		*b = 30 + ((12 - 30) * t + 25) / 50;
	}
}
void draw_battery_icon(double cx, double cy, double w, double h, int level, int charging) {
	double x = cx - w / 2 - 2, y = cy - h / 2, t = h > 18 ? 2.6 : 2.2, nub = h * 0.18 + 1;
	double ix = x + t + 1.5, iy = y + t + 1.5, iw = w - 2 * t - 3, ih = h - 2 * t - 3;
	int lv = level < 0 ? 0 : level > 100 ? 100 : level;
	double fw = iw * lv / 100.0;
	if (lv > 0 && fw < 2) fw = 2;
	if (fb_color) {
		int r, g, b;
		battery_rgb(lv, &r, &g, &b);
		draw_tint_begin(r, g, b);
	}
	round_frame(x, y, w, h, 3.5, t, BLACK);
	fill_rect(x + w + 1, cy - h * 0.22, nub, h * 0.44, BLACK);
	if (fw > 0) fill_rect(ix, iy, fw, ih, fb_color ? BLACK : (lv <= 10 && !charging ? GRAY : BLACK));
	if (charging) {
		double s = ih * 0.95, bx = cx - 2, by = cy;
		double bolt[] = {bx + s * 0.12, by - s * 0.62, bx - s * 0.42, by + s * 0.08, bx - s * 0.02, by + s * 0.08,
				 bx - s * 0.12, by + s * 0.62, bx + s * 0.42, by - s * 0.08, bx + s * 0.02, by - s * 0.08};
		Rect old = current_clip(), fill = drect(ix, iy, fw, ih), rest = drect(ix + fw, iy, iw - fw, ih);
		set_clip(fill), polygon(bolt, 6, WHITE);
		set_clip(rest), polygon(bolt, 6, BLACK);
		set_clip(old);
	}
	if (fb_color) draw_tint_end();
}

int (*status_bt_linked)(void);
static int bt_linked(void) {
	int b = bt_state();
	return b == 2 || (b == 1 && status_bt_linked && status_bt_linked());
}
static int slot_look(void) { return bt_look() * 7 + bt_linked() * 5 + wifi_look() * 13 + light_level() * 1009; }
static int slot_shown = -1;

/* Compact single-row top-bar pill: Light · BLE · Wi-Fi · Battery */
static void draw_slot(double x, double y, double w, double h) {
	double X = x, Y = 14.0, W = w + 16.0, H = HEADER_H - 28.0;
	(void)y, (void)h;
	fill_rect(X - 2, Y - 2, W + 4, H + 4, WHITE);
	round_rect(X, Y, W, H, H / 2, WHITE);
	round_frame(X, Y, W, H, H / 2, 3.0, BLACK);
	slot_shown = slot_look();
	if (cap < 0 && !battery_now(&cap, &chg)) cap = -2;
	double cy = Y + H / 2.0;
	/* 1. Light */
	light_icon(X + 25.0, cy, 25.0);
	/* 2. BLE */
	int bt = bt_state();
	int g = bt == 1 || bt == 2 ? BLACK : bt == 3 || bt == 4 ? LIGHT : GRAY;
	double btx = X + 61.0;
	icon_bluetooth(btx, cy, 27.0, g);
	if (bt_linked()) disc(btx - 10.0, cy, 2.2, BLACK), disc(btx + 10.0, cy, 2.2, BLACK);
	if (bt_connected_count() >= 2) text_box(BOLD, 6.8, btx + 11.0, Y + 10.0, 14.0, 20.0, LEFT, BLACK, "2");
	/* 3. Wi-Fi */
	double wx = X + 100.0;
	wifi_arcs(wx - 18.0, cy - 19.0, 36.0, 36.0);
	/* 4. Battery */
	if (cap > -2) draw_battery_icon(X + 141.0, cy, 28.0, 14.0, cap, chg);
}
static void header_slot(double x, double y, double w, double h) {
	lx = x, ly = y, lw = w, lh = h, owner = top_drawn();
	draw_slot(x, y, w, h);
}
void status_slot(double x, double y, double w, double h) { header_slot(x, y, w, h); }
static void repaint(void) {
	if (lw <= 0 || owner != top() || redraw_pending()) return;
	draw_slot(lx, ly, lw, lh);
	update(drect(lx - 2, 10, DW - lx + 2, HEADER_H - 16), WF_GL16, 0);
}
void status_open(void) {
	if (top() == &power_opts_screen || top() == &status_screen) {
		while (top() == &power_opts_screen || top() == &status_screen) pop();
		return;
	}
	power_menu_close();
	push(&status_screen);
	logm("status: control center opened");
}
static int open_soon;
void status_open_soon(void) { open_soon = 1; }
static void light_changed(void) {
	repaint();
	if (top() == &status_screen) redraw_overlay();
}
void status_slot_now(void) {
	if (cyberslate_awake() && slot_shown >= 0 && slot_look() != slot_shown) repaint();
}
void status_tick(void) {
	if (open_soon && lw > 0 && !redraw_pending() && top() != &status_screen) {
		open_soon = 0;
		push(&status_screen);
	}
	if (slot_shown >= 0 && slot_look() != slot_shown) repaint();
	long m = (long)(time(NULL) / 60);
	if (m != read_min) read_min = m, light_read_bg(light_changed);
	static time_t batt_at;
	if (time(NULL) - batt_at < 2) return;
	batt_at = time(NULL);
	int c, g;
	if (!battery_now(&c, &g) || (c == cap && g == chg)) return;
	cap = c, chg = g;
	repaint();
	if (top() == &status_screen) redraw_overlay();
}
static void panel_changed(void) { if (top() == &status_screen) redraw_overlay(); }

/* ---- public globals kept for cyberslate.h ABI compatibility ----------------------------------------------------- */
StatusMode status_mode;
const StatusSync *status_sync;
StatusBtn status_btn_third, status_btn_wide;
StatusBtn status_row2[3];
double status_row2_share[3];
int status_bt_first;
int (*status_wifi_own)(WifiOwn *o);
int status_batt_first;
StatusBtn status_beside_batt;
StatusPlay status_play;
StatusHead status_head;

static const WifiOwn *wifi_own(void) {
	static WifiOwn o;
	memset(&o, 0, sizeof(o));
	if (!status_wifi_own || !status_wifi_own(&o)) return NULL;
	if (!o.who) o.who = "";
	if (!o.says) o.says = o.who;
	return &o;
}

/* ---- Control Center layout geometry ----------------------------------------------------------------------------- */
#define BLUR_FADE 70
#define CC_PAD 22.0
#define CC_GAP 12.0
#define CC_TOP 16.0
#define CC_ROW1_H 148.0
#define CC_ROW2_Y (CC_TOP + CC_ROW1_H + 14.0)
#define CC_ROW2_H 74.0
#define CC_BAR_H (CC_ROW1_H + 14.0 + CC_ROW2_H)   /* 236 du vertical brightness & warmth sliders! */
#define CC_BRI_W 80.0
#define CC_WARM_W 74.0
#define PLAY_H 76.0
#define HEAD_H 82.0

enum {
	HOT_P_WIFI = 1, HOT_P_BT, HOT_P_WIFI_APP, HOT_P_BT_APP, HOT_P_BATT,
	HOT_P_SYNC, HOT_P_DARK, HOT_P_PWR, HOT_P_SLEEP,
	HOT_P_BRI_BAR, HOT_P_WARM_BAR,
	HOT_P_PLAY, HOT_P_PLAYROW,
	HOT_P_HEAD0 = 320
};

static char ssid[96];
static int ssid_ws = -1;
static double ssid_at = -1e9;
static int p_look, p_dark = -1;

/* Vertical slider state (shared between direct drag & continuous pull-down swipe!) */
static double bri_x, warm_x;
static int has_warm;
static int bar_drag;         /* 0: none, 1: brightness, 2: warmth */
static int bar_moved, bar_was;
static double pull_open_y, pull_open_ms;
static int pull_engaged, pull_warm;

static int val_from_y(double y, int maxv) {
	if (maxv <= 0) return 0;
	double pad = 16.0;
	double y0 = CC_TOP + pad, y1 = CC_TOP + CC_BAR_H - pad;
	double frac = (y1 - y) / (y1 - y0);
	if (frac <= 0.0) return 0;
	if (frac >= 1.0) return maxv;
	int v = (int)lround(frac * maxv);
	return v < 0 ? 0 : v > maxv ? maxv : v;
}

static void draw_vslider(double x, double y, double w, double h, int val, int maxv, int is_warm) {
	double r = 22.0;
	double frac = maxv > 0 ? (double)val / (double)maxv : 0.0;
	if (frac < 0.0) frac = 0.0;
	if (frac > 1.0) frac = 1.0;

	/* Crisp white capsule track + black fill rising cleanly from bottom to top */
	fill_rect(x - 2, y - 2, w + 4, h + 4, WHITE);
	round_rect(x, y, w, h, r, WHITE);

	double fh = (h - 4.0) * frac;
	double fill_top = y + h - 2.0 - fh;
	if (fh > 1.0) {
		Rect old = current_clip();
		set_clip(drect(x + 2.0, fill_top, w - 4.0, fh + 2.0));
		round_rect(x + 2.0, y + 2.0, w - 4.0, h - 4.0, r - 2.0, BLACK);
		set_clip(old);
	}
	round_frame(x, y, w, h, r, 2.5, BLACK);

	/* Top percentage / warmth readout (automatically inverts white when fill reaches top) */
	double cx = x + w / 2.0;
	int top_inv = (fill_top < y + 36.0);
	char lbl[16];
	if (is_warm) {
		if (val <= 0) snprintf(lbl, sizeof(lbl), "%s", warmth_is_ref() ? "Ref" : "Cool");
		else snprintf(lbl, sizeof(lbl), "%d%%", (int)lround(frac * 100.0));
	} else {
		if (val <= 0) snprintf(lbl, sizeof(lbl), "Off");
		else snprintf(lbl, sizeof(lbl), "%d%%", (int)lround(frac * 100.0));
	}
	text_box(SEMI, 8.2, x + 4.0, y + 10.0, w - 8.0, 26.0, CENTRE, top_inv ? WHITE : DARK, lbl);

	/* Bottom icon (Sun for brightness, Moon/Warmth for warmth; auto-inverts cleanly over black fill!) */
	double icy = y + h - 32.0;
	int bot_inv = (fill_top < icy + 4.0);
	int ic_fg = bot_inv ? WHITE : BLACK;
	int ic_bg = bot_inv ? BLACK : WHITE;
	if (is_warm) {
		icon_moon(cx - 1.5, icy + 1.0, 11.5, ic_fg, ic_bg);
	} else {
		icon_sun(cx, icy, 30.0, ic_fg);
	}
}

static void vslider_update(int is_warm, int val, int wf) {
	double x = is_warm ? warm_x : bri_x;
	double w = is_warm ? CC_WARM_W : CC_BRI_W;
	int maxv = is_warm ? (warmth_max() > 0 ? warmth_max() : 10) : (light_max() > 0 ? light_max() : 24);
	draw_vslider(x, CC_TOP, w, CC_BAR_H, val, maxv, is_warm);
	update(drect(x - 3, CC_TOP - 3, w + 6, CC_BAR_H + 6), wf, 0);
}

static int head_shown(void) { return status_head.shown && status_head.shown(); }
static double head_h(void) {
	if (!head_shown()) return 0;
	double h = status_head.height ? status_head.height() : HEAD_H;
	return h > 0 ? h : HEAD_H;
}
static double play_at = -1e9;
static int play_st;
static char play_t[300], play_s[300];
static void play_fresh(void) { play_at = -1e9; }
static int play_state(char *t, size_t tn, char *s, size_t sn) {
	if (!status_play.state) return 0;
	if (now_ms() - play_at > 250) play_st = status_play.state(play_t, sizeof(play_t), play_s, sizeof(play_s)), play_at = now_ms();
	snprintf(t, tn, "%s", play_t), snprintf(s, sn, "%s", play_s);
	return play_st;
}
static int play_shown(void) {
	if (status_head.shown ? !head_shown() : !bt_linked()) return 0;
	char t[300], s[300];
	return play_state(t, sizeof(t), s, sizeof(s)) != 0;
}
static double base_h(void) { return CC_TOP + CC_BAR_H + 18.0; }
static double p_h(void) {
	double h = base_h();
	if (play_shown()) h += PLAY_H + 6.0;
	if (head_shown()) h += head_h() + 6.0;
	return h;
}
static int play_look(void) {
	if (!play_shown()) return 0;
	char t[300], s[300];
	int st = play_state(t, sizeof(t), s, sizeof(s)), h = st;
	for (const char *c = t; *c; c++) h = h * 31 + (unsigned char)*c;
	return h;
}

/* ---- blurred backdrop below top-edge drawer --------------------------------------------------------------------- */
static unsigned char *backdrop;
static unsigned short *bd_small;
static int bd_w, bd_h, bd_state;
static int bd_new;
static void bd_free(void) { free(backdrop), free(bd_small), backdrop = NULL, bd_small = NULL, bd_state = 0; }
static int bd_sample(void) {
	bd_small = blur_blocks(fb, (size_t)stride, inv_gray, &bd_w, &bd_h);
	if (!bd_small) { bd_free(); return 0; }
	return 1;
}
static double drawn_h, area_h;
static int bd_y0;
static Rect panel_rect_h(double h) { return drect(0, 0, DW, h + 4); }
static Rect panel_rect(void) { return panel_rect_h(p_h()); }
static int bd_from(void) {
	Rect p = rect_clamp(panel_rect_h(base_h()));
	int y = p.y + p.h - 24;
	return y < 0 ? 0 : y;
}
static int bd_foot(void) { Rect p = rect_clamp(panel_rect()); return p.y + p.h; }
static int bd_make(void) {
	if (!backdrop) backdrop = malloc((size_t)W * H);
	if (!backdrop || !bd_small) { bd_free(); return 0; }
	bd_y0 = bd_from();
	blur_spread(bd_small, bd_w, bd_h, BLUR_FADE, backdrop, bd_y0);
	bd_state = 2;
	return 1;
}
static void backdrop_put(int from_base) {
	int y0 = from_base || bd_foot() < bd_y0 ? bd_y0 : bd_foot();
	for (int y = y0; y < H; y++) memcpy(fb + (size_t)y * stride, backdrop + (size_t)y * W, W);
	draw_rgb_clear_rect((Rect){0, y0, W, H - y0});
}
static Rect c_area(void) {
	double h = p_h();
	if (bd_new) { bd_new = 0; return (Rect){0, 0, W, H}; }
	return panel_rect_h(area_h > h ? area_h : h);
}

static int own_look(void) {
	const WifiOwn *o = wifi_own();
	int k = 0;
	if (!o) return 0;
	for (const char *s = o->says; *s; s++) k = k * 31 + *s;
	return (k & 0xffff) + 1;
}
static int look_now(void) {
	return own_look() * 61 + wifi_look() * 7 + cap * 3 + chg + (int)strlen(ssid) + bt_look() * 11 + bt_linked() * 19 +
	       light_level() * 23 + warmth_level() * 29 + p_dark * 31 + play_look() * 37 +
	       (wifi_mode_held() != NULL) * 43 + (bt_mode_held() != NULL) * 47 +
	       (head_shown() ? status_head.look() * 53 + 59 : 0) + (status_sync ? status_sync->busy() * 67 : 0);
}
static void got_ssid(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	char n[96];
	snprintf(n, sizeof(n), "%s", out ? out : "");
	n[strcspn(n, "\n")] = 0;
	if (!n[0] || !strcmp(n, ssid)) return;
	snprintf(ssid, sizeof(ssid), "%s", n);
	if (top() == &status_screen) redraw_overlay();
}
static void ssid_ask(void) {
	ssid_at = now_ms();
	if (netd_active()) {
		char n[96] = "";
		if (netd_status(NULL, NULL, 0, NULL, n, sizeof(n), NULL, 0) == 0) {
			got_ssid(0, n, NULL);
			return;
		}
	}
}

static void chevron(double x, double cy) {
	line(x - 5, cy - 9, x + 4, cy, 3.0, DARK);
	line(x + 4, cy, x - 5, cy + 9, 3.0, DARK);
}
static void radio_card(int is_bt, double x, double y, double w, double h, int on, const char *name, const char *state,
		       int hot_sw, int hot_app) {
	round_frame(x, y, w, h, 18, 2, LIGHT);
	double r = 26.0, cx = x + 16.0 + r, cy = y + 16.0 + r;
	if (on == 1) {
		disc(cx, cy, r, BLACK);
		if (is_bt) icon_bluetooth(cx, cy, r * 1.15, WHITE);
		else icon_wifi(cx, cy, r * 1.15, 1, WHITE);
	} else {
		disc(cx, cy, r, on < 0 ? GRAY : BLACK);
		disc(cx, cy, r - 2.6, WHITE);
		if (is_bt) icon_bluetooth(cx, cy, r * 1.15, on < 0 ? GRAY : BLACK);
		else icon_wifi(cx, cy, r * 1.15, 1, on < 0 ? GRAY : BLACK);
	}
	hot_shape(hot_sw, x + 4, y + 4, 2 * r + 24, 2 * r + 22, cx - r, cy - r, 2 * r, 2 * r, r);
	chevron(x + w - 20, cy);
	char st[64];
	snprintf(st, sizeof(st), "%s", state);
	fit_text(st, sizeof(st), SANS, 8.8, w - 28);
	text_box(SEMI, 11.0, x + 16, y + 78, w - 28, 32, LEFT, BLACK, name);
	text_box(SANS, 8.8, x + 16, y + 110, w - 28, 24, LEFT, DARK, st);
	hot(hot_app, x + 2 * r + 28, y + 4, w - (2 * r + 32), 2 * r + 22, 14);
	hot(hot_app, x + 4, y + 74, w - 8, h - 78, 14);
}
static void batt_lines(char *t, size_t tn, char *sub, size_t sn) {
	snprintf(t, tn, "%d%%", cap < 0 ? 0 : cap);
	double hl = chg ? -1 : battlog_hours_left();
	if (chg == 1) snprintf(sub, sn, "Charging");
	else if (chg == 2) snprintf(sub, sn, "Full");
	else if (hl < 0) snprintf(sub, sn, "Battery");
	else if (hl >= 1) snprintf(sub, sn, "~%.0f hr%s left", hl, hl < 1.5 ? "" : "s");
	else snprintf(sub, sn, "< 1 hr left");
}

static void draw_sync_icon(double cx, double cy, int fg) {
	double r = 11.0;
	arc(cx, cy, r, 2.6, 44.0, 326.0, fg);
	double a = 326.0 * M_PI / 180.0;
	double tx = cx + r * cos(a), ty = cy + r * sin(a);
	double ux = -sin(a), uy = cos(a), nx = cos(a), ny = sin(a);
	double tri[] = {
		tx + ux * 5.2, ty + uy * 5.2,
		tx - ux * 3.8 + nx * 5.0, ty - uy * 3.8 + ny * 5.0,
		tx - ux * 3.8 - nx * 5.0, ty - uy * 3.8 - ny * 5.0,
	};
	polygon(tri, 3, fg);
}

static void c_draw(void) {
	p_look = look_now();
	double h = p_h();
	int shrank = drawn_h > h + 0.5;
	area_h = drawn_h > h ? drawn_h : h;
	drawn_h = h;
	if (bd_state == 0 && bd_sample()) {
		if (bd_make()) backdrop_put(0), bd_new = 1;
	} else if (bd_state == 2) backdrop_put(shrank);

	/* Top-edge drawer background */
	fill_rect(0, 0, DW, h, WHITE);
	fill_rect(0, h - 3.5, DW, 3.5, BLACK);

	int lv = light_level(), lm = light_max() > 0 ? light_max() : 24;
	int wlv = warmth_level(), wmx = warmth_max() > 0 ? warmth_max() : 10;
	has_warm = (wlv >= 0);

	/* RIGHT ZONE: Vertical Brightness pillar (far right) + optional Vertical Warmth pillar beside it */
	bri_x = DW - CC_PAD - CC_BRI_W;
	draw_vslider(bri_x, CC_TOP, CC_BRI_W, CC_BAR_H, lv, lm, 0);
	hot_plain(HOT_P_BRI_BAR, bri_x - 6, CC_TOP - 8, CC_BRI_W + 18, CC_BAR_H + 16);

	double main_right = bri_x - CC_GAP;
	if (has_warm) {
		warm_x = bri_x - CC_GAP - CC_WARM_W;
		draw_vslider(warm_x, CC_TOP, CC_WARM_W, CC_BAR_H, wlv, wmx, 1);
		hot_plain(HOT_P_WARM_BAR, warm_x - 4, CC_TOP - 8, CC_WARM_W + 8, CC_BAR_H + 16);
		main_right = warm_x - CC_GAP;
	}

	double main_w = main_right - CC_PAD;
	double cw = (main_w - 2 * CC_GAP) / 3.0;

	/* LEFT ROW 1: Bluetooth · Wi-Fi · Battery */
	char st[120];
	double bx0 = CC_PAD;
	int b = bt_state(), bn = bt_connected_count();
	const char *bh = bt_mode_held();
	snprintf(st, sizeof(st), "%s", bn >= 2 ? "2 headsets" : b == 2 ? (bt_name()[0] ? bt_name() : "Connected") :
		 b == 1 ? (bt_linked() ? "Connected" : "On") : b == 3 ? "Turning on\xe2\x80\xa6" :
		 b == 4 ? "Turning off\xe2\x80\xa6" : b == 0 ? "Off" : "\xe2\x80\xa6");
	if (bh) snprintf(st, sizeof(st), "%s", bh);
	radio_card(1, bx0, CC_TOP, cw, CC_ROW1_H, bh || b >= 3 || b < 0 ? -1 : b > 0, "Bluetooth", st, HOT_P_BT, HOT_P_BT_APP);

	double wx0 = bx0 + cw + CC_GAP;
	int ws = wifi_state();
	const char *wh = wifi_mode_held();
	const WifiOwn *own = wifi_own();
	if (wh) snprintf(st, sizeof(st), "%s", wh);
	else if (own) snprintf(st, sizeof(st), "%s", own->says);
	else if (ws == 2) snprintf(st, sizeof(st), "%s", ssid[0] ? ssid : "Connecting\xe2\x80\xa6");
	else snprintf(st, sizeof(st), "%s", ws == 3 ? "No internet" : ws == 1 ? (wifi_connecting() ? "Connecting\xe2\x80\xa6" : "Not connected") : "Off");
	radio_card(0, wx0, CC_TOP, cw, CC_ROW1_H, wh ? -1 : own ? 1 : ws > 0, "Wi-Fi", st, HOT_P_WIFI, HOT_P_WIFI_APP);

	double ax0 = wx0 + cw + CC_GAP;
	round_frame(ax0, CC_TOP, cw, CC_ROW1_H, 18, 2, LIGHT);
	draw_battery_icon(ax0 + 40.0, CC_TOP + 42.0, 44.0, 22.0, cap, chg);
	chevron(ax0 + cw - 20.0, CC_TOP + 42.0);
	char bt_t[32], bt_sub[64];
	batt_lines(bt_t, sizeof(bt_t), bt_sub, sizeof(bt_sub));
	fit_text(bt_sub, sizeof(bt_sub), SANS, 8.8, cw - 28);
	text_box(BOLD, 13.5, ax0 + 16, CC_TOP + 76, cw - 28, 34, LEFT, BLACK, cap < 0 ? "\xe2\x80\x94" : bt_t);
	text_box(SANS, 8.8, ax0 + 16, CC_TOP + 110, cw - 28, 24, LEFT, DARK, bt_sub);
	hot(HOT_P_BATT, ax0, CC_TOP, cw, CC_ROW1_H, 18);

	/* LEFT ROW 2: Clean Action & Power Strip (Sync · Dark mode · ⏻ · Sleep — no Home/Screenshot/Ticket) */
	double ay = CC_ROW2_Y, ah = CC_ROW2_H, g2 = 12.0;
	int locked = lock_showing(), sec = stack_has_secure();
	if (!locked && !sec) {
		double avail = main_w - 3 * g2;
		double w_sync = floor(avail * 0.24);
		double w_dark = floor(avail * 0.34);
		double w_pwr  = 84.0;
		double w_slp  = avail - w_sync - w_dark - w_pwr;
		double cx = CC_PAD;

		/* Sync pill with refresh icon */
		int syncing = status_sync && status_sync->busy();
		round_rect(cx, ay, w_sync, ah, 18, syncing ? BLACK : WHITE);
		round_frame(cx, ay, w_sync, ah, 18, 2.5, BLACK);
		draw_sync_icon(cx + 32.0, ay + ah / 2.0, syncing ? WHITE : BLACK);
		text_box(SEMI, 10.2, cx + 52.0, ay, w_sync - 60.0, ah, LEFT, syncing ? WHITE : BLACK, "Sync");
		hot(HOT_P_SYNC, cx, ay, w_sync, ah, 18);
		cx += w_sync + g2;

		/* Dark mode pill with moon icon */
		int dk = (p_dark == 1);
		round_rect(cx, ay, w_dark, ah, 18, dk ? BLACK : WHITE);
		round_frame(cx, ay, w_dark, ah, 18, 2.5, BLACK);
		icon_moon(cx + 32.0, ay + ah / 2.0 + 1.0, 10.5, dk ? WHITE : BLACK, dk ? BLACK : WHITE);
		text_box(SEMI, 10.2, cx + 54.0, ay, w_dark - 62.0, ah, LEFT, dk ? WHITE : BLACK, "Dark mode");
		hot(HOT_P_DARK, cx, ay, w_dark, ah, 18);
		cx += w_dark + g2;

		/* Power options (Restart / Turn off) icon pill */
		round_rect(cx, ay, w_pwr, ah, 18, WHITE);
		round_frame(cx, ay, w_pwr, ah, 18, 2.5, BLACK);
		icon_startup(cx + w_pwr / 2, ay + ah / 2, 42.0, BLACK);
		hot(HOT_P_PWR, cx, ay, w_pwr, ah, 18);
		cx += w_pwr + g2;

		/* Sleep primary pill */
		round_rect(cx, ay, w_slp, ah, 18, BLACK);
		text_box(BOLD, 10.8, cx, ay, w_slp, ah, CENTRE, WHITE, "Sleep");
		hot(HOT_P_SLEEP, cx, ay, w_slp, ah, 18);
	} else {
		double avail = main_w - 2 * g2;
		double w_dark = floor(avail * 0.44), w_pwr = 86.0, w_slp = avail - w_dark - w_pwr;
		double cx = CC_PAD;
		int dk = (p_dark == 1);
		round_rect(cx, ay, w_dark, ah, 18, dk ? BLACK : WHITE);
		round_frame(cx, ay, w_dark, ah, 18, 2.5, BLACK);
		icon_moon(cx + 34.0, ay + ah / 2.0 + 1.0, 10.5, dk ? WHITE : BLACK, dk ? BLACK : WHITE);
		text_box(SEMI, 10.5, cx + 56.0, ay, w_dark - 64.0, ah, LEFT, dk ? WHITE : BLACK, "Dark mode");
		hot(HOT_P_DARK, cx, ay, w_dark, ah, 18);
		cx += w_dark + g2;

		round_rect(cx, ay, w_pwr, ah, 18, WHITE);
		round_frame(cx, ay, w_pwr, ah, 18, 2.5, BLACK);
		icon_startup(cx + w_pwr / 2, ay + ah / 2, 42.0, BLACK);
		hot(HOT_P_PWR, cx, ay, w_pwr, ah, 18);
		cx += w_pwr + g2;

		round_rect(cx, ay, w_slp, ah, 18, BLACK);
		text_box(BOLD, 10.8, cx, ay, w_slp, ah, CENTRE, WHITE, "Sleep");
		hot(HOT_P_SLEEP, cx, ay, w_slp, ah, 18);
	}

	/* Optional Row 3: Now Playing & Headset controls when Bluetooth audio is connected */
	double ey = base_h();
	double full_w = DW - 2 * CC_PAD;
	if (play_shown()) {
		char pt[300], ps[300];
		int pst = play_state(pt, sizeof(pt), ps, sizeof(ps));
		double pcx = CC_PAD + 34, pcy = ey + PLAY_H / 2 - 2, pr = 26;
		hline(CC_PAD, DW - CC_PAD, ey - 4, 1.5, LIGHT);
		disc(pcx, pcy, pr, BLACK);
		if (pst == 1) fill_rect(pcx - 9, pcy - 11, 6.5, 22, WHITE), fill_rect(pcx + 2.5, pcy - 11, 6.5, 22, WHITE);
		else {
			double tri[] = {pcx - 7, pcy - 12, pcx + 13, pcy, pcx - 7, pcy + 12};
			polygon(tri, 3, WHITE);
		}
		hot_shape(HOT_P_PLAY, CC_PAD, ey, 84, PLAY_H - 4, pcx - pr, pcy - pr, 2 * pr, 2 * pr, pr);
		double ptx = CC_PAD + 88, ptw = DW - CC_PAD - 36 - ptx;
		fit_text(pt, sizeof(pt), SEMI, 10.5, ptw);
		fit_text(ps, sizeof(ps), SANS, 8.8, ptw);
		text_box(SEMI, 10.5, ptx, ey + 6, ptw, 36, LEFT, BLACK, pt);
		text_box(SANS, 8.8, ptx, ey + 40, ptw, 28, LEFT, DARK, ps);
		hot(HOT_P_PLAYROW, ptx - 4, ey, DW - CC_PAD - (ptx - 4), PLAY_H - 4, 14);
		chevron(DW - CC_PAD - 14, ey + PLAY_H / 2);
		ey += PLAY_H + 6.0;
	}
	if (head_shown()) {
		hline(CC_PAD, DW - CC_PAD, ey - 4, 1.5, LIGHT);
		status_head.draw(CC_PAD, ey, full_w, head_h() - 4, HOT_P_HEAD0);
	}
}

/* Continuous top-right pull-down gesture hook (registered as ui.c's header_extra_drag):
 *   what == 0: open Control Center mid-swipe
 *   what == 1: if user continues dragging down/up along the right side after open, scrub Brightness (or Warmth) live!
 *   what == 2: finger lifted -> settle in GL16 if scrubbed. */
static int cc_pull_drag(int what, double x, double y) {
	if (what == 0) {
		if (top() == &status_screen) return 0;
		status_open();
		pull_open_y = y;
		pull_open_ms = now_ms();
		pull_engaged = 0;
		pull_warm = 0;
		return top() == &status_screen;
	}
	if (top() != &status_screen) return 0;
	if (what == 1) {
		if (!pull_engaged) {
			/* Engage live vertical brightness/warmth scrub when continuing a pull-down
			 * directly over the right-edge slider pillar(s) inside the drawer's y range. */
			if (now_ms() - pull_open_ms < 110.0) return 1;
			double zone_x = has_warm ? warm_x : bri_x;
			if (x < zone_x || y > CC_TOP + CC_BAR_H + 10.0 || fabs(y - pull_open_y) < 14.0) return 1;
			pull_engaged = 1;
			pull_warm = (has_warm && x < bri_x - 4.0) ? 1 : 0;
		}
		int maxv = pull_warm ? (warmth_max() > 0 ? warmth_max() : 10) : (light_max() > 0 ? light_max() : 24);
		int v = val_from_y(y, maxv);
		int was = pull_warm ? warmth_level() : light_level();
		if (v != was) {
			if (pull_warm) warmth_set(v);
			else light_set(v);
			vslider_update(pull_warm, v, WF_DU);
		}
		return 1;
	}
	if (what == 2) {
		if (pull_engaged) {
			int v = pull_warm ? warmth_level() : light_level();
			vslider_update(pull_warm, v, WF_GL16);
			pull_engaged = 0;
		}
		return 1;
	}
	return 0;
}

void status_setup(void) {
	header_extra_w = STATUS_W;
	header_extra_draw = header_slot;
	header_extra_tap = status_open;
	header_extra_drag = cc_pull_drag;
	header_extra_show = NULL;
	wifi_repaint = repaint;
	if (status_sync) status_sync->on_changed(panel_changed);
	battery_now(&cap, &chg);
	light_recall();
	light_read_bg(light_changed);
	read_min = (long)(time(NULL) / 60);
}

static void c_enter(void) {
	bd_free();
	drawn_h = 0, area_h = 0, bd_y0 = 0, bd_new = 0;
	bar_drag = 0, bar_moved = 0, pull_engaged = 0;
	status_screen.tick_ms = 200;
	if (p_dark < 0 || !panel_inverted) p_dark = ui_dark_get();
	else p_dark = panel_inverted() ? 1 : 0;
	light_read_bg(light_changed);
	warmth_read();
	bt_tick(0);
	ssid_ws = wifi_state();
	if (ssid_ws != 2) ssid[0] = 0;
	if (ssid_ws != 0) ssid_ask();
}
static void open_app(Screen *s) { pop(); push(s); }
static void own_end_yes(void *ctx) {
	(void)ctx;
	const WifiOwn *o = wifi_own();
	if (!o || !o->end) return;
	logm("status: %s's network ended (the Wi-Fi tile)", o->who);
	o->end();
}
static void own_end_ask(const WifiOwn *o, double at_y) {
	char note[220];
	snprintf(note, sizeof(note), "%s is using it. The slate goes back to its Wi-Fi.", o->who);
	logm("status: the Wi-Fi tile asks before ending %s's network", o->who);
	ui_confirm(at_y, "End the slate's network?", note, "End it", own_end_yes, NULL);
}
static void c_event(const Ev *e) {
	if (e->type == EV_KEY) { pop(); return; }
	if (e->type == EV_SWIPE && e->dir == 'u') { pop(); return; }
	play_fresh();
	if (e->type == EV_DOWN) {
		int h = e->hot;
		if (h == HOT_P_BRI_BAR || h == HOT_P_WARM_BAR) {
			int is_w = (h == HOT_P_WARM_BAR);
			bar_drag = is_w ? 2 : 1;
			bar_moved = 0;
			bar_was = is_w ? warmth_level() : light_level();
			int maxv = is_w ? (warmth_max() > 0 ? warmth_max() : 10) : (light_max() > 0 ? light_max() : 24);
			int v = val_from_y(e->y0, maxv);
			if (is_w) warmth_set(v);
			else light_set(v);
			vslider_update(is_w, v, WF_DU);
		} else {
			bar_drag = 0;
		}
		return;
	}
	if (e->type == EV_MOVE && bar_drag) {
		int is_w = (bar_drag == 2);
		if (fabs(e->y - e->y0) > 10.0) bar_moved = 1;
		int maxv = is_w ? (warmth_max() > 0 ? warmth_max() : 10) : (light_max() > 0 ? light_max() : 24);
		int v = val_from_y(e->y, maxv);
		int was = is_w ? warmth_level() : light_level();
		if (v != was) {
			if (is_w) warmth_set(v);
			else light_set(v);
			vslider_update(is_w, v, WF_DU);
		}
		return;
	}
	if (e->type == EV_UP && bar_drag) {
		int is_w = (bar_drag == 2);
		bar_drag = 0;
		int maxv = is_w ? (warmth_max() > 0 ? warmth_max() : 10) : (light_max() > 0 ? light_max() : 24);
		int v = val_from_y(bar_moved ? e->y : e->y0, maxv);
		if (!bar_moved && e->y0 >= CC_TOP + CC_BAR_H - 42.0 && bar_was > 0 && v <= 2) v = 0;
		if (is_w) warmth_set(v);
		else light_set(v);
		vslider_update(is_w, v, WF_GL16);
		return;
	}
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_P_BRI_BAR || h == HOT_P_WARM_BAR) return;
	if ((h == HOT_P_WIFI && wifi_mode_held()) || (h == HOT_P_BT && bt_mode_held())) {
		open_app(&bluetooth_screen);
		return;
	}
	const WifiOwn *own = h == HOT_P_WIFI || h == HOT_P_WIFI_APP ? wifi_own() : NULL;
	if (own && own->screen) {
		pop();
		if (!stack_has(own->screen)) push(own->screen);
		return;
	}
	if (own && h == HOT_P_WIFI) {
		if (own->end) own_end_ask(own, e->y);
		return;
	}
	if (h == HOT_P_WIFI) {
		int ws = wifi_state();
		if (ws == 0 || ws == 3) wifi_tap();
		else {
			wifi_off("the control center");
			if (wifi_user_switch) wifi_user_switch(0);
		}
	} else if (h == HOT_P_BT) {
		int b = bt_state();
		if (b == 0) bt_set(1);
		else if (b == 1 || b == 2) bt_set(0);
	} else if (h == HOT_P_SYNC && status_sync) {
		if (!status_sync->busy()) status_sync->now();
		redraw_overlay();
	} else if (h == HOT_P_DARK) {
		p_dark = !p_dark, ui_dark_set(p_dark);
	} else if (h == HOT_P_PWR) {
		push(&power_opts_screen);
		return;
	} else if (h == HOT_P_SLEEP) {
		pop();
		power_sleep_now("the control center's Sleep");
		return;
	} else if ((h == HOT_P_HEAD0 || h == HOT_P_HEAD0 + 1 || (h >= HOT_P_HEAD0 + 3 && h <= HOT_P_HEAD0 + 7)) && status_head.tap) {
		status_head.tap(h - HOT_P_HEAD0);
	} else if (h == HOT_P_HEAD0 + 2 || h == HOT_P_HEAD0 + 8) {
		return;
	} else if (h == HOT_P_PLAY && status_play.toggle) {
		status_play.toggle();
		if (top() != &status_screen) return;
	} else if (h == HOT_P_PLAYROW && status_play.open) {
		pop();
		status_play.open();
		return;
	} else if (h == HOT_P_WIFI_APP) {
		open_app(wifi_app_screen);
		return;
	} else if (h == HOT_P_BT_APP) {
		open_app(&bluetooth_screen);
		return;
	} else if (h == HOT_P_BATT) {
		open_app(&battery_screen);
		return;
	} else if (e->y > p_h()) {
		pop();
		return;
	} else {
		return;
	}
	redraw_overlay();
}
static void c_tick(void) {
	bt_tick(bt_events ? 30000 : 3000);
	int ws = wifi_state();
	if (ws != 2) ssid[0] = 0;
	else if (ssid_ws != 2 || (!ssid[0] && now_ms() - ssid_at > 3000)) ssid_ask();
	ssid_ws = ws;
	if (look_now() != p_look) redraw_overlay();
}
static void c_leave(void) { bd_free(); }
Screen status_screen = {.name = "status", .enter = c_enter, .leave = c_leave, .draw = c_draw, .event = c_event,
			.tick = c_tick, .overlay = 1, .area = c_area, .moves = 1};
