/*
 * status.c — single-row header status pill (Light · BLE · Wi-Fi · Battery) and full-width top-edge Control Center.
 *
 * Header pill (STATUS_W): compact single-row rounded pill matching top-bar buttons (Light · Bluetooth · Wi-Fi · Battery).
 * Open Control Center (status_screen): spans full screen width (0..DW) flush to the top edge (y = 0) over a blurred
 * backdrop:
 *   Row 1: Light (Brightness + Warmth bars) · Bluetooth (toggle + ›) · Wi-Fi (toggle + ›) · Battery (gauge + ›)
 *   Row 2: Home · Screenshot · Ticket · Dark mode · ⏻ (Restart / Turn off) · Sleep
 *   Row 3 (optional, when Bluetooth audio is connected): Now Playing + Headset battery/volume/ANC controls.
 */
#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cyberslate.h"
#include "icons.h"

Screen *wifi_app_screen = &wifinets_screen;

static int cap = -1, chg;
static long read_min;
static double lx, ly, lw, lh;
static Screen *owner;

static const char *ac_online(void) {
	static char path[300];
	static int looked;
	if (looked) return path;
	looked = 1;
	DIR *d = opendir("/sys/class/power_supply");
	struct dirent *e;
	char p[300], t[32];
	while (d && (e = readdir(d)) && !path[0]) {
		if (e->d_name[0] == '.') continue;
		snprintf(p, sizeof(p), "/sys/class/power_supply/%s/type", e->d_name);
		if (read_file(p, t, sizeof(t)) <= 0 || (strncmp(t, "Mains", 5) && strncmp(t, "USB", 3))) continue;
		snprintf(p, sizeof(p), "/sys/class/power_supply/%s/online", e->d_name);
		if (read_file(p, t, sizeof(t)) <= 0 || (t[0] != '0' && t[0] != '1')) continue;
		snprintf(path, sizeof(path), "%s", p);
	}
	if (d) closedir(d);
	return path;
}
int battery_now(int *c, int *charging) {
	char b[32];
	const char *d = batt_dir();
	char p[300];
	snprintf(p, sizeof(p), "%s/capacity", d);
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	*c = atoi(b);
	snprintf(p, sizeof(p), "%s/status", d);
	*charging = 0;
	if (read_file(p, b, sizeof(b)) > 0) *charging = !strncmp(b, "Charging", 8) ? 1 : !strncmp(b, "Full", 4) ? 2 : 0;
	const char *ac = ac_online();
	if (*charging && ac[0] && read_file(ac, b, sizeof(b)) > 0 && b[0] == '0') *charging = 0;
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
		screenshot_discard();
		return;
	}
	power_menu_close();
	if (!lock_showing() && !stack_has_secure()) screenshot_stage();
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
		if (!lock_showing() && !stack_has_secure()) screenshot_stage();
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
void status_setup(void) {
	header_extra_w = STATUS_W;
	header_extra_draw = header_slot;
	header_extra_tap = status_open;
	header_extra_show = NULL;
	wifi_repaint = repaint;
	if (status_sync) status_sync->on_changed(panel_changed);
	battery_now(&cap, &chg);
	light_recall();
	light_read_bg(light_changed);
	read_min = (long)(time(NULL) / 60);
}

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

static const WifiOwn *wifi_own(void) {   /* the slate's own network and its host, as they are; NULL: none */
	static WifiOwn o;
	memset(&o, 0, sizeof(o));
	if (!status_wifi_own || !status_wifi_own(&o)) return NULL;
	if (!o.who) o.who = "";
	if (!o.says) o.says = o.who;
	return &o;
}

/* ---- full-width top-edge Control Center ------------------------------------------------------------------------- */
#define BLUR_FADE 70
#define CC_PAD 22.0
#define CC_GAP 12.0
#define CC_ROW1_Y 14.0
#define CC_ROW1_H 128.0
#define CC_ROW2_Y (CC_ROW1_Y + CC_ROW1_H + 12.0)
#define CC_ROW2_H 60.0
#define PLAY_H 76.0
#define HEAD_H 82.0
#define DOTS_N 16

