/*
 * app_battery.c — Battery (2026-11-08, the user: "a new battery app that shows a graph of usage over time and perhaps we
 * can use our battery logging to have metrics for what app is using the most battery"). From the status card's
 * Battery › and Apps › Utilities › Battery. All from battlog.c's log (logs/battery.tsv, a line a minute while awake):
 *   the level now, Charging / Full / about how many hours of screen-on time are left (battlog.c: sleep left out),
 *   and the gauge's health (charge_full of charge_full_design, cycles, temperature);
 *   the charge over the last 24 hours or 7 days: a line, and two states only (the user, 2026-11-11: "two - awake and
 *   asleep; screen on and off - no legend"): pale where the screen was off (the sleep screen up: ASLEEP, or a gap
 *   between lines: suspended; across a gap fine dots, not the line: no readings), white where it was on.
 *   Charging isn't shaded (the user: "self evident by the fact that the graph goes straight up"): a bracket over the graph spans each stretch on the
 *   charger (batt_plugged: charging, full or held there), a bolt centred on it if it charged ("similar to iPhone
 *   … a bracket … outside the graph itself"; "bracket the whole time it's plugged in"). The line is the gauge's
 *   reading as it was, always (the user: "I don't want false data … if it says 99% then show 99%": on the charger at
 *   full it drifts 100 → 99 % overnight with nothing drawn; a hold at the top was tried and taken out);
 *   BATTERY USE over the same span: what drew it, the most first, each its share and its time. Awake, a minute's
 *   drain (its mean mA × the minute) is the app in front's (our apps by name, "Kindle" = Amazon's UI, "Asleep" = the
 *   screensaver up but not suspended yet); across a gap, the charge's fall is "Asleep". Charging minutes count for
 *   nothing. Below: how long Wi-Fi was up and headphones' audio played (Listen, read aloud).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rossini.h"

enum { HOT_RANGE0 = 10 };
static int range;   /* 0: 24 hours, 1: 7 days */
/* the graph comes a beat after the screen (the user, 2026-11-11: "draw the graph a beat later … prevent ghosting"): the
 * first frame leaves its area white, GRAPH_BEAT_MS later it's drawn and only its area refreshed, so the panel goes from
 * the screen before to white to the graph, not straight from one dense picture to the other. On opening and on 24 h /
 * 7 days; the 5-minute reload draws it in place. */
#define GRAPH_BEAT_MS 700
static int graph_shown;
static double graph_y, graph_due;
static void graph_later(void) { graph_shown = 0, graph_due = now_ms() + GRAPH_BEAT_MS, battery_screen.tick_ms = 100; }
static BattRow *rows;
static int nrows;
typedef struct { char name[32]; double mah, secs; } Use;
#define MAXUSE 24
static Use use[MAXUSE];
static int nuse;
static double total_mah, wifi_s, audio_s, span_s;

static const char *app_label(const char *a) {
	/* what was in front, by the name the user knows it by: the app's own (Apps' table: a Python app's too), but
	 * "apps" is the home screen (ticket #123, 2026-11-30: "What does apps mean here? Like which app?"), and the names
	 * that open a part of another app say that app */
	static const struct { const char *k, *v; } L[] = {
		{"apps", "Home screen"}, {"utilities", "Settings"}, {"app_info", "Home screen"}, {"day", "Calendar"}, {"tomorrow", "Calendar"},
		{"todo", "Calendar"}, {"today", "Today"}, {"whitenoise", "White Noise"}, {"bitchat", "Bitchat"}, {"news", "News"},
	};
	for (size_t i = 0; i < sizeof(L) / sizeof(L[0]); i++)
		if (!strncmp(a, L[i].k, strlen(L[i].k)) && (!a[strlen(L[i].k)] || a[strlen(L[i].k)] == ':')) return L[i].v;
	const RApp *r = rapp(a);
	return r && r->name[0] ? r->name : a;
}
static void add_use(const char *name, double mah, double secs) {
	int i = 0;
	while (i < nuse && strcmp(use[i].name, name)) i++;
	if (i == nuse) {
		if (nuse == MAXUSE) return;
		snprintf(use[nuse++].name, sizeof(use[0].name), "%s", name), use[i].mah = use[i].secs = 0;
	}
	use[i].mah += mah, use[i].secs += secs;
}
static int by_mah(const void *a, const void *b) {
	double x = ((const Use *)a)->mah, y = ((const Use *)b)->mah;
	return x < y ? 1 : x > y ? -1 : 0;
}
static long span(void) { return range ? 7 * 86400L : 86400L; }
static void load(void) {
	free(rows);
	nrows = battlog_load((long)time(NULL) - span(), &rows);
	nuse = 0, total_mah = wifi_s = audio_s = span_s = 0;
	for (int i = 1; i < nrows; i++) {
		const BattRow *a = &rows[i - 1], *b = &rows[i];
		long dt = b->t - a->t;
		if (dt <= 0) continue;
		span_s += dt;
		if (dt <= 90) {
			if (b->wifi) wifi_s += dt;
			if (b->audio) audio_s += dt;
		}
		if (batt_plugged(a) || batt_plugged(b)) continue;
		double d = dt <= 90 ? b->ma * dt / 3600.0 : a->mah - b->mah;
		if (d <= 0) continue;
		add_use(dt > 90 || b->asleep ? "Asleep" : app_label(b->app), d, dt);
		total_mah += d;
	}
	qsort(use, nuse, sizeof(Use), by_mah);
}
static void dur(double s, char *o, size_t n) {
	long m = (long)(s / 60 + 0.5);
	if (m < 60) snprintf(o, n, "%ld min", m);
	else if (m < 48 * 60) snprintf(o, n, "%ld h %02ld min", m / 60, m % 60);
	else snprintf(o, n, "%ld days %ld h", m / 1440, (m % 1440) / 60);
}

