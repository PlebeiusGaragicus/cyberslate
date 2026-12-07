/*
 * datepick.c — dates for the screens, shared by the CyberSlate and Bitchit (2026-11-13: cut from app_todo.c, the
 * To-do's, so Bitchit's Journal has them without the To-do):
 *   date_label  "Today", "Tomorrow", "Yesterday", "Friday" (this week), "Fri, Oct 31", "Oct 31, 2027";
 *   date_pick   a month that pops up over the screen (an overlay) and sets a YYYY-MM-DD: a To-do's due date, New
 *               event's day, a Journal entry's day;
 *   time_pick   a time of day the same way (hours, AM/PM, five minutes): Calendar's New event (app_event.c's own
 *               until 2026-11-30; a Python app asks with app.timepick).
 * Local time; noon keeps day arithmetic clear of DST (as todo_store.c's todo_noon_of, which the To-do's files use).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rossini.h"

static void ymd_of(time_t t, char o[11]) {
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(o, 11, "%Y-%m-%d", &tm);
}
static void today(char o[11]) { ymd_of(time(NULL), o); }
static time_t noon_of(const char *ymd) {
	struct tm tm;
	memset(&tm, 0, sizeof(tm));
	if (sscanf(ymd, "%d-%d-%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) != 3) return 0;
	tm.tm_year -= 1900, tm.tm_mon -= 1, tm.tm_hour = 12, tm.tm_isdst = -1;
	return mktime(&tm);
}
static int days_from(const char *a, const char *b) { return (int)lround(difftime(noon_of(b), noon_of(a)) / 86400.0); }
extern Screen date_pick_screen;
/* "Today", "Tomorrow", "Yesterday", "Friday" (this week), "Fri, Oct 31", "Oct 31, 2027" */
void date_label(const char *ymd, char *o, size_t n) {
	char td[11];
	today(td);
	int d = days_from(td, ymd);
	time_t t = noon_of(ymd), x = time(NULL);
	struct tm tm, now;
	localtime_r(&t, &tm);
	localtime_r(&x, &now);
	char mon[8], wd[16], wds[8];
	strftime(mon, sizeof(mon), "%b", &tm);
	strftime(wd, sizeof(wd), "%A", &tm);
	strftime(wds, sizeof(wds), "%a", &tm);
	if (d == 0) snprintf(o, n, "Today");
	else if (d == 1) snprintf(o, n, "Tomorrow");
	else if (d == -1) snprintf(o, n, "Yesterday");
	else if (d > 1 && d < 7) snprintf(o, n, "%s", wd);
	else if (tm.tm_year == now.tm_year) snprintf(o, n, "%s, %s %d", wds, mon, tm.tm_mday);
	else snprintf(o, n, "%s %d, %d", mon, tm.tm_mday, tm.tm_year + 1900);
}

