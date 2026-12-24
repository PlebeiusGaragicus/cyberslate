/*
 * voicepick.c — the screen a voice is chosen on (voices.h's voice_pick): the slate's own and the Studio's, by group. Who
 * opened it keeps the voice tapped and speaks a sample in it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "speak.h"
#include "ui.h"
#include "voices.h"

/* Full screen, from the Studio's list (voices.c): "kindle:joanna" and "kindle:salli", whichever are installed, unless only
 * the Studio's are asked for; cloned voices (three per row for longer names), then British and American men/women, then
 * other languages on subsequent pages. The list is asked for again on open (at most once a minute) and drawn again if it
 * changed. Tapping a voice hands it to its opener and stays, to audition others; Done or ‹ returns. */
#define PK_CELL 52.0
#define PK_GAP 8.0
#define PK_LABEL 38.0
#define PK_NOTE 34.0
#define PK_TOP (HEADER_H + 10 + PK_NOTE)
#define PK_BOTTOM (DH - 84)
enum { HOT_PK_DONE = 1, HOT_KV0 = 2, HOT_PK0 = 10 };
static VoicePick pk;   /* as asked (its TITLE and CUR kept in the two below) */
static char pk_title[64], pk_cur[64], pk_note[120];
static int pk_page, pk_pages = 1;
/* the groups laid out page by page; DRAW: this page's drawn and its voices made tappable. Returns the pages; *SEL_PAGE
 * (if not NULL): the page with the voice chosen now */
