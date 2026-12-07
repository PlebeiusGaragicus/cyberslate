/*
 * app_hotspot.c — Hotspot Hunt (2026-11-10; docs/proposal-wifisniffer.md). Apps › Utilities. Its first piece, the
 * Spin (the user: "an indicator and tell me to spin.. with a rotating animation so that I can match the speed. I press
 * go and rotate around to keep the arrow pointed at one spot"):
 *   Finding: a full scan through wpa_supplicant's control socket (/var/run/wpa_supplicant/wlan0), then 2 s later its
 *     BSS table (BSS RANGE=ALL, age ≤ 20 s). (No events: Amazon's wpa_supplicant runs ap_scan=2, the driver scans, and it sends CTRL-EVENT-SCAN-STARTED
 *     but never -SCAN-RESULTS: the first build waited for that and recorded nothing, 2026-11-10.) The units = the connected network's BSSIDs and their hidden twins, grouped into physical units
 *     by MAC (bytes 1–4 + the last byte's high nibble: 84:/8a: twins, the 2.4 and 5 GHz radios); not connected, the
 *     3 strongest. At most 4, strongest first, named A B C D.
 *   Ready: the units, how to hold it, Go.
 *   Spin: 3-2-1, then an arrow (pointing at the spot the user faced) turns counter-clockwise, a turn per SPIN_S s,
 *     TURNS turns; the user turns right to keep it on the spot. Only the units' channels are scanned meanwhile (a scan
 *     asked every SCAN_GAP ms; FAIL-BUSY: again next tick). Every tick (100 ms) each radio's BSS entry is read; a
 *     reading counts when its beacon's tsf changed (wpa_supplicant keeps old BSSs), at the heading 50 ms before.
 *   Result: per unit a rose of mean dBm per 22.5° (each BSSID's own mean taken off, both turns, 1-2-1 smoothing): your
 *     body blocks what's behind you, so it reads strongest facing the unit. The arrow, the clock hour (12 = the spot),
 *     the spread (≥ 6 dB clear, 4–6 faint, less: can't tell), per band. Each turn gets its own rose too: more than 60°
 *     apart = "Turns disagree" (no arrow). Radios under WEAK_DBM on average are left out when the unit has a stronger one.
 * Every reading goes to logs/hotspot.tsv (a "# spin" line, then ms since Go, heading°, bssid, freq, dBm).
 * HOTSPOT_CTRL: another control socket (tests).
 */
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "rossini.h"

#define CTRL "/var/run/wpa_supplicant/wlan0"
#define SPIN_S 24.0   /* seconds a turn */
#define TURNS 2
#define COUNT_MS 3000.0
#define NSEC 16
#define MAXB 24
#define MAXU 4
#define MAXS 4000
#define PI_ 3.14159265358979323846
#define SCAN_GAP 350.0   /* ms between scans asked for (two channels take ~0.25 s) */

typedef struct { char mac[18], ssid[33], tsf[24]; int freq, unit, level, live; } Bss;
typedef struct {
	char key[16], ssid[33];
	int level, nradio, nread, best_h, verdict, h1, h2;   /* h1 h2: each turn's clock hour (0: none) */
	double rose[NSEC], ang, spread, sp24, sp5, turns_apart;
} Unit;
typedef struct { float t; unsigned char b; signed char level; } Sample;
static Bss bss[MAXB];
static Unit unit[MAXU];
static Sample *samp;
static int nb, nu, ns, freqs[6], nf;
static char conn_ssid[33], msg[200];

enum { S_WAIT, S_FIND, S_READY, S_COUNT, S_SPIN, S_RESULT };
enum { HOT_GO = 1, HOT_FIND, HOT_AGAIN };
static int st;
static double t_enter, t_find, t0, scan_sent;   /* t0: Go (the spin starts COUNT_MS later); scan_sent 0: none out */
static int csock = -1, last_count;
static char cpath[64];
static FILE *lg;

