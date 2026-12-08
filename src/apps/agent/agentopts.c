/*
 * agentopts.c — the Agent's options, one look in a new chat and in Voice mode (2026-12-04, the user: "Next is the model.
 * Let's have 'Anthropic' and 'Studio' where we can then have a submenu to pick. To providers then individual models as
 * the popup. Have it labeled as 'Model'" … "Let's also make these same changes to the normal agent mode").
 *   model_row        "Model" over a pill of the two providers, the one in use black, its model's name under it
 *   model_card_open  a provider's models on a card over the screen (blurred behind), the one chosen black
 *   tool_chips       the three sets of tools, a chip with a box each (Web, To-do & calendar, Generative UI)
 */
#include <stdio.h>
#include <string.h>

#include "agentopts.h"
#include "agenttools.h"
#include "ui.h"

double opt_caption(double y, const char *label) {
	text_box(SEMI, 9, MARGIN, y - 4, DW - 2 * MARGIN, OPT_CAP_H, LEFT, DARK, label);
	return y + OPT_CAP_H;
}

#define MR_H 92.0
double model_row(double y, int studio, const char *aname, const char *sname, int hot_a, int hot_s) {
	double w = DW - 2 * MARGIN, hw = w / 2;
	round_frame(MARGIN, y, w, MR_H, MR_H / 2, 2.5, BLACK);
	for (int k = 0; k < 2; k++) {
		int on = k == studio;
		double x = MARGIN + k * hw, ix = x + 4, iw = hw - 8, ih = MR_H - 8;
		char nm[160];
		snprintf(nm, sizeof(nm), "%s", (k ? sname : aname) ? (k ? sname : aname) : "Choose a model");
		if (on) round_rect(ix, y + 4, iw, ih, ih / 2, BLACK);
		int g = on ? WHITE : BLACK;
		text_box(SEMI, 10, ix + 34, y + 10, iw - 84, 38, LEFT, g, k ? "Studio" : "Anthropic");
		fit_text(nm, sizeof(nm), SANS, 9, iw - 84);
		text_box(SANS, 9, ix + 34, y + 46, iw - 84, 34, LEFT, on ? WHITE : DARK, nm);
		double cx = ix + iw - 36, cy = y + MR_H / 2;   /* (›: a card of its models) */
		line(cx - 5, cy - 10, cx + 5, cy, 3.5, g), line(cx + 5, cy, cx - 5, cy + 10, 3.5, g);
		hot(k ? hot_s : hot_a, ix, y + 4, iw, ih, ih / 2);
	}
	return y + MR_H;
}

/* one provider's pill, the whole width (an app's Model or Voice setting, on its page in Apps: 2026-12-07, the user:
 * "the model selector should look like that of the Agents app in the new chat screen"): as model_row's half in use */
double pick_pill(double y, const char *kicker, const char *name, int hot_id) {
	double w = DW - 2 * MARGIN, ix = MARGIN + 4, iw = w - 8, ih = MR_H - 8;
	char nm[160];
	snprintf(nm, sizeof(nm), "%s", name && name[0] ? name : "Choose");
	round_frame(MARGIN, y, w, MR_H, MR_H / 2, 2.5, BLACK);
	round_rect(ix, y + 4, iw, ih, ih / 2, BLACK);
	text_box(SEMI, 10, ix + 34, y + 10, iw - 84, 38, LEFT, WHITE, kicker);
	fit_text(nm, sizeof(nm), SANS, 9, iw - 84);
	text_box(SANS, 9, ix + 34, y + 46, iw - 84, 34, LEFT, WHITE, nm);
	double cx = ix + iw - 36, cy = y + MR_H / 2;
	line(cx - 5, cy - 10, cx + 5, cy, 3.5, WHITE), line(cx + 5, cy, cx - 5, cy + 10, 3.5, WHITE);
	hot(hot_id, ix, y + 4, iw, ih, ih / 2);
	return y + MR_H;
}

