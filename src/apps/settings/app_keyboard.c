/*
 * app_keyboard.c — Keyboard (2026-11-09, the user: "a new Utility app called Keyboard where we can change the style of
 * our keyboard … no outlines for the keys but instead just LARGER letters … perhaps we can turn swipe on and off …
 * when I try to type fast with two fingers it sometimes thinks I'm swiping"). Apps › Settings › Keyboard.
 *   KEY STYLE: two cards, each a few keys drawn that way: Outlined (as before) | Large letters (the letter keys bare,
 *     their letters bigger; shift, backspace, space and the rest keep their outline);
 *   Swipe to type: a switch; off, a touch is never a swipe, so a second finger landing fast is a second keystroke;
 *   a box to try it in (the editor as Notes has it: suggestions, autocorrect, and swipes when on).
 * The settings are the keyboard's own (rossini/src/toolkit/keyboard.c, KAPPS_HOME/config/keyboard.conf), read each time a
 * keyboard opens, so every app's keyboard follows them.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rossini.h"
#include "editor.h"
#include "keyboard.h"

enum { HOT_STYLE0 = 7600, HOT_SWIPE = 7610 };
#define SEC_Y (HEADER_H + 22)
#define CARD_Y (SEC_Y + 46)
#define CARD_H 150.0
#define CARD_W ((DW - 2 * MARGIN - 24) / 2)
#define SW_Y (CARD_Y + CARD_H + 20)   /* the swipe row */
#define SW_H 64.0
#define BOX_Y (SW_Y + SW_H + 84)      /* the box to try it in (above the keyboard's strip: KB_TOP) */
#define BOX_PY 12.0