/* ---- wpa_supplicant's control socket ------------------------------------------------------------------------- */
static int ctrl_open(char *path, size_t n, const char *tag) {
	int s = socket(AF_UNIX, SOCK_DGRAM, 0);
	if (s < 0) return -1;
	fcntl(s, F_SETFD, FD_CLOEXEC);   /* (not into spawn()'s children) */
	struct sockaddr_un a = {.sun_family = AF_UNIX}, d = {.sun_family = AF_UNIX};
	snprintf(path, n, "/var/run/hotspot-%d-%s", (int)getpid(), tag);
	unlink(path);
	snprintf(a.sun_path, sizeof(a.sun_path), "%s", path);
	snprintf(d.sun_path, sizeof(d.sun_path), "%s", env_or("HOTSPOT_CTRL", CTRL));
	if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0 || connect(s, (struct sockaddr *)&d, sizeof(d)) < 0) {
		close(s), unlink(path), path[0] = 0;
		return -1;
	}
	return s;
}
static int req_on(int s, const char *cmd, char *out, size_t n) {   /* 1: a reply (within 1 s) */
	char junk[512];
	if (s < 0) return 0;
	while (recv(s, junk, sizeof(junk), MSG_DONTWAIT) > 0) {}   /* (a reply that came too late) */
	if (send(s, cmd, strlen(cmd), 0) < 0) return 0;
	struct pollfd p = {.fd = s, .events = POLLIN};
	if (poll(&p, 1, 1000) <= 0) return 0;
	ssize_t k = recv(s, out, n - 1, 0);
	if (k <= 0) return 0;
	out[k] = 0;
	return 1;
}
static int req(const char *cmd, char *out, size_t n) { return req_on(csock, cmd, out, n); }
static void ctrl_close(void) {
	if (csock >= 0) close(csock);
	csock = -1;
	if (cpath[0]) unlink(cpath), cpath[0] = 0;
}
static int ctrl_ready(void) {
	char b[64];
	if (csock >= 0) return 1;
	csock = ctrl_open(cpath, sizeof(cpath), "c");
	if (csock < 0 || !req("PING", b, sizeof(b)) || strncmp(b, "PONG", 4)) { ctrl_close(); return 0; }
	return 1;
}
static int scans_ok, scans_busy;
static int scan(const char *freq) {   /* 1: asked; 0: not (FAIL-BUSY: one is running) */
	char c[96], b[64];
	snprintf(c, sizeof(c), freq ? "SCAN freq=%s" : "SCAN", freq ? freq : "");
	if (!req(c, b, sizeof(b))) return 0;
	if (!strncmp(b, "OK", 2)) { scans_ok++; return 1; }
	scans_busy++;
	return 0;
}

