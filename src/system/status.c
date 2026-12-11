/*
 * status.c — header status indicator box (top right of every screen) and the control center overlay.
 *
 * Status box (STATUS_W): Wi-Fi, Bluetooth (with dots when linked), battery, SSH, and front-light bar.
 * Control center (status_screen, top overlay over blurred backdrop): front light (+ warmth where supported),
 * radio tiles (Bluetooth · Wi-Fi · Boondocking/SSH), Battery · Sync · Tickets, Today · To-do · Dream catcher,
 * headset battery/volume row, and last-played media row.
 */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "icons.h"
#include "rossini.h"

/* the Wi-Fi row's ›: app_wifi.c's screen; the CyberSlate's own (app_wifinets.c, 2026-11-14: saved networks to join and
 * forget) set by cyberslate.c's prog_init */
Screen *wifi_app_screen = &wifi_screen;

static int cap = -1, chg;          /* the level shown; 1 charging, 2 full */
static long read_min;   /* the wall-clock minute (epoch / 60) of the last read */
static double lx, ly, lw, lh;      /* where the slot was last drawn, and on which screen */
static Screen *owner;

/* the charger's own "online" (a power_supply of type Mains or USB: the Basic's bd71827_ac), found once; "" none. It
 * drops the moment the cable comes out, so a stale "Charging" from the gauge isn't believed (2026-11-15, the user: "it
 * still says charging - it needs to be responsive to that") */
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
		snprintf(p, sizeof(p), "/sys/class/power_supply/%s/online", e->d_name);   /* (an online that says 0 or 1: the
			Basic's max20342_moisture is "USB_WET" with an empty one) */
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
	if (*charging && ac[0] && read_file(ac, b, sizeof(b)) > 0 && b[0] == '0') *charging = 0;   /* (unplugged) */
	return 1;
}
/* the battery, centred at CX, CY, W wide (the nub outside), H high */
void draw_battery_icon(double cx, double cy, double w, double h, int level, int charging) {
	double x = cx - w / 2 - 2, y = cy - h / 2, t = h > 18 ? 2.6 : 2.2, nub = h * 0.18 + 1;
	round_frame(x, y, w, h, 3.5, t, BLACK);
	fill_rect(x + w + 1, cy - h * 0.22, nub, h * 0.44, BLACK);
	double ix = x + t + 1.5, iy = y + t + 1.5, iw = w - 2 * t - 3, ih = h - 2 * t - 3;
	int lv = level < 0 ? 0 : level > 100 ? 100 : level;
	double fw = iw * lv / 100.0;
	if (lv > 0 && fw < 2) fw = 2;
	if (fw > 0) fill_rect(ix, iy, fw, ih, lv <= 10 && !charging ? GRAY : BLACK);
	if (!charging) return;
	double s = ih * 0.95, bx = cx - 2, by = cy;
	double bolt[] = {bx + s * 0.12, by - s * 0.62, bx - s * 0.42, by + s * 0.08, bx - s * 0.02, by + s * 0.08,
			 bx - s * 0.12, by + s * 0.62, bx + s * 0.42, by - s * 0.08, bx + s * 0.02, by - s * 0.08};
	Rect old = current_clip(), fill = drect(ix, iy, fw, ih), rest = drect(ix + fw, iy, iw - fw, ih);
	set_clip(fill), polygon(bolt, 6, WHITE);
	set_clip(rest), polygon(bolt, 6, BLACK);
	set_clip(old);
}
/* the slot (2026-11-13, the user: "(wifi)(bluetooth) || (battery)(SSH) || <- backlight vertical indicator with moon
 * for off"): Wi-Fi's arcs over the battery; Bluetooth's rune over SSH's key (black on, grey off, light grey turning on
 * or off; connected: a dot each side); at the right a thin bar, the light's level filled from the bottom, under
 * light.c's light_icon (a sun whose rays light up with the level; off: a moon) */
static int ssh_on(void);
/* CONNECTED, for the rune's dots and the tile's word: btfd's BTstate 2, or a headset our own stack has for calls
 * (status_bt_linked, the CyberSlate's: headset.c). btfd counts the music's link alone, and ends that one itself after
 * 20 minutes with nothing playing (its power save), while Hands-Free stays: the headset still records and its button
 * works, and the header said "on, nothing connected" (2026-12-03, the user: "it doesn't always update to the connected
 * icon"; twelve such stretches in three days' logs, each from 20 min after a connect or after the last sound) */
int (*status_bt_linked)(void);   /* (rossini.h) */
static int bt_linked(void) {
	int b = bt_state();
	return b == 2 || (b == 1 && status_bt_linked && status_bt_linked());
}
static int slot_look(void) { return bt_look() * 7 + bt_linked() * 5 + ssh_on() * 3 + light_level() * 1009; }
static int slot_shown = -1;
/* its box (the user, 2026-11-13: "a rounded rect box around the control center icons so it looks more like a button -
 * the more cyberpunk we can make it look the better"): a black frame just outside the icons, a hard shadow down and
 * right (the cards' card_frame look), and a notch: a short thick stroke on the top edge at the left, a tab's mark */
/* (the user, again: "the rect should be much larger - it's super crampt": STATUS_W 104 → 150, the box out to the
 * header's height, the icons at their size with room round them) */
