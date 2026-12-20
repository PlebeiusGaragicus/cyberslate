/*
 * piggyback.c — Piggyback: when no Wi-Fi is available, a phone's own mobile data carries the Kindle's requests without
 * a hotspot. The Kindle puts up its own network with no router and no DNS (hostnet.sh start PID local), so a phone
 * that joins keeps its cellular; the phone opens a page served here (piggyback_serve.c, a helper child) and that page
 * relays requests: it takes the next request from the Kindle, posts it out, and posts the answer back.
 *
 * A system service: it runs under any screen once started (a memo is recorded in Journal while it is up) and ends at
 * Stop, when the Kindle sleeps or after 30 minutes (hostnet.sh's guard), or when the app closes.
 *   The screen (Settings › Piggyback): Start → "1. Join" (a WIFI: QR code) → a device joins (udhcpd's leases, or the
 *     small button) → "2. Open" (the page's address) → the browser asks → an Allow | Deny card showing device info →
 *     Linked.
 *   Nothing is handed to a browser that wasn't allowed here, and one browser at a time.
 *   piggyback_linked(): an allowed page is polling. piggyback_post_file(): posts a file (multipart, `file` + FIELDS)
 *     to URL with KEY through it; DONE(0, the answer | 1, why) later. Note: the API key itself is sent to the allowed
 *     phone browser.
 *   What uses it: a Python app's transcribe (pyapp.c), when Wi-Fi has no internet; apps query app.piggyback().
 * Tests (the Mac): CYBERSLATE_HOSTNET (a stand-in for hostnet.sh), HOSTNET_RUN (its folder), CYBERSLATE_PIGGYBACK_PORT,
 * CYBERSLATE_PIGGYBACK_SPOOL. tools/piggyback-test.py.
 */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "helper.h"
#include "cyberslate.h"

enum { N_OFF, N_STARTING, N_UP };
enum { L_NONE, L_ASKED, L_ALLOWED };
static int net, ready, joined, lnk, was_linked;
static Helper sv = HELPER_INIT;
static char token[40], ip[64], ssid[64], psk[32], note[200];
static char who[120], who_ip[64], who_name[24], who_sid[40];   /* the browser that asked; where; its name; its sid */
static double alive_at, look_at;
static int carried;
static char last[160];
#define NPJ 8
#define JOB_MS 300000.0   /* a request the phone never answered fails after this */
#define ALIVE_MS 6000.0   /* the page polls every second: silent this long, it isn't linked */
typedef struct { long id; job_fn done; void *ctx; double at; char name[80]; } PJob;
static PJob pj[NPJ];
static long next_id = 1;
extern Screen piggyback_ask;

static const char *run_dir(void) { return env_or("HOSTNET_RUN", "/var/run/hostnet"); }
static const char *spool(void) { return env_or("CYBERSLATE_PIGGYBACK_SPOOL", run_path("piggyback")); }
static void hostnet(char *cmd, size_t n, const char *args) {
	char q[700], hp[640];
	const char *h = getenv("CYBERSLATE_HOSTNET");
	if (h) snprintf(hp, sizeof(hp), "%s", h);
	else snprintf(hp, sizeof(hp), "%s/hostnet.sh", cs_dir);
	sh_quote(q, sizeof(q), hp);
	snprintf(cmd, n, "sh %s %s", q, args);
}
static void show(void) {
	if (top() == &piggyback_screen || top() == &piggyback_ask) redraw(RD_FAST);
}
Screen *piggyback_status(const char **says) {   /* (cyberslate.h) the control center's Wi-Fi tile while it is up */
	if (net == N_OFF) return NULL;
	*says = net == N_STARTING ? "Piggyback \xc2\xb7 starting" : lnk != L_ALLOWED ? "Piggyback \xc2\xb7 waiting" :
		now_ms() - alive_at < ALIVE_MS ? "Piggyback \xc2\xb7 linked" : "Piggyback \xc2\xb7 silent";
	return &piggyback_screen;
}
int piggyback_up(void) { return net != N_OFF; }
int piggyback_linked(void) { return net == N_UP && lnk == L_ALLOWED && now_ms() - alive_at < ALIVE_MS; }