/* ---- finding the units ---------------------------------------------------------------------------------------- */
static void key_of(const char *mac, char *k) {   /* bytes 1–4 + the last byte's high nibble: "d8:1b:7a:73:5" */
	snprintf(k, 16, "%.11s:%c", mac + 3, mac[15]);
}
typedef struct { char mac[18], ssid[33], key[16]; int freq, level; } Seen;
static void find_units(void) {
	static char b[16384];
	Seen *s = calloc(129, sizeof(Seen));
	int n = 0;
	nb = nu = nf = 0, conn_ssid[0] = 0;
	if (!s) return;
	if (req("STATUS", b, sizeof(b))) {
		char *p = strstr(b, "\nssid=");
		if (p) sscanf(p + 6, "%32[^\n]", conn_ssid);
	}
	/* wpa_supplicant's BSS table, an entry a request (BSS FIRST, then NEXT-id): SCAN_RESULTS is emptied when a scan
	 * starts and filled when it ends (09:40: 1 radio found instead of 11), and BSS RANGE=ALL stops at the 4 KB reply
	 * cap (10:05: 7 of 11). Seen in the last 20 s counts. MASK: id bssid freq level age ssid. */
	char c[48] = "BSS FIRST MASK=0x1287";
	for (int guard = 0; guard < 400 && n < 128 && req(c, b, sizeof(b)) && !strncmp(b, "id=", 3); guard++) {
		Seen *e = &s[n];
		int id = atoi(b + 3), age = 999;
		memset(e, 0, sizeof(*e));
		for (char *l = strtok(b, "\n"); l; l = strtok(NULL, "\n"))
			if (!strncmp(l, "bssid=", 6)) snprintf(e->mac, sizeof(e->mac), "%s", l + 6);
			else if (!strncmp(l, "freq=", 5)) e->freq = atoi(l + 5);
			else if (!strncmp(l, "level=", 6)) e->level = atoi(l + 6);
			else if (!strncmp(l, "age=", 4)) age = atoi(l + 4);
			else if (!strncmp(l, "ssid=", 5)) snprintf(e->ssid, sizeof(e->ssid), "%s", l + 5);
		if (strlen(e->mac) == 17 && age <= 20) key_of(e->mac, e->key), n++;
		snprintf(c, sizeof(c), "BSS NEXT-%d MASK=0x1287", id);
	}
	for (int pass = 0; pass < 2 && !nu; pass++)   /* the connected network's units, else the strongest of all */
		for (;;) {
			int bi = -1;
			for (int i = 0; i < n; i++) {
				if (pass == 0 && (!conn_ssid[0] || strcmp(s[i].ssid, conn_ssid))) continue;
				int taken = 0;
				for (int u = 0; u < nu; u++) taken |= !strcmp(unit[u].key, s[i].key);
				if (!taken && (bi < 0 || s[i].level > s[bi].level)) bi = i;
			}
			if (bi < 0 || nu == (pass ? 3 : MAXU)) break;
			Unit *u = &unit[nu++];
			memset(u, 0, sizeof(*u));
			snprintf(u->key, sizeof(u->key), "%s", s[bi].key);
			snprintf(u->ssid, sizeof(u->ssid), "%s", s[bi].ssid[0] ? s[bi].ssid : "(hidden)");
			u->level = s[bi].level;
		}
	for (int i = 0; i < n && nb < MAXB; i++)
		for (int u = 0; u < nu; u++)
			if (!strcmp(unit[u].key, s[i].key)) {
				Bss *x = &bss[nb++];
				memset(x, 0, sizeof(*x));
				snprintf(x->mac, sizeof(x->mac), "%s", s[i].mac);
				snprintf(x->ssid, sizeof(x->ssid), "%s", s[i].ssid);
				x->freq = s[i].freq, x->unit = u, x->level = x->live = s[i].level, unit[u].nradio++;
				int f = 0;
				while (f < nf && freqs[f] != x->freq) f++;
				if (f == nf && nf < 6) freqs[nf++] = x->freq;
			}
	free(s);
	logm("hotspot: %d units, %d radios, %d channels (connected to \"%s\")", nu, nb, nf, conn_ssid);
}
static void freq_list(char *o, size_t n) {
	o[0] = 0;
	for (int f = 0; f < nf; f++) snprintf(o + strlen(o), n - strlen(o), "%s%d", f ? "," : "", freqs[f]);
}

/* ---- the spin ------------------------------------------------------------------------------------------------- */
static double spin_ms(void) { return now_ms() - t0 - COUNT_MS; }
static double heading_at(double ms) { return fmod(360.0 * ms / (SPIN_S * 1000.0), 360.0); }
static void read_bss(double t_mid) {   /* after a scan: each radio's level, if its beacon is new */
	char c[64], b[512];
	for (int i = 0; i < nb; i++) {
		snprintf(c, sizeof(c), "BSS %s MASK=0x380", bss[i].mac);   /* (level, tsf, age) */
		if (!req(c, b, sizeof(b))) continue;
		char *lv = strstr(b, "level="), *ts = strstr(b, "tsf=");
		if (!lv || !ts) continue;
		char tsf[24] = "";
		sscanf(ts + 4, "%23s", tsf);
		if (!strcmp(tsf, bss[i].tsf)) continue;
		snprintf(bss[i].tsf, sizeof(bss[i].tsf), "%s", tsf);
		int level = atoi(lv + 6);
		bss[i].live = level;
		if (st != S_SPIN || t_mid < 0 || ns >= MAXS) continue;
		samp[ns++] = (Sample){.t = (float)t_mid, .b = (unsigned char)i, .level = (signed char)level};
		if (lg) fprintf(lg, "%.0f\t%.1f\t%s\t%d\t%d\n", t_mid, heading_at(t_mid), bss[i].mac, bss[i].freq, level);
	}
}
/* a rose for unit U from the radios BAND picks (0 all, 1: 2.4 GHz, 2: 5 GHz) in TURN (-1: both); the readings in it,
 * 0: none. Radios whose mean is under weak_cut are left out (compute: when the unit has a stronger one) */