enum {
	HOT_P_WIFI = 1, HOT_P_BT, HOT_P_WIFI_APP, HOT_P_BT_APP, HOT_P_BATT,
	HOT_P_DOWN, HOT_P_UP, HOT_P_COOL, HOT_P_WARM,
	HOT_P_HOME, HOT_P_SHOT, HOT_P_TICKET, HOT_P_SYNC, HOT_P_DARK, HOT_P_PWR, HOT_P_SLEEP,
	HOT_P_PLAY, HOT_P_PLAYROW,
	HOT_P_DOT0 = 100, HOT_P_WDOT0 = 200, HOT_P_HEAD0 = 320
};

static char ssid[96];
static int ssid_asking, ssid_ws = -1;
static double ssid_at = -1e9;
static int p_look, p_dark = -1;

/* Proportional dot sliders (DOTS_N circles mapped to 0..max_val) */
static double dot_x0, dot_pitch, dot_cy;
static int dot_n, dot_maxv, dot_drag, dot_was, dot_moved;
static double wd_x0, wd_pitch, wd_cy;
static int wd_n, wd_maxv, dot_warm;

static void dots_use(int warm) {
	static int cur;
	if (warm == cur) return;
	double t;
	int ti;
	t = dot_x0, dot_x0 = wd_x0, wd_x0 = t;
	t = dot_pitch, dot_pitch = wd_pitch, wd_pitch = t;
	t = dot_cy, dot_cy = wd_cy, wd_cy = t;
	ti = dot_n, dot_n = wd_n, wd_n = ti;
	ti = dot_maxv, dot_maxv = wd_maxv, wd_maxv = ti;
	cur = warm;
}
static int val_to_dots(int v) {
	if (v <= 0 || dot_maxv <= 0 || dot_n <= 0) return 0;
	int k = (int)lround((double)v * dot_n / dot_maxv);
	if (k == 0 && v > 0) k = 1;
	return k > dot_n ? dot_n : k;
}
static int dots_to_val(int k) {
	if (k <= 0 || dot_n <= 0 || dot_maxv <= 0) return 0;
	if (k >= dot_n) return dot_maxv;
	int v = (int)lround((double)k * dot_maxv / dot_n);
	return v < 1 ? 1 : v > dot_maxv ? dot_maxv : v;
}
static void dots_paint(int val) {
	int kd = val_to_dots(val);
	double r = fmin(6.0, dot_pitch * 0.36);
	fill_rect(dot_x0 - 2, dot_cy - r - 2, dot_pitch * dot_n + 4, 2 * r + 4, WHITE);
	for (int k = 1; k <= dot_n; k++) {
		double dx = dot_x0 + dot_pitch * (k - 0.5);
		disc(dx, dot_cy, r, BLACK);
		if (k > kd) disc(dx, dot_cy, fmax(1.5, r - 2.0), WHITE);
	}
}
static int dot_idx_at(double x) {
	int k = (int)floor((x - dot_x0) / dot_pitch) + 1;
	return k < 0 ? 0 : k > dot_n ? dot_n : k;
}
static void dots_show(int val, int wf) {
	dots_paint(val);
	update(drect(dot_x0 - 4, dot_cy - dot_pitch, dot_pitch * dot_n + 8, 2 * dot_pitch), wf, 0);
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
static double base_h(void) { return CC_ROW2_Y + CC_ROW2_H + 16.0; }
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

/* ---- the blurred backdrop below the top-edge drawer: made before the drawer is first drawn, so that the control
 *      center comes in one change of the screen ---------------------------------------------------------------- */
#define BD 8
static unsigned char *backdrop;
static unsigned short *bd_small;
static int bd_w, bd_h, bd_state;   /* (bd_state 2: made) */
static int bd_new;                 /* … in this draw: the frame sent to the panel is the whole screen, this once */
static const unsigned char bayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
static void bd_free(void) { free(backdrop), free(bd_small), backdrop = NULL, bd_small = NULL, bd_state = 0; }
static unsigned short *bd_blocks(const unsigned char *src, size_t sstride, int inv, int *bw, int *bh) {
	int w = (W + BD - 1) / BD, h = (H + BD - 1) / BD;
	unsigned short *small = malloc(sizeof(*small) * w * h);
	unsigned char *rows = malloc((size_t)W * 2);
	unsigned short *acc = malloc(sizeof(*acc) * w);
	if (!small || !rows || !acc) { free(small), free(rows), free(acc); return NULL; }
	for (int by = 0; by < h; by++) {
		int y0 = by * BD + 2 < H ? by * BD + 2 : H - 1, y1 = by * BD + 5 < H ? by * BD + 5 : y0;
		memcpy(rows, src + (size_t)y0 * sstride, (size_t)W), memcpy(rows + W, src + (size_t)y1 * sstride, (size_t)W);
		memset(acc, 0, sizeof(*acc) * w);
		for (int x = 0; x < W; x++) acc[x >> 3] += rows[x] + rows[W + x];
		for (int bx = 0; bx < w; bx++) {
			int n = 2 * (bx * BD + BD <= W ? BD : W - bx * BD), g = n == 2 * BD ? acc[bx] >> 4 : acc[bx] / n;
			small[by * w + bx] = (unsigned short)(inv ? 255 - g : g);
		}
	}
	free(rows), free(acc);
	*bw = w, *bh = h;
	return small;
}
static int bd_sample(void) {
	bd_small = bd_blocks(fb, (size_t)stride, inv_gray, &bd_w, &bd_h);
	if (!bd_small) { bd_free(); return 0; }
	return 1;
}
static void smooth121(unsigned short *p, int n, int step) {
	int prev = p[0];
	for (int i = 0; i < n; i++) {
		int cur = p[i * step], next = p[(i + 1 < n ? i + 1 : i) * step];
		p[i * step] = (unsigned short)((prev + 2 * cur + next) >> 2);
		prev = cur;
	}
}
static void bd_spread(unsigned short *small, int bw, int bh, int fade, unsigned char *out_all, int y_from) {
	for (int y = 0; y < bh; y++) smooth121(small + y * bw, bw, 1);
	for (int x = 0; x < bw; x++) smooth121(small + x, bh, bw);
	static unsigned char lut[16][256];
	static int lut_fade = -1, lut_inv = -1;
	if (lut_fade != fade || lut_inv != inv_gray) {
		for (int t = 0; t < 16; t++)
			for (int g0 = 0; g0 < 256; g0++) {
				int g = g0 + (255 - g0) * fade / 255, v = g * 15, q = v / 255, f = v % 255;
				if (q < 15 && f * 16 > (t * 2 + 1) * 255 / 2) q++;
				lut[t][g0] = (unsigned char)(inv_gray ? 255 - q * 17 : q * 17);
			}
		lut_fade = fade, lut_inv = inv_gray;
	}
	static short xs0[2048], xs1[2048];
	static unsigned char xw[2048];
	for (int x = 0; x < W && x < 2048; x++) {
		int fx = x * 2 - (BD - 1), x0 = fx < 0 ? 0 : fx >> 4;
		xs0[x] = (short)x0, xs1[x] = (short)(x0 + 1 < bw ? x0 + 1 : x0), xw[x] = (unsigned char)(fx < 0 ? 0 : fx & 15);
	}
	unsigned short col[512];
	for (int y = y_from < 0 ? 0 : y_from; y < H; y++) {
		int fy = y * 2 - (BD - 1), y0 = fy < 0 ? 0 : fy >> 4, wy = fy < 0 ? 0 : fy & 15, y1 = y0 + 1 < bh ? y0 + 1 : y0;
		const unsigned short *r0 = small + y0 * bw, *r1 = small + y1 * bw;
		for (int i = 0; i < bw && i < 512; i++) col[i] = (unsigned short)(r0[i] * (16 - wy) + r1[i] * wy);
		unsigned char *out = out_all + (size_t)y * W;
		const unsigned char *bay = bayer4 + (y & 3) * 4;
		for (int x = 0; x < W; x++) {
			int wx = xw[x];
			out[x] = lut[bay[x & 3]][(col[xs0[x]] * (16 - wx) + col[xs1[x]] * wx) >> 8];
		}
	}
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
	bd_spread(bd_small, bd_w, bd_h, BLUR_FADE, backdrop, bd_y0);
	bd_state = 2;
	return 1;
}
unsigned char *blur_backdrop(const unsigned char *src, size_t sstride, int src_inv, int fade) {
	int bw, bh;
	unsigned short *small = bd_blocks(src, sstride, src_inv, &bw, &bh);
	unsigned char *out = small ? malloc((size_t)W * H) : NULL;
	if (out) bd_spread(small, bw, bh, fade, out, 0);
	free(small);
	return out;
}
static void backdrop_put(int from_base) {
	int y0 = from_base || bd_foot() < bd_y0 ? bd_y0 : bd_foot();
	for (int y = y0; y < H; y++) memcpy(fb + (size_t)y * stride, backdrop + (size_t)y * W, W);
	draw_rgb_clear_rect((Rect){0, y0, W, H - y0});
}
static Rect c_area(void) {
	double h = p_h();
	if (bd_new) { bd_new = 0; return (Rect){0, 0, W, H}; }   /* (the drawer and what is blurred under it, together) */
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
	ssid_asking = 0;
	char n[96];
	snprintf(n, sizeof(n), "%s", out ? out : "");
	n[strcspn(n, "\n")] = 0;
	if (!n[0] || !strcmp(n, ssid)) return;
	snprintf(ssid, sizeof(ssid), "%s", n);
	if (top() == &status_screen) redraw_overlay();
}
static void ssid_ask(void) {
	if (ssid_asking) return;
	ssid_at = now_ms();
	if (netd_active()) {
		char n[96] = "";
		if (netd_status(NULL, NULL, 0, NULL, n, sizeof(n), NULL, 0) == 0) {
			got_ssid(0, n, NULL);
			return;
		}
	}
	ssid_asking = spawn("wpa_cli -i wlan0 status 2>/dev/null | sed -n 's/^ssid=//p'", got_ssid, NULL) >= 0;
}

static void chevron(double x, double cy) {
	line(x - 5, cy - 9, x + 4, cy, 3.0, DARK);
	line(x + 4, cy, x - 5, cy + 9, 3.0, DARK);
}
static void radio_card(int is_bt, double x, double y, double w, double h, int on, const char *name, const char *state,
		       int hot_sw, int hot_app) {
	round_frame(x, y, w, h, 18, 2, LIGHT);
	double r = 24.0, cx = x + 16.0 + r, cy = y + 14.0 + r;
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
	hot_shape(hot_sw, x + 4, y + 4, 2 * r + 24, 2 * r + 18, cx - r, cy - r, 2 * r, 2 * r, r);
	chevron(x + w - 20, cy);
	char st[64];
	snprintf(st, sizeof(st), "%s", state);
	fit_text(st, sizeof(st), SANS, 8.5, w - 28);
	text_box(SEMI, 10.5, x + 16, y + 68, w - 28, 30, LEFT, BLACK, name);
	text_box(SANS, 8.5, x + 16, y + 96, w - 28, 24, LEFT, DARK, st);
	hot(hot_app, x + 2 * r + 28, y + 4, w - (2 * r + 32), 2 * r + 18, 14);
	hot(hot_app, x + 4, y + 66, w - 8, h - 70, 14);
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

static void c_draw(void) {
	p_look = look_now();
	double h = p_h();
	int shrank = drawn_h > h + 0.5;
	area_h = drawn_h > h ? drawn_h : h;
	drawn_h = h;
	if (bd_state == 0 && bd_sample()) {
		if (bd_make()) backdrop_put(0), bd_new = 1;
	} else if (bd_state == 2) backdrop_put(shrank);

	/* Full-width top-edge panel */
	fill_rect(0, 0, DW, h, WHITE);
	fill_rect(0, h - 3.5, DW, 3.5, BLACK);

	double inner = DW - 2 * CC_PAD;
	double lw_card = floor(inner * 0.41);
	double cw = (inner - lw_card - 3 * CC_GAP) / 3.0;

	/* 1. Light card (Brightness + Warmth) */
	double lx0 = CC_PAD, ly0 = CC_ROW1_Y;
	round_frame(lx0, ly0, lw_card, CC_ROW1_H, 18, 2, LIGHT);
	int lv = light_level(), lm = light_max() > 0 ? light_max() : 24;
	int wlv = warmth_level(), wmx = warmth_max() > 0 ? warmth_max() : 10;
	double lb = 38.0, mx0 = lx0 + 14.0, ux = lx0 + lw_card - 14.0 - lb;
	double cy1 = wlv >= 0 ? (ly0 + 36.0) : (ly0 + CC_ROW1_H / 2.0);
	round_frame(mx0, cy1 - lb / 2, lb, lb, lb / 2, 2.2, lv > 0 ? BLACK : LIGHT);
	icon_moon(mx0 + lb / 2 - 1.5, cy1 + 1.5, lb * 0.25, lv > 0 ? BLACK : LIGHT, WHITE);
	hot_shape(HOT_P_DOWN, mx0 - 6, cy1 - lb / 2 - 6, lb + 12, lb + 12, mx0, cy1 - lb / 2, lb, lb, lb / 2);
	round_frame(ux, cy1 - lb / 2, lb, lb, lb / 2, 2.2, lv < lm ? BLACK : LIGHT);
	icon_sun(ux + lb / 2, cy1, lb * 0.68, lv < lm ? BLACK : LIGHT);
	hot_shape(HOT_P_UP, ux - 6, cy1 - lb / 2 - 6, lb + 12, lb + 12, ux, cy1 - lb / 2, lb, lb, lb / 2);
	dot_x0 = mx0 + lb + 10.0, dot_n = lm < DOTS_N ? lm : DOTS_N, dot_maxv = lm;
	dot_cy = cy1, dot_pitch = (ux - 10.0 - dot_x0) / dot_n;
	dots_paint(lv);
	for (int k = 1; k <= dot_n; k++)
		hot_plain(HOT_P_DOT0 + k, dot_x0 + dot_pitch * (k - 1), cy1 - lb / 2 - 6, dot_pitch, lb + 12);
	if (wlv >= 0) {
		double wy = ly0 + 94.0, wb = fmax(text_w(SEMI, 7.8, "Warm"), text_w(SEMI, 7.8, "Cool")) + 10.0;
		double wmx0 = lx0 + 8.0, wux = lx0 + lw_card - 8.0 - wb;
		int ref = warmth_is_ref();
		text_box(SEMI, 7.8, wmx0, wy - 18, wb, 36, CENTRE, (wlv > 0 || ref) ? BLACK : LIGHT, ref ? "Ref" : "Cool");
		hot_shape(HOT_P_COOL, wmx0 - 4, wy - 20, wb + 8, 40, wmx0, wy - 16, wb, 32, 16);
		text_box(SEMI, 7.8, wux, wy - 18, wb, 36, CENTRE, wlv < wmx ? BLACK : LIGHT, "Warm");
		hot_shape(HOT_P_WARM, wux - 4, wy - 20, wb + 8, 40, wux, wy - 16, wb, 32, 16);
		dots_use(1);
		dot_x0 = wmx0 + wb + 4.0, dot_n = wmx < DOTS_N ? wmx : DOTS_N, dot_maxv = wmx;
		dot_cy = wy, dot_pitch = (wux - 4.0 - dot_x0) / dot_n;
		dots_paint(wlv);
		for (int k = 1; k <= dot_n; k++)
			hot_plain(HOT_P_WDOT0 + k, dot_x0 + dot_pitch * (k - 1), wy - 20, dot_pitch, 40);
		dots_use(0);
	}

	/* 2. BLE / Bluetooth card */
	char st[120];
	double bx0 = lx0 + lw_card + CC_GAP;
	int b = bt_state(), bn = bt_connected_count();
	const char *bh = bt_mode_held();
	snprintf(st, sizeof(st), "%s", bn >= 2 ? "2 headsets" : b == 2 ? (bt_name()[0] ? bt_name() : "Connected") :
		 b == 1 ? (bt_linked() ? "Connected" : "On") : b == 3 ? "Turning on\xe2\x80\xa6" :
		 b == 4 ? "Turning off\xe2\x80\xa6" : b == 0 ? "Off" : "\xe2\x80\xa6");
	if (bh) snprintf(st, sizeof(st), "%s", bh);
	radio_card(1, bx0, ly0, cw, CC_ROW1_H, bh || b >= 3 || b < 0 ? -1 : b > 0, "Bluetooth", st, HOT_P_BT, HOT_P_BT_APP);

	/* 3. Wi-Fi card */
	double wx0 = bx0 + cw + CC_GAP;
	int ws = wifi_state();
	const char *wh = wifi_mode_held();
	const WifiOwn *own = wifi_own();
	if (wh) snprintf(st, sizeof(st), "%s", wh);
	else if (own) snprintf(st, sizeof(st), "%s", own->says);
	else if (ws == 2) snprintf(st, sizeof(st), "%s", ssid[0] ? ssid : "Connecting\xe2\x80\xa6");
	else snprintf(st, sizeof(st), "%s", ws == 3 ? "No internet" : ws == 1 ? (wifi_connecting() ? "Connecting\xe2\x80\xa6" : "Not connected") : "Off");
	radio_card(0, wx0, ly0, cw, CC_ROW1_H, wh ? -1 : own ? 1 : ws > 0, "Wi-Fi", st, HOT_P_WIFI, HOT_P_WIFI_APP);

	/* 4. Battery card */
	double ax0 = wx0 + cw + CC_GAP;
	round_frame(ax0, ly0, cw, CC_ROW1_H, 18, 2, LIGHT);
	draw_battery_icon(ax0 + 38.0, ly0 + 38.0, 42.0, 20.0, cap, chg);
	chevron(ax0 + cw - 20.0, ly0 + 38.0);
	char bt_t[32], bt_sub[64];
	batt_lines(bt_t, sizeof(bt_t), bt_sub, sizeof(bt_sub));
	fit_text(bt_sub, sizeof(bt_sub), SANS, 8.5, cw - 28);
	text_box(BOLD, 12.5, ax0 + 16, ly0 + 66, cw - 28, 32, LEFT, BLACK, cap < 0 ? "\xe2\x80\x94" : bt_t);
	text_box(SANS, 8.5, ax0 + 16, ly0 + 96, cw - 28, 24, LEFT, DARK, bt_sub);
	hot(HOT_P_BATT, ax0, ly0, cw, CC_ROW1_H, 18);

	/* Row 2: Action & Power Strip (Home · Screenshot · Ticket · Sync · Dark mode · ⏻ · Sleep) */
	double ay = CC_ROW2_Y, ah = CC_ROW2_H, g2 = 10.0;
	int locked = lock_showing(), sec = stack_has_secure();
	if (!locked && !sec) {
		double avail = inner - 6 * g2;
		double w_home = floor(avail * 0.10);
		double w_shot = floor(avail * 0.20);
		double w_tick = floor(avail * 0.11);
		double w_sync = floor(avail * 0.10);
		double w_dark = floor(avail * 0.195);
		double w_pwr  = 72.0;
		double w_slp  = avail - w_home - w_shot - w_tick - w_sync - w_dark - w_pwr;
		double cx = CC_PAD;
		int at_home = owner == &apps_screen;
		round_frame(cx, ay, w_home, ah, ah / 2, 2.5, at_home ? LIGHT : BLACK);
		text_box(SEMI, 10, cx, ay, w_home, ah, CENTRE, at_home ? GRAY : BLACK, "Home");
		if (!at_home) hot(HOT_P_HOME, cx, ay, w_home, ah, ah / 2);
		cx += w_home + g2;

		small_button(HOT_P_SHOT, cx, ay, w_shot, ah, "Screenshot", 0);
		cx += w_shot + g2;

		small_button(HOT_P_TICKET, cx, ay, w_tick, ah, "Ticket", 0);
		cx += w_tick + g2;

		/* Sync: everything, for every app, when the owner taps it (statusrow.c); black while it runs */
		int syncing = status_sync && status_sync->busy();
		small_button(HOT_P_SYNC, cx, ay, w_sync, ah, "Sync", syncing);   /* (its place is one short word wide) */
		cx += w_sync + g2;

		small_button(HOT_P_DARK, cx, ay, w_dark, ah, "Dark mode", p_dark == 1);
		cx += w_dark + g2;

		round_rect(cx, ay, w_pwr, ah, ah / 2, WHITE);
		round_frame(cx, ay, w_pwr, ah, ah / 2, 2.5, BLACK);
		icon_startup(cx + w_pwr / 2, ay + ah / 2, 42.0, BLACK);
		hot(HOT_P_PWR, cx, ay, w_pwr, ah, ah / 2);
		cx += w_pwr + g2;

		small_button(HOT_P_SLEEP, cx, ay, w_slp, ah, "Sleep", 1);
	} else {
		double avail = inner - 2 * g2;
		double w_dark = floor(avail * 0.34), w_pwr = 80.0, w_slp = avail - w_dark - w_pwr;
		double cx = CC_PAD;
		small_button(HOT_P_DARK, cx, ay, w_dark, ah, "Dark mode", p_dark == 1);
		cx += w_dark + g2;
		round_rect(cx, ay, w_pwr, ah, ah / 2, WHITE);
		round_frame(cx, ay, w_pwr, ah, ah / 2, 2.5, BLACK);
		icon_startup(cx + w_pwr / 2, ay + ah / 2, 42.0, BLACK);
		hot(HOT_P_PWR, cx, ay, w_pwr, ah, ah / 2);
		cx += w_pwr + g2;
		small_button(HOT_P_SLEEP, cx, ay, w_slp, ah, "Sleep", 1);
	}

	/* Optional Row 3: Now Playing & Headset controls when Bluetooth audio is connected */
	double ey = CC_ROW2_Y + CC_ROW2_H + 14.0;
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
		status_head.draw(CC_PAD, ey, inner, head_h() - 4, HOT_P_HEAD0);
	}
}

static void c_enter(void) {
	bd_free();
	drawn_h = 0, area_h = 0, bd_y0 = 0, bd_new = 0;
	status_screen.tick_ms = 200;   /* (what it shows is looked at this often while it is open: a headset come or gone, the light) */
	if (p_dark < 0 || !panel_inverted) p_dark = ui_dark_get();
	else p_dark = panel_inverted() ? 1 : 0;
	light_read_bg(light_changed);
	warmth_read();
	bt_tick(0);
	ssid_ws = wifi_state();
	if (ssid_ws != 2) ssid[0] = 0;
	if (ssid_ws != 0) ssid_ask();
}
static void open_app(Screen *s) { pop(); screenshot_discard(); push(s); }
/* The Wi-Fi tile's switch while the slate hosts a network of its own and the host has no screen to go to: off would
 * take the network from under its host, so it is asked first, and End ends it as the host does */
static void own_end_yes(void *ctx) {
	(void)ctx;
	const WifiOwn *o = wifi_own();   /* (as it is when End is tapped: one that went meanwhile, a sleep, is not ended twice) */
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
	if (e->type == EV_KEY) { pop(); screenshot_discard(); return; }
	if (e->type == EV_SWIPE && e->dir == 'u') { pop(); screenshot_discard(); return; }
	play_fresh();
	if (e->type == EV_DOWN) {
		int h = e->hot;
		dot_warm = h > HOT_P_WDOT0 && h <= HOT_P_WDOT0 + DOTS_N;
		dot_drag = dot_warm || (h > HOT_P_DOT0 && h <= HOT_P_DOT0 + DOTS_N), dot_moved = 0;
		dots_use(dot_warm);
		dot_was = val_to_dots(dot_warm ? warmth_level() : light_level());
		if (dot_drag) {
			int v = dots_to_val(dot_idx_at(e->x0));
			if (dot_warm) warmth_set(v);
			else light_set(v);
			dots_show(v, WF_DU);
		}
		dots_use(0);
		return;
	}
	if (e->type == EV_MOVE && dot_drag) {
		dots_use(dot_warm);
		int v = dots_to_val(dot_idx_at(e->x)), was = dot_warm ? warmth_level() : light_level();
		if (fabs(e->x - e->x0) > 12) dot_moved = 1;
		if (v != was) {
			if (dot_warm) warmth_set(v);
			else light_set(v);
			dots_show(v, WF_DU);
		}
		dots_use(0);
		return;
	}
	if (e->type == EV_UP && dot_drag) {
		dot_drag = 0;
		dots_use(dot_warm);
		int k = dot_moved ? dot_idx_at(e->x) : dot_idx_at(e->x0);
		if (!dot_moved && k == 1 && dot_was == 1) k = 0;
		int v = dots_to_val(k);
		if (dot_warm) warmth_set(v);
		else light_set(v);
		dots_show(v, WF_GL16);
		dots_use(0);
		redraw_overlay();
		return;
	}
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h > HOT_P_DOT0 && h <= HOT_P_WDOT0 + DOTS_N) return;
	if (h == HOT_P_COOL || h == HOT_P_WARM) { warmth_set(h == HOT_P_WARM ? warmth_max() : 0), redraw_overlay(); return; }
	if (h == HOT_P_DOWN || h == HOT_P_UP) { light_set(h == HOT_P_UP ? light_max() : 0), redraw_overlay(); return; }
	if ((h == HOT_P_WIFI && wifi_mode_held()) || (h == HOT_P_BT && bt_mode_held())) {
		open_app(&bluetooth_screen);
		return;
	}
	const WifiOwn *own = h == HOT_P_WIFI || h == HOT_P_WIFI_APP ? wifi_own() : NULL;
	if (own && own->screen) {
		pop();
		screenshot_discard();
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
	} else if (h == HOT_P_HOME) {
		pop();
		screenshot_discard();
		power_go_home();
		return;
	} else if (h == HOT_P_SHOT && !lock_showing() && !stack_has_secure()) {
		int ok = screenshot_take();
		pop();
		if (ok == 0) push(&screenshot_screen);
		return;
	} else if (h == HOT_P_TICKET && !lock_showing() && !stack_has_secure()) {
		screenshot_discard();
		tickets_from_panel();
		return;
	} else if (h == HOT_P_PWR) {
		push(&power_opts_screen);
		return;
	} else if (h == HOT_P_SLEEP) {
		pop();
		screenshot_discard();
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
		screenshot_discard();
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
		screenshot_discard();
		return;
	} else {
		return;   /* tap on whitespace inside the panel: stay open */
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
