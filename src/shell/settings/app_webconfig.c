/*
 * app_webconfig.c — Apps › Settings › Web Config: configure the slate from a phone's browser (AI endpoint and keys,
 * ABVStudio keys, calendars, SSH key, Wi-Fi networks; served by webconfig.c via `cyberslate web-config`, a helper child
 * of this screen).
 *
 *   Home Wi-Fi: serves http://IP:8080/TOKEN/ as a QR code, with "Connect directly instead" for networks with client
 *     isolation (or when the phone is on another network).
 *   Direct (no Wi-Fi, or requested): hostnet.sh starts the slate's own AP (leaving home Wi-Fi meanwhile) and shows
 *     two QR codes: one to join the AP (WIFI:…) and one to open http://10.42.0.1/ in the browser.
 * Leaving the screen stops the server, tears down the AP (restoring home Wi-Fi), and applies any queued Wi-Fi networks
 * (hostnet.sh stop / wifi-apply). The control center's Wi-Fi tile names it while the AP is up, and ends the AP after
 * asking (webconfig_hosted). Keeps the slate awake while open.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "helper.h"
#include "cyberslate.h"

#define HN_STATE "/var/run/hostnet/state"
enum { M_OFF, M_HOME, M_STARTING, M_DIRECT, M_STOPPED };
static int mode, ready;
static Helper sv = HELPER_INIT;
static char token[40], ip[64], ssid[64], psk[32], note[200];
static char saved[6][100];
static int nsaved;

static double used_at;   /* the page was opened, or last saved something: it holds a standby for USED_MS after */
#define USED_MS (30 * 60000.0)

static void new_token(void) { random_token(token); }   /* (none: "", and the page refuses to start) */
static void add_saved(const char *what) {
	if (nsaved == 6) memmove(saved, saved + 1, sizeof(saved[0]) * 5), nsaved = 5;
	snprintf(saved[nsaved++], sizeof(saved[0]), "%s", what);
}
static void sv_line(char *l) {
	if (!strncmp(l, "ready ", 6)) ready = 1, logm("webconfig: the page is up (%s)", mode == M_DIRECT ? "direct" : "home Wi-Fi");
	else if (!strncmp(l, "saved ", 6)) add_saved(l + 6), used_at = now_ms(), logm("webconfig: saved %s", l + 6);
	else if (!strncmp(l, "wifi ", 5)) {
		char w[100];
		snprintf(w, sizeof(w), "Wi-Fi \"%.60s\" (joined after this)", l + 5);
		add_saved(w);
	} else if (!strncmp(l, "bad ", 4)) snprintf(note, sizeof(note), "%s", l + 4), logm("webconfig: %s", l + 4);
	else return;
	if (top() == &webconfig_screen) redraw(RD_FAST);
}
static void sv_poll(void) {
	if (helper_poll(&sv, sv_line) < 0 && mode != M_OFF) {
		ready = 0;
		if (!note[0]) snprintf(note, sizeof(note), "The page stopped");
		if (top() == &webconfig_screen) redraw(RD_FAST);
	}
}
static void sv_start(int port, int direct) {
	char p[8];
	snprintf(p, sizeof(p), "%d", port);
	char *const av[] = {self_exe, "web-config", p, token, direct ? "direct" : NULL, NULL};
	ready = 0;
	if (!helper_start(&sv, av, NULL)) { snprintf(note, sizeof(note), "The page didn't start"); return; }
	helper_watch(&sv, sv_poll);
}

static void hn_done(int st, const char *out, void *ctx) {
	(void)ctx;
	if (mode != M_STARTING) return;   /* (left meanwhile: hostnet.sh stop is on its way) */
	char s[64], k[32], i[64];
	if (st == 0 && sscanf(out, "on %63s %31s %63s", s, k, i) == 3) {
		snprintf(ssid, sizeof(ssid), "%s", s), snprintf(psk, sizeof(psk), "%s", k), snprintf(ip, sizeof(ip), "%s", i);
		mode = M_DIRECT, note[0] = 0;
		sv_start(80, 1);
		logm("webconfig: direct: %s", ssid);
	} else {
		mode = M_STOPPED;
		snprintf(note, sizeof(note), "No network of its own: %.150s", out[0] ? out : "hostnet.sh failed");
		note[strcspn(note, "\n")] = 0;
		logm("webconfig: %s", note);
	}
	if (top() == &webconfig_screen) redraw(RD_FAST);
}
static void direct_start(void) {
	helper_stop(&sv);
	mode = M_STARTING, ready = 0, note[0] = 0;
	char cmd[900], q[700], hp[640];
	snprintf(hp, sizeof(hp), "%s/hostnet.sh", cs_dir);
	sh_quote(q, sizeof(q), hp);
	snprintf(cmd, sizeof(cmd), "sh %s start %d 2>&1", q, (int)getpid());
	spawn(cmd, hn_done, NULL);
}
static void home_start(void) {
	mode = M_HOME, note[0] = 0;
	sv_start(8080, 0);
}

