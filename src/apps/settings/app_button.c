/*
 * app_button.c — Settings › Buttons: what the two front buttons do, which is fixed (src/shell/buttons.c,
 * docs/device-contract.md), and the one thing to set: which of them turns to the next page.
 */
#include "cyberslate.h"
#include "os.h"
#include "settings.h"

void icon_button(double cx, double cy, double s, int g) {
	double w = s * 0.62, h = s * 0.5, x = cx - w / 2, y = cy - h / 2 - s * 0.06;
	round_frame(x, y, w, h, s * 0.06, s * 0.055, g);
	round_rect(cx - s * 0.22, y + h - s * 0.01, s * 0.16, s * 0.07, s * 0.03, g);
	round_rect(cx + s * 0.06, y + h - s * 0.01, s * 0.16, s * 0.07, s * 0.03, g);
	line(cx, y + h + s * 0.14, cx, y + h + s * 0.27, s * 0.05, g);
	line(cx - s * 0.07, y + h + s * 0.2, cx, y + h + s * 0.13, s * 0.05, g);
	line(cx + s * 0.07, y + h + s * 0.2, cx, y + h + s * 0.13, s * 0.05, g);
}

enum { HOT_SWAP = SETTING_HOT0 };
static void bt_draw(void) {
	clear_screen(WHITE);
	header("Buttons", NULL, 0);
	double y = HEADER_H + 8;
	if (!hwkbd_has_pagekeys()) {
		text_wrap(SANS, 10.5, MARGIN, y + 6, DW - 2 * MARGIN, 0, 0, LEFT, DARK,
			  "A press of the power button puts the slate in standby, and brings it back. This slate has no front buttons.");
		return;
	}
	int sw = pagebtn_swapped();
	const char *const ROWS[][3] = {
		{"Pages and lists", sw ? "Next" : "Previous", sw ? "Previous" : "Next"},
		{"A player", "Pause", "Play"},
		{"A player, pressed twice", "Skip back", "Skip forward"},
		{"Held, in any app", "Control center", "Voice memo"},
	};
	double x1 = MARGIN + (DW - 2 * MARGIN) * 0.44, x2 = MARGIN + (DW - 2 * MARGIN) * 0.72, rh = 58;
	y = setting_section(y, "AWAKE");
	text_box(SEMI, 8.8, x1, y - 36, x2 - x1, 28, LEFT, DARK, "LEFT");
	text_box(SEMI, 8.8, x2, y - 36, DW - MARGIN - x2, 28, LEFT, DARK, "RIGHT");
	for (size_t i = 0; i < sizeof(ROWS) / sizeof(ROWS[0]); i++, y += rh) {
		text_box(SEMI, 10.5, MARGIN, y, x1 - MARGIN - 12, rh, LEFT, BLACK, ROWS[i][0]);
		text_box(SANS, 10.5, x1, y, x2 - x1 - 12, rh, LEFT, BLACK, ROWS[i][1]);
		text_box(SANS, 10.5, x2, y, DW - MARGIN - x2, rh, LEFT, BLACK, ROWS[i][2]);
		hline(MARGIN, DW - MARGIN, y + rh, 1.5, LIGHT);
	}
	y = setting_section(y + 8, "IN STANDBY");
	text_box(SANS, 10.5, MARGIN, y, DW - 2 * MARGIN, rh, LEFT, BLACK, "What the dock at the foot of the screen shows over each button.");
	hline(MARGIN, DW - MARGIN, y + rh, 1.5, LIGHT);
	setting_switch(y + rh + 10, HOT_SWAP, "Swap the pages", sw ? "The left button turns to the next page" : "The right button turns to the next page", sw);
}
static void bt_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_SWAP) pagebtn_swap(!pagebtn_swapped()), redraw(RD_FAST);
}
Screen button_screen = {.name = "button", .draw = bt_draw, .event = bt_event};
