/*
 * settings.c — row widgets for Settings pages (settings.h; used by each app's RApp.settings).
 * Each function draws a row at Y across the page's width and returns the next y.
 */
#include <stdio.h>

#include "settings.h"
#include "ui.h"

double setting_row(double y, int hot_id, const char *k, const char *v) {   /* a setting: name, value ›; returns the next y */
	double rh = DH < 900 ? 62 : 76, kw = DW > 900 ? 420 : 260;
	text_box(SEMI, 10.5, MARGIN, y, kw, rh, LEFT, BLACK, k);
	char vv[200];
	snprintf(vv, sizeof(vv), "%s", v);
	fit_text(vv, sizeof(vv), SANS, 10, DW - 2 * MARGIN - kw - 40);
	text_box(SANS, 10, MARGIN + kw, y, DW - 2 * MARGIN - kw - 30, rh, RIGHT, v[0] ? DARK : GRAY, vv);
	text_box(SEMI, 12, DW - MARGIN - 26, y, 26, rh, RIGHT, BLACK, "›");
	hot(hot_id, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, rh - 6, 14);
	hline(MARGIN, DW - MARGIN, y + rh, 1.5, LIGHT);
	return y + rh + 2;
}/* a switch: name and a line under it at the left, knob right = on */
double setting_switch(double y, int hot_id, const char *name, const char *sub, int on) {
	double rh = DH < 900 ? 66 : 76;
	double sx = DW - MARGIN - SWITCH_W, sy = y + (rh - SWITCH_H) / 2;
	text_box(SEMI, 10.5, MARGIN, y + 3, sx - MARGIN - 20, 34, LEFT, BLACK, name);
	text_box(SANS, 9, MARGIN, y + (DH < 900 ? 34 : 40), sx - MARGIN - 20, 28, LEFT, GRAY, sub);
	switch_pill(sx, sy, on, BLACK);
	hot_shape(hot_id, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, rh - 6, sx, sy, SWITCH_W, SWITCH_H, SWITCH_H / 2);
	hline(MARGIN, DW - MARGIN, y + rh, 1.5, LIGHT);
	return y + rh + 2;
}
/* NAME over a row of N choices, the chosen one black (as Bitcoin's years); returns the next y */
double setting_choice(double y, const char *name, const char *const *labs, int n, int cur, int hot0) {
	double w = DW - 2 * MARGIN, bw = w / n, ch = DH < 900 ? 56 : 64;
	text_box(SEMI, 10.5, MARGIN, y + 4, w, 40, LEFT, BLACK, name);
	y += DH < 900 ? 44 : 52;
	round_frame(MARGIN, y, w, ch, ch / 2, 2.5, BLACK);
	for (int k = 0; k < n; k++) {
		double bx = MARGIN + k * bw;
		if (k == cur) round_rect(bx + 4, y + 4, bw - 8, ch - 8, (ch - 8) / 2, BLACK);
		text_box(SEMI, 10.5, bx, y, bw, ch, CENTRE, k == cur ? WHITE : BLACK, labs[k]);
		hot_shape(hot0 + k, bx, y, bw, ch, bx + 4, y + 4, bw - 8, ch - 8, (ch - 8) / 2);
	}
	return y + ch + (DH < 900 ? 12 : 18);
}
/* one of a list to pick one from (a model): its name, a tick at the right on the one chosen */
double setting_check(double y, int hot_id, const char *name, int on) {
	double rh = DH < 900 ? 58 : 68;
	char nm[200];
	snprintf(nm, sizeof(nm), "%s", name);
	fit_text(nm, sizeof(nm), on ? BOLD : SEMI, 10.5, DW - 2 * MARGIN - 90);
	text_box(on ? BOLD : SEMI, 10.5, MARGIN, y, DW - 2 * MARGIN - 80, rh, LEFT, BLACK, nm);
	if (on) text_box(BOLD, 13, DW - MARGIN - 70, y, 64, rh, RIGHT, BLACK, "\xe2\x9c\x93");
	hot(hot_id, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, rh - 6, 14);
	hline(MARGIN, DW - MARGIN, y + rh, 1.5, LIGHT);
	return y + rh + 2;
}
/* a number: its name at the left; − VALUE + at the right (a ring each, the value between) */
double setting_stepper(double y, int hot_minus, int hot_plus, const char *name, const char *value) {
	double rh = DH < 900 ? 64 : 76;
	double r = 24, cy = y + rh / 2, xp = DW - MARGIN - r, xm = xp - 190;
	text_box(SEMI, 10.5, MARGIN, y, xm - r - MARGIN - 16, rh, LEFT, BLACK, name);
	ring(xm, cy, r, 2.5, BLACK), ring(xp, cy, r, 2.5, BLACK);
	hline(xm - 11, xm + 11, cy, 3, BLACK);
	hline(xp - 11, xp + 11, cy, 3, BLACK), fill_rect(xp - 1.5, cy - 11, 3, 22, BLACK);
	text_box(SEMI, 12, xm + r, y, xp - xm - 2 * r, rh, CENTRE, BLACK, value);
	hot(hot_minus, xm - r, cy - r, 2 * r, 2 * r, r), hot(hot_plus, xp - r, cy - r, 2 * r, 2 * r, r);
	hline(MARGIN, DW - MARGIN, y + rh, 1.5, LIGHT);
	return y + rh + 2;
}
double setting_section(double y, const char *t) {
	double sh = DH < 900 ? 48 : 62;
	text_box(SEMI, 9, MARGIN, y + (DH < 900 ? 10 : 20), DW - 2 * MARGIN, 36, LEFT, DARK, t);
	hline(MARGIN, DW - MARGIN, y + sh, 1.5, LIGHT);
	return y + sh + 2;
}