/* ---- the graph ------------------------------------------------------------------------------------------------- */
#define GX (MARGIN + 60)
#define GW (DW - MARGIN - GX)
#define GH 230.0
/* a charging stretch from X0 to X1, over the graph's top Y: a line with its ends turned down (┌──┐), a bolt above it */
static void charge_bracket(double x0, double x1, double bx, double y) {   /* (BX: the bolt's x, < 0: no bolt) */
	if (x1 - x0 < 3) x1 = x0 + 3;
	double by = y - 12;
	hline(x0, x1, by, 2.5, DARK);
	line(x0 + 1.25, by, x0 + 1.25, by + 8, 2.5, DARK);
	line(x1 - 1.25, by, x1 - 1.25, by + 8, 2.5, DARK);
	if (x1 - x0 < 22 || bx < 0) return;
	double cx = fmin(fmax(bx, x0 + 11), x1 - 11), cy = by - 11, s = 11;   /* (status.c's bolt) */
	fill_rect(cx - 9, by - 2, 18, 4, WHITE);
	double bolt[] = {cx + s * 0.25, cy - s, cx - s * 0.55, cy + s * 0.15, cx - s * 0.02, cy + s * 0.15,
			 cx - s * 0.25, cy + s, cx + s * 0.55, cy - s * 0.15, cx + s * 0.02, cy - s * 0.15};
	polygon(bolt, 6, DARK);
}
/* across a gap: round dots 2.4 across every 7 (the user, 2026-11-11: "bring back the dotted line, but with finer dots";
 * the dashes before were 2.5 thick and 8 long) */
