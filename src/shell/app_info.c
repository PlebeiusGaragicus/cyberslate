/*
 * app_info.c — per-app Settings page (long-press a tile), declared Python settings UI, and Archive card.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agentopts.h"
#include "settings.h"
#include "apps_int.h"

static int info_app;
static int info_in_app;
/* app I's page: this file's (app_info_screen), or for a Python app that draws its own (app.json "settings": NAME) that
 * screen of the app's, pushed over the live app when opened from the header Genie button or opened alone via deep link */
static void apps_info_open_ex(int i, int in_app) {
	const RApp *a = &(*apps_row(i));
	if (a->py_settings) {
		const char *c = strchr(a->py_settings, ':');
		const char *scr = c ? c + 1 : a->py_settings;
		if (in_app && a->screen && top() == a->screen) {
			pyapp_push_at(a->screen, scr);
			return;
		}
		char link[96];
		snprintf(link, sizeof(link), "%.*s:!%s", c ? (int)(c - a->py_settings) : 0, a->py_settings, scr);
		cyberslate_open(link);
		return;
	}
	info_app = i, info_in_app = in_app, push(&app_info_screen);
}
void apps_info_open(int i) { apps_info_open_ex(i, 0); }
int apps_info(const char *id) {   /* app ID's page (the deep link apps:info:ID, for screenshots); 0 = no such app */
	for (int i = 0; i < apps_count(); i++)
		if (!strcmp(apps_row(i)->id, id)) { apps_info_open_ex(i, 0); return 1; }
	return 0;
}

static int genie_target_idx(void) {
	Screen *t = top_drawn();
	if (!t || t->overlay || t->secure || stack_has_secure()) return -1;
	if (t == &apps_screen || t == &settings_screen || t == &experiments_screen || t == &app_info_screen ||
	    t == &lock_screen || t == &unlock_screen)
		return -1;
	const char *front = cyberslate_front_now();
	if (!front || !*front || !strcmp(front, "apps") || !strcmp(front, "utilities") || !strcmp(front, "settings"))
		return -1;
	const char *id = (!strcmp(front, "assistant") || !strcmp(front, "blankslate") || !strcmp(front, "agent")) ? "chat"
		       : (!strcmp(front, "podcasts") || !strcmp(front, "audiobooks")) ? (apps_find_idx("audio") >= 0 ? "audio" : front)
		       : (!strcmp(front, "todo") || !strcmp(front, "day") || !strcmp(front, "tomorrow") || !strcmp(front, "today")) ? "calendar"
		       : front;
	if (pyapp_screen_is(id, "settings") || pyapp_screen_is(id, "calendar_settings") || pyapp_screen_is(id, "todosettings") ||
	    pyapp_screen_is("blankslate", "blankslate_settings"))
		return -1;
	int idx = apps_find_idx(id);
	if (idx < 0) return -1;
	const RApp *a = apps_row(idx);
	if (a->util == 1) return -1;   /* already inside a System Settings page */
	const char *nm = NULL, *sub = NULL;
	int sw_on = 0;
	PySetting ps;
	int has = a->vibe || (a->settings != NULL) || (a->py_settings != NULL) ||
		  (a->py && (pyapp_switch(a->id, 0, &nm, &sub, &sw_on) || pyapp_setting(a->id, 0, &ps)));
	return has ? idx : -1;
}
int apps_genie_show(void) { return genie_target_idx() >= 0; }
void apps_genie_open(void) {
	int idx = genie_target_idx();
	if (idx >= 0) apps_info_open_ex(idx, 1);
}

/* ---- an app's page: Settings ------------------------------------------------------------------------------------ */
/* Per-app settings page (hold an app tile): displays the tile, name, and a small Open button in one top row, with all
 * of the app's settings directly below in a band scrolled by up/down swipe on release (no nested settings drill-down).
 * C apps provide RApp.settings / .settings_tap using toolkit/settings.h; Python apps use declared kit.Settings
 * (pyapp_setting) and app.json switches. Apps needing custom UI (e.g. Calendar's list of calendar URLs) declare
 * app.json "settings": NAME and draw their own screen starting with the same top row (apps_page_head / d.app_head). */