static double rmean[MAXB], weak_cut = -127;
#define WEAK_DBM -82   /* (near the noise, −89…−94 here: 10:05, unit C's 5 GHz at −83 pointed elsewhere each turn) */
static int rose_of(int u, int band, int turn, double *r) {
	double acc[NSEC] = {0};
	int cnt[NSEC] = {0}, total = 0;
	for (int i = 0; i < nb; i++) {
		if (bss[i].unit != u || (band == 1 && bss[i].freq >= 3000) || (band == 2 && bss[i].freq < 3000)) continue;
		if (rmean[i] < weak_cut) continue;
		double sum[NSEC] = {0};
		int n[NSEC] = {0}, filled = 0;
		for (int k = 0; k < ns; k++) {
			if (samp[k].b != i || (turn >= 0 && (int)(samp[k].t / (SPIN_S * 1000)) != turn)) continue;
			int sec = (int)floor((heading_at(samp[k].t) + 180.0 / NSEC) / (360.0 / NSEC)) % NSEC;
			sum[sec] += samp[k].level, n[sec]++, total++;
		}
		double mean = 0;
		for (int k = 0; k < NSEC; k++) if (n[k]) mean += sum[k] / n[k], filled++;
		if (filled < NSEC / 2) continue;   /* (too few headings to say anything) */
		mean /= filled;
		for (int k = 0; k < NSEC; k++) if (n[k]) acc[k] += sum[k] / n[k] - mean, cnt[k]++;
	}
	double v[NSEC];
	int any = 0;
	for (int k = 0; k < NSEC; k++) any |= cnt[k] > 0;
	if (!any) return 0;
	for (int k = 0; k < NSEC; k++) {   /* a gap: the nearest headings either side */
		if (cnt[k]) { v[k] = acc[k] / cnt[k]; continue; }
		int a = 1, b = 1;
		while (!cnt[(k - a + NSEC) % NSEC]) a++;
		while (!cnt[(k + b) % NSEC]) b++;
		int ka = (k - a + NSEC) % NSEC, kb = (k + b) % NSEC;
		v[k] = (acc[ka] / cnt[ka] * b + acc[kb] / cnt[kb] * a) / (a + b);
	}
	for (int k = 0; k < NSEC; k++) r[k] = (v[(k + NSEC - 1) % NSEC] + 2 * v[k] + v[(k + 1) % NSEC]) / 4;
	return total;
}
static double spread_of(const double *r) {
	double lo = r[0], hi = r[0];
	for (int k = 1; k < NSEC; k++) lo = fmin(lo, r[k]), hi = fmax(hi, r[k]);
	return hi - lo;
}
static double ang_of(const double *r) {   /* the rose's weighted direction: 0° = the spot, clockwise */
	double lo = r[0], sx = 0, sy = 0;
	for (int k = 1; k < NSEC; k++) lo = fmin(lo, r[k]);
	for (int k = 0; k < NSEC; k++) {
		double a = k * 2 * PI_ / NSEC, w = r[k] - lo;
		sx += w * sin(a), sy += w * cos(a);
	}
	return fmod(atan2(sx, sy) * 180 / PI_ + 360, 360);
}
static int hour_of(double ang) {
	int h = (int)lround(ang / 30) % 12;
	return h ? h : 12;
}
static void compute(void) {
	for (int i = 0; i < nb; i++) {   /* each radio's mean level */
		double sum = 0;
		int n = 0;
		for (int k = 0; k < ns; k++) if (samp[k].b == i) sum += samp[k].level, n++;
		rmean[i] = n ? sum / n : -127;
	}
	for (int u = 0; u < nu; u++) {
		Unit *x = &unit[u];
		double r[NSEC], a1 = -1, a2 = -1;
		weak_cut = -127;
		for (int i = 0; i < nb; i++) if (bss[i].unit == u && rmean[i] >= WEAK_DBM) weak_cut = WEAK_DBM;
		x->nread = rose_of(u, 0, -1, x->rose);
		x->spread = x->nread ? spread_of(x->rose) : 0;
		x->sp24 = rose_of(u, 1, -1, r) ? spread_of(r) : -1;
		x->sp5 = rose_of(u, 2, -1, r) ? spread_of(r) : -1;
		x->ang = ang_of(x->rose), x->best_h = hour_of(x->ang);
		x->h1 = x->h2 = 0, x->turns_apart = 0;
		if (rose_of(u, 0, 0, r)) a1 = ang_of(r), x->h1 = hour_of(a1);
		if (TURNS > 1 && rose_of(u, 0, 1, r)) a2 = ang_of(r), x->h2 = hour_of(a2);
		if (a1 >= 0 && a2 >= 0) x->turns_apart = fabs(fmod(a1 - a2 + 540, 360) - 180);
		/* 0 none, 1 can't tell (< 4 dB), 4 the turns disagree (> 60° apart: 10:05, the desk unit's 6 and 1 o'clock),
		 * 2 faint, 3 clear */
		x->verdict = !x->nread ? 0 : x->spread < 4 ? 1 : x->turns_apart > 60 ? 4 : x->spread >= 6 ? 3 : 2;
		if (lg) fprintf(lg, "# unit %c %s %s: %d readings, %.0f deg (%d o'clock), spread %.1f dB (2.4 %.1f, 5 %.1f), "
				"turns %d and %d o'clock (%.0f deg apart), weak cut %.0f, verdict %d\n", 'A' + u, x->key, x->ssid,
				x->nread, x->ang, x->best_h, x->spread, x->sp24, x->sp5, x->h1, x->h2, x->turns_apart, weak_cut,
				x->verdict);
	}
	if (lg) fflush(lg);
}
static int spun;   /* a spin drew its A2 frames: the screen it closes to flashes once (the toolkit's deghost, black then
		     * white then the screen, ~9 s on this panel, ran at every Back until 2026-11-15, a spin or not) */
