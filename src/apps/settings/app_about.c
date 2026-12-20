/*
 * app_about.c — Settings › About: what is installed, and on what. Read when it opens; nothing on the network.
 *
 *   THIS BUILD   the commit (tools/deploy.sh's VERSION, CYBERSLATE_DIR/VERSION: "REV DATE TIME rossini MD5"; REV
 *                "+dirty": not all of it committed), when it was installed (the Mac's clock, Pacific), the binary's
 *                fingerprint (MD5's first 8), the installs so far (logs/deploy.txt's "deploy: done" lines), how long
 *                this run has been going (/proc/self/stat).
 *   THIS KINDLE  the model (/etc/version.txt: "stinger" the Oasis 3, "rossini" the Kindle Basic 2024), Amazon's
 *                software (/etc/prettyversion.txt), Linux (uname), up for (/proc/uptime), storage (statvfs of
 *                CYBERSLATE_HOME, /mnt/us's).
 *
 * In tools/shots.sh (SHOT_NOW set) every value is a fixed sample, so the screenshot doesn't change.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "icons.h"
#include "cyberslate.h"

enum { NROW = 10 };
static struct { const char *sec; char k[24], v[120]; } R[NROW];
static int nr;
static char rev[48];
static void add(const char *sec, const char *k, const char *v) {
	if (nr >= NROW) return;
	R[nr].sec = sec;
	snprintf(R[nr].k, sizeof(R[nr].k), "%s", k);
	snprintf(R[nr].v, sizeof(R[nr].v), "%s", v && *v ? v : "\xe2\x80\x94");   /* (unknown: a dash) */
	nr++;
}
static void span(double s, char *o, size_t n) {   /* 3 min, 5 h 12 min, 2 days 4 h */
	long m = (long)(s / 60), h = m / 60, d = h / 24;
	if (d) snprintf(o, n, "%ld day%s %ld h", d, d == 1 ? "" : "s", h % 24);
	else if (h) snprintf(o, n, "%ld h %ld min", h, m % 60);
	else snprintf(o, n, "%ld min", m);
}
static void when(const char *date, const char *tm, char *o, size_t n) {   /* "YYYY-MM-DD" "HH:MM:SS" → "Day D Mon YYYY, HH:MM" */
	static const char *const MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"},
				 *const DAY[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	int y, mo, d, hh, mm;
	if (sscanf(date, "%d-%d-%d", &y, &mo, &d) != 3 || sscanf(tm, "%d:%d", &hh, &mm) != 2 || mo < 1 || mo > 12) {
		snprintf(o, n, "%s %s", date, tm);
		return;
	}
	int a = (14 - mo) / 12, yy = y - a, m2 = mo + 12 * a - 2, wd = (d + yy + yy / 4 - yy / 100 + yy / 400 + 31 * m2 / 12) % 7;
	snprintf(o, n, "%s %d %s %d, %02d:%02d", DAY[wd], d, MON[mo - 1], y, hh, mm);
}
typedef struct { int n; char first[16]; } Installs;   /* logs/deploy.txt's "deploy: done" lines: how many, the first one's date */
static void installs_in(const char *path, void *ctx) {
	Installs *in = ctx;
	FILE *f = fopen(path, "r");
	char line[512];
	while (f && fgets(line, sizeof(line), f))
		if (strstr(line, "deploy: done") && !in->n++) sscanf(line, "%15s", in->first);
	if (f) fclose(f);
}
static void gather(void) {
	nr = 0;
	char b[4096], v[160], p[600];
	if (getenv("SHOT_NOW")) {   /* (the screenshots' sample) */
		snprintf(rev, sizeof(rev), "01cd9ca");
		add("THIS BUILD", "Build", "01cd9ca"), add("THIS BUILD", "Installed", "Sat 14 Nov 2026, 19:33");
		add("THIS BUILD", "Fingerprint", "b150526c"), add("THIS BUILD", "Installs", "142 since Sat 7 Nov");
		add("THIS BUILD", "This run", "12 min");
		add("THIS KINDLE", "Model", "Kindle Basic 2024"), add("THIS KINDLE", "Software", "Kindle 5.19.6");
		add("THIS KINDLE", "Linux", "4.9.77-lab126"), add("THIS KINDLE", "Up for", "1 day 2 h");
		add("THIS KINDLE", "Storage", "8.5 GB free of 12.6 GB");
		return;
	}
	/* the build */
	char r[48] = "", dt[16] = "", tm[16] = "", md5[16] = "";
	snprintf(p, sizeof(p), "%s/VERSION", cs_dir);
	if (read_file(p, b, sizeof(b)) > 0) sscanf(b, "%47s %15s %15s %*s %15s", r, dt, tm, md5);
	char *dirty = strstr(r, "+dirty");
	if (dirty) *dirty = 0;
	snprintf(rev, sizeof(rev), "%s", r);
	if (r[0]) snprintf(v, sizeof(v), "%s%s", r, dirty ? ", with changes not committed" : "");
	else snprintf(v, sizeof(v), "Not installed by deploy.sh");
	add("THIS BUILD", "Build", v);
	v[0] = 0;
	if (dt[0]) when(dt, tm, v, sizeof(v));
	add("THIS BUILD", "Installed", v);
	add("THIS BUILD", "Fingerprint", md5);
	v[0] = 0;
	{
		Installs in = {0, ""};
		logs_each("deploy.txt", NULL, installs_in, &in);   /* (the old months' too: logs/YYYY-MM/deploy.txt, oldest first) */
		int n = in.n;
		const char *first = in.first;
		if (n) {
			char w[64] = "";
			when(first, "00:00", w, sizeof(w));
			char *c = strchr(w, ',');
			if (c) *c = 0;
			char *sp = strrchr(w, ' ');   /* (no year) */
			if (sp) *sp = 0;
			snprintf(v, sizeof(v), "%d since %s", n, w);
		}
	}
	add("THIS BUILD", "Installs", v);
	v[0] = 0;
	if (read_file("/proc/self/stat", b, sizeof(b)) > 0) {
		char *c = strrchr(b, ')');   /* (field 22, starttime, counted after the name) */
		unsigned long long st = 0;
		int k = 2;
		for (char *t = c ? c + 1 : NULL; t && *t; t++)
			if (*t == ' ' && ++k == 22) { st = strtoull(t + 1, NULL, 10); break; }
		char u[64];
		long hz = sysconf(_SC_CLK_TCK);
		if (st && hz > 0 && read_file("/proc/uptime", u, sizeof(u)) > 0) span(atof(u) - (double)st / hz, v, sizeof(v));
	}
	add("THIS BUILD", "This run", v);
	/* the device (runtime detection: Kobo or Kindle) */
	int kobo = startup_is_kobo();
	const char *dev_sec = kobo ? "THIS KOBO" : "THIS KINDLE";
	v[0] = 0;
	if (kobo) {
		snprintf(v, sizeof(v), "%s", ui_device_name[0] ? ui_device_name : "Kobo");
	} else if (read_file("/etc/version.txt", b, sizeof(b)) > 0) {
		snprintf(v, sizeof(v), "%s", strstr(b, "stinger") ? "Kindle Oasis 3" : strstr(b, "rossini") ? "Kindle Basic 2024" : "Kindle");
	}
	add(dev_sec, "Model", v);
	v[0] = 0;
	if (kobo) {
		if (read_file("/mnt/onboard/.kobo/version", b, sizeof(b)) > 0) {
			/* CSV: serial,kernel,firmware_version,... */
			char *c1 = strchr(b, ','), *c2 = c1 ? strchr(c1 + 1, ',') : NULL;
			if (c2) {
				c2++;
				size_t len = strcspn(c2, ",\r\n");
				if (len > 0) snprintf(v, sizeof(v), "Kobo %.*s", (int)len, c2);
			}
		}
	} else if (read_file("/etc/prettyversion.txt", b, sizeof(b)) > 0) {
		char *c = strpbrk(b, "(\n");
		if (c) *c = 0;
		for (size_t n = strlen(b); n && b[n - 1] == ' '; n--) b[n - 1] = 0;
		snprintf(v, sizeof(v), "%s", b);
	}
	add(dev_sec, "Software", v);
	struct utsname un;
	add(dev_sec, "Linux", uname(&un) == 0 ? un.release : "");
	v[0] = 0;
	if (read_file("/proc/uptime", b, sizeof(b)) > 0) span(atof(b), v, sizeof(v));
	add(dev_sec, "Up for", v);
	v[0] = 0;
	struct statvfs sv;
	if (statvfs(cs_home, &sv) == 0 && sv.f_blocks) {
		double gb = 1e9, fr = (double)sv.f_bavail * sv.f_frsize / gb, all = (double)sv.f_blocks * sv.f_frsize / gb;
		snprintf(v, sizeof(v), "%.1f GB free of %.1f GB", fr, all);
	}
	add(dev_sec, "Storage", v);
}

#define ROW_H 62.0
static void about_draw(void) {
	clear_screen(WHITE);
	header("About", NULL, 0);
	double y = HEADER_H + 24;
	text_box(CYBER, 26, MARGIN, y, DW - 2 * MARGIN, 70, CENTRE, BLACK, "CYBERSLATE");
	char t[96];
	snprintf(t, sizeof(t), "Build %s", rev[0] ? rev : "\xe2\x80\x94");
	text_box(SEMI, 11, MARGIN, y + 72, DW - 2 * MARGIN, 40, CENTRE, DARK, t);
	y += 120;
	const char *sec = NULL;
	for (int i = 0; i < nr; i++) {
		if (!sec || strcmp(sec, R[i].sec)) {   /* a section's title */
			sec = R[i].sec;
			text_box(SEMI, 9, MARGIN, y + 16, DW - 2 * MARGIN, 40, LEFT, DARK, sec);
			hline(MARGIN, DW - MARGIN, y + 58, 1.5, LIGHT);
			y += 60;
		}
		text_box(SEMI, 10.5, MARGIN, y, 200, ROW_H, LEFT, BLACK, R[i].k);
		char vv[120];
		snprintf(vv, sizeof(vv), "%s", R[i].v);
		fit_text(vv, sizeof(vv), SANS, 10, DW - 2 * MARGIN - 200);
		text_box(SANS, 10, MARGIN + 200, y, DW - 2 * MARGIN - 200, ROW_H, RIGHT, DARK, vv);
		hline(MARGIN, DW - MARGIN, y + ROW_H, 1.5, LIGHT);
		y += ROW_H + 2;
	}
}
static void about_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
}
static void about_enter(void) { gather(); }
Screen about_screen = {.name = "about", .enter = about_enter, .draw = about_draw, .event = about_event};

/* the tile: an i in a ring */
void icon_about(double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;
	disc(cx, cy, s * 0.40, g), disc(cx, cy, s * 0.33, bg);
	disc(cx, cy - s * 0.17, s * 0.055, g);
	round_rect(cx - s * 0.045, cy - s * 0.08, s * 0.09, s * 0.30, s * 0.03, g);
}