static void dotted(double x0, double y0, double x1, double y1) {
	double L = hypot(x1 - x0, y1 - y0);
	for (double s = 0; s <= L; s += 7) disc(x0 + (x1 - x0) * s / fmax(L, 1e-9), y0 + (y1 - y0) * s / fmax(L, 1e-9), 1.2, DARK);
}
static void graph(double y) {
	long t1 = (long)time(NULL), t0 = t1 - span();
	double h = GH;
	for (int p = 0; p <= 100; p += 50) {   /* 0 50 100 % */
		double gy = y + h - h * p / 100.0;
		hline(GX, GX + GW, gy, p ? 1 : 2, p ? LIGHT : GRAY);
		char t[8];
		snprintf(t, sizeof(t), "%d%%", p);
		text_box(SANS, 8, 0, gy - 16, GX - 8, 32, RIGHT, GRAY, t);
	}
#define TX(t) (GX + GW * (double)((t) - t0) / (double)(t1 - t0))
	for (int i = 1; i < nrows; i++) {   /* the screen off: suspended (a gap) or the sleep screen up (that minute's ASLEEP) */
		const BattRow *a = &rows[i - 1], *b = &rows[i];
		double x0 = fmax(GX, TX(a->t)), x1 = TX(b->t);
		if (x1 > x0 && (b->t - a->t > 90 || b->asleep)) fill_rect(x0, y, x1 - x0 + 0.5, h, PALE);
	}
	double c0 = -1, c1 = -1;   /* on the charger: a bracket above the graph, a bolt centred on it if it charged */
	int charged = 0;
	for (int i = 1; i <= nrows; i++) {
		int on = i < nrows && batt_plugged(&rows[i]);
		if (on) {
			double x0 = fmax(GX, TX(rows[i - 1].t)), x1 = TX(rows[i].t);
			if (c0 < 0) c0 = x0;
			c1 = x1;
			if (rows[i].st == 'C') charged = 1;
		} else if (c0 >= 0) {
			charge_bracket(c0, c1, charged ? (c0 + c1) / 2 : -1, y);   /* (the bolt centred: the user, 2026-11-11) */
			c0 = -1, charged = 0;
		}
	}
	for (int i = 1; i < nrows; i++) {
		const BattRow *a = &rows[i - 1], *b = &rows[i];
		double x0 = TX(a->t), x1 = TX(b->t), y0 = y + h - h * a->cap / 100.0, y1 = y + h - h * b->cap / 100.0;
		if (b->t - a->t <= 90) line(x0, y0, x1, y1, 3.5, BLACK);
		else dotted(x0, y0, x1, y1);   /* (a gap: no readings, so fine dots, not the line) */
	}
	struct tm tm;   /* the time along the bottom: every 6 h, or each day */
	time_t t = t0;
	localtime_r(&t, &tm);
	tm.tm_min = tm.tm_sec = 0, tm.tm_isdst = -1;
	if (range) tm.tm_hour = 0, tm.tm_mday++;
	else tm.tm_hour = (tm.tm_hour / 6 + 1) * 6;
	for (time_t m = mktime(&tm); m < t1; ) {
		double x = TX(m);
		struct tm lt;
		localtime_r(&m, &lt);
		char lab[16];
		if (range) strftime(lab, sizeof(lab), "%a", &lt);
		else if (lt.tm_hour == 0) snprintf(lab, sizeof(lab), "12 AM");
		else if (lt.tm_hour == 12) snprintf(lab, sizeof(lab), "Noon");
		else snprintf(lab, sizeof(lab), "%d %s", lt.tm_hour % 12, lt.tm_hour < 12 ? "AM" : "PM");
		line(x, y + h, x, y + h + 8, 1.5, GRAY);
		text_box(SANS, 8, x - 50, y + h + 8, 100, 30, CENTRE, GRAY, lab);
		struct tm nx = lt;
		nx.tm_isdst = -1;
		if (range) nx.tm_mday++;
		else nx.tm_hour += 6;
		m = mktime(&nx);
	}
#undef TX
}