/* ---- a date: a month that pops up over the screen ------------------------------------------------------------ */
#define POP_X (MARGIN - 6)
#define POP_W (DW - 2 * MARGIN + 12)
#define POP_Y 190.0
#define POP_H 610.0
#define CELL_H 66.0
static int pm_year, pm_mon;   /* the month shown (year, 0–11) */
static char none_[11], *pick = none_;   /* the date it sets: YYYY-MM-DD, "" = none */
static int pick_none;         /* offers No date */
static int pick_years;        /* « and » too: a year at a step (a date that may be far off: a birthday) */
enum { HOT_PM = 1, HOT_NM, HOT_PNONE, HOT_PCANCEL, HOT_PY, HOT_NY, HOT_DAY0 = 100 };
static Rect pop_area(void) { return drect(POP_X, POP_Y, POP_W, POP_H); }
void date_pick(char *ymd, int allow_none) {
	pick = ymd, pick_none = allow_none, pick_years = 0;
	push(&date_pick_screen);
}
void date_pick_years(char *ymd, int allow_none) {   /* (rossini.h) the same, with « » that step a year */
	pick = ymd, pick_none = allow_none, pick_years = 1;
	push(&date_pick_screen);
}
static void date_enter(void) {
	char d[11];
	if (pick[0]) snprintf(d, sizeof(d), "%s", pick);
	else today(d);
	pm_year = atoi(d), pm_mon = atoi(d + 5) - 1;
}
static void month_step(int d) {
	pm_mon += d;
	if (pm_mon < 0) pm_mon = 11, pm_year--;
	if (pm_mon > 11) pm_mon = 0, pm_year++;
	redraw_overlay();   /* (the card alone: the whole screen was refreshed for a month's step) */
}
static void date_draw(void) {
	round_rect(POP_X, POP_Y, POP_W, POP_H, 22, WHITE);
	round_frame(POP_X, POP_Y, POP_W, POP_H, 22, 3, BLACK);
	struct tm tm;
	memset(&tm, 0, sizeof(tm));
	tm.tm_year = pm_year - 1900, tm.tm_mon = pm_mon, tm.tm_mday = 1, tm.tm_hour = 12, tm.tm_isdst = -1;
	time_t first = mktime(&tm);
	localtime_r(&first, &tm);
	char title[40], td[11];
	strftime(title, sizeof(title), "%B %Y", &tm);
	today(td);
	double x0 = POP_X + 20, w = POP_W - 40, y = POP_Y + 18;
	if (pick_years) {   /* « ‹ › »: a year, a month */
		text_box(BOLD, 13, x0, y, w - 300, 56, LEFT, BLACK, title);
		small_button(HOT_PY, x0 + w - 282, y + 4, 64, 48, "«", 0);
		small_button(HOT_PM, x0 + w - 210, y + 4, 64, 48, "‹", 0);
		small_button(HOT_NM, x0 + w - 136, y + 4, 64, 48, "›", 0);
		small_button(HOT_NY, x0 + w - 64, y + 4, 64, 48, "»", 0);
	} else {
		text_box(BOLD, 13, x0, y, w - 200, 56, LEFT, BLACK, title);
		small_button(HOT_PM, x0 + w - 182, y + 4, 84, 48, "‹", 0);
		small_button(HOT_NM, x0 + w - 84, y + 4, 84, 48, "›", 0);
	}
	static const char *WD[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	double cw = w / 7, gy = y + 100;
	for (int i = 0; i < 7; i++) text_box(SANS, 8.5, x0 + i * cw, gy - 38, cw, 34, CENTRE, DARK, WD[i]);
	for (int day = 1; day <= 31; day++) {
		char ymd[11], chk[11];
		snprintf(ymd, sizeof(ymd), "%04d-%02d-%02d", pm_year, pm_mon + 1, day);
		ymd_of(noon_of(ymd), chk);
		if (strcmp(chk, ymd)) break;   /* (past the month's end) */
		int cell = tm.tm_wday + day - 1;
		double cx0 = x0 + cell % 7 * cw, cy0 = gy + cell / 7 * CELL_H, cx = cx0 + cw / 2, cy = cy0 + CELL_H / 2;
		char n[4];
		snprintf(n, sizeof(n), "%d", day);
		int sel = !strcmp(ymd, pick), now = !strcmp(ymd, td);
		if (sel) disc(cx, cy, 28, BLACK);
		else if (now) ring(cx, cy, 27, 2.5, BLACK);
		text_box(now || sel ? SEMI : SANS, 11, cx0, cy0, cw, CELL_H, CENTRE, sel ? WHITE : strcmp(ymd, td) < 0 ? GRAY : BLACK, n);
		hot(HOT_DAY0 + day, cx0 + 3, cy0 + 3, cw - 6, CELL_H - 6, 28);
	}
	double bw = pick_none ? (w - 16) / 2 : w, by = POP_Y + POP_H - 84;
	if (pick_none) button(HOT_PNONE, x0, by, bw, 66, "No date", 0);
	button(HOT_PCANCEL, x0 + w - bw, by, bw, 66, "Cancel", 0);
}
static void date_event(const Ev *e) {
	if (e->type == EV_SWIPE && (e->dir == 'l' || e->dir == 'r')) { month_step(e->dir == 'l' ? 1 : -1); return; }
	if (e->type == EV_KEY) { month_step(!strcmp(e->key, "pageup") ? -1 : 1); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_PM || e->hot == HOT_NM) { month_step(e->hot == HOT_PM ? -1 : 1); return; }
	if (pick_years && (e->hot == HOT_PY || e->hot == HOT_NY)) {
		pm_year += e->hot == HOT_PY ? -1 : 1;
		if (pm_year < 1900) pm_year = 1900;
		if (pm_year > 2200) pm_year = 2200;
		redraw_overlay();
		return;
	}
	if (e->hot == HOT_PNONE && pick_none) { pick[0] = 0; pop(); return; }
	if (e->hot > HOT_DAY0 && e->hot <= HOT_DAY0 + 31) {
		snprintf(pick, 11, "%04d-%02d-%02d", pm_year, pm_mon + 1, e->hot - HOT_DAY0);
		pop();
		return;
	}
	if (e->hot == HOT_PCANCEL || e->hot < 0) pop();   /* (a tap outside closes it too) */
}
Screen date_pick_screen = {.name = "date_pick", .enter = date_enter, .draw = date_draw, .event = date_event, .overlay = 1,
			   .area = pop_area, .blur = 1};

/* ---- a time: hours, AM/PM, five minutes, over the screen (app_event.c's card, 2026-10-29; here for any screen) --- */
#define TP_X (MARGIN - 6)
#define TP_W (DW - 2 * MARGIN + 12)
#define TP_Y 170.0
#define TP_H 640.0
#define TCELL_H 68.0
static int tp_none, *tp_out = &tp_none, tp_h, tp_m, tp_pm;   /* where Done puts it; hour 1–12, minute, PM */
static char tp_title[32];
enum { HOT_TAM = 1, HOT_TPM, HOT_TDONE, HOT_TCANCEL, HOT_TH0 = 100, HOT_TM0 = 200 };
extern Screen time_pick_screen;
static Rect tp_area(void) { return drect(TP_X, TP_Y, TP_W, TP_H); }
void time_pick(int *min, int start, const char *title) {   /* (rossini.h) open at START; *MIN set only if Done is tapped */
	int m = start < 0 ? 0 : start % 1440;
	tp_out = min, tp_h = m / 60 % 12 ? m / 60 % 12 : 12, tp_m = m % 60 / 5 * 5, tp_pm = m >= 720;
	snprintf(tp_title, sizeof(tp_title), "%s", title ? title : "");
	push(&time_pick_screen);
}
static int tp_min(void) { return (tp_h % 12 + (tp_pm ? 12 : 0)) * 60 + tp_m; }
static void tp_cells(double x0, double y, double w, int first_hot, const char *const *labels, int sel) {
	double cw = w / 6;
	for (int i = 0; i < 12; i++) {
		double cx0 = x0 + i % 6 * cw, cy0 = y + i / 6 * TCELL_H;
		if (i == sel) round_rect(cx0 + 6, cy0 + 6, cw - 12, TCELL_H - 12, (TCELL_H - 12) / 2, BLACK);
		text_box(i == sel ? SEMI : SANS, 12, cx0, cy0, cw, TCELL_H, CENTRE, i == sel ? WHITE : BLACK, labels[i]);
		hot(first_hot + i, cx0 + 3, cy0 + 3, cw - 6, TCELL_H - 6, (TCELL_H - 6) / 2);
	}
}
static void tp_draw(void) {
	round_rect(TP_X, TP_Y, TP_W, TP_H, 22, WHITE);
	round_frame(TP_X, TP_Y, TP_W, TP_H, 22, 3, BLACK);
	double x0 = TP_X + 20, w = TP_W - 40, y = TP_Y + 18;
	char t[32];
	int m = tp_min(), h = m / 60 % 24;
	snprintf(t, sizeof(t), "%d:%02d %s", h % 12 ? h % 12 : 12, m % 60, h < 12 ? "AM" : "PM");
	text_box(BOLD, 13, x0, y, w / 2, 56, LEFT, BLACK, tp_title);
	text_box(BOLD, 13, x0 + w / 2, y, w / 2, 56, RIGHT, BLACK, t);
	static const char *const H[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"};
	static const char *const M[] = {":00", ":05", ":10", ":15", ":20", ":25", ":30", ":35", ":40", ":45", ":50", ":55"};
	text_box(SANS, 9, x0, y + 70, w, 30, LEFT, DARK, "Hour");
	tp_cells(x0, y + 102, w, HOT_TH0, H, tp_h - 1);
	double bw = (w - 16) / 2, by = y + 102 + 2 * TCELL_H + 14;
	button(HOT_TAM, x0, by, bw, 60, "AM", !tp_pm);
	button(HOT_TPM, x0 + bw + 16, by, bw, 60, "PM", tp_pm);
	text_box(SANS, 9, x0, by + 76, w, 30, LEFT, DARK, "Minutes");
	tp_cells(x0, by + 108, w, HOT_TM0, M, tp_m / 5);
	double ky = TP_Y + TP_H - 84;
	button(HOT_TCANCEL, x0, ky, bw, 66, "Cancel", 0);
	button(HOT_TDONE, x0 + bw + 16, ky, bw, 66, "Done", 1);
}
static void tp_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot >= HOT_TH0 && e->hot < HOT_TH0 + 12) tp_h = e->hot - HOT_TH0 + 1;
	else if (e->hot >= HOT_TM0 && e->hot < HOT_TM0 + 12) tp_m = (e->hot - HOT_TM0) * 5;
	else if (e->hot == HOT_TAM || e->hot == HOT_TPM) tp_pm = e->hot == HOT_TPM;
	else if (e->hot == HOT_TDONE) { *tp_out = tp_min(); pop(); return; }
	else if (e->hot == HOT_TCANCEL || e->hot < 0) { pop(); return; }   /* (a tap outside closes it too) */
	redraw_overlay();   /* (the card alone) */
}
Screen time_pick_screen = {.name = "time_pick", .draw = tp_draw, .event = tp_event, .overlay = 1, .area = tp_area, .blur = 1};