static void go(void) {
	spun = 1;
	ns = 0, t0 = now_ms(), scan_sent = 0, last_count = -1, st = S_COUNT, scans_ok = scans_busy = 0;
	for (int i = 0; i < nb; i++) bss[i].tsf[0] = 0;
	char p[300];
	snprintf(p, sizeof(p), "%s/logs/hotspot.tsv", kapps_home);
	if (!lg) lg = fopen(p, "a");
	if (lg) {
		char f[64];
		freq_list(f, sizeof(f));
		fprintf(lg, "# spin %ld: %d s a turn, %d turns, channels %s, connected \"%s\"\n", (long)time(NULL), (int)SPIN_S,
			TURNS, f, conn_ssid);
		for (int i = 0; i < nb; i++) fprintf(lg, "# radio %s %d unit %c \"%s\"\n", bss[i].mac, bss[i].freq, 'A' + bss[i].unit, bss[i].ssid);
		fflush(lg);
	}
	hotspot_screen.tick_ms = 100;
	logm("hotspot: spin (%d radios)", nb);
	redraw(RD_FULL);
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */
#define DIAL_CY 470.0
#define DIAL_R 250.0
#define STAT_Y (DIAL_CY + DIAL_R + 40)
static void arrow(double cx, double cy, double len, double deg, double t, int g) {   /* deg: 0 up, clockwise */
	double a = deg * PI_ / 180, ux = sin(a), uy = -cos(a), nx = -uy, ny = ux, hl = t * 4.2, hw = t * 2.6;
	double tx = cx + ux * len, ty = cy + uy * len, bx = tx - ux * hl, by = ty - uy * hl;
	line(cx - ux * len * 0.28, cy - uy * len * 0.28, bx, by, t, g);
	double head[] = {tx, ty, bx + nx * hw, by + ny * hw, bx - nx * hw, by - ny * hw};
	polygon(head, 3, g);
}
static void draw_dial(void) {   /* (black and white only: it's refreshed with DU) */
	double cx = DW / 2, cy = DIAL_CY, e = spin_ms();
	fill_rect(MARGIN, cy - DIAL_R - 20, DW - 2 * MARGIN, 2 * DIAL_R + 40, WHITE);
	ring(cx, cy, DIAL_R, 4, BLACK);
	for (int k = 0; k < 12; k++) {
		double a = k * PI_ / 6;
		line(cx + sin(a) * (DIAL_R - 22), cy - cos(a) * (DIAL_R - 22), cx + sin(a) * (DIAL_R - 6), cy - cos(a) * (DIAL_R - 6),
		     k % 3 ? 2.5 : 5, BLACK);
	}
	if (st == S_COUNT) {
		char n[8];
		snprintf(n, sizeof(n), "%d", (int)ceil(-e / 1000));
		arrow(cx, cy, DIAL_R - 40, 0, 16, BLACK);
		disc(cx, cy, 70, WHITE), ring(cx, cy, 70, 4, BLACK);
		text_box(BOLD, 36, cx - 70, cy - 70, 140, 140, CENTRE, BLACK, n);
	} else {
		arrow(cx, cy, DIAL_R - 40, -heading_at(e), 16, BLACK);   /* (the spot, while the user turns right) */
		disc(cx, cy, 16, BLACK);
	}
}
static void draw_stat(void) {
	double y = STAT_Y, e = spin_ms(), total = TURNS * SPIN_S * 1000;
	fill_rect(MARGIN, y, DW - 2 * MARGIN, DH - y - 10, WHITE);
	char t[160];
	if (st == S_COUNT) snprintf(t, sizeof(t), "Get ready: face your spot");
	else snprintf(t, sizeof(t), "Turn %d of %d", (int)(e / (SPIN_S * 1000)) + 1, TURNS);
	text_box(SEMI, 13, MARGIN, y, DW - 2 * MARGIN, 50, CENTRE, BLACK, t);
	double bw = DW - 2 * MARGIN - 80, f = st == S_SPIN ? fmin(1, e / total) : 0;
	round_frame(MARGIN + 40, y + 62, bw, 22, 11, 2.5, BLACK);
	if (f > 0.02) round_rect(MARGIN + 40, y + 62, bw * f, 22, 11, BLACK);
	t[0] = 0;
	for (int u = 0; u < nu; u++) {
		int best = -127;
		for (int i = 0; i < nb; i++) if (bss[i].unit == u && bss[i].live > best) best = bss[i].live;
		snprintf(t + strlen(t), sizeof(t) - strlen(t), "%s%c %d", u ? "     " : "", 'A' + u, best);
	}
	snprintf(t + strlen(t), sizeof(t) - strlen(t), "  dBm \xc2\xb7 %d readings", ns);
	text_box(SANS, 10, MARGIN, y + 100, DW - 2 * MARGIN, 40, CENTRE, BLACK, t);
}
static Rect dial_rect(void) { return drect(MARGIN, DIAL_CY - DIAL_R - 20, DW - 2 * MARGIN, 2 * DIAL_R + 40); }
static Rect stat_rect(void) { return drect(MARGIN, STAT_Y, DW - 2 * MARGIN, 150); }

static void draw_rose(const Unit *x, double cx, double cy, double R) {
	double lo = x->rose[0];
	for (int k = 1; k < NSEC; k++) lo = fmin(lo, x->rose[k]);
	double sp = fmax(x->spread, 3), pts[2 * NSEC];
	ring(cx, cy, R, 1.5, LIGHT);
	for (int k = 0; k < NSEC; k++) {
		double a = k * 2 * PI_ / NSEC, r = R * (0.25 + 0.75 * (x->rose[k] - lo) / sp);
		pts[2 * k] = cx + sin(a) * r, pts[2 * k + 1] = cy - cos(a) * r;
	}
	polygon(pts, NSEC, LIGHT);
	for (int k = 0; k < NSEC; k++)
		line(pts[2 * k], pts[2 * k + 1], pts[(2 * k + 2) % (2 * NSEC)], pts[(2 * k + 3) % (2 * NSEC)], 3, BLACK);
	if (x->verdict == 2 || x->verdict == 3) arrow(cx, cy, R * 0.92, x->ang, 5, BLACK);
	disc(cx, cy, 5, BLACK);
	text_box(SEMI, 7.5, cx - 30, cy - R - 26, 60, 22, CENTRE, GRAY, "12");
}
static void draw_result(void) {
	static const char *V[] = {"No readings", "Can't tell", "Faint", "Clear", "Turns disagree"};
	double y = HEADER_H + 14, rows = DH - y - 150, rh = fmin(250, rows / (nu ? nu : 1));
	text_wrap(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
		  "12 o'clock = the spot you faced. A unit reads strongest when you face it: your body blocks it from behind.");
	y += 70;
	for (int u = 0; u < nu; u++, y += rh) {
		const Unit *x = &unit[u];
		double R = rh * 0.5 - 24;
		if (x->nread) draw_rose(x, MARGIN + R + 10, y + rh / 2, R);
		double tx = MARGIN + 2 * R + 50, tw = DW - MARGIN - tx;
		char t[160];
		snprintf(t, sizeof(t), "%c \xc2\xb7 %s \xc2\xb7 \xe2\x80\xa6%sx", 'A' + u, x->ssid, x->key + 6);
		text_box(SEMI, 10.5, tx, y + 14, tw, 34, LEFT, BLACK, t);
		if (x->verdict == 2 || x->verdict == 3) snprintf(t, sizeof(t), "That way: %d o'clock", x->best_h);
		else snprintf(t, sizeof(t), "%s", V[x->verdict]);
		text_box(BOLD, 15, tx, y + 50, tw, 52, LEFT, BLACK, t);
		if (x->h1 && x->h2) snprintf(t, sizeof(t), "%s \xc2\xb7 %.0f dB \xc2\xb7 turns: %d and %d o'clock", V[x->verdict], x->spread, x->h1, x->h2);
		else snprintf(t, sizeof(t), "%s \xc2\xb7 %.0f dB stronger facing it", V[x->verdict], x->spread);
		text_box(SANS, 9, tx, y + 106, tw, 30, LEFT, DARK, t);
		char a[40] = "", b[40] = "";
		if (x->sp24 >= 0) snprintf(a, sizeof(a), "2.4 GHz %.0f dB", x->sp24);
		if (x->sp5 >= 0) snprintf(b, sizeof(b), "5 GHz %.0f dB", x->sp5);
		snprintf(t, sizeof(t), "%s%s%s \xc2\xb7 %d readings", a, a[0] && b[0] ? " \xc2\xb7 " : "", b, x->nread);
		text_box(SANS, 8.5, tx, y + 138, tw, 28, LEFT, GRAY, t);
	}
	button(HOT_AGAIN, MARGIN, DH - 120, DW - 2 * MARGIN, 84, "Spin again", 1);
}
static void draw_ready(void) {
	double y = HEADER_H + 20;
	text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, "SPIN TO FIND THE DIRECTION");
	y += 44;
	y = text_wrap(SANS, 11, MARGIN, y, DW - 2 * MARGIN, 0, 0, LEFT, BLACK,   /* (text_wrap returns the y under it) */
		       "1. Stand up and face a spot you'll remember: a door, a window.\n"
		       "2. Hold the Kindle flat in front of your chest, close to your body.\n"
		       "3. Tap Go. After 3, 2, 1 the arrow points at your spot and starts turning. "
		       "Turn to your right so it stays on the spot: a turn every 24 seconds, twice round.") + 30;
	text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, "BASE STATIONS");
	y += 44;
	for (int u = 0; u < nu; u++, y += 78) {
		char t[120];
		snprintf(t, sizeof(t), "%c  %s", 'A' + u, unit[u].ssid);
		text_box(SEMI, 12, MARGIN, y, DW - 2 * MARGIN - 160, 44, LEFT, BLACK, t);
		snprintf(t, sizeof(t), "%d radio%s \xc2\xb7 \xe2\x80\xa6%sx", unit[u].nradio, unit[u].nradio == 1 ? "" : "s", unit[u].key + 6);
		text_box(SANS, 8.5, MARGIN + 38, y + 40, DW - 2 * MARGIN - 200, 30, LEFT, GRAY, t);
		snprintf(t, sizeof(t), "%d dBm", unit[u].level);
		text_box(SEMI, 12, DW - MARGIN - 160, y, 160, 44, RIGHT, BLACK, t);
	}
	if (!nu) text_wrap(SANS, 11, MARGIN, y, DW - 2 * MARGIN, 0, 0, LEFT, DARK, "No base stations found.");
	button(HOT_FIND, MARGIN, DH - 120, (DW - 2 * MARGIN) * 0.38, 84, "Find again", 0);
	if (nu) button(HOT_GO, MARGIN + (DW - 2 * MARGIN) * 0.42, DH - 120, (DW - 2 * MARGIN) * 0.58, 84, "Go", 1);
}
static void h_draw(void) {
	clear_screen(WHITE);
	header("Hotspot Hunt", NULL, 0);
	if (st == S_READY) draw_ready();
	else if (st == S_COUNT || st == S_SPIN) {
		text_box(SEMI, 12, MARGIN, HEADER_H + 30, DW - 2 * MARGIN, 44, CENTRE, BLACK, "Turn right \xc2\xb7 keep the arrow on your spot");
		draw_dial(), draw_stat();
	} else if (st == S_RESULT) draw_result();
	else text_wrap(SANS, 12, MARGIN + 30, DH / 2 - 60, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK, msg);
}