/* a card: four keys of the home row in STYLE, its name under them; the chosen one framed in black */
static void style_card(int style, double x, double y) {
	int on = kb_style == style;
	round_rect(x, y, CARD_W, CARD_H, 20, WHITE);
	round_frame(x, y, CARD_W, CARD_H, 20, on ? 4 : 2, on ? BLACK : LIGHT);
	static const char *const K[] = {"a", "s", "d", "f"};
	double kw = (CARD_W - 40 - 3 * 8) / 4, kh = 64, ky = y + 22;
	for (int i = 0; i < 4; i++) {
		double kx = x + 20 + i * (kw + 8);
		if (style == KB_STYLE_OUTLINED) {
			round_frame(kx, ky, kw, kh, 10, 2, GRAY);
			text_box(SANS, 11, kx, ky - 2, kw, kh, CENTRE, BLACK, K[i]);
		} else text_box(SEMI, 16, kx, ky - 4, kw, kh, CENTRE, BLACK, K[i]);
	}
	double ly = y + CARD_H - 58;
	if (on) disc(x + 34, ly + 24, 9, BLACK);
	else round_frame(x + 25, ly + 15, 18, 18, 9, 2, GRAY);
	text_box(SEMI, 11, x + 54, ly, CARD_W - 64, 48, LEFT, BLACK, kb_mode_key ? (style == KB_STYLE_OUTLINED ? "Tap typing" : "Swipe typing")
		 : style == KB_STYLE_OUTLINED ? "Outlined" : "Large letters");
	hot(HOT_STYLE0 + style, x, y, CARD_W, CARD_H, 20);
}
static double box_h(void) { return ed_line_h() + 2 * BOX_PY; }
static void k_draw(void) {
	clear_screen(WHITE);
	header("Keyboard", NULL, 0);
	text_box(SEMI, 9, MARGIN, SEC_Y, DW - 2 * MARGIN, 40, LEFT, DARK, "KEY STYLE");
	style_card(KB_STYLE_OUTLINED, MARGIN, CARD_Y);
	style_card(KB_STYLE_LARGE, MARGIN + CARD_W + 24, CARD_Y);
	if (kb_mode_key)   /* (the CyberSlate: the two cards are the whole choice; the keyboard's own key switches too) */
		text_wrap(SANS, 9, MARGIN, SW_Y, DW - 2 * MARGIN, 4, 0, LEFT, GRAY,
			  kb_swipe_on ? "Swipe typing: slide across the letters to type a word. The key left of the comma switches "
					"back to tap typing."
				      : "Tap typing: every touch is a key, so typing fast with two fingers never turns into a swipe. "
					"The key left of the comma switches to swipe typing.");
	else {
	text_box(SEMI, 13, MARGIN, SW_Y, DW - 2 * MARGIN - 130, SW_H, LEFT, BLACK, "Swipe to type");
	switch_pill(DW - MARGIN - SWITCH_W, SW_Y + 2, kb_swipe_on, BLACK);
	hot_shape(HOT_SWIPE, MARGIN, SW_Y - 6, DW - 2 * MARGIN, SW_H + 12, DW - MARGIN - SWITCH_W, SW_Y + 2, SWITCH_W, SWITCH_H, SWITCH_H / 2);   /* (press feedback, on the switch) */
	text_wrap(SANS, 9, MARGIN, SW_Y + SW_H, DW - 2 * MARGIN, 2, 0, LEFT, GRAY,
		  kb_swipe_on ? "Slide across the letters to type a word."
			      : "Off: every touch is a key, so typing fast with two fingers never turns into a swipe.");
	}
	round_frame(MARGIN - 6, BOX_Y, DW - 2 * MARGIN + 12, box_h(), 28, 2.5, ed_kb_on() ? BLACK : GRAY);
	ed_draw();
	int n;
	ed_text(&n);
	if (!n && !ed_kb_on()) text(SANS, 11, MARGIN + 16, BOX_Y + BOX_PY, GRAY, "Try it here");
}
static void place(void) {
	double y = BOX_Y + BOX_PY, b = y + ed_line_h();
	ed_area(y, b, b);
}
static void k_enter(void) {
	kb_settings_load();
	EdOpts o = {.screen = &keyboard_screen, .x = MARGIN + 16, .w = DW - 2 * MARGIN - 32, .pt = 11, .fx = MARGIN + 8,
		    .fw = DW - 2 * MARGIN - 16};   /* (the band a line is cleared in: inside the frame's round ends) */
	ed_open(&o, NULL, 0, 0);
	place();
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_KB")) ed_set_kb(1);
}
static void k_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot >= HOT_STYLE0 && e->hot <= HOT_STYLE0 + KB_STYLE_LARGE) {
		if (kb_style != e->hot - HOT_STYLE0) {
			kb_style = e->hot - HOT_STYLE0;
			if (kb_mode_key) kb_swipe_on = kb_style == KB_STYLE_LARGE;
			if (kb_settings_save()) logm("keyboard: can't save config/keyboard.conf");
			kb_settings_load();   /* (the keys are laid out again in the new style) */
			redraw(RD_FULL);      /* (GC16: the keys' outlines come and go cleanly) */
		}
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_SWIPE) {
		kb_swipe_on = !kb_swipe_on;
		if (kb_settings_save()) logm("keyboard: can't save config/keyboard.conf");
		redraw(RD_FAST);
		return;
	}
	int style = kb_style;
	if (ed_event(e)) {
		if (kb_style != style) redraw(RD_FULL);   /* (the keyboard's own tap | swipe key: the cards follow) */
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (ed_kb_on() && e->y < KB_TOP) ed_set_kb(0);   /* (a tap elsewhere: the keyboard goes) */
}
static void k_leave(void) { ed_close(), keyboard_screen.tick_ms = 0; }
Screen keyboard_screen = {.name = "keyboard", .enter = k_enter, .draw = k_draw, .event = k_event, .leave = k_leave,
			  .tick = ed_tick, .flush = ed_flush, .moves = 1};

/* (rossini.h) its tile (2026-11-09): a keyboard, three rows of keys and a space bar (here since 2026-11-13: Bitchit too) */
void icon_keyboard_tile(double cx, double cy, double s, int g) {
	double w = s * 0.78, h = s * 0.5, x = cx - w / 2, y = cy - h / 2, t = s * 0.045;
	round_frame(x, y, w, h, s * 0.07, t, g);
	double kw = s * 0.075, gap = (w - 2 * s * 0.08 - 6 * kw) / 5;
	for (int r = 0; r < 2; r++)
		for (int i = 0; i < 6; i++) round_rect(x + s * 0.08 + i * (kw + gap), y + s * 0.08 + r * s * 0.12, kw, s * 0.075, s * 0.015, g);
	round_rect(x + w * 0.27, y + h - s * 0.15, w * 0.46, s * 0.07, s * 0.02, g);
}