/* ---- the screen ------------------------------------------------------------------------------------------------ */
enum { HOT_DIRECT = 1 };
static void saved_list_at(double x, double y) {
	if (!nsaved) return;
	text(SEMI, 9.5, x, y, GRAY, "Saved from the phone");
	for (int i = 0; i < nsaved; i++) text(SANS, 10.5, x, y + 32 + i * 34, BLACK, saved[i]);
}
static void wc_draw(void) {
	clear_screen(WHITE);
	header("Web Config", NULL, 0);
	int wide = DW > 900;
	double y = HEADER_H + 20;
	char url[160], qr[200];
	if (mode == M_HOME) {
		snprintf(url, sizeof(url), "http://%s:8080/%s/", ip, token);
		if (wide) {
			double qs = 360.0, qcx = MARGIN + qs / 2 + 20;
			if (ready) qr_draw(url, qcx, y + 18, qs);
			else text_box(SANS, 12, MARGIN, y + 18, qs + 40, qs, CENTRE, GRAY, note[0] ? note : "Starting…");
			double rx = MARGIN + qs + 72, rw = DW - MARGIN - rx;
			double ry = text_wrap(SANS, 11.5, rx, y + 24, rw, 4, 0, LEFT, BLACK,
					      "Scan with your phone's camera: the slate's settings open in its browser (your phone on this Wi-Fi).") + 24;
			ry = text_wrap(MONO, 8.8, rx, ry, rw, 2, 0, LEFT, DARK, url) + 28;
			button(HOT_DIRECT, rx, ry, rw, 78, "Connect directly instead", 0);
			saved_list_at(rx, ry + 102);
		} else {
			text_wrap(SANS, 12, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, BLACK,
				  "Scan with your phone's camera: the slate's settings open in its browser (your phone on this Wi-Fi).");
			if (ready) qr_draw(url, DW / 2, y + 100, 380);
			else text_box(SANS, 12, 0, y + 100, DW, 380, CENTRE, GRAY, note[0] ? note : "Starting…");
			text_wrap(SANS, 9, MARGIN, y + 490, DW - 2 * MARGIN, 2, 0, CENTRE, DARK, url);
			button(HOT_DIRECT, MARGIN, y + 560, DW - 2 * MARGIN, 84, "Connect directly instead", 0);
			saved_list_at(MARGIN, y + 680);
		}
	} else if (mode == M_STARTING) {
		text_wrap(SANS, 12, MARGIN, y + 140, DW - 2 * MARGIN, 4, 0, CENTRE, BLACK,
			  "Making the slate's own Wi-Fi network… It leaves your Wi-Fi until you close this.");
	} else if (mode == M_DIRECT) {   /* two QR codes: join the AP, then open the page in a browser tab */
		snprintf(qr, sizeof(qr), "WIFI:T:WPA;S:%s;P:%s;;", ssid, psk);
		snprintf(url, sizeof(url), "http://%s/", ip);
		double half = (DW - 2 * MARGIN) / 2, cl = MARGIN + half / 2, cr = MARGIN + half * 1.5;
		double qs = wide ? 260.0 : 320.0;
		text_box(SEMI, 12, MARGIN, y, half, 44, CENTRE, BLACK, "1. Join");
		text_box(SEMI, 12, MARGIN + half, y, half, 44, CENTRE, BLACK, "2. Open");
		qr_draw(qr, cl, y + 48, qs);
		qr_draw(url, cr, y + 48, qs);
		double ty = y + 48 + qs + 8;
		text_box(SANS, 10, MARGIN, ty, half, 34, CENTRE, DARK, ssid);
		text_box(SANS, 10, MARGIN + half, ty, half, 34, CENTRE, DARK, url);
		char l[160];
		snprintf(l, sizeof(l), "password %s", psk);
		text_box(SANS, 10, MARGIN, ty + 32, half, 34, CENTRE, DARK, l);
		text_wrap(SANS, 10.5, MARGIN, ty + 74, DW - 2 * MARGIN, 2, 0, CENTRE, BLACK,
			  "Scan the first with your phone's camera to join the slate's network, then the second to open settings in your browser.");
		if (!ready) text_box(SANS, 10, 0, ty + 142, DW, 36, CENTRE, GRAY, note[0] ? note : "The page is starting…");
		saved_list_at(MARGIN, ty + 178);
	} else {
		text_wrap(SANS, 12, MARGIN, y + 60, DW - 2 * MARGIN, 4, 0, CENTRE, BLACK, note[0] ? note : "Stopped.");
		button(HOT_DIRECT, MARGIN, y + 220, DW - 2 * MARGIN, 84, "Start the slate's network again", 1);
		saved_list_at(MARGIN, y + 340);
	}
	text_wrap(SANS, 9, MARGIN, DH - 56, DW - 2 * MARGIN, 2, 0, CENTRE, GRAY,
		  mode == M_HOME ? "Closing this ends the page." : "Closing this ends the page and puts the slate back on its Wi-Fi.");
}
static void wc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_DIRECT && mode != M_STARTING && mode != M_DIRECT) direct_start(), redraw(RD_FAST);
}
static void wc_tick(void) {
	if (mode == M_OFF) return;
	if (now_ms() - used_at < USED_MS) awake_working("Web Config is open");   /* (the phone is typing: the slate mustn't sleep
		under it; left open and forgotten, it holds nothing after half an hour) */
	if (mode == M_DIRECT && !exists(HN_STATE) && !getenv("CYBERSLATE_PREVIEW")) {
		mode = M_STOPPED, ready = 0;
		helper_stop(&sv);
		snprintf(note, sizeof(note), "The slate's network stopped (it slept, or 30 minutes went by).");
		if (top() == &webconfig_screen) redraw(RD_FAST);
	}
}
static void wc_enter(void) {
	nsaved = 0, note[0] = 0, ip[0] = 0, used_at = now_ms();
	new_token();
	if (getenv("CYBERSLATE_PREVIEW")) {   /* (previews: nothing started; the home Wi-Fi's look, or the direct one's) */
		snprintf(token, sizeof(token), "0123456789abcdef0123456789abcdef");
		if (getenv("CYBERSLATE_WEBCONFIG_DIRECT")) mode = M_DIRECT, snprintf(ssid, sizeof(ssid), "CyberSlate-D3B5"),
						      snprintf(psk, sizeof(psk), "k7mq2xh9ra"), snprintf(ip, sizeof(ip), "10.42.0.1");
		else mode = M_HOME, snprintf(ip, sizeof(ip), "192.168.4.93");
		ready = 1;
		return;
	}
	if (os_net_ip(ip, sizeof(ip))) home_start();
	else direct_start();
	logm("webconfig: opened (%s)", mode == M_HOME ? "home Wi-Fi" : "direct");
}
static void wc_leave(void) {
	int was = mode;
	mode = M_OFF, ready = 0;
	helper_stop(&sv);
	if (getenv("CYBERSLATE_PREVIEW")) return;
	char cmd[900], q[700], hp[640];
	snprintf(hp, sizeof(hp), "%s/hostnet.sh", cs_dir);
	sh_quote(q, sizeof(q), hp);
	snprintf(cmd, sizeof(cmd), "sh %s %s > /dev/null 2>&1", q, was == M_HOME ? "wifi-apply" : "stop webconfig-closed");
	run_bg(cmd);
	logm("webconfig: closed (%s)", was == M_HOME ? "home Wi-Fi" : "the home Wi-Fi coming back");
}
Screen webconfig_screen = {.name = "webconfig", .enter = wc_enter, .draw = wc_draw, .event = wc_event, .tick = wc_tick,
			   .leave = wc_leave};