static void finish(PJob *j, int status, const char *out) {
	job_fn fn = j->done;
	void *ctx = j->ctx;
	memset(j, 0, sizeof(*j));
	if (fn) fn(status, out, ctx);
}
static void fail_all(const char *why) {
	for (int i = 0; i < NPJ; i++)
		if (pj[i].done) finish(&pj[i], 1, why);
}
static void result(long id, int st) {
	char p[800];
	snprintf(p, sizeof(p), "%s/%ld.out", spool(), id);
	size_t cap = 1 << 20;
	char *out = malloc(cap);
	int n = out ? read_file(p, out, cap) : -1;
	unlink(p);
	PJob *j = NULL;
	for (int i = 0; i < NPJ; i++)
		if (pj[i].done && pj[i].id == id) j = &pj[i];
	if (j) {
		char name[80], why[240];
		snprintf(name, sizeof(name), "%s", j->name);
		if (st >= 200 && st < 300 && n >= 0) {
			carried++;
			snprintf(last, sizeof(last), "%s: its answer came back", name);
			logm("piggyback: %s carried (%d bytes back)", name, n);
			finish(j, 0, out);
		} else {
			if (st) snprintf(why, sizeof(why), "The server answered %d (through the phone)", st);
			else snprintf(why, sizeof(why), "The phone couldn't send it%s%.150s", n > 0 ? ": " : "", n > 0 ? out : "");
			snprintf(last, sizeof(last), "%s: not sent", name);
			logm("piggyback: %s: %s", name, why);
			finish(j, 1, why);
		}
	}
	free(out);
}

/* "iPhone · Safari · iOS 18.7" from a browser's User-Agent line */
static void ua_name(const char *ua, char *o, size_t n) {
	const char *dev = strstr(ua, "iPhone") ? "iPhone" : strstr(ua, "iPad") ? "iPad" : strstr(ua, "Android") ? "Android" :
			  strstr(ua, "Macintosh") ? "Mac" : strstr(ua, "Windows") ? "Windows PC" : strstr(ua, "Linux") ? "Linux" : "A device";
	const char *br = strstr(ua, "Edg") ? "Edge" : strstr(ua, "CriOS") || strstr(ua, "Chrome/") ? "Chrome" :
			 strstr(ua, "FxiOS") || strstr(ua, "Firefox/") ? "Firefox" : strstr(ua, "Safari/") ? "Safari" : "a browser";
	char os[24] = "";
	const char *v = strstr(ua, "iPhone OS ");
	if (v) v += 10;
	else if ((v = strstr(ua, "CPU OS "))) v += 7;
	for (size_t i = 0; v && i < sizeof(os) - 1 && (v[i] == '_' || (v[i] >= '0' && v[i] <= '9')); i++) os[i] = v[i] == '_' ? '.' : v[i], os[i + 1] = 0;
	snprintf(o, n, "%s \xc2\xb7 %s%s%s", dev, br, os[0] ? " \xc2\xb7 iOS " : "", os);
}

