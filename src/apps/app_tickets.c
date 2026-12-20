/*
 * Tickets (Settings › Tickets) — feedback notes and crash reports with optional screenshots,
 * synced to the dev machine via tools/vibecode.sh.
 *
 * Stored in CYBERSLATE_HOME/vibecode/T-YYYYMMDD-HHMMSS.txt (plus optional .png), numbered sequentially
 * via vibecode/.last, with header fields: number, created, from, screenshot, markup, status (open|done|ignored), seen.
 * Marked-up screenshots (markup.c) highlight regions for the developer: ID.png holds the screenshot composited with
 * red marks, ID.orig.png keeps the original unedited capture, ID.marks stores the stroke points (so re-opening Markup
 * lets Undo remove previous strokes), and the ticket header records a "markup:" line.
 */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "editor.h"
#include "json.h"
#include "keyboard.h"
#include "cyberslate.h"

int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);
int stbi_info(char const *filename, int *x, int *y, int *comp);

#define MAXT 400
typedef struct { char id[32], first[120], status[16]; int shot, num, seen; } Ticket;
static Ticket tk[MAXT];
static int ntk;               /* the list */
static char cur_id[32];       /* the ticket shown on ticket_screen / ticket_more_screen */
static char del_id[32];       /* the ticket confirmed for deletion */
static char pend_shot[64];    /* the screenshot waiting for the text (an ID's .png), "" none */
static char pend_from[32];

static Ticket *cur_ticket(void) {
	if (!cur_id[0]) return NULL;
	for (int i = 0; i < ntk; i++)
		if (!strcmp(tk[i].id, cur_id)) return &tk[i];
	return NULL;
}

static void dir(char *p, size_t n) { snprintf(p, n, "%s/vibecode", cs_home); }
static void path_of(const char *id, const char *ext, char *p, size_t n) {
	char d[600];
	dir(d, sizeof(d));
	snprintf(p, n, "%s/%s.%s", d, id, ext);
}
/* ---- a screenshot's markup ------------------------------------------------------------------------------------- */
static float *mk_pts;
static int mk_n;
static Gray mk_base;   /* the picture as taken, full size (while it's marked up) */
static char mk_id[32];
static void (*mk_after)(void);
#define MK_LINE "markup: red marks on the screenshot (what the note points at)"
static void mark_header(const char *id);
static void marked(void) {   /* Done: ID.png the picture with its marks, ID.orig.png as taken, ID.marks the strokes */
	char png[700], orig[700], mk[700];
	path_of(mk_id, "png", png, sizeof(png)), path_of(mk_id, "orig.png", orig, sizeof(orig)), path_of(mk_id, "marks", mk, sizeof(mk));
	if (mk_base.px) {
		if (!exists(orig) && !stbi_write_png(orig, mk_base.w, mk_base.h, 1, mk_base.px, mk_base.w)) logm("tickets: can't keep %s", orig);
		else if (markup_png(png, mk_base.px, mk_base.w, mk_base.h, mk_base.w, mk_pts, mk_n) != 0) logm("tickets: can't write %s", png);
		if (mk_n) markup_save(mk, mk_pts, mk_n);
		else unlink(mk);
		logm("tickets: %s marked up (%d points)", mk_id, mk_n);
	}
	gray_free(&mk_base);
	mark_header(mk_id);
	if (mk_after) mk_after();
}
/* ID's screenshot marked up (its marks so far on it); AFTER once it's Done */
static void shot_markup(const char *id, void (*after)(void)) {
	char png[700], orig[700], mk[700];
	int w, h, n;
	path_of(id, "png", png, sizeof(png)), path_of(id, "orig.png", orig, sizeof(orig)), path_of(id, "marks", mk, sizeof(mk));
	const char *base = exists(orig) ? orig : png;
	gray_free(&mk_base);
	if (!stbi_info(base, &w, &h, &n)) { logm("tickets: no screenshot to mark up (%s)", base); return; }
	mk_base = image_load(base, w, h);
	if (!mk_base.px || (!mk_pts && !(mk_pts = malloc(sizeof(float) * 2 * MARKUP_MAX)))) { gray_free(&mk_base); return; }
	mk_n = exists(orig) ? markup_load(mk, mk_pts, MARKUP_MAX) : 0;
	snprintf(mk_id, sizeof(mk_id), "%s", id), mk_after = after;
	markup_open(mk_base.px, mk_base.w, mk_base.h, mk_base.w, mk_pts, &mk_n, MARKUP_MAX, marked);
}
static void new_id(char *o, size_t n) {
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(o, n, "T-%Y%m%d-%H%M%S", &tm);
}
/* Scan vibecode/T-*.txt headers without clobbering the UI's tk[] array: returns the highest ticket number on disk,
 * and if check_num > 0 sets *num_open = 1 when that ticket exists and is neither done nor ignored. */