/* ---- the card ---- */
#define MC_MAX 64
#define MC_ROW 84.0
#define MC_PER 8
#define MC_W (DW - 2 * MARGIN)
static char mc_title[80], mc_note[200], mc_cur[200], mc_ids[MC_MAX][200], mc_names[MC_MAX][160];
static int mc_n, mc_page;
static void (*mc_pick)(const char *id);
enum { HOT_MC_CARD = 1, HOT_MC_PREV, HOT_MC_NEXT, HOT_MC_ROW0 = 10 };
static int mc_rows(void) { int r = mc_n - mc_page * MC_PER; return r > MC_PER ? MC_PER : r < 1 ? 1 : r; }
static double mc_h(void) { return 150 + mc_rows() * MC_ROW + (mc_n > MC_PER ? 80 : 0) + 70; }
static double mc_y(void) { double h = mc_h(); return h < DH - 80 ? (DH - h) / 2 : 40; }
static Rect mc_area(void) { return drect(MARGIN - 8, mc_y() - 8, MC_W + 16, mc_h() + 16); }
static void mc_draw(void) {
	double x = MARGIN, y = mc_y(), h = mc_h(), bw = MC_W - 60;
	card_frame(x, y, MC_W, h);
	hot_plain(HOT_MC_CARD, x, y, MC_W, h);
	text_box(SEMI, 13, x + 30, y + 24, bw, 50, LEFT, BLACK, mc_title);
	text_wrap(SANS, 9, x + 30, y + 80, bw, 2, 0, LEFT, DARK, mc_note);
	if (!mc_n) text_box(SANS, 10, x + 30, y + 150, bw, MC_ROW - 14, CENTRE, DARK, "None listed yet");
	for (int k = 0; k < MC_PER && mc_page * MC_PER + k < mc_n; k++) {
		int i = mc_page * MC_PER + k, on = !strcmp(mc_cur, mc_ids[i]);
		double ry = y + 150 + k * MC_ROW, rh = MC_ROW - 14;
		char nm[160];
		snprintf(nm, sizeof(nm), "%s", mc_names[i][0] ? mc_names[i] : mc_ids[i]);
		fit_text(nm, sizeof(nm), on ? SEMI : SANS, 10.5, bw - 48);
		if (on) round_rect(x + 30, ry, bw, rh, rh / 2, BLACK);
		else round_frame(x + 30, ry, bw, rh, rh / 2, 2, BLACK);
		text_box(on ? SEMI : SANS, 10.5, x + 54, ry, bw - 48, rh, LEFT, on ? WHITE : BLACK, nm);
		hot(HOT_MC_ROW0 + k, x + 30, ry, bw, rh, rh / 2);
	}
	if (mc_n > MC_PER) {   /* (more than a card holds: ‹ n / m ›) */
		int np = (mc_n + MC_PER - 1) / MC_PER;
		double py = y + 150 + mc_rows() * MC_ROW + 6, bw2 = 120;
		char t[24];
		snprintf(t, sizeof(t), "%d / %d", mc_page + 1, np);
		small_button(HOT_MC_PREV, x + 30, py, bw2, 60, "\xe2\x80\xb9", 0);
		text_box(SANS, 9.5, x + 30 + bw2, py, bw - 2 * bw2, 60, CENTRE, DARK, t);
		small_button(HOT_MC_NEXT, x + 30 + bw - bw2, py, bw2, 60, "\xe2\x80\xba", 0);
	}
	text_box(SANS, 9, x + 30, y + h - 56, bw, 36, CENTRE, GRAY, "A tap outside closes this");
}
static void mc_event(const Ev *e) {
	if (e->type != EV_TAP || e->hot == HOT_MC_CARD) return;
	if (e->hot == HOT_MC_PREV || e->hot == HOT_MC_NEXT) {
		int np = (mc_n + MC_PER - 1) / MC_PER;
		mc_page = (mc_page + (e->hot == HOT_MC_NEXT ? 1 : np - 1)) % np;
		redraw(RD_FAST);
		return;
	}
	int i = mc_page * MC_PER + e->hot - HOT_MC_ROW0;
	void (*pick)(const char *) = mc_pick;
	char id[200] = "";
	if (e->hot >= HOT_MC_ROW0 && i < mc_n) snprintf(id, sizeof(id), "%s", mc_ids[i]);
	pop();   /* (a row, or a tap beside the card: closed) */
	if (id[0] && pick) pick(id), redraw(RD_FAST);
}
static Screen model_card = {.name = "model_card", .draw = mc_draw, .event = mc_event, .overlay = 1, .area = mc_area, .blur = 1};
void model_card_open(const char *title, const char *note, const char *const *ids, const char *const *names, int n, const char *cur,
		     void (*pick)(const char *id)) {
	snprintf(mc_title, sizeof(mc_title), "%s", title);
	snprintf(mc_note, sizeof(mc_note), "%s", note ? note : "");
	snprintf(mc_cur, sizeof(mc_cur), "%s", cur ? cur : "");
	mc_n = n < MC_MAX ? n : MC_MAX, mc_pick = pick, mc_page = 0;
	for (int i = 0; i < mc_n; i++) {
		snprintf(mc_ids[i], sizeof(mc_ids[0]), "%s", ids[i]);
		snprintf(mc_names[i], sizeof(mc_names[0]), "%s", names && names[i] ? names[i] : "");
		if (!strcmp(mc_ids[i], mc_cur)) mc_page = i / MC_PER;   /* (the card opens at the one chosen) */
	}
	push(&model_card);
}

/* ---- the tools ---- */
const int OPT_SET_BIT[OPT_NSETS] = {AT_WEB, AT_CAL, AT_VIEWS};
static const char *const SET_LABEL[OPT_NSETS] = {"Web search", "Calendar & Todo", "Generative UI"};   /* (the user's, 2026-12-04
	evening: "Tools (Web search)(Calendar & Todo)(Generative UI)") */
double tool_chips(double y, int sets, int hot0) {   /* small chips as the modes', black when on */
	double cx = MARGIN, ch = 46, cg = 10;
	for (int i = 0; i < OPT_NSETS; i++) {
		int on = (sets & OPT_SET_BIT[i]) != 0;
		double cw = text_w(SANS, 9, SET_LABEL[i]) + 36;
		if (cx + cw > DW - MARGIN) cx = MARGIN, y += ch + cg;
		if (on) round_rect(cx, y, cw, ch, ch / 2, BLACK);
		else round_rect(cx, y, cw, ch, ch / 2, WHITE), round_frame(cx, y, cw, ch, ch / 2, 2, BLACK);
		text_box(on ? SEMI : SANS, 9, cx, y, cw, ch, CENTRE, on ? WHITE : BLACK, SET_LABEL[i]);
		hot(hot0 + i, cx, y, cw, ch, ch / 2);
		cx += cw + cg;
	}
	return y + ch;
}