/* ---- the page's server, and the network -------------------------------------------------------------------------- */
static void stopped(const char *why);
static void sv_line(char *l) {
	if (!strncmp(l, "ready ", 6)) ready = 1, logm("piggyback: the page is up");
	else if (!strncmp(l, "ask ", 4)) {
		char *ua = strchr(l + 4, '\t'), *sd = NULL;
		if (ua) {
			*ua++ = 0;
			sd = strchr(ua, '\t');
			if (sd) *sd++ = 0;
		}
		snprintf(who_ip, sizeof(who_ip), "%s", l + 4);
		snprintf(who_sid, sizeof(who_sid), "%s", sd ? sd : "");
		ua_name(ua ? ua : "", who, sizeof(who));
		lnk = L_ASKED, joined = 1;
		logm("piggyback: %s at %s asks", who, who_ip);
		if (top() == &piggyback_screen) push(&piggyback_ask);
	} else if (!strcmp(l, "alive")) { alive_at = now_ms(); return; }   /* (every 2 s: nothing drawn for it) */
	else if (!strncmp(l, "done ", 5)) {
		long id = 0;
		int st = 0;
		if (sscanf(l + 5, "%ld %d", &id, &st) >= 1) result(id, st);
	} else if (!strncmp(l, "bad ", 4)) snprintf(note, sizeof(note), "%s", l + 4), logm("piggyback: %s", l + 4);
	else return;
	show();
}
static void sv_poll(void) {
	if (helper_poll(&sv, sv_line) < 0 && net == N_UP) stopped("The page's server stopped.");
}
static void sv_start(void) {
	char p[8];
	snprintf(p, sizeof(p), "%d", atoi(env_or("CYBERSLATE_PIGGYBACK_PORT", "80")));
	mkdir(spool(), 0700), chmod(spool(), 0700);
	char *const av[] = {self_exe, "piggyback-serve", p, token, (char *)spool(), NULL};
	ready = 0;
	if (!helper_start(&sv, av, NULL)) { stopped("The page didn't start."); return; }
	helper_watch(&sv, sv_poll);
}
static void net_stop(const char *why) {   /* everything of it ends; the Kindle's Wi-Fi comes back */
	int was = net;
	net = N_OFF, ready = 0, joined = 0, lnk = L_NONE, was_linked = 0;
	helper_stop(&sv);
	fail_all("Piggyback stopped");
	wifi_need_off("piggyback");
	if (top() == &piggyback_ask) pop();
	if (was == N_OFF || getenv("CYBERSLATE_PREVIEW")) return;
	char cmd[900];
	hostnet(cmd, sizeof(cmd), "stop piggyback > /dev/null 2>&1");
	run_bg(cmd);
	logm("piggyback: stopped (%s); the Kindle's Wi-Fi coming back", why);
}
static void stopped(const char *why) {
	snprintf(note, sizeof(note), "%s", why);
	awake_lease_release("piggyback");
	net_stop(why);
	show();
}
static void hn_done(int st, const char *out, void *ctx) {
	(void)ctx;
	if (net != N_STARTING) return;   /* (stopped meanwhile) */
	char s[64], k[32], i[64];
	if (st == 0 && sscanf(out, "on %63s %31s %63s", s, k, i) == 3) {
		snprintf(ssid, sizeof(ssid), "%s", s), snprintf(psk, sizeof(psk), "%s", k), snprintf(ip, sizeof(ip), "%s", i);
		net = N_UP, note[0] = 0;
		sv_start();
		logm("piggyback: its network is up: %s", ssid);
	} else {
		char why[200];
		snprintf(why, sizeof(why), "No network of its own: %.150s", out[0] ? out : "hostnet.sh failed");
		why[strcspn(why, "\n")] = 0;
		stopped(why);
	}
	show();
}
static void net_start(void) {
	char cmd[900], args[80];
	net = N_STARTING, ready = 0, joined = 0, lnk = L_NONE, was_linked = 0, carried = 0, note[0] = 0, last[0] = 0, who[0] = 0, who_name[0] = 0, who_sid[0] = 0;
	if (!random_token(token)) { stopped("No random token: not started."); return; }
	wifi_need_on("piggyback", 1, 0);   /* (the radio isn't turned off under it: wifi_need.c) */
	snprintf(args, sizeof(args), "start %d local 2>&1", (int)getpid());
	hostnet(cmd, sizeof(cmd), args);
	spawn(cmd, hn_done, NULL);
	logm("piggyback: starting");
}

/* a device joined: BusyBox udhcpd writes its leases when asked (SIGUSR1): an 8-byte time, then 36 bytes a lease
 * (expires[4] ip[4] mac[6] hostname[20] pad[2]); `iw station dump` lists nothing on this driver */
static void leases_look(void) {
	char p[400], pid[32];
	unsigned char b[8 + 36 * 16];
	snprintf(p, sizeof(p), "%s/udhcpd.leases", run_dir());
	FILE *f = fopen(p, "rb");
	size_t n = f ? fread(b, 1, sizeof(b), f) : 0;
	if (f) fclose(f);
	if (n >= 8 + 36 && (n - 8) % 36 == 0) {
		const unsigned char *r = b + n - 36;
		joined = 1;
		snprintf(who_ip, sizeof(who_ip), "%u.%u.%u.%u", r[4], r[5], r[6], r[7]);
		size_t k = 0;
		for (; k < 20 && r[14 + k] >= 32 && r[14 + k] < 127; k++) who_name[k] = (char)r[14 + k];
		who_name[k] = 0;
		logm("piggyback: a device joined (%s%s%s)", who_ip, who_name[0] ? ", " : "", who_name);
		show();
		return;
	}
	snprintf(p, sizeof(p), "%s/udhcpd.pid", run_dir());
	if (read_file(p, pid, sizeof(pid)) > 0 && atoi(pid) > 1) kill(atoi(pid), SIGUSR1);
}

