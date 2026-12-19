/*
 * field.c — single-field text input screen (URL, login, password, location, or note):
 *   apps_field       pushes field_screen in plain editor mode (no autocorrect, capitals, or suggestions); Save calls
 *                    DONE with the text trimmed and tabs/newlines collapsed to spaces; [‹] cancels without saving.
 *   apps_note_field  same screen in prose mode (suggestions, autocorrect, and sentence capitalization enabled).
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "editor.h"
#include "keyboard.h"
#include "cyberslate.h"

enum { HOT_F_SAVE = 1, HOT_F_LS = 2 };
static char f_title[64], f_hint[200];
static int f_prose;   /* apps_note_field's: words (suggestions, autocorrect, capitals) */
static void (*f_done)(const char *text);
extern Screen field_screen;
static void field_kb_changed(int on) { (void)on, redraw(RD_FAST); }
static double f_top(void) {
	int nl = f_hint[0] ? text_lines(SANS, 9.5, DW - 2 * MARGIN, f_hint) : 0;
	if (nl > 3) nl = 3;
	return HEADER_H + 20 + nl * line_h(SANS, 9.5) + 28;
}
static void field_ls_done(const LsItem *it, int n, const char *why, void *ctx) {
	(void)why, (void)ctx;
	for (int i = 0; i < n; i++) {
		if (it[i].kind != LS_TEXT || !it[i].path) continue;
		char buf[4096];
		int fd = open(it[i].path, O_RDONLY | O_NOFOLLOW);
		ssize_t r = fd >= 0 ? read(fd, buf, sizeof(buf) - 1) : -1;
		if (fd >= 0) close(fd);
		if (r <= 0) continue;
		buf[r] = 0;
		if (!f_prose) {
			for (char *c = buf; *c; c++)
				if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
		}
		size_t k = strlen(buf);
		while (k && (buf[k - 1] == ' ' || buf[k - 1] == '\n' || buf[k - 1] == '\r')) buf[--k] = 0;
		char *b = buf;
		if (!f_prose) while (*b == ' ') b++;
		ed_set_text(b, (int)strlen(b));
		memset(buf, 0, sizeof(buf));
		redraw(RD_FAST);
		return;
	}
}
static void field_draw(void) {
	double top = f_top();
	double box_bot = KB_TOP - 84;
	clear_screen(WHITE);
	header(f_title, "Save", HOT_F_SAVE);
	text_wrap(SANS, 9.5, MARGIN, HEADER_H + 20, DW - 2 * MARGIN, 3, 0, LEFT, DARK, f_hint);
	round_frame(MARGIN - 6, top - 12, DW - 2 * MARGIN + 12, box_bot - (top - 12), 12, 2, GRAY);
	small_button(HOT_F_LS, DW - MARGIN - 332, KB_TOP - 70, 332, 52, "Paste via LocalSend", 0);
	ed_draw();
}
static void field_event(const Ev *e) {
	if (ed_event(e)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }   /* (not saved) */
	if (e->hot == HOT_F_LS) {
		LsAsk ask = {.who = f_title[0] ? f_title : "Paste", .kinds = "text", .max_files = 1, .auto_close = 1};
		localsend_receive(&ask, field_ls_done, NULL);
		return;
	}
	if (e->hot == HOT_F_SAVE) {
		int n;
		const char *t = ed_text(&n);
		char *v = strndup(t, (size_t)n);
		for (char *c = v; v && *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
		size_t k = v ? strlen(v) : 0;   /* (no spaces at the ends) */
		while (k && v[k - 1] == ' ') v[--k] = 0;
		char *b = v;
		while (b && *b == ' ') b++;
		void (*done)(const char *) = f_done;
		pop();
		if (done && b) done(b);
		free(v);
	}
}
static void field_tick(void) { ed_tick(); }
static void field_flush(void) { ed_flush(); }
static char f_text[1024];
static void field_enter(void) {
	double top = f_top();
	EdOpts o = {.screen = &field_screen, .x = MARGIN, .w = DW - 2 * MARGIN, .pt = 11, .y = top, .bottom = KB_TOP - 94,
		    .bottom_kb = KB_TOP - 94, .fx = MARGIN - 4, .fw = DW - 2 * MARGIN + 8, .kb_changed = field_kb_changed, .plain = !f_prose};
	ed_open(&o, f_text, (int)strlen(f_text), 0);
	ed_set_kb(1);
}
static void field_leave(void) {
	ed_close();
	memset(f_text, 0, sizeof(f_text));
}
Screen field_screen = {.name = "field", .enter = field_enter, .draw = field_draw, .event = field_event, .tick = field_tick,
		       .flush = field_flush, .leave = field_leave, .moves = 1};
static void field_(const char *title, const char *hint, const char *text, void (*done)(const char *)) {
	snprintf(f_title, sizeof(f_title), "%s", title);
	snprintf(f_hint, sizeof(f_hint), "%s", hint);
	snprintf(f_text, sizeof(f_text), "%s", text ? text : "");
	f_done = done;
	push(&field_screen);
}
void apps_field(const char *title, const char *hint, const char *text, void (*done)(const char *)) {
	f_prose = 0, field_(title, hint, text, done);
}
void apps_note_field(const char *title, const char *hint, const char *text, void (*done)(const char *)) {
	f_prose = 1, field_(title, hint, text, done);
}