static double fit_pt(int f, double pt, double w, const char *s) {   /* PT, smaller if S is wider than W (less a margin) */
	double tw = text_w(f, pt, s);
	return tw > w - 24 ? pt * (w - 24) / tw : pt;
}
static void b_draw(void) {
	clear_screen(WHITE);
	header("Battery", NULL, 0);
	int cap = 0, chg = 0;
	battery_now(&cap, &chg);
	double y = HEADER_H + 20;
	char t[96];
	snprintf(t, sizeof(t), "%d%%", cap);
	/* the right column starts after the number (the user, 2026-11-11: "100%" didn't fit its 200 wide box) */
	double nx = MARGIN + fmax(200, text_w(BOLD, 30, t) + 16), nw = DW - MARGIN - nx;
	text_box(BOLD, 30, MARGIN, y, nx - MARGIN, 100, LEFT, BLACK, t);
	double hl = chg ? -1 : battlog_hours_left();
	if (chg == 1) snprintf(t, sizeof(t), "Charging");
	else if (chg == 2) snprintf(t, sizeof(t), "Full");
	else if (hl < 0) snprintf(t, sizeof(t), "Learning how fast it drains");
	else if (hl < 1) snprintf(t, sizeof(t), "Under an hour of screen-on time");
	else snprintf(t, sizeof(t), "About %.0f h of screen-on time", hl);   /* (battlog.c: sleep left out) */
	if (hl >= 1 && !chg && text_w(SEMI, 12, t) > nw - 24) snprintf(t, sizeof(t), "About %.0f h screen-on", hl);   /* (beside 100%) */
	text_box(SEMI, fit_pt(SEMI, 12, nw, t), nx, y + 8, nw, 46, LEFT, BLACK, t);
	long full = 0, design = 0, cyc = 0, temp = 0;
	full = batt_read("charge_full"), design = batt_read("charge_full_design"), cyc = batt_read("battery_cycle");
	temp = batt_read("temp");
	if (design > 0)
		snprintf(t, sizeof(t), "Health %ld%% \xc2\xb7 %ld cycles \xc2\xb7 %ld\xc2\xb0" "C", full * 100 / design, cyc, temp);
	else t[0] = 0;
	text_box(SANS, fit_pt(SANS, 10, nw, t), nx, y + 54, nw, 40, LEFT, DARK, t);
	y += 120;
	const char *r[2] = {"24 hours", "7 days"};
	double sw = DW - 2 * MARGIN, segw = sw / 2;   /* (a segmented pair, as Bot's settings) */
	round_rect(MARGIN, y, sw, 60, 14, WHITE);
	for (int i = 0; i < 2; i++) {
		double sx = MARGIN + i * segw;
		if (i == range) round_rect(sx + 5, y + 5, segw - 10, 50, 10, BLACK);
		text_box(i == range ? SEMI : SANS, 10, sx, y, segw, 60, CENTRE, i == range ? WHITE : BLACK, r[i]);
		hot(HOT_RANGE0 + i, sx, y, segw, 60, 12);
	}
	round_frame(MARGIN, y, sw, 60, 14, 2.5, BLACK);
	y += 104;   /* (room over the graph for the charging bracket and its bolt) */
	if (nrows < 2) {
		text_wrap(SANS, 11, MARGIN + 30, y + 70, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK,
			  "Collecting: a reading is kept every minute the Kindle is awake. The graph and the list fill in as it's used.");
		return;
	}
	graph_y = y;
	if (graph_shown) graph(y);   /* (a beat after the rest: b_tick) */
	y += GH + 56;
	text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 40, LEFT, DARK, "BATTERY USE");
	y += 44;
	for (int i = 0; i < nuse && y + 64 <= DH - 60; i++, y += 64) {
		char pc[16], d[32];
		snprintf(pc, sizeof(pc), "%.0f%%", total_mah > 0 ? 100 * use[i].mah / total_mah : 0);
		dur(use[i].secs, d, sizeof(d));
		text_box(SEMI, 11, MARGIN, y, 300, 40, LEFT, BLACK, use[i].name);
		text_box(SANS, 8.5, MARGIN, y + 34, 300, 28, LEFT, GRAY, d);
		double bx = MARGIN + 310, bw = DW - MARGIN - 90 - bx, f = total_mah > 0 ? use[i].mah / total_mah : 0;
		round_rect(bx, y + 16, bw, 18, 9, PALE);
		if (f > 0) round_rect(bx, y + 16, fmax(18, bw * f), 18, 9, BLACK);
		text_box(SEMI, 11, DW - MARGIN - 80, y, 80, 50, RIGHT, BLACK, pc);
	}
	char w1[32], a1[32];
	dur(wifi_s, w1, sizeof(w1)), dur(audio_s, a1, sizeof(a1));
	snprintf(t, sizeof(t), "Wi-Fi up %s \xc2\xb7 audio %s \xc2\xb7 %.0f mAh used", w1, a1, total_mah);
	text_box(SANS, 8.5, MARGIN, DH - 54, DW - 2 * MARGIN, 36, LEFT, GRAY, t);
}
static void b_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot >= HOT_RANGE0 && e->hot < HOT_RANGE0 + 2 && range != e->hot - HOT_RANGE0) {
		range = e->hot - HOT_RANGE0;
		load();
		graph_later();
		redraw(RD_FAST);
	}
}
static double loaded_at;
static void b_enter(void) { load(), loaded_at = now_ms(), graph_later(); }
static void b_tick(void) {   /* (a new line each minute: the list and the graph again, every 5 minutes) */
	if (!graph_shown && now_ms() >= graph_due) {
		graph_shown = 1, battery_screen.tick_ms = 0;
		if (nrows >= 2 && !redraw_pending()) redraw_area(drect(MARGIN, graph_y - 44, DW - 2 * MARGIN, GH + 84));
		return;   /* (a redraw due draws it anyway) */
	}
	if (now_ms() - loaded_at < 300000) return;
	loaded_at = now_ms();
	load();
	redraw(RD_FAST);
}
static void b_leave(void) { free(rows), rows = NULL, nrows = 0; }
Screen battery_screen = {.name = "battery", .enter = b_enter, .draw = b_draw, .event = b_event, .tick = b_tick,
			 .leave = b_leave};
