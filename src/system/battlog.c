/*
 * battlog.c — the battery's log (2026-11-08, the user: a Battery app with "a graph of usage over time … use our battery
 * logging to have metrics for what app is using the most battery"). It replaces power-log.sh's hand-started shell loop
 * for this: a child of the gesture watcher (`rossini watch`, started at boot, respawned; this dies with it), no
 * processes started, the fuel gauge's sysfs (bd71827_bat) and a few files read.
 *
 * Every 10 s while awake the current (current_now: µA, negative = drawn); every 60 s one line to logs/battery.tsv:
 *   EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP
 * mA the minute's mean drawn (negative charging), STATUS C charging, F full, N not charging (plugged in and full, the
 * charger holding it: since 2026-11-11, D before), D otherwise; APP our app in front
 * (/tmp/rossini-front, main.c's front_set, while /tmp/rossini-app.pid's process lives) or "kindle" (Amazon's UI);
 * WIFI 1 = wlan0 up; AUDIO 1 = rossini-tts used the CPU this minute (speaking: Listen, Bot's read aloud), or rossini-play
 * did (Audiobooks, 2026-11-08: ~3% of a core, so its own threshold); ASLEEP 1 =
 * the screensaver is up (/tmp/rossini-asleep, sleepscreen.c's) but the Kindle isn't suspended yet. Suspended, this
 * process is frozen with everything else: the next line comes after a gap, and CHARGE across it is the sleep's drain.
 * The CyberSlate's lines have four more columns (2026-11-20, docs/plan-power.md step 1: any minute, days later, says
 * why the Kindle was awake), from battlog_more (awake.c sets it; NULL on Bitchit: the nine above, as before):
 *   … ASLEEP BT LIGHT IDLE_s HOLD
 * A "# …" line names the columns; a new one is written when they change (the last one in the file isn't these).
 * Kept for good (logs_keep, the CyberSlate): the file moves to logs/YYYY-MM/ with the month (sys.c's logs_month),
 * nothing goes. Without it (Bitchit) as before: ~2 weeks per file (~1.4 MB), then it becomes battery.tsv.1 (the one
 * before goes).
 *
 * battlog_load reads them back (the Battery app), oldest first: logs/YYYY-MM/battery.tsv, battery.tsv.1, battery.tsv;
 * a line's columns past the ninth are left unread there. battlog_hours_left: screen-on hours left at the recent
 * screen-on rate (sleep left out).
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

#include "rossini.h"

#define FRONT "/tmp/rossini-front"
#define ROT_BYTES (1400 * 1024)

void front_set(const char *app) { write_file(FRONT, app); }
const char *battlog_more_names;           /* (rossini.h) the program's own columns after ASLEEP: their names, */
void (*battlog_more)(char *o, size_t n);  /* and the minute's values, each after a space ("": none this minute) */

static long rd(const char *name) { return batt_read(name); }   /* (sys.c: the Basic's units on either Kindle) */
static void front_app(char *o, size_t n) {
	char b[64];
	snprintf(o, n, "kindle");
	if (read_file("/tmp/rossini-app.pid", b, sizeof(b)) <= 0 || atoi(b) <= 0 || kill(atoi(b), 0) != 0) return;
	if (read_file(FRONT, b, sizeof(b)) > 0 && b[0]) {
		b[strcspn(b, " \n\t")] = 0;
		snprintf(o, n, "%s", b);
	} else snprintf(o, n, "apps");
}
static long ticks_of(const char *comm) {   /* the CPU so far of the processes called COMM ("(rossini-tts)"), -1 none */
	DIR *d = opendir("/proc");
	struct dirent *de;
	long sum = -1;
	while (d && (de = readdir(d))) {
		if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
		char p[64], b[512];
		snprintf(p, sizeof(p), "/proc/%s/stat", de->d_name);
		if (read_file(p, b, sizeof(b)) <= 0 || !strstr(b, comm)) continue;
		char *c = strrchr(b, ')');
		unsigned long ut = 0, st = 0;
		if (c && sscanf(c + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &ut, &st) == 2) sum = (sum < 0 ? 0 : sum) + (long)(ut + st);
	}
	if (d) closedir(d);
	return sum;
}
/* (rossini.h) the "# …" line naming the columns, and the line of this minute (MA: the minute's mean current; AUDIO:
 * a voice or the player worked): what loop() writes, and what `rossini battlog-line` prints (the tests) */
