/*
 * battlog.c — logs/battery.tsv read back for the Battery page and the control center.
 *
 * The file is cyberslate-powerd's (write_battlog): a line a minute,
 *   EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP BT LIGHT IDLE_s HOLD
 * with APP from the run folder's front (front_set, here) and WIFI, AUDIO and the last four from what awake.c publishes
 * there (WIFI is 0 in a sleep, where the radios are off). battlog_load
 * reads it oldest first: logs/YYYY-MM/battery.tsv, battery.tsv.1, battery.tsv (columns past the ninth are ignored).
 * battlog_hours_left estimates the screen-on hours left at the recent screen-on rate (sleep left out).
 */
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cyberslate.h"

#define FRONT run_path("front")
#define ROT_BYTES (1400 * 1024)

void front_set(const char *app) { write_file(FRONT, app); }

/* ---- reading it back ------------------------------------------------------------------------------------------ */
static void load_file(const char *p, long since, BattRow **rows, int *n, int *cap) {
	FILE *f = fopen(p, "r");
	if (!f) return;
	char l[256];
	while (fgets(l, sizeof(l), f)) {
		BattRow r;
		memset(&r, 0, sizeof(r));
		if (l[0] == '#' || sscanf(l, "%ld %d %d %d %c %23s %d %d %d", &r.t, &r.cap, &r.mah, &r.ma, &r.st, r.app, &r.wifi,
					  &r.audio, &r.asleep) != 9 || r.t < since)
			continue;
		if (*n == *cap) *cap = *cap ? *cap * 2 : 1024, *rows = realloc(*rows, (size_t)*cap * sizeof(BattRow));
		(*rows)[(*n)++] = r;
	}
	fclose(f);
}
static int row_cmp(const void *a, const void *b) {
	long x = ((const BattRow *)a)->t, y = ((const BattRow *)b)->t;
	return x < y ? -1 : x > y;
}
typedef struct { long since; BattRow **rows; int n, cap; } Load;
static void load_one(const char *p, void *ctx) {
	Load *l = ctx;
	load_file(p, l->since, l->rows, &l->n, &l->cap);
}
int battlog_load(long since, BattRow **rows) {
	Load l = {since, rows, 0, 0};
	char from[16] = "";
	time_t t = (time_t)since;
	struct tm tm;
	*rows = NULL;
	if (since > 0 && localtime_r(&t, &tm)) snprintf(from, sizeof(from), "%04d-%02d", tm.tm_year + 1900, tm.tm_mon + 1);
	logs_each("battery.tsv", from[0] ? from : NULL, load_one, &l);   /* (the months since SINCE, battery.tsv.1, battery.tsv) */
	/* sort by time: a rotated battery.tsv.1 read after monthly archives may predate them */
	for (int i = 1; i < l.n; i++)
		if ((*rows)[i].t < (*rows)[i - 1].t) { qsort(*rows, (size_t)l.n, sizeof(BattRow), row_cmp); break; }
	return l.n;
}
/* Estimated screen-on hours left: current charge divided by the mean mA of the newest 3 h of screen-on minutes (awake,
 * screensaver down, off charger) in the last 3 days. Using only screen-on time avoids wild swings from varying sleep
 * duration. Cached for one minute because multiple screens query it. */
double battlog_hours_left(void) {
	static long at = -1;
	static double cached = -1;
	long now = (long)time(NULL);
	if (at >= 0 && now / 60 == at / 60) return cached;
	BattRow *r;
	int n = battlog_load(now - 3 * 86400, &r);
	double mah = 0, secs = 0;
	for (int i = n - 1; i >= 1 && secs < 3 * 3600; i--) {
		long dt = r[i].t - r[i - 1].t;
		if (dt <= 0 || dt > 90 || r[i].asleep || batt_plugged(&r[i]) || batt_plugged(&r[i - 1])) continue;
		mah += r[i].ma * dt / 3600.0, secs += dt;
	}
	int last = n ? r[n - 1].mah : 0;
	free(r);
	at = now, cached = secs < 600 || mah <= 0 ? -1 : last / (mah / (secs / 3600.0));
	return cached;
}