void piggyback_tick(void) {   /* (prog_tick: once a second, whatever is in front) */
	if (net != N_UP || getenv("CYBERSLATE_PREVIEW")) return;
	double t = now_ms();
	char p[400];
	snprintf(p, sizeof(p), "%s/state", run_dir());
	if (!exists(p)) { stopped("The Kindle's network stopped (it slept, or 30 minutes went by)."); return; }
	if (!joined && t - look_at >= 2000) look_at = t, leases_look();
	int linked = piggyback_linked(), busy = 0;
	if (linked != was_linked) {
		was_linked = linked;
		logm("piggyback: %s", linked ? "linked: requests go through the phone" : "the phone's page stopped answering");
		if (linked) pyapp_piggyback();   /* (what waited for the internet: Journal's memos) */
		show();
	}
	for (int i = 0; i < NPJ; i++) {
		if (!pj[i].done) continue;
		if (t - pj[i].at > JOB_MS) {
			helper_sendf(&sv, "drop %ld", pj[i].id);
			snprintf(last, sizeof(last), "%s: the phone didn't answer", pj[i].name);
			finish(&pj[i], 1, "The phone didn't answer");
			show();
		} else busy = 1;
	}
	if (busy || top() == &piggyback_screen || top() == &piggyback_ask)
		awake_lease_acquire("piggyback", "Piggyback relay", 30000);
	else
		awake_lease_release("piggyback");
	if (lnk == L_ASKED && top() == &piggyback_screen) push(&piggyback_ask);
}

int piggyback_post_file(const char *url, const char *key, const char *file, const char *fields, job_fn done, void *ctx) {
	if (!piggyback_linked() || !done || strpbrk(url, "\t\r\n") || strpbrk(key, "\t\r\n") || strpbrk(file, "\t\r\n") ||
	    (fields && strpbrk(fields, "\t\r\n")))
		return 0;
	PJob *j = NULL;
	for (int i = 0; i < NPJ && !j; i++)
		if (!pj[i].done) j = &pj[i];
	if (!j) return 0;
	const char *b = strrchr(file, '/');
	*j = (PJob){.id = next_id++, .done = done, .ctx = ctx, .at = now_ms()};
	snprintf(j->name, sizeof(j->name), "%s", b ? b + 1 : file);
	helper_sendf(&sv, "job %ld\t%s\tBearer %s\t%s\t%s\t%s", j->id, url, key, file, j->name, fields ? fields : "");
	logm("piggyback: %s to go through the phone (%ld)", j->name, j->id);
	return 1;
}