enum { HOT_OPEN = 1, HOT_ARCHIVE = 2, HOT_CHANGE = 3, HOT_PYSW = SETTING_HOT0 + 91, HOT_PYF = SETTING_HOT0 + 120 };   /* (HOT_PYSW + I:
	its switch I; HOT_PYF + 20 * I + K: its declared setting I, choice K) */
#define INFO_TOP (HEADER_H + (DH < 900 ? 118.0 : 180.0))   /* the band of settings: from here to the foot */
static double info_off, info_h;          /* how far it is scrolled; how tall the rows were at the last draw */
static const char *info_py(const RApp *a) { return a->py ? a->id : NULL; }
static void info_enter(void) {
	info_off = 0;
	if (info_py(apps_row(info_app))) pyapp_settings_want(info_py(apps_row(info_app)));
}
/* the page's top row: the tile, the name and its line, plus Open when viewed from outside the app */
static void page_head(int i, int hot_open) {
	const RApp *a = &(*apps_row(i));
	int sm = DH < 900;
	double y = HEADER_H + (sm ? 12 : 24), ts = sm ? 84 : 100, bw = (!info_in_app && hot_open > 0) ? 150 : 0;
	double tx = MARGIN + ts + 22, tw = DW - 2 * MARGIN - (ts + 22) - (bw > 0 ? bw + 16 : 0);
	apps_draw_tile(i, MARGIN + ts / 2, y + ts / 2, ts);
	text_box(BOLD, 14, tx, y - 2, tw, 46, LEFT, BLACK, a->name);
	text_wrap(SANS, 9.5, tx, y + 44, tw, 2, 0, LEFT, DARK, a->what);
	if (bw > 0) button(hot_open, DW - MARGIN - bw, y + (ts - 60) / 2, bw, 60, "Open", 1);
	hline(MARGIN, DW - MARGIN, INFO_TOP - 6, 1.5, LIGHT);
}
void apps_page_head(const char *id, int hot_open) {
	int i = apps_find_idx(id);
	if (apps_count() && i >= 0) page_head(i, hot_open);
}
static double info_rows(const RApp *a, double y) {
	const char *nm, *sub;
	int on;
	PySetting s;
	const char *pid = info_py(a);
	if (!a->py && a->settings) y = a->settings(y);   /* (a C app's own rows first; the Python app's it also shows under them) */
	for (int i = 0; pid && i < 8 && pyapp_setting(pid, i, &s); i++) {   /* (what its code declares) */
		const char *labs[PYSET_MAX];
		for (int k = 0; k < s.n; k++) labs[k] = s.names[k];
		if (s.heading[0]) {
			for (char *c = s.heading; *c; c++) *c = (char)toupper((unsigned char)*c);
			y = setting_section(y, s.heading);
		}
		if (s.kind == 's') { y = setting_switch(y, HOT_PYF + 20 * i, s.label, s.note, s.cur); continue; }
		if (s.kind == 'd' || s.kind == 'n' || s.kind == 't') {   /* (a date, a number, a line of text: a row, a note under it) */
			char v[200] = "Not set";
			if (s.kind == 'd' && s.value[0]) date_label(s.value, v, sizeof(v));
			else if (s.value[0]) snprintf(v, sizeof(v), "%s", s.value);
			if (s.kind == 'n') y = setting_stepper(y, HOT_PYF + 20 * i, HOT_PYF + 20 * i + 1, s.label, v);
			else y = setting_row(y, HOT_PYF + 20 * i, s.label, v);
			if (s.note[0]) text_box(SANS, 9, MARGIN, y - 2, DW - 2 * MARGIN, 36, LEFT, GRAY, s.note), y += 38;
			continue;
		}
		if (s.kind == 'c') y = setting_choice(y, s.label, labs, s.n, s.cur, HOT_PYF + 20 * i);
		else {   /* (a model or a voice: the Agent's pill opening a selection card) */
			if (s.kind == 'v') studio_voices_fetch();   /* (once a minute at most; the page is drawn again when it changed) */
			y = opt_caption(y + 8, s.label[0] ? s.label : s.kind == 'v' ? "Voice" : "Model");
			y = pick_pill(y, "Studio", s.cur >= 0 ? s.names[s.cur] : NULL, HOT_PYF + 20 * i) + 24;
		}
		if (s.note[0]) text_box(SANS, 9, MARGIN, y - 10, DW - 2 * MARGIN, 36, LEFT, GRAY, s.note), y += 34;
	}
	for (int i = 0; a->py && pyapp_switch(a->id, i, &nm, &sub, &on); i++) y = setting_switch(y, HOT_PYSW + i, nm, sub, on);   /* (its
		app.json's switches: rows here, as the C apps' are) */
	if (a->py && a->settings) y = a->settings(y);
	return y;
}
/* Every vibe-coded app automatically gets Archive and Change buttons pinned at the foot of its settings page.
 * Archiving hides the tile without deleting files (recoverable via Settings › Hidden apps) and always asks first in a
 * confirmation card explaining how to restore it. */