#define SLOT_SH 4.0   /* the shadow's offset */
static void slot_box(double x, double y, double w, double h) {   /* (X, Y, W, H: the box with its shadow) */
	double r = 18, bw = w - SLOT_SH, bh = h - SLOT_SH;   /* (the tap highlight's radius) */
	fill_rect(x, y - 1, w, h + 1, WHITE);   /* (from the notch's row: drawn over itself, it darkened at each repaint) */
	round_rect(x + SLOT_SH, y + SLOT_SH, bw, bh, r, BLACK);   /* (the shadow) */
	round_rect(x, y, bw, bh, r, WHITE);
	round_frame(x, y, bw, bh, r, 2.5, BLACK);
	fill_rect(x + r + 4, y - 1, 30, 5, BLACK);   /* (the notch) */
}
static void draw_slot(double x, double y, double w, double h) {
	/* (the box: the header's height, and out to the screen's right edge, as the tap's highlight is: the user, "Push it
	 * all the way to the right edge... the same shape and size as the inversion highlight … Give more space between
	 * icons"; its shadow under it only, the right one off the screen) */
	double X = x, Y = y - 4, W = DW - 3 - X + SLOT_SH, H = h + 8 > HEADER_H - 6 - Y ? HEADER_H - 6 - Y : h + 8;
	slot_box(X, Y, W, H);
	x = X + 20, y = Y + 7, w = W - SLOT_SH - 40, h = H - SLOT_SH - 14;   /* (the icons: spread across it) */
	slot_shown = slot_look();
	if (cap < 0 && !battery_now(&cap, &chg)) cap = -2;
	double bw = 7, bx = x + w - bw, a = x + 20, b = x + 44 + (bx - 14 - x - 44) / 2, low = y + h - 9;
	/* the CyberSlate (status_bt_first; the user, 2026-11-15: "Switch locations for the wifi and bluetooth. bluetooth
	 * with battery below it, wifi with ssh below it, brightness"): Bluetooth over the battery, Wi-Fi over SSH, as the
	 * control center's tiles go. Bitchit: Wi-Fi over the battery, Bluetooth over SSH */
	double wx = status_bt_first ? b : a, btx = status_bt_first ? a : b;
	wifi_arcs(wx - 22, y - 6, 44, 44);
	if (cap > -2) draw_battery_icon(a, low, 30, 14, cap, chg);
	int bt = bt_state();
	int g = bt == 1 || bt == 2 ? BLACK : bt == 3 || bt == 4 ? LIGHT : GRAY;
	icon_bluetooth(btx, y + 14, 32, g);
	if (bt_linked()) disc(btx - 12, y + 14, 2.4, BLACK), disc(btx + 12, y + 14, 2.4, BLACK);
	if (ssh_on()) icon_ssh(b - 2, low, 38, BLACK);   /* (off: not there at all; the user, 2026-11-13: "should not be greyed") */
	double ly0 = y + 23, ly1 = y + h, mx = light_max() > 0 ? light_max() : 1, f = light_level() / mx;
	light_icon(bx + bw / 2, y + 9, 23);
	round_frame(bx, ly0, bw, ly1 - ly0, bw / 2, 1.5, GRAY);
	if (f > 0) round_rect(bx, ly1 - (ly1 - ly0) * (f > 1 ? 1 : f), bw, (ly1 - ly0) * (f > 1 ? 1 : f), bw / 2, BLACK);
}
static void header_slot(double x, double y, double w, double h) {
	lx = x, ly = y, lw = w, lh = h, owner = top_drawn();
	draw_slot(x, y, w, h);
}
void status_slot(double x, double y, double w, double h) { header_slot(x, y, w, h); }
static void repaint(void) {   /* the slot alone, if the screen in front has it */
	if (lw <= 0 || owner != top() || redraw_pending()) return;
	draw_slot(lx, ly, lw, lh);
	update(drect(lx, ly - 4, DW - lx, HEADER_H - 2 - ly), WF_GL16, 0);   /* (its box: the header's height, to the edge) */
}
void status_open(void) {
	if (top() == &status_screen) pop();
	else { power_menu_close(); push(&status_screen); logm("status: the panel opened"); }
}
static int open_soon;
void status_open_soon(void) { open_soon = 1; }
static void light_changed(void) {   /* (light_read_bg's answer differs from what's drawn: the slot, and the panel if it's up) */
	repaint();
	if (top() == &status_screen) redraw_overlay();
}
void status_slot_now(void) {   /* (rossini.h) a radio's or the headset's change was just told: the slot now, not at the next second */
	if (rossini_awake() && slot_shown >= 0 && slot_look() != slot_shown) repaint();
}
void status_tick(void) {   /* once a second: the battery every 2 s, the light on the minute */
	if (open_soon && lw > 0 && !redraw_pending() && top() != &status_screen) open_soon = 0, push(&status_screen);
	if (slot_shown >= 0 && slot_look() != slot_shown) repaint();   /* (Bluetooth, SSH or the light changed: the slot) */
	long m = (long)(time(NULL) / 60);   /* (on the minute: with the clock's turn, not 30 s off it) */
	if (m != read_min) read_min = m, light_read_bg(light_changed);   /* (the slot's light bar: a change made outside the panel, e.g.
							* Amazon's, shows within the minute) */
	static time_t batt_at;   /* (every 2 s since 2026-11-15, a minute before: a cable pulled showed "Charging" for up to
				  * a minute; two small sysfs reads) */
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
	header_extra_show = NULL;   /* (every header: the battery) */
	wifi_repaint = repaint;
	if (status_sync) status_sync->on_changed(panel_changed);
	battery_now(&cap, &chg);
	light_recall();   /* (as last known: drawn at once; powerd's own answer follows, and repaints if it differs) */
	light_read_bg(light_changed);
	read_min = (long)(time(NULL) / 60);
}

/* ---- the panel ---------------------------------------------------------------------------------------------- */
#define P_SH 8.0  /* its hard shadow, down and right (the slot box's look) */
#define PX 6.0    /* nearer the edges (the user, 2026-11-13: "push the open control panel even more slightly towards the top
		     and left and right edges so it fills up the screen more. Perhaps make it pop a little more"; 20 and 14 before) */
#define PW (DW - 2 * PX - P_SH + 4)
#define PY 6.0    /* at the top, over the header (the user, 2026-11-10; under the slot before) */
#define BLUR_FADE 70    /* what's behind: slightly blurred (backdrop_make) and washed toward white */
#define LIGHT_Y (PY + 10)   /* the light at the top (2026-11-13; under the tiles before) */
#define LIGHT_H 96.0
#define WARM_H (warm_lv >= 0 ? 84.0 : 0)   /* the warmth row, where there is warmth */
#define TILE_Y (LIGHT_Y + LIGHT_H + WARM_H + 4)
#define TILE_H 176.0
#define TILE_GAP 14.0
#define TILE_W ((PW - 36 - 2 * TILE_GAP) / 3)
#define BTN_Y (TILE_Y + TILE_H + TILE_GAP)   /* Vibe code | Dream catcher */
#define BTN_H 84.0
#define ROW_H 96.0   /* (sync) | Battery */
#define PLAY_H 96.0  /* the play row (status_play) */
#define LB 64.0           /* the moon and sun buttons */
#define DOTS_MAX 30
enum { HOT_P_WIFI = 1, HOT_P_BT, HOT_P_SSH, HOT_P_WIFI_APP, HOT_P_BT_APP, HOT_P_SSH_APP, HOT_P_DOWN, HOT_P_UP, HOT_P_DARK,
       HOT_P_BATT, HOT_P_SYNC, HOT_P_THIRD, HOT_P_WIDE, HOT_P_PLAY, HOT_P_PLAYROW, HOT_P_COOL, HOT_P_WARM, HOT_P_DOT0 = 100,
       HOT_P_WDOT0 = 200, HOT_P_R2_0 = 300, HOT_P_BESIDE = 310, HOT_P_MODE, HOT_P_MODE_APP, HOT_P_HEAD0 = 320 };
StatusMode status_mode;   /* (rossini.h) */
/* the warmth (the Oasis 3): powerd's currentAmberLevel, -1 where there is none (asked once a process: the Basic has none) */
static int warm_lv = -2, warm_mx = 24;
static void warm_read(void) {
	if (warm_lv == -1) return;
	warm_lv = lipc_get_int("com.lab126.powerd", "currentAmberLevel", -1);
}
static void warm_set(int n) {
	warm_lv = n < 0 ? 0 : n > warm_mx ? warm_mx : n;
	char v[16];
	snprintf(v, sizeof(v), "%d", warm_lv);
	lipc_set_bg("com.lab126.powerd", "currentAmberLevel", v);
}
/* the network's name, kept from the last opening (shown at once, asked again at each), asked again when Wi-Fi comes
 * up while the panel is open and every 3 s while connected with none known. Connected, the tile says only the name
 * (the user, 2026-11-28: "if it's on and connected it should always just show the network name"); with none known
 * yet it says Connecting… */
static char ssid[96];
static int ssid_asking, ssid_ws = -1;
static double ssid_at = -1e9;
static int p_look, p_dark = -1, ssh_busy;   /* ssh_busy: 1 starting, 2 stopping */
static double wifi_ask_at;                  /* the "Tap again" for Wi-Fi off with Bluetooth on */
static int ssh_on(void) {
	char b[32];
	return read_file("/var/run/kssh.pid", b, sizeof(b)) > 0 && kill(atoi(b), 0) == 0;
}
/* the light's circles, a level each, filled up to it; a finger along them sets the level under it (the user,
 * 2026-11-13: "scrolling along the brightness … should adjust the brightness under my finger") */
static double dot_x0, dot_pitch, dot_cy;
static int dot_n, dot_drag, dot_was, dot_moved;   /* a drag on them; the level as it began; it moved */
static double wd_x0, wd_pitch, wd_cy;   /* the warmth's circles, drawn by the same code (dots_use picks which) */
static int wd_n, dot_warm;              /* dot_drag is on the warmth's */
static void dots_use(int warm) {   /* (swaps the light's and the warmth's geometry in and out) */
	static int cur;
	if (warm == cur) return;
	double t;
	int ti;
	t = dot_x0, dot_x0 = wd_x0, wd_x0 = t;
	t = dot_pitch, dot_pitch = wd_pitch, wd_pitch = t;
	t = dot_cy, dot_cy = wd_cy, wd_cy = t;
	ti = dot_n, dot_n = wd_n, wd_n = ti;
	cur = warm;
}
static void dots_paint(int lv) {
	double r = dot_pitch * 0.36;
	fill_rect(dot_x0, dot_cy - r - 2, dot_pitch * dot_n, 2 * r + 4, WHITE);
	for (int k = 1; k <= dot_n; k++) {
		double dx = dot_x0 + dot_pitch * (k - 0.5);
		disc(dx, dot_cy, r, BLACK);
		if (k > lv) disc(dx, dot_cy, r - 2, WHITE);
	}
}
static int dot_level(double x) {   /* the level under X: left of the first circle 0, right of the last the top */
	int k = (int)floor((x - dot_x0) / dot_pitch) + 1;
	return k < 0 ? 0 : k > dot_n ? dot_n : k;
}
static void dots_show(int lv, int wf) {   /* just the circles, now (DU while the finger moves) */
	dots_paint(lv);
	update(drect(dot_x0 - 4, dot_cy - dot_pitch, dot_pitch * dot_n + 8, 2 * dot_pitch), wf, 0);
}
/* (rossini.h) what the program shows (docs/plan-bitchit-split.md step 4; `#ifdef CHIT` until then): the Sync row
 * (status_sync, NULL none) is the CyberSlate's, and so are its buttons (status_btn_*); Bitchit has no Sync (the user,
 * 2026-11-13: "remove the sync line") and blanks the screen behind instead of the blur, which "causes massive ghosting
 * on this old device" */