/* ---- the screen ----------------------------------------------------------------------------------------------- */
static void start_find(void) {
	st = S_WAIT, t_find = now_ms(), scan_sent = 0;
	snprintf(msg, sizeof(msg), "Looking for base stations\xe2\x80\xa6");
	hotspot_screen.tick_ms = 200;
}
static void h_tick(void) {
	double t = now_ms();
	if (st == S_WAIT) {   /* the control socket (Wi-Fi may be coming on), then a full scan */
		if (!ctrl_ready()) {
			if (t - t_enter > 30000) snprintf(msg, sizeof(msg), "Wi-Fi isn't on. Turn it on (the icon above the battery), then Back and open this again.");
			else snprintf(msg, sizeof(msg), "Waiting for Wi-Fi\xe2\x80\xa6");
			redraw(RD_FAST);
			return;
		}
		if (scan(NULL)) st = S_FIND, scan_sent = t;
		else if (t - t_enter > 6000) st = S_FIND, scan_sent = t;   /* (busy all along: wifid's scan, use what it finds) */
		return;
	}
	if (st == S_FIND) {
		if (t - scan_sent < 2000) return;
		find_units(), st = S_READY, hotspot_screen.tick_ms = 0;
		redraw(RD_FULL);
		return;
	}
	if (st == S_READY || st == S_RESULT) return;
	keep_awake();
	double e = spin_ms();
	if (st == S_COUNT && e >= 0) st = S_SPIN;
	if (st == S_SPIN && e >= TURNS * SPIN_S * 1000) {
		compute(), st = S_RESULT, hotspot_screen.tick_ms = 0;
		logm("hotspot: spin done, %d readings, %d scans (%d busy)", ns, scans_ok, scans_busy);
		if (lg) fprintf(lg, "# done: %d readings, %d scans, %d busy\n", ns, scans_ok, scans_busy), fflush(lg);
		redraw(RD_FLASH);
		return;
	}
	read_bss(t - 50 - t0 - COUNT_MS);   /* (new beacons since the last tick: ~50 ms ago on average) */
	if (t - scan_sent >= SCAN_GAP) {
		char f[64];
		freq_list(f, sizeof(f));
		if (scan(f)) scan_sent = t;
	}
	int c = st == S_COUNT ? (int)ceil(-e / 1000) : -2;
	if (st == S_COUNT && c == last_count) return;   /* (the countdown: a frame a second) */
	last_count = c;
	draw_dial(), update_free(dial_rect(), WF_DU);
	draw_stat(), update_free(stat_rect(), WF_DU);
}
static void h_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_GO && st == S_READY && nu) go();
	else if (e->hot == HOT_AGAIN && st == S_RESULT) go();
	else if (e->hot == HOT_FIND && st == S_READY) start_find(), redraw(RD_FAST);
}
static void h_enter(void) {
	wifi_auto_on();
	t_enter = now_ms();
	samp = calloc(MAXS, sizeof(Sample));
	nu = nb = ns = 0;
	start_find();
}
static void h_leave(void) {
	if (spun) spun = 0, redraw(RD_FLASH);
	ctrl_close();
	free(samp), samp = NULL;
	if (lg) fclose(lg), lg = NULL;
	hotspot_screen.tick_ms = 0;
}
Screen hotspot_screen = {.name = "hotspot", .enter = h_enter, .draw = h_draw, .event = h_event, .tick = h_tick,
			 .leave = h_leave};