#define ARCHIVE_H 104.0
enum { HOT_AR_YES = 1, HOT_AR_NO };
#define AR_H 420.0
#define AR_X (MARGIN + 10)
#define AR_W (DW - 2 * AR_X)
#define AR_Y ((DH - AR_H) / 2)
extern Screen archive_card;
static Rect ar_area(void) { return drect(AR_X - 4, AR_Y - 4, AR_W + 12, AR_H + 14); }
static void ar_draw(void) {
	const RApp *a = apps_row(info_app);
	char t[120];
	double x = AR_X + 36, w = AR_W - 72;
	card_frame(AR_X, AR_Y, AR_W, AR_H);
	snprintf(t, sizeof(t), "Archive %s?", a->name);
	text_box(BOLD, 14, x, AR_Y + 24, w, 60, CENTRE, BLACK, t);
	text_wrap(SANS, 10, x, AR_Y + 96, w, 4, 0, CENTRE, DARK,
		  "Its tile leaves Apps. Nothing is deleted: the app and everything it keeps stay on this Kindle. "
		  "To get it back: Settings \xe2\x80\xba Hidden apps, and switch it on.");
	button(HOT_AR_NO, x, AR_Y + AR_H - 116, w / 2 - 10, 84, "Cancel", 0);
	button(HOT_AR_YES, x + w / 2 + 10, AR_Y + AR_H - 116, w / 2 - 10, 84, "Archive", 1);
}
static void ar_event(const Ev *e) {
	const RApp *a = apps_row(info_app);
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_AR_YES) {
		logm("apps: %s archived", a->id);
		app_set_hidden(a->id, 1);
		pop();   /* the card, */
		pop();   /* … and the page: Apps, without its tile */
		toast("Archived");
	} else if (e->hot == HOT_AR_NO) pop();
}
Screen archive_card = {.name = "archive_card", .draw = ar_draw, .event = ar_event, .overlay = 1, .area = ar_area, .blur = 1};
static void info_draw(void) {
	const RApp *a = apps_row(info_app);
	clear_screen(WHITE);
	header(a->name, NULL, 0);
	double band = DH - INFO_TOP - (a->vibe ? ARCHIVE_H : 0);
	page_head(info_app, HOT_OPEN);
	if (a->vibe) {   /* (pinned: Archive, and Change beside it: the Vibe code app, opened on this app) */
		double bw = (DW - 2 * MARGIN - 20) / 2;
		button(HOT_ARCHIVE, MARGIN, DH - ARCHIVE_H + 6, bw, 76, "Archive", 0);
		button(HOT_CHANGE, MARGIN + bw + 20, DH - ARCHIVE_H + 6, bw, 76, "Change", 0);
	}
	double max = info_h > band ? info_h - band : 0;
	if (info_off > max) info_off = max;
	Rect old = current_clip();
	set_clip(drect(0, INFO_TOP, DW, band));
	hots_band(INFO_TOP, band);
	info_h = info_rows(a, INFO_TOP - info_off) - (INFO_TOP - info_off) + 24;
	hots_band(0, 0);
	set_clip(old);
	if (info_h > band) {   /* more than fits: a thin bar at the right, where the band is in it */
		double bh = band * band / info_h, by = INFO_TOP + (band - bh) * info_off / (info_h - band);
		round_rect(DW - 10, by, 5, bh, 2.5, DARK);
	}
}
static char set_date[11], set_was[11];   /* a declared date being picked (its row tapped), and what it was */
static int set_i, set_dating;
static void set_text_done(const char *text) {   /* a declared line of text, typed and saved */
	pyapp_setting_set(info_py(apps_row(info_app)), set_i, text);
	redraw(RD_FAST);
}
static void info_resume(void) {
	if (set_dating && strcmp(set_date, set_was)) pyapp_setting_set(info_py(apps_row(info_app)), set_i, set_date);
	set_dating = 0;
}
static void pick_card_picked(const char *k) {   /* (a row of the card: its index) */
	pyapp_setting_pick(info_py(apps_row(info_app)), set_i, atoi(k));
}
static void pick_card(const PySetting *s) {   /* a model's or a voice's card: its rows are the setting's choices by index */
	static char ks[PYSET_MAX][8];
	const char *ids[PYSET_MAX], *names[PYSET_MAX];
	for (int k = 0; k < s->n; k++) snprintf(ks[k], sizeof(ks[k]), "%d", k), ids[k] = ks[k], names[k] = s->names[k];
	model_card_open(s->kind == 'v' ? "Voices" : "Your Studio",
			s->kind == 'v' ? "Your Studio's voices, yours first. Heard through headphones." : "Answered by your ABVStudio.",
			ids, names, s->n, s->cur >= 0 ? ks[s->cur] : "", pick_card_picked);
}
static void info_event(const Ev *e) {
	const RApp *a = apps_row(info_app);
	double band = DH - INFO_TOP - (a->vibe ? ARCHIVE_H : 0), max = info_h > band ? info_h - band : 0;
	if ((e->type == EV_SWIPE && (e->dir == 'u' || e->dir == 'd')) || e->type == EV_KEY) {   /* the rows, most of a band at a time */
		if (max <= 0) return;
		int down = e->type == EV_KEY ? strcmp(e->key, "pageup") != 0 : e->dir == 'u';
		double to = info_off + (down ? 1 : -1) * band * 0.7;
		to = to < 0 ? 0 : to > max ? max : to;
		if (to != info_off) info_off = to, redraw(RD_FAST);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_OPEN) { pop(); cyberslate_open(a->id); return; }
	if (e->hot == HOT_ARCHIVE && a->vibe) { push(&archive_card); return; }
	if (e->hot == HOT_CHANGE && a->vibe) {   /* open Vibe code to modify this app ("vibecoder:change:ID") */
		char link[96];
		snprintf(link, sizeof(link), "vibecoder:change:%s", a->id);
		pop();
		cyberslate_open(link);
		return;
	}
	if (a->py && e->hot >= HOT_PYSW && e->hot < HOT_PYSW + 8) { pyapp_switch_flip(a->id, e->hot - HOT_PYSW); redraw(RD_FAST); return; }
	if (info_py(a) && e->hot >= HOT_PYF && e->hot < HOT_PYF + 20 * 8) {
		PySetting s;
		int i = (e->hot - HOT_PYF) / 20;
		if (!pyapp_setting(info_py(a), i, &s)) return;
		if (s.kind == 'd') {   /* (the month over the page, with years; kept at the resume) */
			snprintf(set_date, sizeof(set_date), "%s", s.value), snprintf(set_was, sizeof(set_was), "%s", s.value);
			set_i = i, set_dating = 1;
			date_pick_years(set_date, 1);
			return;
		}
		if (s.kind == 't') {
			set_i = i;
			apps_note_field(s.label, s.note, s.value, set_text_done);
			return;
		}
		if (s.kind == 'm' || s.kind == 'v') { set_i = i, pick_card(&s); return; }
		pyapp_setting_pick(info_py(a), i, (e->hot - HOT_PYF) % 20);
		redraw(RD_FAST);
		return;
	}
	if (a->settings_tap) a->settings_tap(e);
}
Screen app_info_screen = {.name = "app_info", .draw = info_draw, .event = info_event, .enter = info_enter, .resume = info_resume};