const StatusSync *status_sync;   /* (cyberslate.c: statusrow.c's) */
int status_blank;
StatusBtn status_btn_third, status_btn_wide;   /* (rossini.h; name NULL: none) */
StatusBtn status_row2[3];   /* (rossini.h; the second row's: name NULL none) */
double status_row2_share[3];   /* (rossini.h) their widths' shares (all 0: equal) */
int status_bt_first;        /* (rossini.h) the tiles Bluetooth · Wi-Fi · SSH (the CyberSlate, 2026-11-15) */
/* (rossini.h) the Kindle's Wi-Fi is its own network just now (the CyberSlate's Piggyback): what the tile says of it
 * (*SAYS) and the screen its taps open; NULL: no. Without it the tile said "Connecting…" all the while (the user,
 * 2026-12-02), and a tap on its switch turned the radio off under the phone */
Screen *(*status_wifi_own)(const char **says);
static Screen *wifi_own(const char **says) {
	static const char *none = "";
	if (says) *says = none;
	return status_wifi_own ? status_wifi_own(says ? says : &none) : NULL;
}
int status_batt_first;      /* (rossini.h) (sync) | Battery right under the tiles, the buttons under it (the CyberSlate) */
StatusBtn status_beside_batt;   /* (rossini.h) a third beside (sync) | Battery, under SSH (the CyberSlate: Vibe code) */
StatusPlay status_play;   /* (rossini.h; state NULL: no play row) */
StatusHead status_head;   /* (rossini.h; shown NULL: no headset row) */
#define HEAD_H 96.0
static int head_shown(void) { return status_head.shown && status_head.shown(); }
static double head_h(void) {
	if (!head_shown()) return 0;
	double h = status_head.height ? status_head.height() : HEAD_H;
	return h > 0 ? h : HEAD_H;
}
static int has_btns(void) { return status_btn_third.name || status_btn_wide.name; }
static int has_row2(void) { return status_row2[0].name || status_row2[1].name || status_row2[2].name; }
static int play_shown(void);
/* where the rows are (top to bottom): the buttons (status_btn_*), the second row, (sync) | Battery, the play row; with
 * status_batt_first (the CyberSlate, 2026-11-15) (sync) | Battery first, under the tiles */
enum { L_BTN, L_ROW2, L_BATT, L_HEAD, L_PLAY, L_END };
static double lay(int k) {
	double btn, row2, batt, play, head;
	if (!status_batt_first) {
		btn = BTN_Y, row2 = btn + (has_btns() ? BTN_H + 8 : 0);
		batt = !has_btns() && !has_row2() ? BTN_Y - TILE_GAP + 8 : row2 + (has_row2() ? BTN_H + 8 : 0);
		play = batt + ROW_H + 4;
	} else {
		batt = BTN_Y - TILE_GAP + 8;
		btn = batt + ROW_H + 4, row2 = btn + (has_btns() ? BTN_H + 8 : 0);
		play = row2 + (has_row2() ? BTN_H + 8 : 0) + 4;
	}
	head = play;   /* (the headset's row over the play row) */
	if (head_shown()) play += head_h() + 4;
	double end = play - 4 + (play_shown() ? PLAY_H + 4 : 0) + 8;
	return k == L_BTN ? btn : k == L_ROW2 ? row2 : k == L_BATT ? batt : k == L_HEAD ? head : k == L_PLAY ? play : end;
}
/* status_play.state, asked once for a draw's many questions (it reads config/lastplay: 8–10 times a draw until
 * 2026-11-15): its answer kept 250 ms, and dropped at every tap on the panel (play_fresh) */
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
static int play_shown(void) {   /* the row: only with something to play (the user, 2026-11-13: "if nothing playing we can hide that row") */
	char t[300], s[300];
	return play_state(t, sizeof(t), s, sizeof(s)) != 0;
}
static double p_h(void) { return lay(L_END) - PY; }
static int play_look(void) {   /* (the row's state and title, for look_now) */
	if (!status_play.state) return 0;
	char t[300], s[300];
	int st = play_state(t, sizeof(t), s, sizeof(s)), h = st;
	for (const char *c = t; *c; c++) h = h * 31 + (unsigned char)*c;
	return h;
}
/* THE BACKDROP: the screen below, blurred and washed toward white, kept while the panel is open (every redraw of the
 * panel redraws the screen below too; the backdrop is then memcpy'd over it, ~2 ms). The user, 2026-11-10: "a tad too
 * slow" (the toolkit's blur_rect over the whole screen: ~300 ms at every redraw), then "show the panel first, then
 * blur. And perhaps we can reduce the copy of the screen yet again". So:
 *   1. the panel's first draw samples the screen below (bd_sample: 8×8 blocks' averages from 2 rows of each 8; the fb
 *      is device memory, slow to read: byte by byte 149 ms for the screen, all rows memcpy'd 79 ms, 2 of 4 37 ms),
 *      draws only the panel and refreshes only its rectangle (c_area);
 *   2. its next tick (30 ms on) smooths the small picture ([1 2 1]: the blocks showed without it) and scales it back
 *      up bilinearly (the scaling is most of the blur),
 *      washes it toward white and dithers it to the panel's 16 levels through a table (this core has no divide), puts
 *      it in the fb UNDER the panel and refreshes that part: no overlap with the panel's refresh. Only under it since
 *      2026-11-13 (the user: "forgo the blurring etc from behind, sides and top … only bother about it for the bottom
 *      half of the screen that's not covered"): the slivers above and beside the panel stay as the screen was, unrefreshed,
 *      and only the rows from a play row's height above the panel's foot down are made (BD_SPARE). */
#define BD 8   /* the blocks */
static unsigned char *backdrop;   /* W × H, fb bytes */
static unsigned short *bd_small;  /* the blocks, as grey (0 black … 255 white) */
static int bd_w, bd_h, bd_state;  /* 0 nothing yet, 1 sampled (the panel is up, the blur not yet), 2 made */
static const unsigned char bayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
static void bd_free(void) { free(backdrop), free(bd_small), backdrop = NULL, bd_small = NULL, bd_state = 0; }
/* SRC (W × H greys, rows STRIDE apart; INV: 0 is white) → the 8×8 blocks' averages (2 rows of each 8), as grey
 * (0 black … 255 white): malloc'd, *BW × *BH. (Shared since 2026-11-12: the lock screen blurs the sleep frame) */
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
	if (status_blank) return 0;   /* (Bitchit: no blur, the screen behind blank: c_draw) */
	double t0 = now_ms();
	bd_small = bd_blocks(fb, (size_t)stride, inv_gray, &bd_w, &bd_h);
	if (!bd_small) { bd_free(); return 0; }
	logm("status: backdrop sampled %.0f ms", now_ms() - t0);
	return 1;
}
static void smooth121(unsigned short *p, int n, int step) {   /* [1 2 1]/4 along a line, in place */
	int prev = p[0];
	for (int i = 0; i < n; i++) {
		int cur = p[i * step], next = p[(i + 1 < n ? i + 1 : i) * step];
		p[i * step] = (unsigned short)((prev + 2 * cur + next) >> 2);
		prev = cur;
	}
}
/* the blocks (SMALL, BW × BH, smoothed here in place) → OUT (W × H fb bytes): scaled up bilinearly (most of the blur),
 * washed toward white by FADE (0–255), dithered to the panel's 16 levels through a table */