static int pk_layout(int draw, int *sel_page) {
	int npv;
	const StudioVoice *pv = studio_voices(&npv);
	double lx = MARGIN, w = DW - 2 * MARGIN, y = PK_TOP;
	int page = 0;
	if (pk.studio && !studio_here()) {
		if (draw) text_wrap(SANS, 9, lx, y + 10, w, 3, 0, LEFT, GRAY, "The Studio's voices need the Studio's key on this slate.");
		return 1;
	}
	if (!pk.studio) {   /* the slate's own */
		double cw = (w - 3 * PK_GAP) / 4;
		if (draw) text_box(SEMI, 9, lx, y, w, PK_LABEL - 4, LEFT, DARK, "On this slate");
		y += PK_LABEL;
		for (int v = 0, c = 0; v < 2; v++) {
			char j[700], m[700];
			if (!voice_files(v, j, sizeof(j), m, sizeof(m)) && !getenv("CYBERSLATE_PREVIEW")) continue;   /* (previews: both) */
			int sel = !strcmp(VOICE_OWN_ID[v], pk_cur);
			double x = lx + c++ * (cw + PK_GAP);
			if (sel && sel_page) *sel_page = 0;
			if (!draw || pk_page != 0) continue;
			if (sel) round_rect(x, y, cw, PK_CELL, PK_CELL / 2, BLACK);
			else round_frame(x, y, cw, PK_CELL, PK_CELL / 2, 2.5, BLACK);
			text_box(sel ? SEMI : SANS, 10, x, y, cw, PK_CELL, CENTRE, sel ? WHITE : BLACK, VOICE_OWN_NAME[v]);
			hot(HOT_KV0 + v, x, y, cw, PK_CELL, PK_CELL / 2);
		}
		y += PK_CELL + PK_GAP + 4;
		if (!studio_here()) {
			if (draw)
				text_wrap(SANS, 9, lx, y + 10, w, 3, 0, LEFT, GRAY,
					  "The Studio's voices, as in Books, need the Studio's key on this slate.");
			return 1;
		}
	}
	for (int g = 0, i = 0; g < VG_N; g++) {
		int n = 0;
		while (i + n < npv && pv[i + n].group == g) n++;
		if (!n && g != VG_MINE) continue;
		int cols = g == VG_MINE ? 3 : 4, rows = (n + cols - 1) / cols;
		double cw = (w - (cols - 1) * PK_GAP) / cols;
		/* a new page: the other languages start one; a group that doesn't fit whole here but would on a page of its
		 * own; and a group's label goes with its first row */
		double gh = PK_LABEL + (n ? rows * (PK_CELL + PK_GAP) - PK_GAP : 2 * PK_LABEL - 16);
		if (y > PK_TOP && (g == VG_ES || (y + gh > PK_BOTTOM && gh <= PK_BOTTOM - PK_TOP))) page++, y = PK_TOP;
		else if (y + PK_LABEL + PK_CELL > PK_BOTTOM) page++, y = PK_TOP;
		if (draw && page == pk_page) {
			text_box(SEMI, 9, lx, y, w, PK_LABEL - 4, LEFT, DARK, VOICE_GROUP[g]);
			if (g == VG_MINE && n) text_box(SANS, 8, lx + 200, y, w - 200, PK_LABEL - 4, RIGHT, GRAY, "Cloned on the Studio · slower to make");
		}
		y += PK_LABEL;
		if (!n) {   /* (no cloned voice in the Studio's list) */
			if (draw && page == pk_page)
				text_wrap(SANS, 9, lx, y - 6, w, 2, 0, LEFT, GRAY,
					  "None yet. A voice you clone in the Studio's Voices is listed here once the Studio shares it with this slate.");
			y += 2 * PK_LABEL - 16;
		}
		for (int r = 0; r < rows; r++) {
			if (y + PK_CELL > PK_BOTTOM) page++, y = PK_TOP;
			for (int c = 0; c < cols && r * cols + c < n; c++) {
				int k = i + r * cols + c, sel = !strcmp(pv[k].id, pk_cur);
				if (sel && sel_page) *sel_page = page;
				if (!draw || page != pk_page) continue;
				double x = lx + c * (cw + PK_GAP);
				char nm[48];
				snprintf(nm, sizeof(nm), "%s", pv[k].name);
				fit_text(nm, sizeof(nm), sel ? SEMI : SANS, 10, cw - 28);
				if (sel) round_rect(x, y, cw, PK_CELL, PK_CELL / 2, BLACK);
				else round_frame(x, y, cw, PK_CELL, PK_CELL / 2, 2.5, BLACK);
				text_box(sel ? SEMI : SANS, 10, x, y, cw, PK_CELL, CENTRE, sel ? WHITE : BLACK, nm);
				hot(HOT_PK0 + k, x, y, cw, PK_CELL, PK_CELL / 2);
			}
			y += PK_CELL + PK_GAP;
		}
		i += n;
		y += 4;
	}
	return page + 1;
}
static Screen pick_screen;
int voice_pick_up(void) { return top() == &pick_screen; }
void voice_pick_say(const char *note) { snprintf(pk_note, sizeof(pk_note), "%s", note); }
void voice_pick_list_changed(void) {
	if (!voice_pick_up()) return;
	pk_pages = pk_layout(0, NULL);
	if (pk_page >= pk_pages) pk_page = pk_pages - 1;
	redraw(RD_FAST);
}
static void pick_enter(void) {
	studio_voices_load();
	studio_voices_fetch();
	int sp = 0;
	pk_pages = pk_layout(0, &sp);
	pk_page = sp < pk_pages ? sp : 0;
	pk_note[0] = 0;
}
static void pick_leave(void) { if (pk.left) pk.left(); }
static void pick_tick(void) { if (pk.tick) pk.tick(); }
static void pick_draw(void) {
	clear_screen(WHITE);
	header(pk_title, "Done", HOT_PK_DONE);
	text_box(SANS, 9, MARGIN, HEADER_H + 6, DW - 2 * MARGIN, PK_NOTE, LEFT, pk_note[0] ? BLACK : GRAY,
		 pk_note[0] ? pk_note : "Tap a voice to hear it and choose it.");
	pk_pages = pk_layout(1, NULL);
	pager(DH - 76, pk_page, pk_pages);
}
static void pick_event(const Ev *e) {
	if (e->type == EV_SWIPE && pk_pages > 1 && (e->dir == 'l' || e->dir == 'r')) {
		pk_page = (pk_page + (e->dir == 'l' ? 1 : -1) + pk_pages) % pk_pages;
		redraw(RD_FAST);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK || e->hot == HOT_PK_DONE) { pop(); return; }
	if (e->hot == HOT_PREV || e->hot == HOT_NEXT) {
		pk_page = (pk_page + (e->hot == HOT_NEXT ? 1 : -1) + pk_pages) % pk_pages;
		redraw(RD_FAST);
		return;
	}
	int n;
	const StudioVoice *v = studio_voices(&n);
	if ((e->hot >= HOT_KV0 && e->hot < HOT_KV0 + 2) || (e->hot >= HOT_PK0 && e->hot < HOT_PK0 + n)) {   /* chosen, and heard (again, if it was the one chosen) */
		snprintf(pk_cur, sizeof(pk_cur), "%s", e->hot < HOT_PK0 ? VOICE_OWN_ID[e->hot - HOT_KV0] : v[e->hot - HOT_PK0].id);
		pk.chose(pk_cur);
		redraw(RD_FAST);
	}
}
static Screen pick_screen = {.name = "voice-pick", .enter = pick_enter, .leave = pick_leave, .draw = pick_draw,
			     .event = pick_event, .tick = pick_tick, .tick_ms = 200};
void voice_pick(const VoicePick *p) {
	pk = *p;
	snprintf(pk_title, sizeof(pk_title), "%s", p->title);
	snprintf(pk_cur, sizeof(pk_cur), "%s", p->cur);
	push(&pick_screen);
}