/* The control center's Wi-Fi tile (cyberslate.h) while this is on the slate's own network: its End stops the page and
 * the network as the 30 minutes do, and the screen says so, with its button to start again */
static void wc_host_end(void) {
	if (mode != M_STARTING && mode != M_DIRECT) return;
	mode = M_STOPPED, ready = 0;
	helper_stop(&sv);
	snprintf(note, sizeof(note), "The slate's network was ended at the control center.");
	if (!getenv("CYBERSLATE_PREVIEW")) {
		char cmd[900], q[700], hp[640];
		snprintf(hp, sizeof(hp), "%s/hostnet.sh", cs_dir);
		sh_quote(q, sizeof(q), hp);
		snprintf(cmd, sizeof(cmd), "sh %s stop webconfig-ended > /dev/null 2>&1", q);
		run_bg(cmd);
	}
	logm("webconfig: its network ended (the control center); the home Wi-Fi coming back");
	if (top() == &webconfig_screen) redraw(RD_FAST);
}
int webconfig_hosted(WifiOwn *o) {
	if (mode != M_STARTING && mode != M_DIRECT) return 0;
	*o = (WifiOwn){.who = "Web Config", .says = mode == M_STARTING ? "Web Config\xe2\x80\xa6" : "Web Config", .end = wc_host_end};
	return 1;
}

/* the tile: a phone with a gear */
void icon_webconfig(double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;
	double w = s * 0.40, h = s * 0.68, x = cx - w / 2 - s * 0.10, y = cy - h / 2;
	round_rect(x, y, w, h, s * 0.07, g);
	round_rect(x + s * 0.04, y + s * 0.08, w - s * 0.08, h - s * 0.17, s * 0.03, bg);
	double gx = cx + s * 0.20, gy = cy + s * 0.14, r = s * 0.17;
	disc(gx, gy, r * 1.25, bg);
	for (int i = 0; i < 8; i++) {
		double a = i * 3.14159265 / 4;
		line(gx + cos(a) * r * 0.6, gy + sin(a) * r * 0.6, gx + cos(a) * r * 1.05, gy + sin(a) * r * 1.05, s * 0.07, g);
	}
	disc(gx, gy, r * 0.72, g);
	disc(gx, gy, r * 0.3, bg);
}
