/*
 * agent_home.c — the Assistant's page: the way into the two voices and the list of Blank Slate's kept chats.
 *
 * Row 1: the Personal Assistant (pyapps/assistant: it knows the owner) and its read-only Files. Row 2: Blank Slate
 * (pyapps/blankslate: it knows nothing of them), a fresh chat by one tap. Below: Blank Slate's latest chats, the one
 * held first (chatdoor.h: the list that app writes), All, Pending (a clip or a message waiting) or Working (an answer
 * coming, Answering…); a tap takes one up again, "Recent chats ›" opens all of them there, where one is deleted. ‹ closes the app.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "apps.h"
#include "cfg.h"
#include "cyberslate.h"
#include "icons.h"
#include "pyapp.h"
#include "settings.h"
#include "ui.h"

#define H_ROW_H 106.0
#define HM_ROWS 5
enum { HOT_HM_ALL = 2, HOT_HM_SLATE, HOT_HM_ASSIST, HOT_HM_FILES, HOT_HM_F0 = 20, HOT_HM_ROW0 = 100 };
#define HM_SCAN 200
static char hm_note[160];
static ChatRef hm_all[HM_SCAN], hm_chat[HM_ROWS];
static int hm_n, hm_nall, hm_filter;   /* (filter: 0 All | 1 Pending: clips or messages waiting | 2 Working: an answer coming) */
static void past_when(time_t t, char *o, size_t on) {   /* format timestamp as "Today 7:28 PM", "Yesterday …", or "Oct 4 …" */
	struct tm a, b;
	time_t now = time(NULL);
	localtime_r(&t, &a);
	localtime_r(&now, &b);
	char d[32], h[16];
	strftime(h, sizeof(h), "%I:%M %p", &a);
	struct tm am = a, bm = b;   /* days between the two local midnights */
	am.tm_hour = am.tm_min = am.tm_sec = bm.tm_hour = bm.tm_min = bm.tm_sec = 0, am.tm_isdst = bm.tm_isdst = -1;
	int days = (int)lround(difftime(mktime(&bm), mktime(&am)) / 86400.0);
	if (days == 0) snprintf(d, sizeof(d), "Today");
	else if (days == 1) snprintf(d, sizeof(d), "Yesterday");
	else strftime(d, sizeof(d), a.tm_year == b.tm_year ? "%b %e" : "%b %e, %Y", &a);
	for (char *s = strstr(d, "  "); s; s = strstr(d, "  ")) memmove(s, s + 1, strlen(s));   /* ("Oct  4") */
	snprintf(o, on, "%s %s", d, h[0] == '0' ? h + 1 : h);
}
static void assistant_status(char *o, size_t n) {   /* optional 1-line status written by pyapps/assistant (e.g. held session) */
	char p[700];
	o[0] = 0;
	snprintf(p, sizeof(p), "%s/assistant/status.txt", cs_home);
	if (read_file(p, o, n) > 0) o[strcspn(o, "\r\n")] = 0;
}
static void icon_folder(double cx, double cy, double s, int g) {   /* simple crisp folder glyph for Files */
	double w = s * 0.92, h = s * 0.68, x = cx - w / 2, y = cy - h / 2 + s * 0.05;
	round_frame(x, y, w, h, 8, 2.5, g);
	round_rect(x, y - s * 0.14, w * 0.44, s * 0.18, 5, g);
	line(x + 10, y + h * 0.42, x + w - 10, y + h * 0.42, 2, g);
}
static void icon_voice_bars(double cx, double cy, double s, int g) {   /* (the Voice mode card's five bars, small) */
	static const double H[5] = {0.3, 0.62, 0.92, 0.62, 0.3};
	for (int i = 0; i < 5; i++) round_rect(cx - s * 0.5 + i * s * 0.22, cy - H[i] * s / 2, s * 0.13, H[i] * s, s * 0.065, g);
}
static void draw_filters(double x, double y, double w, double h, int n_pend, int n_work) {
	char l1[32], l2[32];
	snprintf(l1, sizeof(l1), n_pend ? "Pending %d" : "Pending", n_pend);
	snprintf(l2, sizeof(l2), n_work ? "Working %d" : "Working", n_work);
	const char *lbl[3] = {"All", l1, l2};
	double fr[3] = {0.22, 0.39, 0.39}, sx = x;
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 1.5, BLACK);
	for (int i = 0; i < 3; i++) {
		double sw = w * fr[i];
		if (i == hm_filter) round_rect(sx + 2, y + 2, sw - 4, h - 4, (h - 4) / 2, BLACK);
		else if (i > 0 && i - 1 != hm_filter) line(sx, y + 8, sx, y + h - 8, 1.0, LIGHT);
		text_box(SEMI, 7.8, sx + 3, y, sw - 6, h, CENTRE, i == hm_filter ? WHITE : BLACK, lbl[i]);
		hot_shape(HOT_HM_F0 + i, sx, y - 8, sw, h + 16, sx + 2, y + 2, sw - 4, h - 4, (h - 4) / 2);
		sx += sw;
	}
}
static void hm_row(int id, double rx, double rw, double y, const ChatRef *c) {
	char sub[300];
	int about = c->about[0] != 0;
	double tx = rx + (about ? 42 : 0);
	if (c->live) snprintf(sub, sizeof(sub), "Answering\xe2\x80\xa6");
	else if (c->pending) snprintf(sub, sizeof(sub), "%s", os_net_online() ? "Pending \xc2\xb7 ready when opened" : "Pending \xc2\xb7 waiting for Wi-Fi");
	else past_when((time_t)c->when, sub, sizeof(sub));
	if (about) snprintf(sub + strlen(sub), sizeof(sub) - strlen(sub), " \xc2\xb7 %s", c->about);
	if (about) icon_kindle(rx + 16, y + H_ROW_H / 2 - 2, 48, DARK);
	text_box(SEMI, 10.8, tx, y + 10, rx + rw - tx, 42, LEFT, BLACK, c->title[0] ? c->title : "(no question yet)");
	text_box(SANS, 8.8, tx, y + 54, rx + rw - tx, 34, LEFT, DARK, sub);
	hline(rx, rx + rw, y + H_ROW_H - 2, 1.5, LIGHT);
	hot(id, rx - 10, y + 2, rw + 20, H_ROW_H - 6, 14);
}
static void home_draw(void) {
	clear_screen(WHITE);
	header("Assistant", NULL, 0);
	char ast[160];
	assistant_status(ast, sizeof(ast));

	double lx = MARGIN, lw = 434.0;
	double rx = lx + lw + 40.0, rw = DW - MARGIN - rx;
	double y1 = HEADER_H + 20.0, h1 = 196.0;
	double yf = y1 + h1 + 16.0, hf = 114.0;
	double y2 = yf + hf + 16.0, h2 = 196.0;

	/* Left column: Personal Assistant, Assistant Files, and Blank Slate */
	round_rect(lx, y1, lw, h1, 22, BLACK);
	icon_agent(lx + 50, y1 + 64, 62, WHITE);
	text_box(SEMI, 12.6, lx + 96, y1 + 26, lw - 110, 44, LEFT, WHITE, "Personal Assistant");
	text_wrap(SANS, 8.9, lx + 96, y1 + 78, lw - 110, 3, 0, LEFT, LIGHT,
		  ast[0] ? ast : "Knows you \xc2\xb7 Local Studio only \xc2\xb7 Schedule, notes & voice");
	hot(HOT_HM_ASSIST, lx, y1, lw, h1, 22);

	round_rect(lx, yf, lw, hf, 20, WHITE);
	round_frame(lx, yf, lw, hf, 20, 2.5, BLACK);
	icon_folder(lx + 50, yf + hf / 2, 46, BLACK);
	text_box(SEMI, 11.5, lx + 96, yf + 18, lw - 110, 38, LEFT, BLACK, "Assistant Files \xe2\x80\xba");
	text_box(SANS, 8.5, lx + 96, yf + 58, lw - 110, 34, LEFT, DARK, "Cabinet notes & archived sessions");
	hot(HOT_HM_FILES, lx, yf, lw, hf, 20);

	round_rect(lx, y2, lw, h2, 22, WHITE);
	round_frame(lx, y2, lw, h2, 22, 3.0, BLACK);
	icon_voice_bars(lx + 50, y2 + 64, 48, BLACK);
	text_box(SEMI, 13.0, lx + 96, y2 + 26, lw - 110, 44, LEFT, BLACK, "Blank Slate");
	text_wrap(SANS, 8.9, lx + 96, y2 + 78, lw - 110, 3, 0, LEFT, DARK,
		  "Fresh chat \xc2\xb7 No personal memory \xc2\xb7 Books, papers & web");
	hot(HOT_HM_SLATE, lx, y2, lw, h2, 22);

	fill_rect(lx + lw + 19.5, HEADER_H + 18, 1.5, DH - HEADER_H - 36, LIGHT);

	/* Right column: Blank Slate Recent chats + filter */
	double ry = HEADER_H + 16.0;
	if (hm_note[0]) {
		text_wrap(SANS, 9.0, rx, ry + 4, rw, 2, 0, LEFT, BLACK, hm_note);
	} else {
		int n_pend = 0, n_work = 0;
		for (int i = 0; i < hm_nall; i++) n_pend += hm_all[i].pending > 0, n_work += hm_all[i].live;
		double fw = 248.0;
		text_box(SEMI, 10.6, rx, ry, rw - fw - 6, 48, LEFT, BLACK, "Recent chats \xe2\x80\xba");
		hot(HOT_HM_ALL, rx - 8, ry - 2, rw - fw, 52, 12);
		draw_filters(rx + rw - fw, ry + 4, fw, 40, n_pend, n_work);
	}
	ry += 56.0;
	hline(rx, rx + rw, ry - 2, 2.0, BLACK);
	for (int i = 0; i < hm_n; i++, ry += H_ROW_H) hm_row(HOT_HM_ROW0 + i, rx, rw, ry, &hm_chat[i]);
	if (!hm_n) text_wrap(SANS, 10.0, rx + 20, ry + 70, rw - 40, 0, 0, CENTRE, DARK,
			     hm_filter == 1 ? "Nothing pending right now." : hm_filter == 2 ? "Nothing running right now." : "No chats yet. Every Blank Slate chat is kept here.");
}
static void scan(void) {
	hm_nall = chat_list(NULL, hm_all, HM_SCAN), hm_n = 0;
	for (int i = 0; i < hm_nall && hm_n < HM_ROWS; i++)
		if (hm_filter == 0 || (hm_filter == 1 && hm_all[i].pending > 0) || (hm_filter == 2 && hm_all[i].live)) hm_chat[hm_n++] = hm_all[i];
}
static void home_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	hm_note[0] = 0;
	if (e->hot >= HOT_HM_F0 && e->hot < HOT_HM_F0 + 3) { hm_filter = e->hot - HOT_HM_F0; scan(); redraw(RD_FAST); return; }
	Screen *s;
	if (e->hot == HOT_HM_ASSIST || e->hot == HOT_HM_FILES) {
		if ((s = pyapp_screen("assistant"))) {
			logm("assistant: open (%s)", e->hot == HOT_HM_FILES ? "files" : "session");
			pyapp_push_at(s, e->hot == HOT_HM_FILES ? "!files" : "!session");
		} else snprintf(hm_note, sizeof(hm_note), "The Assistant isn't installed yet."), redraw(RD_FAST);
		return;
	}
	int k = e->hot - HOT_HM_ROW0, ok = 1;
	if (e->hot == HOT_HM_SLATE) ok = chat_new();
	else if (e->hot == HOT_HM_ALL) {
		if ((s = pyapp_screen(CHAT_APP))) pyapp_push_at(s, "!kept");
		else ok = 0;
	} else if (k >= 0 && k < hm_n) ok = chat_take(hm_chat[k].id);
	else return;
	if (!ok) snprintf(hm_note, sizeof(hm_note), "Blank Slate isn't installed yet."), redraw(RD_FAST);
}
static void home_enter(void) {
	hm_note[0] = 0;
	scan();
	agent_models_refresh();
}
static void home_resume(void) { scan(); }   /* (back from a chat or the list) */
static void home_tick(void) {   /* (an answer coming: the list says when it has come) */
	static long seen;
	char p[700];
	struct stat st;
	snprintf(p, sizeof(p), "%s/%s/chats.tsv", cs_home, CHAT_APP);
	if (stat(p, &st) == 0 && (long)st.st_mtime != seen) seen = (long)st.st_mtime, scan(), redraw(RD_FAST);
}
Screen agent_home_screen = {.name = "assistant_home", .enter = home_enter, .draw = home_draw, .event = home_event, .resume = home_resume,
			     .tick = home_tick, .tick_ms = 3000};

/* ---- the header's ✦ in Assistant: its settings (RApp.settings) ---------------------------------------------------- */
enum { HOT_SET_MODEL = SETTING_HOT0, HOT_SET_CHAT };
double agent_settings(double y) {
	char m[200] = "", def[200], cur[200];
	LlmModel lm;
	if (llm_models(def, sizeof(def), cur, sizeof(cur)) == 0 && def[0]) llm_model_meta(def, &lm), snprintf(m, sizeof(m), "%s", lm.name[0] ? lm.name : def);
	y = setting_section(y, "THE MODEL");
	y = setting_row(y, HOT_SET_MODEL, "Default model", m[0] ? m : "Not set up");
	return setting_row(y, HOT_SET_CHAT, "Blank Slate's chat settings", "Mode, model, thinking, terse");
}
int agent_settings_tap(const Ev *e) {
	if (e->hot == HOT_SET_MODEL) { agent_default_model_open(); return 1; }
	if (e->hot == HOT_SET_CHAT) {   /* (the chat in front's: For new chats there keeps them as the next chats') */
		Screen *s = pyapp_screen(CHAT_APP);
		if (s) pyapp_push_at(s, "settings");
		return 1;
	}
	return 0;
}