/* ---- the screen -------------------------------------------------------------------------------------------------- */
enum { HOT_START = 1, HOT_STOP, HOT_STEP, HOT_ALLOW, HOT_DENY };
static int first_again;   /* "2. Open" is up and the first code was asked for again */
static void pb_draw(void) {
	clear_screen(WHITE);
	header("Piggyback", NULL, 0);
	int wide = DW > 900;
	double y = HEADER_H + 24, w = DW - 2 * MARGIN;
	char qr[200], url[160], l[240];
	if (net == N_OFF) {
		if (note[0]) y = text_wrap(SEMI, 11.5, MARGIN, y, w, 3, 0, LEFT, BLACK, note) + 20;
		y = text_wrap(SANS, 11.5, MARGIN, y, w, 5, 0, LEFT, BLACK,
			      "No Wi-Fi where you are? Your phone can carry this Kobo's voice memos out to be put into words, over "
			      "its own mobile data. No hotspot is needed.") + 18;
		y = text_wrap(SANS, 11.5, MARGIN, y, w, 5, 0, LEFT, BLACK,
			      "The Kobo makes a small Wi-Fi network of its own. Your phone joins it, keeps its mobile data, and "
			      "keeps one page open in its browser.") + 18;
		if (wifi_online())
			y = text_wrap(SANS, 10.5, MARGIN, y, w, 3, 0, LEFT, DARK,
				      "This Kobo is on Wi-Fi now and doesn't need this. Starting takes it off Wi-Fi until you stop.") + 18;
		button(HOT_START, MARGIN, y + 10, w, 84, "Start", 1);
	} else if (net == N_STARTING) {
		text_wrap(SANS, 12, MARGIN, y + 140, w, 4, 0, CENTRE, BLACK, "Making the Kobo's own Wi-Fi network\xe2\x80\xa6");
	} else if (lnk == L_ALLOWED) {
		int linked = piggyback_linked();
		text_box(BOLD, 16, MARGIN, y, w, 56, CENTRE, BLACK, linked ? "Linked" : "The phone's page isn't answering");
		text_box(SEMI, 12, MARGIN, y + 60, w, 42, CENTRE, DARK, who);
		y = text_wrap(SANS, 11.5, MARGIN, y + 122, w, 5, 0, LEFT, BLACK,
			      linked ? "Voice memos get their words through the phone now, the ones that waited first. Keep the page open on "
				       "the phone, and the phone unlocked."
				     : "Open the page again on the phone (it must stay open, and the phone on this Kobo's Wi-Fi).") + 24;
		snprintf(l, sizeof(l), "Carried so far: %d", carried);
		text(SEMI, 12, MARGIN, y, BLACK, l);
		if (last[0]) text_wrap(SANS, 11, MARGIN, y + 40, w, 2, 0, LEFT, DARK, last);
		button(HOT_STOP, MARGIN, DH - 196, w, 84, "Stop: back to Wi-Fi", 0);
	} else if (!joined || first_again) {
		snprintf(qr, sizeof(qr), "WIFI:T:WPA;S:%s;P:%s;;", ssid, psk);
		double qs = wide ? 320.0 : 360.0;
		if (wide) {
			double qcx = MARGIN + qs / 2 + 16;
			qr_draw(qr, qcx, y + 10, qs);
			double rx = MARGIN + qs + 64, rw = DW - MARGIN - rx;
			text_box(BOLD, 14, rx, y + 10, rw, 48, LEFT, BLACK, "1. Join");
			snprintf(l, sizeof(l), "%s \xc2\xb7 password %s", ssid, psk);
			text_box(SEMI, 10.5, rx, y + 60, rw, 36, LEFT, DARK, l);
			text_wrap(SANS, 10.8, rx, y + 108, rw, 5, 0, LEFT, BLACK,
				  "Scan this with your phone's camera to join the Kobo's network. Keep mobile data on: the phone will say "
				  "this Wi-Fi has no internet, and that is right.");
			small_button(HOT_STEP, rx, y + 270, 310, 64, "It has joined: next", 0);
			small_button(HOT_STOP, rx + 324, y + 270, 150, 64, "Stop", 0);
		} else {
			text_box(BOLD, 14, MARGIN, y, w, 50, CENTRE, BLACK, "1. Join");
			qr_draw(qr, DW / 2, y + 60, qs);
			text_box(SEMI, 11, MARGIN, y + 430, w, 40, CENTRE, BLACK, ssid);
			snprintf(l, sizeof(l), "password %s", psk);
			text_box(SANS, 10, MARGIN, y + 466, w, 40, CENTRE, DARK, l);
			text_wrap(SANS, 11, MARGIN, y + 520, w, 4, 0, LEFT, BLACK,
				  "Scan this with your phone's camera to join the Kobo's network. Keep mobile data on.");
			small_button(HOT_STEP, MARGIN, DH - 196, 330, 64, "It has joined: next", 0);
			small_button(HOT_STOP, DW - MARGIN - 160, DH - 196, 160, 64, "Stop", 0);
		}
	} else {
		snprintf(url, sizeof(url), "http://%s/%s/", ip, token);
		double qs = wide ? 320.0 : 360.0;
		snprintf(l, sizeof(l), "%s joined. Now scan this one: a page opens in the phone's browser, and this Kobo asks you "
				       "whether to allow it.", who_name[0] ? who_name : "A device");
		if (wide) {
			double qcx = MARGIN + qs / 2 + 16;
			if (ready) qr_draw(url, qcx, y + 10, qs);
			else text_box(SANS, 12, MARGIN, y + 10, qs + 32, qs, CENTRE, GRAY, "The page is starting\xe2\x80\xa6");
			double rx = MARGIN + qs + 64, rw = DW - MARGIN - rx;
			text_box(BOLD, 14, rx, y + 10, rw, 48, LEFT, BLACK, "2. Open");
			text_wrap(SANS, 10.8, rx, y + 74, rw, 5, 0, LEFT, BLACK, l);
			small_button(HOT_STEP, rx, y + 270, 310, 64, "The first code again", 0);
			small_button(HOT_STOP, rx + 324, y + 270, 150, 64, "Stop", 0);
		} else {
			text_box(BOLD, 14, MARGIN, y, w, 50, CENTRE, BLACK, "2. Open");
			if (ready) qr_draw(url, DW / 2, y + 60, qs);
			else text_box(SANS, 12, 0, y + 60, DW, qs, CENTRE, GRAY, "The page is starting\xe2\x80\xa6");
			text_wrap(SANS, 11, MARGIN, y + 450, w, 4, 0, LEFT, BLACK, l);
			small_button(HOT_STEP, MARGIN, DH - 196, 330, 64, "The first code again", 0);
			small_button(HOT_STOP, DW - MARGIN - 160, DH - 196, 160, 64, "Stop", 0);
		}
	}
	text_wrap(SANS, 9, MARGIN, DH - 74, w, 2, 0, CENTRE, GRAY,
		  net == N_OFF ? "The Kobo's key for ABVStudio is used by the phone's page while it runs."
			       : "It ends when the Kobo sleeps, after 30 minutes, or at Stop: the Kobo goes back to its Wi-Fi.");
}
static void pb_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_START && net == N_OFF) net_start(), redraw(RD_FAST);
	else if (e->hot == HOT_STOP && net != N_OFF) note[0] = 0, net_stop("Stop"), redraw(RD_FAST);
	else if (e->hot == HOT_STEP && net == N_UP) {
		if (!joined) joined = 1;
		else first_again = !first_again;
		redraw(RD_FAST);
	}
}
static void pb_enter(void) {
	first_again = 0;
	if (net == N_OFF) note[0] = 0;
}
Screen piggyback_screen = {.name = "piggyback", .enter = pb_enter, .draw = pb_draw, .event = pb_event};