static int scan_tickets_meta(int check_num, int *num_open) {
	char d[600];
	dir(d, sizeof(d));
	int max_n = 0;
	if (num_open) *num_open = 0;
	DIR *dp = opendir(d);
	struct dirent *e;
	while (dp && (e = readdir(dp))) {
		size_t l = strlen(e->d_name);
		if (strncmp(e->d_name, "T-", 2) || l < 6 || strcmp(e->d_name + l - 4, ".txt") || l - 4 >= sizeof(tk[0].id)) continue;
		char p[700], b[1024] = "";
		snprintf(p, sizeof(p), "%s/%s", d, e->d_name);
		if (read_file(p, b, sizeof(b)) <= 0) continue;
		char *body = strstr(b, "\n\n");
		int num = 0;
		char st[16] = "";
		for (char *sv, *ln = strtok_r(body ? (*body = 0, b) : b, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
			if (!strncmp(ln, "number: ", 8)) num = atoi(ln + 8);
			else if (!strncmp(ln, "status: ", 8)) snprintf(st, sizeof(st), "%s", ln + 8);
		}
		if (num > max_n) max_n = num;
		if (check_num > 0 && num == check_num && strcmp(st, "done") && strcmp(st, "ignored") && num_open) *num_open = 1;
	}
	if (dp) closedir(dp);
	return max_n;
}
/* the numbers: the highest ever given (vibecode/.last, or a ticket's if higher) */
static int last_num(void) {
	char d[600], p[700], b[16] = "";
	dir(d, sizeof(d)), snprintf(p, sizeof(p), "%s/.last", d);
	read_file(p, b, sizeof(b));
	int n = atoi(b), m = scan_tickets_meta(0, NULL);
	return m > n ? m : n;
}
static void set_last(int n) {
	char d[600], p[700], b[16];
	dir(d, sizeof(d)), snprintf(p, sizeof(p), "%s/.last", d), snprintf(b, sizeof(b), "%d\n", n);
	write_file(p, b);
}
/* "Nov 13, 4:02 PM" from the ID (T-YYYYMMDD-HHMMSS) */
static void when_of(const char *id, char *o, size_t n) {
	struct tm tm = {0};
	if (sscanf(id, "T-%4d%2d%2d-%2d%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min) != 5) { snprintf(o, n, "%s", id); return; }
	static const char *M[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	int h = tm.tm_hour % 12 ? tm.tm_hour % 12 : 12;
	snprintf(o, n, "%s %d, %d:%02d %s", M[(tm.tm_mon + 11) % 12], tm.tm_mday, h, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
}
static int cmp_desc(const void *a, const void *b) { return strcmp(((const Ticket *)b)->id, ((const Ticket *)a)->id); }
static void load(void) {
	char d[600];
	dir(d, sizeof(d));
	ntk = 0;
	DIR *dp = opendir(d);
	struct dirent *e;
	while (dp && (e = readdir(dp)) && ntk < MAXT) {
		size_t l = strlen(e->d_name);
		if (strncmp(e->d_name, "T-", 2) || l < 6 || strcmp(e->d_name + l - 4, ".txt") || l - 4 >= sizeof(tk[0].id)) continue;
		Ticket *t = &tk[ntk];
		memset(t, 0, sizeof(*t));
		snprintf(t->id, sizeof(t->id), "%.*s", (int)(l - 4), e->d_name);
		char p[700], b[4096] = "";
		path_of(t->id, "txt", p, sizeof(p));
		if (read_file(p, b, sizeof(b)) <= 0) continue;
		char *body = strstr(b, "\n\n");
		for (char *sv, *ln = strtok_r(body ? (*body = 0, b) : b, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
			if (!strncmp(ln, "status: ", 8)) snprintf(t->status, sizeof(t->status), "%s", ln + 8);
			else if (!strncmp(ln, "number: ", 8)) t->num = atoi(ln + 8);
			else if (!strncmp(ln, "screenshot: ", 12)) t->shot = 1;
			else if (!strncmp(ln, "seen: ", 6)) t->seen = 1;
		}
		if (body) snprintf(t->first, sizeof(t->first), "%.*s", (int)strcspn(body + 2, "\n"), body + 2);
		ntk++;
	}
	if (dp) closedir(dp);
	qsort(tk, (size_t)ntk, sizeof(Ticket), cmp_desc);
}

/* ---- writing one ------------------------------------------------------------------------------------------------- */
extern Screen tickets_screen;
/* Filed from the control center: returns straight to the underlying app and shows a brief confirmation card for 2 s
 * (tapping or swiping dismisses it early), avoiding stacking the ticket list on top of the app. */
#define FILED_MS 2000.0
static char filed_msg[64];
static double filed_at;
static Rect filed_area(void) { return drect(MARGIN + 60, DH / 2 - 70, DW - 2 * MARGIN - 120, 140); }
static void filed_draw(void) {
	double x = MARGIN + 70, y = DH / 2 - 60, w = DW - 2 * MARGIN - 140, h = 112;
	card_frame(x, y, w, h);
	icon_tickets(x + 62, y + h / 2, 56, BLACK);
	text_box(SEMI, 12, x + 110, y, w - 130, h, LEFT, BLACK, filed_msg[0] ? filed_msg : "Ticket #50 filed");   /* (previews) */
	hot(1, x, y, w, h, 18);
}
static void filed_event(const Ev *e) { if (e->type == EV_TAP || e->type == EV_SWIPE) pop(); }
static void filed_tick(void);
Screen tickets_filed_screen = {.name = "vibecode_filed", .draw = filed_draw, .event = filed_event, .tick = filed_tick,
				.overlay = 1, .area = filed_area, .tick_ms = 250};
static void filed_tick(void) {
	if (now_ms() - filed_at >= FILED_MS && top() == &tickets_filed_screen) pop();
}
static void save(const char *text) {
	if (!*text) { logm("vibe code: empty: not saved"); return; }
	char d[600], id[32], p[700], when[40], b[4400];
	dir(d, sizeof(d));
	mkdir(d, 0755);
	int num = last_num() + 1;
	if (pend_shot[0]) snprintf(id, sizeof(id), "%.*s", (int)(strlen(pend_shot) - 4), pend_shot);
	else new_id(id, sizeof(id));
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M %Z", &tm);
	char mk[700];
	path_of(id, "marks", mk, sizeof(mk));
	snprintf(b, sizeof(b), "number: %d\ncreated: %s\nfrom: %s\n%s%s%s%sstatus: open\n\n%s\n", num, when, pend_from[0] ? pend_from : "vibecode",
		 pend_shot[0] ? "screenshot: " : "", pend_shot, pend_shot[0] ? "\n" : "", pend_shot[0] && exists(mk) ? MK_LINE "\n" : "", text);
	path_of(id, "txt", p, sizeof(p));
	if (write_file(p, b) != 0) logm("vibe code: can't write %s", p);
	else set_last(num), logm("vibe code: #%d %s filed (%s%s)", num, id, pend_from[0] ? pend_from : "vibecode", pend_shot[0] ? ", a screenshot" : "");
	pend_shot[0] = pend_from[0] = 0;
	if (top() == &tickets_screen) { load(), redraw(RD_FAST); return; }   /* filed from Tickets list: stay on the list */
	snprintf(filed_msg, sizeof(filed_msg), "Ticket #%d filed", num);   /* (from the control center: back there) */
	filed_at = now_ms();
	push(&tickets_filed_screen);
}
/* New-ticket compose screen: prompt ("What do you want to change?"), multiline editor, and an optional screenshot
 * thumbnail on the right (tapping expands it full-screen; tapping again returns to editing). */
#define C_TOP (HEADER_H + (DH < 900 ? 58.0 : 76.0))
#define C_TW (DW > 900 ? 196.0 : 150.0)
#define C_TH (DH < 900 ? 124.0 : (C_TW * 1448 / 1072))
enum { HOT_CSAVE = 1, HOT_CSHOT = 2, HOT_CINC = 3, HOT_CMARK = 4 };
static Gray c_thumb, c_whole;
static int c_view;   /* the screenshot shown whole */
static int c_include = 1;   /* Include checkbox under the thumbnail: when unchecked, Save files text only and deletes
			     * the pending screenshot files */
extern Screen tickets_new_screen;
static void c_shot_path(char *p, size_t n) {
	char d[600];
	dir(d, sizeof(d));
	snprintf(p, n, "%s/%s", d, pend_shot);
}
static void c_kb_changed(int on) { (void)on, redraw(RD_FAST); }
static void c_draw(void) {
	clear_screen(WHITE);
	char p[700];
	if (c_view) {   /* the screenshot, whole */
		header("Screenshot", NULL, 0);
		double top = HEADER_H + 16, bh = DH - top - 70, bw = DW - 2 * MARGIN;
		if (!c_whole.px) c_shot_path(p, sizeof(p)), c_whole = image_load(p, px(bw), px(bh));
		if (c_whole.px) {
			double w = c_whole.w / U, h = c_whole.h / U, x = (DW - w) / 2;
			image_draw(&c_whole, (int)lround(X(x)), (int)lround(Y(top)));
			round_frame(x - 2, top - 2, w + 4, h + 4, 4, 2, GRAY);
		}
		text_box(SANS, 9, MARGIN, DH - 60, DW - 2 * MARGIN, 40, CENTRE, GRAY, "Tap to go back to the text");
		hot_plain(HOT_CSHOT, 0, HEADER_H, DW, DH - HEADER_H);   /* (the screenshot isn't inverted by a press) */
		return;
	}
	header("New ticket", "Save", HOT_CSAVE);
	text_box(SEMI, 10.5, MARGIN, HEADER_H + 8, DW - 2 * MARGIN, 44, LEFT, BLACK, "What do you want to change?");
	double right = pend_shot[0] ? DW - MARGIN - C_TW - 20 : DW - MARGIN;
	round_frame(MARGIN - 6, C_TOP - 12, right - MARGIN + 12, KB_TOP - 22 - C_TOP + 12, 12, 2, GRAY);
	if (pend_shot[0]) {
		double x = DW - MARGIN - C_TW;
		if (!c_thumb.px) c_shot_path(p, sizeof(p)), c_thumb = image_load(p, px(C_TW), px(C_TH));
		if (c_thumb.px) {
			double w = c_thumb.w / U, h = c_thumb.h / U;
			image_draw(&c_thumb, (int)lround(X(x + (C_TW - w) / 2)), (int)lround(Y(C_TOP - 12)));
			round_frame(x + (C_TW - w) / 2 - 2, C_TOP - 14, w + 4, h + 4, 4, 2, GRAY);
			if (!c_include) {   /* (left out: struck through) */
				line(x + (C_TW - w) / 2, C_TOP - 12, x + (C_TW + w) / 2, C_TOP - 12 + h, 4, BLACK);
				line(x + (C_TW + w) / 2, C_TOP - 12, x + (C_TW - w) / 2, C_TOP - 12 + h, 4, BLACK);
			}
			hot_plain(HOT_CSHOT, x - 10, C_TOP - 20, C_TW + 20, h + 16);
			double by = C_TOP - 12 + h + 10, bw = C_TW + 16, bx = x - 8, bh = DH < 900 ? 48.0 : 56.0;
			round_frame(bx, by, bw, bh, 14, 2, BLACK);
			round_frame(bx + 12, by + (bh - 24) / 2, 24, 24, 5, 3, BLACK);
			if (c_include) line(bx + 17, by + bh / 2, bx + 22, by + bh / 2 + 6, 3.5, BLACK), line(bx + 22, by + bh / 2 + 6, bx + 32, by + bh / 2 - 7, 3.5, BLACK);
			text_box(SEMI, 9.5, bx + 44, by, bw - 50, bh, LEFT, BLACK, "Include");
			hot(HOT_CINC, bx, by, bw, bh, 14);
			if (c_include) small_button(HOT_CMARK, bx, by + bh + 8, bw, bh, "Markup", 0);
		}
	}
	ed_draw();
}
static void c_event(const Ev *e) {
	if (c_view) {
		if (e->type == EV_TAP) c_view = 0, gray_free(&c_whole), ed_set_kb(1), redraw(RD_FAST);
		return;
	}
	if (ed_event(e)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();   /* (not saved) */
	else if (e->hot == HOT_CSHOT) c_view = 1, ed_set_kb(0), redraw(RD_FAST);
	else if (e->hot == HOT_CMARK && pend_shot[0]) {
		char id[32];
		snprintf(id, sizeof(id), "%.*s", (int)(strlen(pend_shot) - 4), pend_shot);
		ed_set_kb(0);
		shot_markup(id, NULL);   /* (back here: c_resume) */
	}
	else if (e->hot == HOT_CINC) c_include = !c_include, logm("vibe code: the screenshot %s", c_include ? "included" : "left out"), redraw(RD_FAST);
	else if (e->hot == HOT_CSAVE) {
		int n;
		const char *t = ed_text(&n);
		char *v = strndup(t, (size_t)n);
		if (!v) return;
		size_t k = strlen(v);   /* (no blank at the ends) */
		while (k && (v[k - 1] == ' ' || v[k - 1] == '\n')) v[--k] = 0;
		char *b = v;
		while (*b == ' ' || *b == '\n') b++;
		pop();
		if (!c_include && pend_shot[0]) {   /* (left out: the picture taken for it goes; nothing was filed with it) */
			char p[700], id[32];
			c_shot_path(p, sizeof(p));
			unlink(p);
			snprintf(id, sizeof(id), "%.*s", (int)(strlen(pend_shot) - 4), pend_shot);
			path_of(id, "orig.png", p, sizeof(p)), unlink(p);
			path_of(id, "marks", p, sizeof(p)), unlink(p);
			pend_shot[0] = 0;
		}
		save(b);
		free(v);
	}
}
static void c_tick(void) { if (!c_view) ed_tick(); }
static void c_flush(void) { if (!c_view) ed_flush(); }
static void c_enter(void) {
	c_view = 0, c_include = 1;
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_VIBE_SHOT") && !pend_shot[0])   /* (shots: a seed's screenshot going with it) */
		snprintf(pend_shot, sizeof(pend_shot), "%s", getenv("CYBERSLATE_VIBE_SHOT")), c_view = getenv("CYBERSLATE_VIBE_VIEW") != NULL;
	EdOpts o = {.screen = &tickets_new_screen, .x = MARGIN, .w = (pend_shot[0] ? DW - MARGIN - C_TW - 20 : DW - MARGIN) - MARGIN,
		    .pt = 11, .y = C_TOP, .bottom = KB_TOP - 30, .bottom_kb = KB_TOP - 30, .fx = MARGIN - 4,
		    .fw = (pend_shot[0] ? DW - MARGIN - C_TW - 20 : DW - MARGIN) - MARGIN + 8, .kb_changed = c_kb_changed};   /* default editor mode:
		    keyboard suggestions, autocorrect, and auto-capitalization */
	ed_open(&o, "", 0, 0);
	ed_set_kb(!c_view);
}
static void c_leave(void) { ed_close(), gray_free(&c_thumb), gray_free(&c_whole); }
static void c_resume(void) { gray_free(&c_thumb), gray_free(&c_whole), ed_set_kb(1); }   /* (back from Markup: its marks on it) */
Screen tickets_new_screen = {.name = "vibecode_new", .enter = c_enter, .draw = c_draw, .event = c_event, .tick = c_tick,
			      .flush = c_flush, .leave = c_leave, .resume = c_resume, .moves = 1};
static void compose(void) { push(&tickets_new_screen); }
/* (status.c) the panel's row: the panel gone, the screen under it drawn and saved, then the text */
void tickets_from_panel(void) {
	char d[600], id[32], p[700], from[32] = "";
	if (top() == &status_screen) pop();
	ui_draw_now();
	read_file(run_path("front"), from, sizeof(from));
	from[strcspn(from, "\n")] = 0;
	dir(d, sizeof(d));
	mkdir(d, 0755);
	new_id(id, sizeof(id));
	path_of(id, "png", p, sizeof(p));
	snprintf(pend_from, sizeof(pend_from), "%s", from);
	if (stack_has_secure()) pend_shot[0] = 0, logm("vibe code: screenshot refused (secure screen)");
	else if (stbi_write_png(p, W, H, 1, fb, stride)) snprintf(pend_shot, sizeof(pend_shot), "%s.png", id), logm("vibe code: screenshot %s", p);
	else pend_shot[0] = 0, logm("vibe code: the screenshot wasn't saved");
	compose();
}

/* (cyberslate.h) the power button's screenshot (screenshot.c): PX (W × H, STRIDE apart) saved as the new ticket's PNG, then
 * the text, as from the panel */
void tickets_from_pixels(const unsigned char *px_, int w, int h, int stride_, const float *pts, int np) {
	char d[600], id[32], p[700], from[32] = "";
	read_file(run_path("front"), from, sizeof(from));
	from[strcspn(from, "\n")] = 0;
	dir(d, sizeof(d));
	mkdir(d, 0755);
	new_id(id, sizeof(id));
	path_of(id, "png", p, sizeof(p));
	snprintf(pend_from, sizeof(pend_from), "%s", from);
	if (markup_png(p, px_, w, h, stride_, pts, np) == 0) snprintf(pend_shot, sizeof(pend_shot), "%s.png", id), logm("vibe code: screenshot %s (the power button's)", p);
	else pend_shot[0] = 0, logm("vibe code: the screenshot wasn't saved");
	if (pend_shot[0] && np > 0) {   /* (marked up: as taken, and the strokes, apart) */
		path_of(id, "orig.png", p, sizeof(p));
		stbi_write_png(p, w, h, 1, px_, stride_);
		path_of(id, "marks", p, sizeof(p));
		markup_save(p, pts, np);
	}
	compose();
}

/* (cyberslate.h) an app crashed (pyapp.c's crash_ticket): a ticket written at once, no screen of its own: "APP crashed:
 * ERROR", where, what it was handling and the traceback; the screen as it was when SHOT. vibecode/.crashes keeps
 * "NUM<tab>APP|ERROR|WHERE" a line, so a crash whose ticket is still open isn't filed again */
int tickets_crash(const char *app, const char *err, const char *where, const char *ev, const char *tb, int shot) {
	char d[600], id[32], p[700], cp[700], when[40], sig[900], line[1000];
	dir(d, sizeof(d));
	mkdir(d, 0755);
	snprintf(sig, sizeof(sig), "%s|%s|%s", app, err, where);
	for (char *s = sig; *s; s++)
		if (*s == '\n' || *s == '\t' || *s == '\r') *s = ' ';
	snprintf(cp, sizeof(cp), "%s/.crashes", d);
	FILE *f = fopen(cp, "r");
	while (f && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		char *tab = strchr(line, '\t');
		if (!tab || strcmp(tab + 1, sig)) continue;
		int n = atoi(line), is_open = 0;
		scan_tickets_meta(n, &is_open);
		if (is_open) {
			fclose(f);
			logm("vibe code: %s crashed as in #%d, still open: not filed again", app, n);
			return 0;
		}
	}
	if (f) fclose(f);
	int num = last_num() + 1;
	new_id(id, sizeof(id));
	int has_shot = 0;
	if (shot && !stack_has_secure()) {
		path_of(id, "png", p, sizeof(p));
		has_shot = stbi_write_png(p, W, H, 1, fb, stride) != 0;
	}
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M %Z", &tm);
	size_t bn = 6000 + strlen(tb);
	char *b = malloc(bn);
	if (!b) return -1;
	snprintf(b, bn, "number: %d\ncreated: %s\nfrom: %s\n%s%s%sstatus: open\n\n%s crashed: %s\n\n"
		 "(Filed by itself when the app crashed.)\nWhere: %s\n%s%s%s%s%s",
		 num, when, app, has_shot ? "screenshot: " : "", has_shot ? id : "", has_shot ? ".png\n" : "", app, err[0] ? err : "it stopped",
		 where[0] ? where : "(no traceback: it stopped without one)", ev[0] ? "While handling: " : "", ev, ev[0] ? "\n" : "",
		 tb[0] ? "\n" : "", tb);
	path_of(id, "txt", p, sizeof(p));
	int bad = write_file(p, b);
	free(b);
	if (bad) { logm("vibe code: can't write %s", p); return -1; }
	set_last(num);
	f = fopen(cp, "a");
	if (f) fprintf(f, "%d\t%s\n", num, sig), fclose(f);
	logm("vibe code: #%d %s filed (%s crashed%s)", num, id, app, has_shot ? ", a screenshot" : "");
	if (top() == &tickets_screen) load(), redraw(RD_FAST);
	return num;
}

/* (cyberslate.h) create a new plain-text ticket (used by granted Python apps such as Assistant). Allocates a fresh
 * sequential number and unique T-ID using O_CREAT|O_EXCL so existing tickets can never be overwritten or edited. */
int tickets_create_text(const char *from, const char *text, char *id_out, size_t id_n) {
	if (id_out && id_n) id_out[0] = 0;
	if (!text) return -1;
	while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') text++;
	size_t len = strlen(text);
	while (len && (text[len - 1] == ' ' || text[len - 1] == '\t' || text[len - 1] == '\r' || text[len - 1] == '\n')) len--;
	if (!len) return -1;
	if (len > 4000) {
		len = 4000;
		while (len && ((unsigned char)text[len] & 0xC0) == 0x80) len--;
	}
	char who[32] = "";
	if (from && from[0]) {
		size_t k = 0;
		for (const char *s = from; *s && k + 1 < sizeof(who); s++)
			if (isalnum((unsigned char)*s) || *s == '-' || *s == '_') who[k++] = *s;
		who[k] = 0;
	}
	if (!who[0]) snprintf(who, sizeof(who), "assistant");
	char d[600], base[24], id[32], p[700], when[40];
	dir(d, sizeof(d));
	mkdir(d, 0755);
	new_id(base, sizeof(base));
	int fd = -1;
	for (int seq = 0; seq < 100 && fd < 0; seq++) {
		if (seq == 0) snprintf(id, sizeof(id), "%s", base);
		else snprintf(id, sizeof(id), "%s-%d", base, seq + 1);
		path_of(id, "txt", p, sizeof(p));
		fd = open(p, O_WRONLY | O_CREAT | O_EXCL, 0644);
	}
	if (fd < 0) { logm("vibe code: can't allocate ticket file in %s", d); return -1; }
	int num = last_num() + 1;
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M %Z", &tm);
	size_t cap = len + 256;
	char *b = malloc(cap);
	if (!b) { close(fd), unlink(p); return -1; }
	int n = snprintf(b, cap, "number: %d\ncreated: %s\nfrom: %s\nstatus: open\n\n%.*s\n", num, when, who, (int)len, text);
	int bad = n <= 0 || (size_t)n >= cap;
	if (!bad) {
		size_t off = 0;
		while (off < (size_t)n) {
			ssize_t w = write(fd, b + off, (size_t)n - off);
			if (w <= 0) { bad = 1; break; }
			off += (size_t)w;
		}
	}
	free(b);
	if (close(fd) != 0 || bad) { unlink(p), logm("vibe code: can't write %s", p); return -1; }
	set_last(num);
	if (id_out && id_n) snprintf(id_out, id_n, "%s", id);
	logm("vibe code: #%d %s filed (%s)", num, id, who);
	if (top() == &tickets_screen) load(), redraw(RD_FAST);
	return num;
}

typedef struct {
	char id[32], created[48], from[48], status[16];
	int num, shot, seen;
	char *body;
} TicketFull;

static int cmp_full_desc(const void *a, const void *b) {
	const TicketFull *x = a, *y = b;
	if (x->num != y->num) return y->num - x->num;
	return strcmp(y->id, x->id);
}

/* (cyberslate.h) append a JSON array of tickets (read-only) to *O without touching the UI's tk[] array. */
void tickets_json(char **o, size_t *ol, size_t *oc, const char *status_filter, int limit) {
	char d[600];
	dir(d, sizeof(d));
	int want_all = !status_filter || !status_filter[0] || !strcmp(status_filter, "all");
	TicketFull *list = NULL;
	int n = 0, cap = 0;
	DIR *dp = opendir(d);
	struct dirent *e;
	while (dp && (e = readdir(dp)) && n < 2000) {
		size_t l = strlen(e->d_name);
		if (strncmp(e->d_name, "T-", 2) || l < 6 || strcmp(e->d_name + l - 4, ".txt") || l - 4 >= sizeof(list[0].id)) continue;
		char id[32], p[700], b[8192];
		snprintf(id, sizeof(id), "%.*s", (int)(l - 4), e->d_name);
		path_of(id, "txt", p, sizeof(p));
		if (read_file(p, b, sizeof(b)) <= 0) continue;
		TicketFull tf;
		memset(&tf, 0, sizeof(tf));
		snprintf(tf.id, sizeof(tf.id), "%s", id);
		snprintf(tf.status, sizeof(tf.status), "open");
		char *body = strstr(b, "\n\n");
		for (char *sv, *ln = strtok_r(body ? (*body = 0, b) : b, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
			if (!strncmp(ln, "number: ", 8)) tf.num = atoi(ln + 8);
			else if (!strncmp(ln, "created: ", 9)) snprintf(tf.created, sizeof(tf.created), "%s", ln + 9);
			else if (!strncmp(ln, "from: ", 6)) snprintf(tf.from, sizeof(tf.from), "%s", ln + 6);
			else if (!strncmp(ln, "status: ", 8)) {
				if (!strcmp(ln + 8, "done") || !strcmp(ln + 8, "ignored")) snprintf(tf.status, sizeof(tf.status), "%s", ln + 8);
				else snprintf(tf.status, sizeof(tf.status), "open");
			} else if (!strncmp(ln, "screenshot: ", 12)) tf.shot = 1;
			else if (!strncmp(ln, "seen: ", 6)) tf.seen = 1;
		}
		if (!want_all && strcmp(tf.status, status_filter) != 0) continue;
		const char *bt = body ? body + 2 : "";
		size_t bl = strlen(bt);
		while (bl && (bt[bl - 1] == '\n' || bt[bl - 1] == '\r')) bl--;
		tf.body = malloc(bl + 1);
		if (!tf.body) continue;
		memcpy(tf.body, bt, bl), tf.body[bl] = 0;
		if (n == cap) {
			int nc = cap ? cap * 2 : 64;
			TicketFull *nl = realloc(list, (size_t)nc * sizeof(*nl));
			if (!nl) { free(tf.body); break; }
			list = nl, cap = nc;
		}
		list[n++] = tf;
	}
	if (dp) closedir(dp);
	if (n > 1) qsort(list, (size_t)n, sizeof(*list), cmp_full_desc);
	int emit = (limit > 0 && limit < n) ? limit : n;
	json_put(o, ol, oc, "[", 1);
	for (int i = 0; i < emit; i++) {
		const TicketFull *t = &list[i];
		char hd[160];
		int hl = snprintf(hd, sizeof(hd), "%s{\"number\":%d,\"screenshot\":%d,\"seen\":%d,\"id\":",
				  i ? "," : "", t->num, t->shot, t->seen);
		json_put(o, ol, oc, hd, (size_t)hl);
		json_quote(o, ol, oc, t->id, strlen(t->id));
		json_put(o, ol, oc, ",\"status\":", 10);
		json_quote(o, ol, oc, t->status, strlen(t->status));
		json_put(o, ol, oc, ",\"created\":", 11);
		json_quote(o, ol, oc, t->created, strlen(t->created));
		json_put(o, ol, oc, ",\"from\":", 8);
		json_quote(o, ol, oc, t->from, strlen(t->from));
		json_put(o, ol, oc, ",\"body\":", 8);
		json_quote(o, ol, oc, t->body, strlen(t->body));
		json_put(o, ol, oc, "}", 1);
	}
	json_put(o, ol, oc, "]", 1);
	for (int i = 0; i < n; i++) free(list[i].body);
	free(list);
}

/* ---- the list ----------------------------------------------------------------------------------------------------- */
/* Filter tabs (Open | Done | Ignored | All), defaulting to Open on each entry; T_PER rows per page. A ✓ marks tickets
 * synced to the dev machine; unsynced open tickets show "New". */
enum { HOT_NEW = 1, HOT_T0 = 100, HOT_MORE = 2, HOT_TAB0 = 10 };
enum { F_OPEN, F_DONE, F_IGN, F_ALL };
#define T_ROW (DH < 900 ? 100.0 : 104.0)
#define T_Y (HEADER_H + 60)
#define T_PER (DH < 900 ? 5 : 7)
static int filt, pg;
static int is_done(const Ticket *t) { return !strcmp(t->status, "done"); }
static int is_ignored(const Ticket *t) { return !strcmp(t->status, "ignored"); }
static int kind(const Ticket *t) { return is_done(t) ? F_DONE : is_ignored(t) ? F_IGN : F_OPEN; }
static int shown(int *ix) {   /* the tickets the filter shows, as indexes into tk */
	int n = 0;
	for (int i = 0; i < ntk; i++)
		if (filt == F_ALL || filt == kind(&tk[i])) ix[n++] = i;
	return n;
}
static void seen_mark(double cx, double cy) {   /* ✓ in a disc: on the dev machine */
	disc(cx, cy, 14, BLACK);
	line(cx - 7, cy, cx - 2, cy + 5, 3, WHITE);
	line(cx - 2, cy + 5, cx + 7, cy - 5, 3, WHITE);
}
static int npages(int n) { return n ? (n + T_PER - 1) / T_PER : 1; }
static void list_draw(void) {
	int ix[MAXT], n = shown(ix), nd = 0, ni = 0;
	for (int i = 0; i < ntk; i++) nd += is_done(&tk[i]), ni += is_ignored(&tk[i]);
	if (pg >= npages(n)) pg = npages(n) - 1;
	clear_screen(WHITE);
	HeaderBtn b = {"+", HOT_NEW};
	header_n("Tickets", &b, 1);
	if (!ntk) {
		text_box(SEMI, 13, MARGIN, 300, DW - 2 * MARGIN, 60, CENTRE, BLACK, "Nothing yet");
		text_wrap(SANS, 10, MARGIN + 40, 370, DW - 2 * MARGIN - 80, 4, 0, CENTRE, DARK,
			  "Write what should change with +, or open the control center on the screen in question and tap Tickets: "
			  "a screenshot goes with it. The agent reads them over SSH.");
		return;
	}
	char l0[24], l1[24], l2[24], l3[24];
	snprintf(l0, sizeof(l0), "Open %d", ntk - nd - ni), snprintf(l1, sizeof(l1), "Done %d", nd);
	snprintf(l2, sizeof(l2), "Ignored %d", ni), snprintf(l3, sizeof(l3), "All %d", ntk);
	const char *const tabs[] = {l0, l1, l2, l3};
	text_tabs(HOT_TAB0, tabs, 4, filt);
	if (!n) {
		text_box(SEMI, 13, MARGIN, 300, DW - 2 * MARGIN, 60, CENTRE, BLACK,
			 filt == F_OPEN ? "Nothing open" : filt == F_DONE ? "None done yet" : "None ignored");
		return;
	}
	double y = T_Y;
	for (int k = pg * T_PER; k < n && k < (pg + 1) * T_PER; k++, y += T_ROW) {
		Ticket *t = &tk[ix[k]];
		int done = kind(t) != F_OPEN;   /* (done or ignored: greyed) */
		char sub[120], when[40];
		when_of(t->id, when, sizeof(when));
		snprintf(sub, sizeof(sub), "#%d \xc2\xb7 %s \xc2\xb7 %s%s", t->num, is_done(t) ? "Done" : is_ignored(t) ? "Ignored" : t->seen ? "Open" : "New", when,
			 t->shot ? " \xc2\xb7 screenshot" : "");
		char f[120];
		double tw = DW - 2 * MARGIN - (t->seen ? 72 : 30);   /* (the ✓ before the ›) */
		snprintf(f, sizeof(f), "%s", t->first[0] ? t->first : "(no text)");
		fit_text(f, sizeof(f), SEMI, 11, tw);
		text_box(SEMI, 11, MARGIN, y + 8, tw, 48, LEFT, done ? GRAY : BLACK, f);
		text_box(SANS, 9, MARGIN, y + 54, tw, 36, LEFT, done ? GRAY : DARK, sub);
		if (t->seen) seen_mark(DW - MARGIN - 52, y + T_ROW / 2);
		text_box(SEMI, 12, DW - MARGIN - 26, y, 26, T_ROW, RIGHT, BLACK, "\xe2\x80\xba");
		hot(HOT_T0 + ix[k], MARGIN - 12, y + 4, DW - 2 * MARGIN + 24, T_ROW - 8, 14);
		hline(MARGIN, DW - MARGIN, y + T_ROW, 1.5, LIGHT);
	}
	if (npages(n) > 1) pager(DH - 76, pg, npages(n));
}
extern Screen ticket_screen;
static void list_event(const Ev *e) {
	int ix[MAXT], n = shown(ix);
	if (pager_event(e, &pg, npages(n), PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot == HOT_NEW) pend_shot[0] = pend_from[0] = 0, compose();
	else if (e->hot >= HOT_TAB0 && e->hot <= HOT_TAB0 + F_ALL && e->hot - HOT_TAB0 != filt) filt = e->hot - HOT_TAB0, pg = 0, redraw(RD_FAST);
	else if (e->hot >= HOT_T0 && e->hot < HOT_T0 + ntk) {
		snprintf(cur_id, sizeof(cur_id), "%s", tk[e->hot - HOT_T0].id);
		push(&ticket_screen);
	}
}
static void list_enter(void) { load(), filt = F_OPEN, pg = 0; }
static void list_resume(void) { load(), redraw(RD_FAST); }
Screen tickets_screen = {.name = "vibecode", .enter = list_enter, .resume = list_resume, .draw = list_draw, .event = list_event};

/* ---- one ---------------------------------------------------------------------------------------------------------- */
static Gray shot;
extern Screen ticket_more_screen;
static void one_enter(void) {
	if (!cur_id[0] && ntk > 0) snprintf(cur_id, sizeof(cur_id), "%s", tk[0].id);
}
static void one_draw(void) {
	Ticket *t = cur_ticket();
	clear_screen(WHITE);
	if (!t) { header("Ticket", NULL, 0); return; }
	HeaderBtn b = {"\xe2\x80\xa6", HOT_MORE};
	char title[40], when[40], sub[80];
	snprintf(title, sizeof(title), "Ticket #%d", t->num);
	header_n(title, &b, 1);
	when_of(t->id, when, sizeof(when));
	snprintf(sub, sizeof(sub), "%s \xc2\xb7 %s%s", is_done(t) ? "Done" : is_ignored(t) ? "Ignored" : "Open", when,
		 t->seen ? " \xc2\xb7 on the dev machine" : " \xc2\xb7 New: not on the dev machine yet");
	char p[700], buf[4096] = "";
	path_of(t->id, "txt", p, sizeof(p));
	read_file(p, buf, sizeof(buf));
	char *body = strstr(buf, "\n\n");
	double y = HEADER_H + 20;
	text_box(SANS, 9, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, GRAY, sub);
	y += 40;
	y = text_wrap(SANS, 11, MARGIN, y, DW - 2 * MARGIN, 8, 0, LEFT, BLACK, body ? body + 2 : "") + 24;   /* (its foot) */
	if (t->shot && DH - 20 - y > 150) {   /* the screenshot, fitted under the text, framed */
		if (!shot.px) path_of(t->id, "png", p, sizeof(p)), shot = image_load(p, px(DW - 2 * MARGIN), px(DH - 20 - y));
		if (shot.px) {
			double w = shot.w / U, hh = shot.h / U, x = (DW - w) / 2;
			image_draw(&shot, (int)lround(X(x)), (int)lround(Y(y)));
			round_frame(x - 2, y - 2, w + 4, hh + 4, 4, 2, GRAY);
		}
	}
}
static void one_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot == HOT_MORE && cur_ticket()) push(&ticket_more_screen);
}
static void one_leave(void) { gray_free(&shot); cur_id[0] = 0; }
static void one_resume(void) { gray_free(&shot); }   /* (back from Markup: the picture with its marks) */
Screen ticket_screen = {.name = "ticket", .enter = one_enter, .draw = one_draw, .event = one_event, .leave = one_leave, .resume = one_resume};

/* ---- its … menu: Mark as done, Mark as ignored ("Mark as open" when active), Mark up, Delete (with confirmation) -- */
enum { HOT_M_DONE = 1, HOT_M_IGN, HOT_M_DEL, HOT_M_MARK };
#define MO_X (MARGIN - 14)
#define MO_W (DW - 2 * MARGIN + 28)
static double mo_h(void) {
	Ticket *t = cur_ticket();
	return (t && t->shot) ? 548.0 : 440.0;   /* (Mark up the screenshot, when it has one) */
}
#define MO_Y (HEADER_H + 10)
static Rect mo_area(void) { return drect(MO_X - 4, MO_Y - 4, MO_W + 16, mo_h() + 16); }
static void set_status(const char *st) {   /* the file's status line, then the list's */
	Ticket *t = cur_ticket();
	if (!t) return;
	char p[700], buf[4400], out[4500];
	path_of(t->id, "txt", p, sizeof(p));
	int n = read_file(p, buf, sizeof(buf));
	if (n <= 0) return;
	char *l = strstr(buf, "\nstatus: ");
	if (!l) { logm("vibe code: %s has no status line", t->id); return; }
	char *end = strchr(l + 1, '\n');
	snprintf(out, sizeof(out), "%.*s\nstatus: %s%s", (int)(l - buf), buf, st, end ? end : "\n");
	if (write_file(p, out) != 0) { logm("vibe code: can't write %s", p); return; }
	snprintf(t->status, sizeof(t->status), "%s", st);
	logm("vibe code: #%d %s", t->num, st);
}
/* Keep ID's header in sync with ID.marks: insert a "markup:" line after "screenshot:" if marks exist, else remove it */
static void mark_header(const char *id) {
	char p[700], mk[700], buf[4400], out[4600];
	path_of(id, "txt", p, sizeof(p)), path_of(id, "marks", mk, sizeof(mk));
	int n = read_file(p, buf, sizeof(buf));
	if (n <= 0) return;   /* (not filed yet: save() writes it) */
	char *body = strstr(buf, "\n\n"), *l = strstr(buf, "\nmarkup: ");
	if (!body) return;
	if (l && l < body) {   /* (out first) */
		char *end = strchr(l + 1, '\n');
		memmove(l, end, strlen(end) + 1);
		body = strstr(buf, "\n\n");
	}
	char *sh = strstr(buf, "\nscreenshot: ");
	if (exists(mk) && sh && sh < body) {
		char *end = strchr(sh + 1, '\n');
		snprintf(out, sizeof(out), "%.*s\n" MK_LINE "%s", (int)(end - buf), buf, end);
	} else snprintf(out, sizeof(out), "%s", buf);
	if (strcmp(out, buf) || l) write_file(p, out);
}
static void mo_draw(void) {
	Ticket *tk_cur = cur_ticket();
	if (!tk_cur) return;
	double h = mo_h();
	card_frame(MO_X, MO_Y, MO_W, h);
	double x = MO_X + 28, w = MO_W - 56;
	char t[40];
	snprintf(t, sizeof(t), "Ticket #%d", tk_cur->num);
	text_box(BOLD, 13, x, MO_Y + 18, w, 50, LEFT, BLACK, t);
	button(HOT_M_DONE, x, MO_Y + 84, w, 92, is_done(tk_cur) ? "Mark as open" : "Mark as done", 0);
	button(HOT_M_IGN, x, MO_Y + 192, w, 92, is_ignored(tk_cur) ? "Mark as open" : "Mark as ignored", 0);
	if (tk_cur->shot) button(HOT_M_MARK, x, MO_Y + 300, w, 92, "Mark up the screenshot", 0);
	button(HOT_M_DEL, x, MO_Y + h - 124, w, 92, "Delete", 0);
}
static void mo_del_yes(void *ctx) {
	const char *id = (const char *)ctx;
	if (!id || !id[0]) { pop(); return; }
	char p[700];
	path_of(id, "txt", p, sizeof(p)), unlink(p);
	path_of(id, "png", p, sizeof(p)), unlink(p);
	path_of(id, "orig.png", p, sizeof(p)), unlink(p);
	path_of(id, "marks", p, sizeof(p)), unlink(p);
	logm("vibe code: %s deleted", id);
	pop(), pop();   /* (the menu, the ticket: back to the list) */
}
static void mo_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	Ticket *t = cur_ticket();
	if (!t) { pop(); return; }
	if (e->hot == HOT_M_DEL) {
		snprintf(del_id, sizeof(del_id), "%s", t->id);
		ui_confirm(e->y, "Delete this ticket?", "Its note and screenshot are removed.", "Delete", mo_del_yes, del_id);
		return;
	}
	if (e->hot == HOT_M_MARK && t->shot) {
		char id[32];
		snprintf(id, sizeof(id), "%s", t->id);
		pop();   /* (the menu: Done comes back to the ticket) */
		shot_markup(id, NULL);
		return;
	}
	if (e->hot == HOT_M_DONE) set_status(is_done(t) ? "open" : "done");
	else if (e->hot == HOT_M_IGN) set_status(is_ignored(t) ? "open" : "ignored");
	pop();   /* (the choice made, or a tap outside: the ticket again) */
	redraw(RD_FAST);
}
Screen ticket_more_screen = {.name = "ticket_more", .draw = mo_draw, .event = mo_event, .overlay = 1, .blur = 1,
			     .area = mo_area};

/* the tile: </> and a sparkle (code, made from a wish) */
void icon_tickets(double cx, double cy, double s, int g) {
	double t = s * 0.065, h = s * 0.20, w = s * 0.13, y = cy + s * 0.06;
	line(cx - s * 0.16, y - h, cx - s * 0.16 - w, y, t, g), line(cx - s * 0.16 - w, y, cx - s * 0.16, y + h, t, g);   /* < */
	line(cx + s * 0.16, y - h, cx + s * 0.16 + w, y, t, g), line(cx + s * 0.16 + w, y, cx + s * 0.16, y + h, t, g);   /* > */
	line(cx + s * 0.06, y - h * 1.05, cx - s * 0.06, y + h * 1.05, t, g);   /* / */
	double sx = cx + s * 0.27, sy = cy - s * 0.27, a = s * 0.11, b = s * 0.03;   /* the sparkle */
	double sp[] = {sx, sy - a, sx + b, sy - b, sx + a, sy, sx + b, sy + b, sx, sy + a, sx - b, sy + b, sx - a, sy, sx - b, sy - b};
	polygon(sp, 8, g);
}