static void bd_spread(unsigned short *small, int bw, int bh, int fade, unsigned char *out_all, int y_from) {   /* (rows from Y_FROM) */
	for (int y = 0; y < bh; y++) smooth121(small + y * bw, bw, 1);   /* (without it the blocks show: 2026-11-10) */
	for (int x = 0; x < bw; x++) smooth121(small + x, bh, bw);
	static unsigned char lut[16][256];   /* grey → washed, dithered at each Bayer threshold, as fb bytes */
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
	for (int x = 0; x < W && x < 2048; x++) {   /* (each column's two blocks and its weight in 16ths: centres at 8i+3.5) */
		int fx = x * 2 - (BD - 1), x0 = fx < 0 ? 0 : fx >> 4;
		xs0[x] = (short)x0, xs1[x] = (short)(x0 + 1 < bw ? x0 + 1 : x0), xw[x] = (unsigned char)(fx < 0 ? 0 : fx & 15);
	}
	unsigned short col[512];   /* (this row between its two block rows, once per block column) */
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
static Rect panel_rect(void);
#define BD_SPARE (PLAY_H + 80)   /* (made from this far above the panel's foot: play/ANC rows may change while open) */
static int bd_from(void) {   /* the first row of the backdrop made */
	Rect p = rect_clamp(panel_rect()), s = drect(0, 0, DW, BD_SPARE);
	return p.y + p.h - s.h;
}
static int bd_foot(void) { Rect p = rect_clamp(panel_rect()); return p.y + p.h; }   /* the first row under the panel */
static int bd_make(void) {
	double t0 = now_ms();
	if (!backdrop) backdrop = malloc((size_t)W * H);
	if (!backdrop || !bd_small) { bd_free(); return 0; }
	bd_spread(bd_small, bd_w, bd_h, BLUR_FADE, backdrop, bd_from());
	bd_state = 2;
	logm("status: backdrop made %.0f ms", now_ms() - t0);
	return 1;
}
/* (rossini.h) SRC blurred as the panel's backdrop is, washed by FADE: W × H fb bytes, malloc'd; NULL if no memory */
unsigned char *blur_backdrop(const unsigned char *src, size_t sstride, int src_inv, int fade) {
	int bw, bh;
	unsigned short *small = bd_blocks(src, sstride, src_inv, &bw, &bh);
	unsigned char *out = small ? malloc((size_t)W * H) : NULL;
	if (out) bd_spread(small, bw, bh, fade, out, 0);
	free(small);
	return out;
}
static Rect panel_rect(void) { return drect(PX - 2, PY - 2, PW + P_SH + 4, p_h() + P_SH + 4); }   /* (with its shadow) */
static void backdrop_put(void) {   /* (under the panel only) */
	int y0 = bd_foot() < bd_from() ? bd_from() : bd_foot();
	for (int y = y0; y < H; y++) memcpy(fb + (size_t)y * stride, backdrop + (size_t)y * W, W);
}
static void backdrop_around(void) {   /* the backdrop under the panel, and that refreshed (above and beside it: as it was) */
	backdrop_put();
	int y0 = bd_foot();
	if (y0 < H) update((Rect){0, y0, W, H - y0}, WF_GL16, 0);
}
/* (a fresh draw, its opening or redraw_overlay, refreshes just the panel: what's around it changes only in
 * backdrop_around; every redraw of the panel is a redraw_overlay, 2026-11-10) */
static int p_whole;   /* status_blank: the fresh draw that opens the panel refreshes the whole screen (blanked) */
static Rect c_area(void) {
	if (p_whole) { p_whole = 0; return (Rect){0, 0, W, H}; }
	return panel_rect();
}
static int asking(void) { return wifi_ask_at > 0 && now_ms() - wifi_ask_at < 4000; }
static Screen *wifi_own(const char **says);
static int own_look(void) {   /* (what the Wi-Fi tile says of the Kindle's own network, as a number: 0 none) */
	const char *s;
	int k = 0;
	if (!wifi_own(&s)) return 0;
	for (; *s; s++) k = k * 31 + *s;
	return (k & 0xffff) + 1;
}
static int look_now(void) {
	return own_look() * 61 + wifi_look() * 7 + cap * 3 + chg + (int)strlen(ssid) + bt_look() * 11 + bt_linked() * 19 + ssh_on() * 13 + ssh_busy * 17 +
	       (status_sync ? status_sync->look() : 0) * 19 + light_level() * 23 + p_dark * 29 + asking() * 31 + play_look() * 37 +
	       (status_mode.on ? status_mode.on() * 41 : 0) + (wifi_mode_held() != NULL) * 43 + (bt_mode_held() != NULL) * 47 +
	       (head_shown() ? status_head.look() * 53 + 59 : 0);
}
static void got_ssid(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	ssid_asking = 0;
	char n[96];
	snprintf(n, sizeof(n), "%s", out ? out : "");
	n[strcspn(n, "\n")] = 0;
	if (!n[0] || !strcmp(n, ssid)) return;   /* (no answer: the name known stands) */
	snprintf(ssid, sizeof(ssid), "%s", n);
	if (top() == &status_screen) redraw_overlay();
}
static void ssid_ask(void) {
	if (ssid_asking) return;
	ssid_at = now_ms();
	ssid_asking = spawn("n=$(wpa_cli -i wlan0 status 2>/dev/null | sed -n 's/^ssid=//p'); [ -n \"$n\" ] || "
			    "n=$(lipc-get-prop com.lab126.wifid currentEssid 2>/dev/null | sed -n 's/.*essid[^\"]*\"\\([^\"]*\\)\".*/\\1/p' | head -n 1); "
			    "echo \"$n\"", got_ssid, NULL) >= 0;
}
static void chevron(double x, double cy) {
	line(x - 6, cy - 12, x + 6, cy, 3.5, DARK);
	line(x + 6, cy, x - 6, cy + 12, 3.5, DARK);
}
static void icon_contrast(double cx, double cy, double s, int g, int bg) {   /* Dark mode: a ring, its right half filled */
	double r = s * 0.42;
	disc(cx, cy, r, g), disc(cx, cy, r - s * 0.09, bg);
	Rect old = current_clip();
	set_clip(drect(cx, cy - r, r, 2 * r)), disc(cx, cy, r, g);
	set_clip(old);
}
static void tile_icon(int which, double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;   /* (white on the black disc of a switch that's on) */
	if (which == 0) icon_wifi(cx, cy, s, 1, g);
	else if (which == 1) icon_bluetooth(cx, cy, s, g);
	else if (which == 2) icon_ssh(cx, cy, s, g);
	else if (which == 4 && status_mode.icon) status_mode.icon(cx, cy, s, g);
	else icon_contrast(cx, cy, s, g, bg);
}
static void tile_switch(int which, double cx, double cy, double r, int on) {   /* ON 1 black, 0 outlined, -1 grey */
	if (on == 1) disc(cx, cy, r, BLACK), tile_icon(which, cx, cy, r * 1.15, WHITE);
	else {
		disc(cx, cy, r, on < 0 ? GRAY : BLACK), disc(cx, cy, r - 3, WHITE);
		tile_icon(which, cx, cy, r * 1.15, on < 0 ? GRAY : BLACK);
	}
}
/* a tile: the round switch (ON 1 black, 0 outlined, -1 changing: grey), the name ›, the state (2 lines) */
static void tile(int which, double x, int on, const char *name, const char *state, int hot_sw, int hot_app) {
	double y = TILE_Y, cx = x + TILE_W / 2, cy = y + 58, r = 42;
	round_frame(x, y, TILE_W, TILE_H, 18, 2, LIGHT);
	tile_switch(which, cx, cy, r, on);
	if (hot_sw) hot_shape(hot_sw, x + 4, y + 4, TILE_W - 8, 100, cx - r, cy - r, 2 * r, 2 * r, r);   /* (the round switch inverts, the rule) */
	double nw = text_w(SEMI, 11, name);
	text_box(SEMI, 11, cx - nw / 2 - (hot_app ? 10 : 0), y + 100, nw, 40, CENTRE, BLACK, name);
	if (hot_app) chevron(cx + nw / 2 + 4, y + 121);
	text_wrap(SANS, 8.5, x + 10, y + 138, TILE_W - 20, 1, 0, CENTRE, DARK, state);
	if (hot_app) hot(hot_app, x + 4, y + 104, TILE_W - 8, TILE_H - 108, 16);
}
/* a half tile (the CyberSlate's third column: the mode over SSH): the round switch at the left, the name › and the
 * state beside it; the switch inverts alone (hot_shape), the words open the page */
static void half_tile(int which, double x, double y, int on, const char *name, const char *state, int hot_sw, int hot_app) {
	double h = (TILE_H - TILE_GAP) / 2, r = 22, cx = x + 10 + r, cy = y + h / 2;
	round_frame(x, y, TILE_W, h, 18, 2, LIGHT);
	tile_switch(which, cx, cy, r, on);
	hot_shape(hot_sw, x + 4, y + 4, 2 * r + 18, h - 8, cx - r, cy - r, 2 * r, 2 * r, r);
	double tx = cx + r + 8, tw = x + TILE_W - 8 - tx, nmw = x + TILE_W - 24 - tx, fs = 9.5;   /* (› at the right edge) */
	char nm[40], st[80];
	snprintf(nm, sizeof(nm), "%s", name), snprintf(st, sizeof(st), "%s", state);
	while (fs > 7.5 && text_w(SEMI, fs, nm) > nmw - 6) fs -= 0.5;   /* (Boondocking: as large as fits) */
	fit_text(nm, sizeof(nm), SEMI, fs, nmw), fit_text(st, sizeof(st), SANS, 7.5, tw);
	text_box(SEMI, fs, tx, y + 6, nmw + 4, 40, LEFT, BLACK, nm);
	double ax = x + TILE_W - 18;
	line(ax - 3, y + 20, ax + 2, y + 26, 2.5, DARK), line(ax + 2, y + 26, ax - 3, y + 32, 2.5, DARK);   /* › */
	text_box(SANS, 7.5, tx, y + 42, tw, 30, LEFT, DARK, st);
	hot(hot_app, tx - 6, y + 4, x + TILE_W - 4 - (tx - 6), h - 8, 14);
}
/* the Sync button's line: Syncing…, how long since the last one, or "Sync" (never). Its age, not its time or day
 * (ticket #57, 2026-11-16: "it should show hours since sync"): just now, minutes, hours to two days, then days */
static void sync_sub(char *sub, size_t n, int busy) {
	time_t at = status_sync->at();
	long ago = at ? (long)(time(NULL) - at) : 0;
	if (wifi_mode_held()) snprintf(sub, n, "Paused");   /* (a radio mode: no sync till it ends) */
	else if (busy) snprintf(sub, n, "Syncing\xe2\x80\xa6");
	else if (!at) snprintf(sub, n, "Sync");
	else if (ago < 60) snprintf(sub, n, "Just now");
	else if (ago < 3600) snprintf(sub, n, "%ld min ago", ago / 60);
	else if (ago < 48 * 3600) snprintf(sub, n, "%ld hr%s ago", ago / 3600, ago < 2 * 3600 ? "" : "s");
	else snprintf(sub, n, "%ld days ago", ago / 86400);
}
static void batt_lines(char *t, size_t tn, char *sub, size_t sn, int narrow) {   /* the level; how long it lasts */
	snprintf(t, tn, narrow ? "%d%%" : "Battery \xc2\xb7 %d%%", cap < 0 ? 0 : cap);
	double hl = chg ? -1 : battlog_hours_left();
	if (chg == 1) snprintf(sub, sn, "Charging");
	else if (chg == 2) snprintf(sub, sn, "Full");
	else if (hl < 0) snprintf(sub, sn, narrow ? "Learning\xe2\x80\xa6" : "Learning how fast it drains\xe2\x80\xa6");
	else if (hl >= 1 && narrow) snprintf(sub, sn, "~%.0f hr%s", hl, hl < 1.5 ? "" : "s");   /* (an estimate: the user,
		2026-11-15, 'say "~ # hrs" instead to signify estimate for remaining battery life') */
	else if (hl >= 1) snprintf(sub, sn, "About %.0f h of screen-on time", hl);   /* (sleep left out) */
	else snprintf(sub, sn, narrow ? "< 1 hr" : "Under an hour of screen-on time");
}
static void c_draw(void) {
	p_look = look_now();
	double x = PX, y = PY, h = p_h();
	if (status_blank) {   /* (Bitchit, the older panels: the screen behind blank, no blur; the user, 2026-11-13: "on
		* this old hardware we can blank instead of blur with a tap to close notice", as its Settings popup) */
		clear_screen(WHITE);
		text_box(SANS, 11, 0, y + h + (DH - y - h) / 2 - 25, DW, 50, CENTRE, DARK, "Tap to close");   /* (DARK: GRAY, 0x88, sits on the fast waveforms' black/white line; a window of Amazon's passing over ours left it half drawn on the PW4, 2026-11-13) */
	} else if (bd_state == 0 && bd_sample()) bd_state = 1, status_screen.tick_ms = 30;   /* (the screen below, as it opens) */
	else if (bd_state == 2) backdrop_put();
	round_rect(x + P_SH, y + P_SH, PW, h, 24, BLACK);   /* (a hard shadow: it pops) */
	round_rect(x, y, PW, h, 24, WHITE);
	round_frame(x, y, PW, h, 24, 4, BLACK);
	char st[120];
	/* the tiles */
	int ws = wifi_state();
	const char *wh = wifi_mode_held(), *bh = bt_mode_held();   /* (a radio mode: radio.c, the CyberSlate's) */
	const char *own_says;
	int own = wifi_own(&own_says) != NULL;
	if (wh) snprintf(st, sizeof(st), "%s", wh);
	else if (asking()) snprintf(st, sizeof(st), "Tap again: Bluetooth too");
	else if (own) snprintf(st, sizeof(st), "%s", own_says);
	else if (ws == 2) snprintf(st, sizeof(st), "%s", ssid[0] ? ssid : "Connecting\xe2\x80\xa6");
	else snprintf(st, sizeof(st), "%s", ws == 3 ? "No internet" : ws == 1 ? "Connecting\xe2\x80\xa6" : "Off");
	fit_text(st, sizeof(st), SANS, 8.5, TILE_W - 20);
	double c0 = x + 18, c1 = c0 + TILE_W + TILE_GAP;   /* (Bluetooth first on the CyberSlate: status_bt_first) */
	tile(0, status_bt_first ? c1 : c0, asking() || wh ? -1 : own ? 1 : ws > 0, "Wi-Fi", st, HOT_P_WIFI, HOT_P_WIFI_APP);
	int b = bt_state();
	snprintf(st, sizeof(st), "%s", b == 2 ? (bt_name()[0] ? bt_name() : "Connected") : b == 1 ? (bt_linked() ? "Connected" : "On") : b == 3 ? "Turning on\xe2\x80\xa6" :
		 b == 4 ? "Turning off\xe2\x80\xa6" : b == 0 ? "Off" : "\xe2\x80\xa6");
	if (bh) snprintf(st, sizeof(st), "%s", bh);
	fit_text(st, sizeof(st), SANS, 8.5, TILE_W - 20);
	tile(1, status_bt_first ? c0 : c1, bh || b >= 3 || b < 0 ? -1 : b > 0, "Bluetooth", st, HOT_P_BT, HOT_P_BT_APP);
	int so = ssh_on();
	const char *sst = wh ? wh : ssh_busy == 1 ? "Starting\xe2\x80\xa6" : ssh_busy == 2 ? "Stopping\xe2\x80\xa6" : so ? "On \xc2\xb7 stays awake" : "Off";
	double c2 = x + 18 + 2 * (TILE_W + TILE_GAP);
	if (status_mode.name) {   /* (the CyberSlate: the mode over a half-height SSH) */
		double hh = (TILE_H - TILE_GAP) / 2;
		int mon = status_mode.on();
		half_tile(4, c2, TILE_Y, bh ? -1 : mon, status_mode.name, bh ? bh : mon ? "On \xc2\xb7 Wi-Fi off" : "Off", HOT_P_MODE, HOT_P_MODE_APP);
		half_tile(2, c2, TILE_Y + hh + TILE_GAP, wh || ssh_busy ? -1 : so, "SSH", so && !wh && !ssh_busy ? "On" : sst, HOT_P_SSH, HOT_P_SSH_APP);
	} else tile(2, c2, ssh_busy ? -1 : so, "SSH", sst, HOT_P_SSH, HOT_P_SSH_APP);
	/* the light (at the top since 2026-11-13) */
	int lv = light_level(), lm = light_max(), mx = lm > DOTS_MAX ? DOTS_MAX : lm;
	double cy = LIGHT_Y + LIGHT_H / 2, mx0 = x + 22, ux = x + PW - 22 - LB;
	if (p_dark >= 0) {   /* Dark / Light at the row's left (Amazon's dark mode: everything inverts), then a bar */
		tile_switch(3, mx0 + LB / 2, cy, LB / 2, p_dark == 1);
		hot_shape(HOT_P_DARK, mx0 - 8, cy - LB / 2 - 10, LB + 16, LB + 20, mx0, cy - LB / 2, LB, LB, LB / 2);
		mx0 += LB + 30;
		fill_rect(mx0 - 16, cy - 26, 1.5, 52, LIGHT);
	}
	round_frame(mx0, cy - LB / 2, LB, LB, LB / 2, 2.5, lv > 0 ? BLACK : LIGHT);   /* darker */
	icon_moon(mx0 + LB / 2 - 2, cy + 2, LB * 0.26, lv > 0 ? BLACK : LIGHT, WHITE);
	hot_shape(HOT_P_DOWN, mx0 - 8, cy - LB / 2 - 10, LB + 16, LB + 20, mx0, cy - LB / 2, LB, LB, LB / 2);
	round_frame(ux, cy - LB / 2, LB, LB, LB / 2, 2.5, lv < lm ? BLACK : LIGHT);   /* brighter */
	icon_sun(ux + LB / 2, cy, LB * 0.7, lv < lm ? BLACK : LIGHT);
	hot_shape(HOT_P_UP, ux - 8, cy - LB / 2 - 10, LB + 16, LB + 20, ux, cy - LB / 2, LB, LB, LB / 2);
	dot_x0 = mx0 + LB + 18, dot_n = mx, dot_cy = cy, dot_pitch = (ux - 18 - dot_x0) / mx;
	dots_paint(lv);
	for (int k = 1; k <= mx; k++)
		hot_plain(HOT_P_DOT0 + k, dot_x0 + dot_pitch * (k - 1), cy - LB / 2 - 10, dot_pitch, LB + 20);
	if (warm_lv >= 0) {   /* the warmth, under it: Cool · its circles · Warm, lined up with the light's */
		double wy = cy + LIGHT_H / 2 + WARM_H / 2 - 6;
		int wm = warm_mx > DOTS_MAX ? DOTS_MAX : warm_mx;
		text_box(SEMI, 9, mx0 - 12, wy - LB / 2, LB + 24, LB, CENTRE, warm_lv > 0 ? BLACK : LIGHT, "Cool");
		hot(HOT_P_COOL, mx0 - 8, wy - LB / 2 - 6, LB + 16, LB + 12, LB / 2);
		text_box(SEMI, 9, ux - 12, wy - LB / 2, LB + 24, LB, CENTRE, warm_lv < warm_mx ? BLACK : LIGHT, "Warm");
		hot(HOT_P_WARM, ux - 8, wy - LB / 2 - 6, LB + 16, LB + 12, LB / 2);
		dots_use(1);
		dot_x0 = mx0 + LB + 18, dot_n = wm, dot_cy = wy, dot_pitch = (ux - 18 - dot_x0) / wm;
		dots_paint(warm_lv);
		for (int k = 1; k <= wm; k++)
			hot_plain(HOT_P_WDOT0 + k, dot_x0 + dot_pitch * (k - 1), wy - LB / 2 - 6, dot_pitch, LB + 12);
		dots_use(0);
	}
	/* the buttons: a third and two thirds (the user, 2026-11-13: "half-wide, half-tall buttons"; Vibe code | Dream
	 * catcher on the CyberSlate) */
	if (has_btns()) {
		double by = lay(L_BTN);
		const StatusBtn *a = &status_btn_third, *b = &status_btn_wide;
		double bx = x + 18, iw = PW - 36, vw = a->name && b->name ? (iw - TILE_GAP) / 3 : a->name ? iw : 0;
		if (a->name) {   /* (narrow: the icon and the name, centred) */
			round_frame(bx, by, vw, BTN_H, 18, 2, LIGHT);
			double tw = text_w(SEMI, 11, a->name), gx = bx + (vw - tw - (a->icon ? 52 : 0)) / 2;
			if (a->icon) a->icon(gx + 20, by + BTN_H / 2, 46, BLACK), gx += 52;
			text_box(SEMI, 11, gx, by, tw + 4, BTN_H, LEFT, BLACK, a->name);
			hot(HOT_P_THIRD, bx, by, vw, BTN_H, 18);
			bx += vw + TILE_GAP;
		}
		if (b->name) {   /* (wide: the icon, the name, a line under it) */
			double dw = x + PW - 18 - bx, tx = bx + (b->icon ? 86 : 24);
			round_frame(bx, by, dw, BTN_H, 18, 2, LIGHT);
			if (b->icon) b->icon(bx + 46, by + BTN_H / 2 + 2, 66, BLACK);
			if (b->sub) {
				text_box(SEMI, 11, tx, by + 8, bx + dw - 10 - tx, 40, LEFT, BLACK, b->name);
				text_box(SANS, 8.5, tx, by + 44, bx + dw - 10 - tx, 30, LEFT, DARK, b->sub);
			} else text_box(SEMI, 11, tx, by, bx + dw - 10 - tx, BTN_H, LEFT, BLACK, b->name);
			hot(HOT_P_WIDE, bx, by, dw, BTN_H, 18);
		}
	}
	if (has_row2()) {   /* (the CyberSlate: Today · To-do · Dream catcher, by status_row2_share: 1 1 2) */
		int n = 0;
		double sh = 0;
		for (int k = 0; k < 3; k++)
			if (status_row2[k].name) n++, sh += status_row2_share[k] > 0 ? status_row2_share[k] : 1;
		double iw = PW - 36 - (n - 1) * TILE_GAP, bx2 = x + 18, y2 = lay(L_ROW2);
		for (int k = 0; k < 3; k++) {
			const StatusBtn *b = &status_row2[k];
			if (!b->name) continue;
			double w = iw * (status_row2_share[k] > 0 ? status_row2_share[k] : 1) / sh;
			round_frame(bx2, y2, w, BTN_H, 18, 2, LIGHT);
			double pt = 10.5, iw2 = b->icon ? 50 : 0;   /* (the name made smaller till it fits) */
			if (b->sub && w > 300) {   /* (wide: the icon, the name, its line under it, as the old wide button) */
				double tx = bx2 + (b->icon ? 86 : 24);
				if (b->icon) b->icon(bx2 + 46, y2 + BTN_H / 2 + 2, 66, BLACK);
				text_box(SEMI, 11, tx, y2 + 8, bx2 + w - 10 - tx, 40, LEFT, BLACK, b->name);
				text_box(SANS, 8.5, tx, y2 + 44, bx2 + w - 10 - tx, 30, LEFT, DARK, b->sub);
			} else {
				while (pt > 8 && text_w(SEMI, pt, b->name) + iw2 > w - 20) pt -= 0.5;
				double tw = text_w(SEMI, pt, b->name), gx = bx2 + (w - tw - iw2) / 2;
				if (b->icon) b->icon(gx + 20, y2 + BTN_H / 2, 46, BLACK), gx += 50;
				text_box(SEMI, pt, gx, y2, tw + 4, BTN_H, LEFT, BLACK, b->name);
			}
			hot(HOT_P_R2_0 + k, bx2, y2, w, BTN_H, 18);
			bx2 += w + TILE_GAP;
		}
	}
	double ry = lay(L_BATT);
	char t[64], sub[96];
	if (status_beside_batt.name) {
		/* THE CYBERSLATE'S: three boxed thirds under the tiles (the user, 2026-11-15: "Swap battery and sync - make sync
		 * a boxed button like the rest"): Battery (under Bluetooth) · Sync (under Wi-Fi) · Vibe code (under SSH); each
		 * press inverts its box */
		double c0 = x + 18, c1 = c0 + TILE_W + TILE_GAP, c2 = c1 + TILE_W + TILE_GAP, vy = ry + 6, vh = ROW_H - 12;
		round_frame(c0, vy, TILE_W, vh, 18, 2, LIGHT);   /* Battery */
		draw_battery_icon(c0 + 40, vy + vh / 2, 46, 22, cap, chg);
		batt_lines(t, sizeof(t), sub, sizeof(sub), 1);
		double tx = c0 + 78, tw = c0 + TILE_W - 10 - tx;
		fit_text(sub, sizeof(sub), SANS, 9.5, tw);
		text_box(SEMI, 12, tx, vy + 2, tw, 42, LEFT, BLACK, cap < 0 ? "\xe2\x80\x94" : t);
		text_box(SANS, 9.5, tx, vy + 40, tw, 34, LEFT, DARK, sub);
		hot(HOT_P_BATT, c0, vy, TILE_W, vh, 18);
		if (status_sync) {   /* Sync */
			int busy = status_sync->busy(), res = status_sync->result();
			round_frame(c1, vy, TILE_W, vh, 18, 2, LIGHT);
			status_sync->icon(c1 + 42, vy + vh / 2, busy ? (int)(now_ms() / 500) % 4 : -1, res);
			sync_sub(sub, sizeof(sub), busy);
			double sx = c1 + 82, sw = c1 + TILE_W - 10 - sx;
			fit_text(sub, sizeof(sub), SANS, 9.5, sw);
			text_box(SEMI, 12, sx, vy + 2, sw, 42, LEFT, busy ? GRAY : BLACK, "Sync");
			text_box(SANS, 9.5, sx, vy + 40, sw, 34, LEFT, DARK, sub);
			if (!busy) hot(HOT_P_SYNC, c1, vy, TILE_W, vh, 18);
		}
		const StatusBtn *v = &status_beside_batt;   /* Vibe code */
		round_frame(c2, vy, TILE_W, vh, 18, 2, LIGHT);
		double vw = text_w(SEMI, 11, v->name), gx = c2 + (TILE_W - vw - (v->icon ? 52 : 0)) / 2;
		if (v->icon) v->icon(gx + 20, vy + vh / 2, 46, BLACK), gx += 52;
		text_box(SEMI, 11, gx, vy, vw + 4, vh, LEFT, BLACK, v->name);
		hot(HOT_P_BESIDE, c2, vy, TILE_W, vh, 18);
	} else {   /* (sync) | Battery › (Bitchit's; the CyberSlate's until 2026-11-15) */
		double bx = x + 4;
		hline(x + 18, x + PW - 18, ry - 4, 1.5, LIGHT);
		if (status_sync) {
			double scx = x + 62, scy = ry + 32, sr = 26;
			int busy = status_sync->busy(), res = status_sync->result();
			round_frame(scx - sr, scy - sr, 2 * sr, 2 * sr, sr, 2.5, busy ? LIGHT : BLACK);
			status_sync->icon(scx, scy, busy ? (int)(now_ms() / 500) % 4 : -1, res);
			sync_sub(sub, sizeof(sub), busy);
			text_box(SANS, 8, scx - 58, scy + sr + 2, 116, 26, CENTRE, DARK, sub);
			if (!busy) hot(HOT_P_SYNC, x + 4, ry, 116, ROW_H - 4, 16);
			fill_rect(x + 126, ry + 14, 1.5, ROW_H - 28, LIGHT);
			bx = x + 128;
		}
		draw_battery_icon(bx + 52, ry + ROW_H / 2, 46, 22, cap, chg);
		batt_lines(t, sizeof(t), sub, sizeof(sub), 0);
		double tx = bx + 104, tw = x + PW - 60 - tx;
		fit_text(sub, sizeof(sub), SANS, 10, tw);
		text_box(SEMI, 12, tx, ry + 6, tw, 44, LEFT, BLACK, cap < 0 ? "Battery" : t);
		text_box(SANS, 10, tx, ry + 44, tw, 36, LEFT, DARK, sub);
		hot(HOT_P_BATT, bx, ry, x + PW - 4 - bx, ROW_H - 4, 16);
		chevron(x + PW - 34, ry + ROW_H / 2);
	}
	if (head_shown()) {   /* the headset: its name, battery, microphone; its own volume; ANC pills when supported */
		double hy = lay(L_HEAD);
		hline(x + 18, x + PW - 18, hy - 4, 1.5, LIGHT);
		status_head.draw(x + 18, hy, PW - 36, head_h() - 4, HOT_P_HEAD0);
	}
	if (!status_play.state) return;
	/* ⏯ | the last played › (nothing played, or it played to its end: no row) */
	char pt[300], ps[300];
	int pst = play_state(pt, sizeof(pt), ps, sizeof(ps));
	if (!pst) return;
	double py = lay(L_PLAY), pcx = x + 62, pcy = py + PLAY_H / 2 - 2, pr = 32;
	hline(x + 18, x + PW - 18, py - 4, 1.5, LIGHT);
	double ptx = x + 128, ptw = x + PW - 60 - ptx;
	disc(pcx, pcy, pr, BLACK);
	if (pst == 1) fill_rect(pcx - 11, pcy - 13, 8, 26, WHITE), fill_rect(pcx + 3, pcy - 13, 8, 26, WHITE);   /* ⏸ */
	else {
		double tri[] = {pcx - 9, pcy - 15, pcx + 16, pcy, pcx - 9, pcy + 15};   /* ▶ */
		polygon(tri, 3, WHITE);
	}
	hot_shape(HOT_P_PLAY, x + 4, py, 116, PLAY_H - 4, pcx - pr, pcy - pr, 2 * pr, 2 * pr, pr);
	fill_rect(x + 126, py + 14, 1.5, PLAY_H - 28, LIGHT);
	fit_text(pt, sizeof(pt), SEMI, 11.5, ptw);
	fit_text(ps, sizeof(ps), SANS, 9.5, ptw);
	text_box(SEMI, 11.5, ptx, py + 8, ptw, 44, LEFT, BLACK, pt);
	text_box(SANS, 9.5, ptx, py + 48, ptw, 34, LEFT, DARK, ps);
	hot(HOT_P_PLAYROW, x + 128, py, PW - 132, PLAY_H - 4, 16);
	chevron(x + PW - 34, py + PLAY_H / 2);
}
static void ssh_done(int st, const char *out, void *ctx) {
	(void)out, (void)ctx;
	logm("status: ssh %s (exit %d)", ssh_on() ? "on" : "off", st);
	ssh_busy = 0, ssh_switching = 0;
	panel_changed();
}
static void c_enter(void) {
	bd_free();   /* (sampled at the first draw, from the screen below as it is now) */
	p_whole = status_blank;
	if (status_blank) redraw(RD_FLASH);   /* (the older panels: the blanking flashes once, clean, as a screen does) */
	wifi_ask_at = 0;
	/* (none of these waits for a lipc call since 2026-11-15, the first opening's dark mode aside: the panel "a tad too
	 * slow") dark mode: asked once, then read off the framebuffer (xfbink.c: the driver's inverted flag) */
	if (p_dark < 0 || !panel_inverted) p_dark = ui_dark_get();
	else p_dark = panel_inverted() ? 1 : 0;
	light_read_bg(light_changed);
	warm_read();
	bt_tick(0);
	ssid_ws = wifi_state();
	ssid_ask();
}
static void open_app(Screen *s) { pop(); push(s); }
static void c_event(const Ev *e) {
	play_fresh();   /* (a tap may change what plays: asked anew) */
	if (e->type == EV_DOWN) {
		int h = e->hot;
		dot_warm = h > HOT_P_WDOT0 && h <= HOT_P_WDOT0 + DOTS_MAX;
		dot_drag = dot_warm || (h > HOT_P_DOT0 && h <= HOT_P_DOT0 + DOTS_MAX), dot_moved = 0;
		dots_use(dot_warm);
		dot_was = dot_warm ? warm_lv : light_level();
		if (dot_drag) {
			int k = dot_level(e->x0);
			if (dot_warm) warm_set(k);
			else light_set(k);
			dots_show(k, WF_DU);
		}
		dots_use(0);
		return;
	}
	if (e->type == EV_MOVE && dot_drag) {
		dots_use(dot_warm);
		int k = dot_level(e->x), was = dot_warm ? warm_lv : light_level();
		if (fabs(e->x - e->x0) > 12) dot_moved = 1;
		if (k != was) {
			if (dot_warm) warm_set(k);
			else light_set(k);
			dots_show(k, WF_DU);
		}
		dots_use(0);
		return;
	}
	if (e->type == EV_UP && dot_drag) {   /* (a tap on the first circle when it was the level: off) */
		dot_drag = 0;
		dots_use(dot_warm);
		int k = dot_moved ? dot_level(e->x) : dot_level(e->x0);
		if (!dot_moved && k == 1 && dot_was == 1) k = 0;
		if (dot_warm) warm_set(k);
		else light_set(k);
		dots_show(k, WF_GL16);   /* (the DU steps' leftovers go) */
		dots_use(0);
		redraw_overlay();   /* (the moon and sun grey out at the ends) */
		return;
	}
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h > HOT_P_DOT0 && h <= HOT_P_WDOT0 + DOTS_MAX) return;   /* (the circles: the drag above did it) */
	if (h == HOT_P_COOL || h == HOT_P_WARM) { warm_set(h == HOT_P_WARM ? warm_mx : 0), redraw_overlay(); return; }
	if (((h == HOT_P_WIFI || h == HOT_P_SSH) && wifi_mode_held()) || (h == HOT_P_BT && bt_mode_held()) ||
	    h == HOT_P_MODE_APP || (h == HOT_P_MODE && bt_mode_held())) {   /* (held by a mode, or the mode's own page) */
		if (!status_mode.open) return;
		pop();
		status_mode.open();
		return;
	}
	if (h == HOT_P_MODE && status_mode.tap) { status_mode.tap(); redraw_overlay(); return; }
	if ((h == HOT_P_WIFI || h == HOT_P_WIFI_APP) && wifi_own(NULL)) {   /* (its own network is up: its screen, where it is
		stopped; never the radio off under it) */
		Screen *o = wifi_own(NULL);
		pop();
		if (!stack_has(o)) push(o);   /* (under the panel already: the panel just goes) */
		return;
	}
	if (h == HOT_P_WIFI) {
		int ws = wifi_state(), b = bt_state();
		if (ws == 0 || ws == 3) wifi_tap();   /* (on; no internet: checks again) */
		else if (wifi_off_keeps_bt) {   /* (the CyberSlate: one tap; held off, its needs told) */
			wifi_off("the control center");
			if (wifi_user_switch) wifi_user_switch(0);
		}
		else if ((b == 1 || b == 2) && !asking()) wifi_ask_at = now_ms();
		else {
			wifi_ask_at = 0;
			logm("status: Wi-Fi off (airplane mode)");
			lipc_set_bg("com.lab126.cmd", "wirelessEnable", "0");
		}
	} else if (h == HOT_P_BT) {
		int b = bt_state();
		if (b == 0) bt_set(1);
		else if (b == 1 || b == 2) bt_set(0);
	} else if (h == HOT_P_SSH) {
		if (ssh_busy || ssh_switching) return;
		int on = ssh_on();
		ssh_busy = on ? 2 : 1, ssh_switching = 1;
		logm("status: ssh %s", on ? "stop" : "start");
		spawn(on ? "sh /mnt/us/sshd/sshd.sh stop 2>&1" : "sh /mnt/us/sshd/sshd.sh start 2>&1", ssh_done, NULL);
	} else if (h == HOT_P_DOWN || h == HOT_P_UP) light_set(h == HOT_P_UP ? light_max() : 0);   /* (the sun: full, the moon:
		off; a step each until 2026-11-13, the user: "tapping the sun should go full and moon zero brightness") */
	else if (h == HOT_P_DARK) p_dark = !p_dark, ui_dark_set(p_dark);
	else if ((h == HOT_P_HEAD0 || h == HOT_P_HEAD0 + 1 || (h >= HOT_P_HEAD0 + 3 && h <= HOT_P_HEAD0 + 5)) && status_head.tap)
		status_head.tap(h - HOT_P_HEAD0);
	else if (h == HOT_P_HEAD0 + 2) return;   /* (the headset's row itself: nothing; not "outside") */
	else if (h == HOT_P_SYNC && status_sync) status_sync->now();
	else if (h == HOT_P_PLAY && status_play.toggle) {   /* (on in place, or its app opened playing: the panel gone then) */
		status_play.toggle();
		if (top() != &status_screen) return;
	} else if (h == HOT_P_PLAYROW && status_play.open) {
		pop();
		status_play.open();
		return;
	}
	else if ((h == HOT_P_THIRD || h == HOT_P_WIDE) && (h == HOT_P_THIRD ? status_btn_third : status_btn_wide).act) {
		pop();   /* (closed first: what's under it is in front again, as the button's act expects) */
		(h == HOT_P_THIRD ? status_btn_third : status_btn_wide).act();
		return;
	}
	else if (h == HOT_P_BESIDE && status_beside_batt.act) {
		pop();
		status_beside_batt.act();
		return;
	}
	else if (h >= HOT_P_R2_0 && h < HOT_P_R2_0 + 3 && status_row2[h - HOT_P_R2_0].act) {
		pop();   /* (closed first, as the buttons above) */
		status_row2[h - HOT_P_R2_0].act();
		return;
	}
	else if (h == HOT_P_WIFI_APP) { open_app(wifi_app_screen); return; }
	else if (h == HOT_P_BT_APP) { open_app(&bluetooth_screen); return; }
	else if (h == HOT_P_SSH_APP) { open_app(&ssh_screen); return; }
	else if (h == HOT_P_BATT) { open_app(&battery_screen); return; }
	else { pop(); return; }   /* (outside: closed) */
	redraw_overlay();
}
static void c_tick(void) {
	if (bd_state == 1 && bd_make()) backdrop_around();   /* (the panel is up: now the blur behind) */
	bt_tick(bt_events ? 30000 : 3000);   /* (btfd's changes come as events: main.c's radio watcher) */
	int ws = wifi_state();
	if (ws == 2 && (ssid_ws != 2 || (!ssid[0] && now_ms() - ssid_at > 3000))) ssid_ask();   /* (just connected, or no name yet) */
	ssid_ws = ws;
	status_screen.tick_ms = status_sync && status_sync->busy() ? 500 : 0;   /* (the arrows turn) */
	if (look_now() != p_look) redraw_overlay();
}
static void c_leave(void) { bd_free(); }   /* (1.5 MB) */
Screen status_screen = {.name = "status", .enter = c_enter, .leave = c_leave, .draw = c_draw, .event = c_event, .tick = c_tick,
			.overlay = 1, .area = c_area, .moves = 1};   /* (moves: the light's drag) */
