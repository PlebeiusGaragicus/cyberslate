/*
 * app_button.c — Apps › Utilities › Button (2026-11-16, the user: "Create the 'button' utility so it's behaviour can be
 * adjusted. I want the option to return to the original behaviour of the power button"; then "two options …: the
 * original behaviour we had, and 'shortcut' mode", named "Power button sleeps" and "Power button shortcuts"): what a
 * press of the power button does while the CyberSlate is up, config/button.conf `tap=kindle|menu` (menu when unset;
 * "screenshot", a mode for an hour, reads as menu):
 *   Power button sleeps     as the Kindle does (before 2026-11-16): a press sleeps and wakes it; powerd has the button,
 *                           except while a player plays (its sleep screen), as before
 *   Power button shortcuts  a press: the shortcuts (powermenu.c: Home, Screenshot, ⏻, Sleep ▾); two presses: sleep
 * A hold is always Amazon's restart menu.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "cfg.h"
#include "rossini.h"

static const struct { const char *id, *name, *what; } MODES[] = {
	{"kindle", "Power button sleeps", "As the Kindle does: a press sleeps it and wakes it."},
	{"menu", "Power button shortcuts", "A press opens the shortcuts at the foot of the screen: Home, Screenshot, Sleep "
					   "(its \xe2\x96\xbe: which sleep screen) and \xe2\x8f\xbb restart or turn off. Two presses sleep."},
};
#define NM 2
static int mode = -1;
static long mode_mt = -1;   /* the file's time when read (read again when it changes: SSH, a test) */
static void conf(char *p, size_t n) { snprintf(p, n, "%s/config/button.conf", kapps_home); }
int button_mode(void) {   /* (rossini.h) BUTTON_KINDLE or BUTTON_MENU */
	char p[600], v[32] = "";
	struct stat st;
	conf(p, sizeof(p));
	long mt = stat(p, &st) == 0 ? (long)st.st_mtime : 0;
	if (mode >= 0 && mt == mode_mt) return mode;
	mode_mt = mt;
	cfg_get(p, "tap", v, sizeof(v));
	mode = BUTTON_MENU;
	for (int i = 0; i < NM; i++)
		if (!strcmp(v, MODES[i].id)) mode = i;
	return mode;
}
static void button_set(int m) {
	char p[600];
	snprintf(p, sizeof(p), "%s/config", kapps_home), mkdir(p, 0755);
	conf(p, sizeof(p));
	cfg_set(p, "tap", MODES[m].id);
	mode = -1, button_mode();
	logm("button: a press is %s", MODES[m].id);
	power_hold_sync();   /* (Kindle: the button back to powerd now) */
}
void icon_button(double cx, double cy, double s, int g) {   /* the Kindle's foot and its button, pressed */
	double w = s * 0.62, h = s * 0.5, x = cx - w / 2, y = cy - h / 2 - s * 0.06;
	round_frame(x, y, w, h, s * 0.06, s * 0.055, g);
	round_rect(cx - s * 0.1, y + h - s * 0.01, s * 0.2, s * 0.07, s * 0.03, g);   /* the button, at its foot */
	line(cx, y + h + s * 0.14, cx, y + h + s * 0.27, s * 0.05, g);                  /* pressed: an arrow up to it */
	line(cx - s * 0.07, y + h + s * 0.2, cx, y + h + s * 0.13, s * 0.05, g);
	line(cx + s * 0.07, y + h + s * 0.2, cx, y + h + s * 0.13, s * 0.05, g);
}
enum { HOT_MODE0 = 10 };
#define CARD_Y (HEADER_H + 90)
static double card_h(int i) { return 84 + text_lines(SANS, 9.5, DW - 2 * MARGIN - 110, MODES[i].what) * line_h(SANS, 9.5) + 22; }
static void bt_draw(void) {
	clear_screen(WHITE);
	header("Button", NULL, 0);
	text_box(SANS, 10.5, MARGIN, HEADER_H + 18, DW - 2 * MARGIN, 56, LEFT, DARK, "What a press of the power button does");
	int cur = button_mode();
	double y = CARD_Y;
	for (int i = 0; i < NM; i++) {
		double x = MARGIN, w = DW - 2 * MARGIN, h = card_h(i);
		int on = cur == i;
		round_frame(x, y, w, h, 20, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 46, y + 48, 16, 3, BLACK);
		if (on) disc(x + 46, y + 48, 9, BLACK);
		text_box(SEMI, 13, x + 84, y + 18, w - 110, 60, LEFT, BLACK, MODES[i].name);
		text_wrap(SANS, 9.5, x + 84, y + 76, w - 110, 0, 0, LEFT, DARK, MODES[i].what);
		hot(HOT_MODE0 + i, x, y, w, h, 20);
		y += h + 16;
	}
	text_wrap(SANS, 9.5, MARGIN, y + 8, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
		  "While something plays (Podcasts, Audiobooks, Read Along, Storytime, Pink Noise), a press is its LOCK "
		  "either way: its sleep screen, the sound going on. Holding the button is always Amazon's restart menu.");
}
static void bt_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot >= HOT_MODE0 && e->hot < HOT_MODE0 + NM) button_set(e->hot - HOT_MODE0), redraw(RD_FAST);
}
Screen button_screen = {.name = "button", .draw = bt_draw, .event = bt_event};