/* the card: a browser asks to carry the Kobo's requests */
#define AK_W 600.0
#define AK_X ((DW - AK_W) / 2)
#define AK_H 440.0
#define AK_Y ((DH - AK_H) / 2)
static Rect ak_area(void) { return drect(AK_X - 4, AK_Y - 4, AK_W + 12, AK_H + 14); }
static void ak_draw(void) {
	double x = AK_X + 36, w = AK_W - 72;
	char l[160];
	card_frame(AK_X, AK_Y, AK_W, AK_H);
	text_box(BOLD, 14, x, AK_Y + 24, w, 60, CENTRE, BLACK, "Allow this phone?");
	text_box(SEMI, 12, x, AK_Y + 92, w, 44, CENTRE, BLACK, who);
	snprintf(l, sizeof(l), "%s%s%s", who_ip, who_name[0] ? " \xc2\xb7 " : "", who_name);
	text_box(SANS, 10, x, AK_Y + 136, w, 40, CENTRE, DARK, l);
	text_wrap(SANS, 10, x, AK_Y + 190, w, 4, 0, CENTRE, DARK,
		  "Its page will carry this Kindle's requests to ABVStudio over the phone's internet, with this Kindle's key.");
	button(HOT_DENY, x, AK_Y + AK_H - 116, w / 2 - 10, 84, "Deny", 0);
	button(HOT_ALLOW, x + w / 2 + 10, AK_Y + AK_H - 116, w / 2 - 10, 84, "Allow", 1);
}
static void ak_event(const Ev *e) {
	if (e->type != EV_TAP || (e->hot != HOT_ALLOW && e->hot != HOT_DENY)) return;
	int yes = e->hot == HOT_ALLOW;
	helper_sendf(&sv, "%s %s", yes ? "allow" : "deny", who_sid);
	lnk = yes ? L_ALLOWED : L_NONE;
	if (yes) alive_at = now_ms();   /* (it polls within the second: linked from now) */
	logm("piggyback: %s %s", who, yes ? "allowed" : "denied");
	pop();
}
Screen piggyback_ask = {.name = "piggyback_ask", .draw = ak_draw, .event = ak_event, .overlay = 1, .area = ak_area, .blur = 1};

/* the tile: a small slate riding on a phone */
void icon_piggyback(double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;
	double w = s * 0.40, h = s * 0.62, x = cx - w / 2 + s * 0.08, y = cy - h / 2 + s * 0.10;
	round_rect(x, y, w, h, s * 0.07, g);                                       /* the phone */
	round_rect(x + s * 0.04, y + s * 0.07, w - s * 0.08, h - s * 0.15, s * 0.03, bg);
	double kw = s * 0.30, kh = s * 0.36, kx = cx - s * 0.30, ky = cy - s * 0.40;   /* the slate, on its shoulder */
	round_rect(kx - s * 0.025, ky - s * 0.025, kw + s * 0.05, kh + s * 0.05, s * 0.06, bg);
	round_rect(kx, ky, kw, kh, s * 0.045, g);
	round_rect(kx + s * 0.035, ky + s * 0.035, kw - s * 0.07, kh - s * 0.10, s * 0.02, bg);
	for (int i = 0; i < 3; i++) line(kx + s * 0.07, ky + s * (0.09 + i * 0.06), kx + kw - s * 0.07, ky + s * (0.09 + i * 0.06), s * 0.022, g);
}
