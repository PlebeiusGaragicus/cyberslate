/*
 * settings.c — the rows a Settings page is made of (settings.h). Moved here from Apps' launcher 2026-11-15, where an
 * app's page was drawn by a chain of strcmp()s over app ids: each app draws its own now (RApp.settings, rossini.h).
 * Each draws at Y across the page's width and returns the next y.
 */
#include <stdio.h>

#include "settings.h"
#include "ui.h"

double setting_row(double y, int hot_id, const char *k, const char *v) {   /* a setting: name, value ›; returns the next y */
	text_box(SEMI, 10.5, MARGIN, y, 220, 76, LEFT, BLACK, k);
	char vv[200];
	snprintf(vv, sizeof(vv), "%s", v);
	fit_text(vv, sizeof(vv), SANS, 10, DW - 2 * MARGIN - 260);
	text_box(SANS, 10, MARGIN + 220, y, DW - 2 * MARGIN - 250, 76, RIGHT, v[0] ? DARK : GRAY, vv);
	text_box(SEMI, 12, DW - MARGIN - 26, y, 26, 76, RIGHT, BLACK, "›");
	hot(hot_id, MARGIN - 12, y + 4, DW - 2 * MARGIN + 24, 68, 14);
	hline(MARGIN, DW - MARGIN, y + 76, 1.5, LIGHT);
	return y + 78;
}/* a switch: name and a line under it at the left, knob right = on */
double setting_switch(double y, int hot_id, const char *name, const char *sub, int on) {
	double sw = 96, sh = 52, sx = DW - MARGIN - sw, sy = y + 12, r = sh / 2;
	text_box(SEMI, 10.5, MARGIN, y + 4, sx - MARGIN - 20, 40, LEFT, BLACK, name);
	text_box(SANS, 9, MARGIN, y + 40, sx - MARGIN - 20, 32, LEFT, GRAY, sub);
	if (on) round_rect(sx, sy, sw, sh, r, BLACK);
	else round_frame(sx, sy, sw, sh, r, 3, BLACK);
	disc(on ? sx + sw - r : sx + r, sy + r, r - 8, on ? WHITE : BLACK);
	hot(hot_id, MARGIN - 12, y + 4, DW - 2 * MARGIN + 24, 68, 14);
	hline(MARGIN, DW - MARGIN, y + 76, 1.5, LIGHT);
	return y + 78;
}
/* NAME over a row of N choices, the chosen one black (as Bitcoin's years); returns the next y */
double setting_choice(double y, const char *name, const char *const *labs, int n, int cur, int hot0) {
	double w = DW - 2 * MARGIN, bw = w / n;
	text_box(SEMI, 10.5, MARGIN, y + 6, w, 44, LEFT, BLACK, name);
	y += 52;
	round_frame(MARGIN, y, w, 64, 32, 2.5, BLACK);
	for (int k = 0; k < n; k++) {
		double bx = MARGIN + k * bw;
		if (k == cur) round_rect(bx + 4, y + 4, bw - 8, 56, 28, BLACK);
		text_box(SEMI, 10.5, bx, y, bw, 64, CENTRE, k == cur ? WHITE : BLACK, labs[k]);
		hot(hot0 + k, bx, y, bw, 64, 0);
	}
	return y + 64 + 18;
}
/* one of a list to pick one from (a model): its name, a tick at the right on the one chosen */
double setting_check(double y, int hot_id, const char *name, int on) {
	char nm[200];
	snprintf(nm, sizeof(nm), "%s", name);
	fit_text(nm, sizeof(nm), on ? BOLD : SEMI, 10.5, DW - 2 * MARGIN - 90);
	text_box(on ? BOLD : SEMI, 10.5, MARGIN, y, DW - 2 * MARGIN - 80, 68, LEFT, BLACK, nm);
	if (on) text_box(BOLD, 13, DW - MARGIN - 70, y, 64, 68, RIGHT, BLACK, "\xe2\x9c\x93");
	hot(hot_id, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, 62, 14);
	hline(MARGIN, DW - MARGIN, y + 68, 1.5, LIGHT);
	return y + 70;
}
/* a number: its name at the left; − VALUE + at the right (a ring each, the value between) */
double setting_stepper(double y, int hot_minus, int hot_plus, const char *name, const char *value) {
	double r = 26, cy = y + 38, xp = DW - MARGIN - r, xm = xp - 190;
	text_box(SEMI, 10.5, MARGIN, y, xm - r - MARGIN - 16, 76, LEFT, BLACK, name);
	ring(xm, cy, r, 2.5, BLACK), ring(xp, cy, r, 2.5, BLACK);
	hline(xm - 11, xm + 11, cy, 3, BLACK);
	hline(xp - 11, xp + 11, cy, 3, BLACK), fill_rect(xp - 1.5, cy - 11, 3, 22, BLACK);
	text_box(SEMI, 12, xm + r, y, xp - xm - 2 * r, 76, CENTRE, BLACK, value);
	hot(hot_minus, xm - r, cy - r, 2 * r, 2 * r, r), hot(hot_plus, xp - r, cy - r, 2 * r, 2 * r, r);
	hline(MARGIN, DW - MARGIN, y + 76, 1.5, LIGHT);
	return y + 78;
}
double setting_section(double y, const char *t) {
	text_box(SEMI, 9, MARGIN, y + 20, DW - 2 * MARGIN, 40, LEFT, DARK, t);
	hline(MARGIN, DW - MARGIN, y + 62, 1.5, LIGHT);
	return y + 64;
}