void battlog_head(char *o, size_t n) {
	snprintf(o, n, "# EPOCH CAP%% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP%s%s (battlog.c)\n",
		 battlog_more && battlog_more_names ? " " : "", battlog_more && battlog_more_names ? battlog_more_names : "");
}
void battlog_line(char *o, size_t n, long ma, int audio) {
	char st[24] = "D", b[32], app[32], sp[200], more[80] = "";
	snprintf(sp, sizeof(sp), "%s/status", batt_dir());
	if (read_file(sp, b, sizeof(b)) > 0) snprintf(st, sizeof(st), "%s", !strncmp(b, "Charging", 8) ? "C" : !strncmp(b, "Full", 4) ? "F" : !strncmp(b, "Not charging", 12) ? "N" : "D");
	front_app(app, sizeof(app));
	int wifi = read_file("/sys/class/net/wlan0/operstate", b, sizeof(b)) > 0 && !strncmp(b, "up", 2);
	if (battlog_more) battlog_more(more, sizeof(more));
	snprintf(o, n, "%ld %ld %ld %ld %s %s %d %d %d%s\n", (long)time(NULL), rd("capacity"), rd("charge_now") / 1000, ma, st, app, wifi,
		 audio, exists("/tmp/rossini-asleep"), more);
}
static void loop(void) {
	char path[600], rot[620];
	snprintf(path, sizeof(path), "%s/logs/battery.tsv", kapps_home);
	snprintf(rot, sizeof(rot), "%s.1", path);
	long sum = 0, n = 0, prev_tts = -1, prev_play = -1;
	time_t last = time(NULL);
	char head[240], said[240] = "";   /* the columns' names, and the last "# …" line the file has */
	battlog_head(head, sizeof(head));
	int month = -1;
	for (;;) {
		sleep(10);
		sum += -rd("current_now") / 1000, n++;
		time_t now = time(NULL);
		if (now - last < 60 && now - last >= 0) continue;
		long tk = ticks_of("(rossini-tts)"), pk = ticks_of("(rossini-play)");
		int audio = (tk >= 0 && prev_tts >= 0 && tk - prev_tts > 300) ||   /* (speaking ≈ 1000+ ticks a minute; idle ~0) */
			    (pk >= 0 && prev_play >= 0 && pk - prev_play > 60);    /* (playing ≈ 180 a minute at 1×; paused ~0) */
		prev_tts = tk, prev_play = pk;
		char line[300];
		battlog_line(line, sizeof(line), n ? sum / n : 0, audio);
		logs_month();   /* (kept by month: last month's file moved away before this line) */
		struct tm tm;
		localtime_r(&now, &tm);
		if (tm.tm_mon != month) month = tm.tm_mon, said[0] = 0;   /* (and at the start: the file looked at) */
		if (!said[0]) {   /* (the names, when the file's last "# …" line isn't these: a new file, new columns) */
			FILE *r = fopen(path, "r");
			char l[300];
			while (r && fgets(l, sizeof(l), r))
				if (l[0] == '#') snprintf(said, sizeof(said), "%s", l);
			if (r) fclose(r);
		}
		FILE *f = fopen(path, "a");
		if (f) {
			if (strcmp(said, head)) fputs(head, f), snprintf(said, sizeof(said), "%s", head);
			fputs(line, f), fclose(f);
		}
		struct stat s;
		if (!logs_keep && stat(path, &s) == 0 && s.st_size > ROT_BYTES) rename(path, rot), said[0] = 0;
		sum = n = 0, last = now;
	}
}
void battlog_start(void) {
	pid_t parent = getpid();
	if (fork() != 0) return;
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != parent) _exit(0);
	signal(SIGCHLD, SIG_DFL);
	char lp[600];
	snprintf(lp, sizeof(lp), "%s/logs/watch.txt", kapps_home);
	setenv("KAPPS_LOG", lp, 1);
	logm("battlog: a line a minute to logs/battery.tsv");
	loop();
	_exit(0);
}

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
	/* by time: battery.tsv.1 (an old rotation, read after the months) may be older than a month's file */
	for (int i = 1; i < l.n; i++)
		if ((*rows)[i].t < (*rows)[i - 1].t) { qsort(*rows, (size_t)l.n, sizeof(BattRow), row_cmp); break; }
	return l.n;
}
/* screen-on hours left (the user, 2026-11-11: "ignore downtime … at this rate, how much screen on time do we have left?"):
 * the charge now over the mean mA of the newest 3 h of screen-on minutes (awake, the sleep screen not up, off the
 * charger) in the last 3 days. The wall-clock rate it replaced (the last 6 h, sleep included) swung from 9 h to 4400 h
 * with how much of the window was asleep; this one held 6-23 h over the same week. Kept a minute: two screens ask. */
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
