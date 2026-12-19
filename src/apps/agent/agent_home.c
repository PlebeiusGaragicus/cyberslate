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

#define H_ROW_H 104.0
#define HM_Y1 (HEADER_H + 22)
#define HM_H1 142.0
#define HM_Y2 (HM_Y1 + HM_H1 + 16)
#define HM_H2 132.0
#define HM_ROWS 5
#define HM_LIST_Y (DH - 14 - HM_ROWS * H_ROW_H - 62)   /* "Recent chats ›": its HM_ROWS rows end at the screen's foot */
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
		text_box(SEMI, 8.0, sx + 4, y, sw - 8, h, CENTRE, i == hm_filter ? WHITE : BLACK, lbl[i]);
		hot_shape(HOT_HM_F0 + i, sx, y - 8, sw, h + 16, sx + 2, y + 2, sw - 4, h - 4, (h - 4) / 2);
		sx += sw;
	}
}
static void hm_row(int id, double y, const ChatRef *c) {
	char sub[300];
	int about = c->about[0] != 0;
	double tx = MARGIN + (about ? 44 : 0);
	if (c->live) snprintf(sub, sizeof(sub), "Answering\xe2\x80\xa6");
	else if (c->pending) snprintf(sub, sizeof(sub), "%s", wifi_online() ? "Pending \xc2\xb7 ready when it is opened" : "Pending \xc2\xb7 waiting for Wi-Fi");
	else past_when((time_t)c->when, sub, sizeof(sub));
	if (about) snprintf(sub + strlen(sub), sizeof(sub) - strlen(sub), " \xc2\xb7 %s", c->about);
	if (about) icon_kindle(MARGIN + 16, y + H_ROW_H / 2 - 2, 52, DARK);
	text_box(SEMI, 11.5, tx, y + 10, DW - MARGIN - tx, 44, LEFT, BLACK, c->title[0] ? c->title : "(no question yet)");
	text_box(SANS, 9.5, tx, y + 54, DW - MARGIN - tx, 36, LEFT, DARK, sub);
	hline(MARGIN, DW - MARGIN, y + H_ROW_H - 2, 1.5, LIGHT);
	hot(id, MARGIN - 14, y + 2, DW - 2 * MARGIN + 28, H_ROW_H - 6, 14);
}
static void home_draw(void) {
	clear_screen(WHITE);
	header("Assistant", NULL, 0);
	double full_w = DW - 2 * MARGIN, gap = 16;
	double fw = 162, aw = full_w - fw - gap;
	char ast[160];
	assistant_status(ast, sizeof(ast));
	round_rect(MARGIN, HM_Y1, aw, HM_H1, 22, BLACK);
	icon_agent(MARGIN + 60, HM_Y1 + HM_H1 / 2, 68, WHITE);
	text_box(SEMI, 14.5, MARGIN + 112, HM_Y1 + 26, aw - 126, 46, LEFT, WHITE, "Personal Assistant");
	text_box(SANS, 9.0, MARGIN + 112, HM_Y1 + 76, aw - 126, 42, LEFT, LIGHT,
		 ast[0] ? ast : "Knows you \xc2\xb7 Local \xc2\xb7 Voice-first");
	hot(HOT_HM_ASSIST, MARGIN, HM_Y1, aw, HM_H1, 22);
	double fx = MARGIN + aw + gap;
	round_rect(fx, HM_Y1, fw, HM_H1, 22, WHITE);
	round_frame(fx, HM_Y1, fw, HM_H1, 22, 3, BLACK);
	icon_folder(fx + fw / 2, HM_Y1 + 50, 50, BLACK);
	text_box(SEMI, 10.5, fx + 8, HM_Y1 + 90, fw - 16, 36, CENTRE, BLACK, "Files \xe2\x80\xba");
	hot(HOT_HM_FILES, fx, HM_Y1, fw, HM_H1, 22);
	round_rect(MARGIN, HM_Y2, full_w, HM_H2, 22, WHITE);
	round_frame(MARGIN, HM_Y2, full_w, HM_H2, 22, 3, BLACK);
	icon_voice_bars(MARGIN + 60, HM_Y2 + HM_H2 / 2, 50, BLACK);
	text_box(SEMI, 14.5, MARGIN + 112, HM_Y2 + 22, full_w - 126, 46, LEFT, BLACK, "Blank Slate");
	text_box(SANS, 9.0, MARGIN + 112, HM_Y2 + 72, full_w - 126, 40, LEFT, DARK, "Fresh \xc2\xb7 No personal memory");
	hot(HOT_HM_SLATE, MARGIN, HM_Y2, full_w, HM_H2, 22);
	double y = HM_LIST_Y > HM_Y2 + HM_H2 + 20 ? HM_LIST_Y : HM_Y2 + HM_H2 + 20;
	if (hm_note[0]) text_wrap(SANS, 9, MARGIN, y + 2, DW - 2 * MARGIN, 2, 0, LEFT, BLACK, hm_note);
	else {
		int n_pend = 0, n_work = 0;
		for (int i = 0; i < hm_nall; i++) n_pend += hm_all[i].pending > 0, n_work += hm_all[i].live;
		text_box(SEMI, 12.5, MARGIN, y, 330, 54, LEFT, BLACK, "Recent chats \xe2\x80\xba");
		hot(HOT_HM_ALL, MARGIN - 10, y - 4, 300, 60, 12);
		double fw = 414.0;
		draw_filters(DW - MARGIN - fw, y + 6, fw, 42, n_pend, n_work);
	}
	y += 58;
	hline(MARGIN, DW - MARGIN, y - 2, 2, BLACK);
	for (int i = 0; i < hm_n; i++, y += H_ROW_H) hm_row(HOT_HM_ROW0 + i, y, &hm_chat[i]);
	if (!hm_n) text_wrap(SANS, 10.5, MARGIN + 40, y + 60, DW - 2 * MARGIN - 80, 0, 0, CENTRE, DARK,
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

/* ---- Apps › hold Assistant: its settings (RApp.settings) ---------------------------------------------------------- */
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
