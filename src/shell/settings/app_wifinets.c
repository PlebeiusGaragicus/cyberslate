/*
 * app_wifinets.c — Settings › Wi-Fi on CyberSlate: switch networks, manage saved profiles, and join new or hidden
 * networks via cyberslate-netd.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "apps.h"
#include "cfg.h"
#include "icons.h"
#include "os.h"
#include "cyberslate.h"
#include "settings.h"

#define MAXN 32
typedef struct { char name[72], km[32]; int netid, inrange, sig, secured; } Net;
static Net saved[MAXN], near_[MAXN];
static int nsaved, nnear, have, radio, cur_connected;
static char cur[72], cm[24], sigtxt[16], ip[32];
static char joining[72];
static int join_ip;
static double joining_at, asked_at, scanned_at, working_until;
static char page_net[72];
static char note[120];
static double note_at;
static int pg;

static Net *find(Net *a, int n, const char *name) {
	for (int i = 0; i < n; i++)
		if (!strcmp(a[i].name, name)) return &a[i];
	return NULL;
}

static void parse_dump(const char *out) {
	int ns = 0, nn = 0, sect = 0;
	Net sv[MAXN], nr[MAXN], sc = {0};
	int have_sc = 0, known = 0;
	char name[72] = "", conn[8] = "";
	radio = 0, cm[0] = sigtxt[0] = 0;
	memset(sv, 0, sizeof(sv)), memset(nr, 0, sizeof(nr));
#define SCAN_DONE() do { \
		if (have_sc && sc.name[0]) { \
			Net *s = find(sv, ns, sc.name); \
			if (s) { \
				s->inrange = 1, s->sig = sc.sig > s->sig ? sc.sig : s->sig; \
				if (!s->km[0]) snprintf(s->km, sizeof(s->km), "%s", sc.km); \
			} else if (!known) { \
				Net *o = find(nr, nn, sc.name); \
				if (!o && nn < MAXN) o = &nr[nn++], *o = sc; \
				else if (o && sc.sig > o->sig) o->sig = sc.sig; \
			} \
		} \
		have_sc = 0, known = 0, memset(&sc, 0, sizeof(sc)); \
	} while (0)
	for (const char *p = out; *p;) {
		size_t n = strcspn(p, "\n");
		char l[160];
		snprintf(l, sizeof(l), "%.*s", (int)(n < sizeof(l) - 1 ? n : sizeof(l) - 1), p);
		p += n + (p[n] == '\n');
		const char *v = l[1] == ' ' ? l + 2 : "";
		switch (l[0]) {
		case 'R': radio = atoi(v) == 1; break;
		case 'C': snprintf(cm, sizeof(cm), "%s", v); break;
		case 'Q': snprintf(sigtxt, sizeof(sigtxt), "%s", v); break;
		case 'N': snprintf(name, sizeof(name), "%s", v); break;
		case 'Y': snprintf(conn, sizeof(conn), "%s", v); break;
		case 'P': sect = 1; if (ns < MAXN) memset(&sv[ns++], 0, sizeof(Net)), sv[ns - 1].netid = -1; break;
		case 'I': if (sect == 1 && ns) sv[ns - 1].netid = atoi(v); break;
		case 'S': SCAN_DONE(); sect = 2, have_sc = 1; break;
		case 'E':
			if (sect == 1 && ns) snprintf(sv[ns - 1].name, sizeof(sv[0].name), "%s", v);
			else if (sect == 2) snprintf(sc.name, sizeof(sc.name), "%s", v);
			break;
		case 'G': if (sect == 2) sc.sig = atoi(v); break;
		case 'K': if (sect == 2) known = !strcmp(v, "yes"); break;
		case 'L': if (sect == 2) sc.secured = !strcmp(v, "yes"); break;
		case 'M':
			if (sect == 1 && ns) snprintf(sv[ns - 1].km, sizeof(sv[0].km), "%s", v);
			else if (sect == 2) snprintf(sc.km, sizeof(sc.km), "%s", v);
			break;
		}
	}
	SCAN_DONE();
#undef SCAN_DONE
	int k = 0;
	for (int i = 0; i < ns; i++)
		if (sv[i].name[0] && sv[i].netid >= 0) sv[k++] = sv[i];
	ns = k;
	for (int i = 1; i < nn; i++)
		for (int j = i; j > 0 && nr[j].sig > nr[j - 1].sig; j--) { Net t = nr[j]; nr[j] = nr[j - 1], nr[j - 1] = t; }
	memcpy(saved, sv, sizeof(sv)), nsaved = ns;
	memcpy(near_, nr, sizeof(nr)), nnear = nn;
	cur_connected = radio && !strcmp(conn, "yes") && !strcmp(cm, "CONNECTED");
	snprintf(cur, sizeof(cur), "%s", cur_connected ? name : "");
	if (!os_net_ip(ip, sizeof(ip))) ip[0] = 0;
	if (joining[0] && cur_connected && !strcmp(cur, joining))
		logm("wifi: joined %s", joining), joining[0] = 0, wifi_note_joining(0);
	have = 1;
	redraw(RD_FAST);
}

static void net_user_switch(int on) { if (wifi_user_switch) wifi_user_switch(on); }
static void net_id_cmd(const char *verb, int id) {
	if (!netd_active()) return;
	char cmd[48];
	snprintf(cmd, sizeof(cmd), "%s %d", verb, id);
	netd_cmd(cmd, NULL, 0);
}
static void ask(void) {
	asked_at = now_ms();
	if (!netd_active()) return;
	static char buf[16384];
	if (netd_dump(buf, sizeof(buf)) == 0) parse_dump(buf);
}

static void scan(void) {
	scanned_at = now_ms();
	if (joining[0] || !strcmp(cm, "CONNECTING") || !strcmp(cm, "PENDING")) return;
	if ((radio || !have) && netd_active()) os_net_scan(NULL);
	working_until = now_ms() + 10000;
}

void wifi_auth_failed(const char *why) {
	if (!joining[0]) return;
	const char *msg = !strcmp(why, "wrong_key") ? "check the password"
			: !strcmp(why, "assoc_reject") || !strcmp(why, "auth_reject") ? "hotspot rejected connection"
			: "couldn't authenticate";
	snprintf(note, sizeof(note), "Couldn't join %s (%s)", joining, msg);
	note_at = now_ms();
	logm("wifi: join %s failed (%s)", joining, why && *why ? why : "auth_fail");
	joining[0] = 0;
	working_until = 0;
	wifi_note_joining(0);
	if (top() == &wifinets_screen) redraw(RD_FAST);
}

/* ---- joining ---------------------------------------------------------------------------------------------------- */
static int held_say(void) {
	const char *h = os_net_mode_held();
	if (!h) return 0;
	snprintf(note, sizeof(note), "%s holds Wi-Fi off (Settings \xe2\x80\xba Bluetooth)", h);
	note_at = now_ms();
	logm("wifi: on asked (Wi-Fi's screen): %s holds it off", h);
	redraw(RD_FAST);
	return 1;
}

static void join(const Net *n) {
	if (held_say()) return;
	net_user_switch(1);
	net_id_cmd("join", n->netid);
	snprintf(joining, sizeof(joining), "%s", n->name);
	joining_at = now_ms(), working_until = now_ms() + 30000, join_ip = 0;
	wifi_note_joining(1);
	logm("wifi: join %s (netid %d)", n->name, n->netid);
}

static void reconnect(const Net *n) {
	if (held_say()) return;
	logm("wifi: reconnect %s (netid %d)", n->name, n->netid);
	net_user_switch(1);
	net_id_cmd("reconnect", n->netid);
	snprintf(joining, sizeof(joining), "%s", n->name);
	joining_at = now_ms(), working_until = now_ms() + 25000, join_ip = 0;
	wifi_note_joining(1);
}

static char new_name[72];
static void create(const char *name, const char *psk) {
	if (held_say()) return;
	if (!netd_active()) return;
	char p[1300], body[320], rep[128] = "", cmd[1400];
	snprintf(body, sizeof(body), "%s\n%d\n%s\n", name, (psk && *psk) ? 1 : 0, (psk && *psk) ? psk : "");
	secret_path(p, sizeof(p), "wifi-new");
	int ok = write_file(p, body) == 0;
	memset(body, 0, sizeof(body));
	if (!ok) { logm("wifi: couldn't write the new network's file"); return; }
	chmod(p, 0600);
	net_user_switch(1);
	snprintf(cmd, sizeof(cmd), "add-file %s", p);
	if (netd_cmd(cmd, rep, sizeof(rep)) == 0) {
		snprintf(joining, sizeof(joining), "%s", name);
		joining_at = now_ms(), working_until = now_ms() + 30000, join_ip = 0;
		wifi_note_joining(1);
		logm("wifi: added & joining %s via cyberslate-netd (%s)", name, psk && *psk ? "a password" : "open");
	} else {
		unlink(p);
		snprintf(note, sizeof(note), "%s wasn't saved: check its password", name), note_at = now_ms();
		logm("wifi: cyberslate-netd refused %s (%s)", name, rep);
	}
}

static void pw_done(const char *pw) {
	if (!*pw) { snprintf(note, sizeof(note), "No password: %s wasn't joined", new_name), note_at = now_ms(); return; }
	if (strlen(pw) < 8) { snprintf(note, sizeof(note), "A Wi-Fi password has 8 letters at least"), note_at = now_ms(); return; }
	create(new_name, pw);
}
static void ask_password(const char *name) {
	char hint[200];
	snprintf(new_name, sizeof(new_name), "%s", name);
	snprintf(hint, sizeof(hint), "The password of %s. Kept securely by cyberslate-netd.", name);
	apps_field("Password", hint, "", pw_done);
}
static void other_pw_done(const char *pw) { create(new_name, pw); }
static void other_name_done(const char *name) {
	if (!*name) return;
	snprintf(new_name, sizeof(new_name), "%s", name);
	apps_field("Password", "Its password; leave it empty for an open network.", "", other_pw_done);
}

/* ---- the list ------------------------------------------------------------------------------------------------------- */
enum { HOT_RADIO = 1, HOT_OTHER = 2, HOT_ROW0 = 100, HOT_MORE0 = 200, HOT_NEAR0 = 300 };
#define CARD_Y (HEADER_H + 12)
#define CARD_H 118.0
#define LIST_Y (CARD_Y + CARD_H + 10)
#define ROW 80.0
#define SECT 54.0
#define LIST_BOTTOM (DH - 84)
extern Screen wifinet_screen;
static const char *strength(int s) { return s >= 4 ? "strong" : s >= 2 ? "good" : "weak"; }
static const char *security(const Net *n) {
	if (!n->km[0]) return n->secured ? "Password" : "";
	int sae = strstr(n->km, "SAE") != NULL, psk = strstr(n->km, "PSK") != NULL;
	return sae && psk ? "WPA2/WPA3" : sae ? "WPA3" : psk ? "WPA2" : strstr(n->km, "NONE") ? "Open" : n->km;
}
static int items(int *it) {
	int n = 0;
	it[n++] = -1;
	for (int i = 0; i < nsaved; i++) it[n++] = i;
	it[n++] = -2;
	for (int i = 0; i < nnear; i++) it[n++] = 1000 + i;
	it[n++] = -4;
	it[n++] = -3;
	return n;
}
static double item_h(int it) { return it == -3 ? 112 : it == -4 ? 70 : it < 0 ? SECT : ROW; }
static int page_of(const int *it, int n, int *first) {
	int p = 0;
	double y = LIST_Y;
	first[0] = 0;
	for (int k = 0; k < n; k++) {
		int head_alone = (it[k] == -1 || it[k] == -2) && k + 1 < n && y + item_h(it[k]) + ROW > LIST_BOTTOM;
		if (y + item_h(it[k]) > LIST_BOTTOM || head_alone) first[++p] = k, y = LIST_Y;
		y += item_h(it[k]);
	}
	first[p + 1] = n;
	return p + 1;
}
static void section(double y, const char *t) {
	text_box(SEMI, 9, MARGIN, y + 14, DW - 2 * MARGIN, 36, LEFT, DARK, t);
	hline(MARGIN, DW - MARGIN, y + SECT - 2, 1.5, LIGHT);
}
static void card_draw(void) {
	round_frame(MARGIN, CARD_Y, DW - 2 * MARGIN, CARD_H, 18, 2, BLACK);
	double tx = MARGIN + 24, tw = DW - 2 * MARGIN - 48 - SWITCH_W - 20;
	char title[96], sub[140];
	if (!have) snprintf(title, sizeof(title), "…"), sub[0] = 0;
	else if (!radio) snprintf(title, sizeof(title), "Wi-Fi is off"),
		snprintf(sub, sizeof(sub), "%s%s", os_net_mode_held() ? os_net_mode_held() : "",
			 os_net_mode_held() ? ": held off, whatever asks" : os_net_held() ? "Kept off: no app turns it on by itself" : "On when an app needs it");
	else if (joining[0]) snprintf(title, sizeof(title), "%s", joining), snprintf(sub, sizeof(sub), ip[0] ? "Joined: checking the internet…" : "Joining…");
	else if (cur_connected) {
		snprintf(title, sizeof(title), "%s", cur[0] ? cur : "Connected");
		snprintf(sub, sizeof(sub), "Connected%s%s%s%s", ip[0] ? " \xc2\xb7 " : "", ip, sigtxt[0] ? " \xc2\xb7 signal " : "", sigtxt);
	} else {
		snprintf(title, sizeof(title), "Not connected");
		snprintf(sub, sizeof(sub), "%s", ip[0] ? "An address, but the internet doesn't answer yet" :
			 !strcmp(cm, "CONNECTING") || !strcmp(cm, "PENDING") ? "Connecting…" : "Tap a network to join it");
	}
	if (note[0] && now_ms() - note_at < 8000) snprintf(sub, sizeof(sub), "%s", note);
	fit_text(title, sizeof(title), SEMI, 14, tw), fit_text(sub, sizeof(sub), SANS, 9, tw);
	text_box(SEMI, 14, tx, CARD_Y + 14, tw, 52, LEFT, BLACK, title);
	text_box(SANS, 9, tx, CARD_Y + 68, tw, 36, LEFT, DARK, sub);
	double sx = DW - MARGIN - 24 - SWITCH_W, sy = CARD_Y + (CARD_H - SWITCH_H) / 2;
	switch_pill(sx, sy, have ? radio : 1, have && !os_net_mode_held() ? BLACK : GRAY);
	hot_shape(HOT_RADIO, sx - 8, sy - 8, SWITCH_W + 16, SWITCH_H + 16, sx, sy, SWITCH_W, SWITCH_H, SWITCH_H / 2);
}
static void draw(void) {
	clear_screen(WHITE);
	header("Wi-Fi", NULL, 0);
	card_draw();
	int it[2 * MAXN + 6], first[2 * MAXN + 8], n = items(it), np = page_of(it, n, first);
	if (pg >= np) pg = np - 1;
	double y = LIST_Y;
	for (int k = first[pg]; k < first[pg + 1]; k++) {
		int i = it[k];
		if (i == -1) {
			char t[48];
			snprintf(t, sizeof(t), "SAVED NETWORKS \xc2\xb7 %d", nsaved);
			section(y, t);
		} else if (i == -2) section(y, "NEARBY, NOT SAVED");
		else if (i == -4) {
			text_box(SANS, 11, MARGIN, y + 4, DW - 2 * MARGIN - 40, 60, LEFT, BLACK, "Other network\xe2\x80\xa6");
			text_box(SEMI, 13, DW - MARGIN - 30, y + 4, 30, 60, RIGHT, BLACK, "\xe2\x80\xba");
			hot(HOT_OTHER, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, 64, 14);
			hline(MARGIN, DW - MARGIN, y + 70, 1.5, LIGHT);
		} else if (i == -3) {
			text_wrap(SANS, 8.5, MARGIN, y + 12, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
				  "Wi-Fi comes on when an app needs it and off when nothing does; your off keeps it off. A saved "
				  "network's \xe2\x80\xba: its details, and Forget, so CyberSlate stops joining it automatically.");
		} else if (i < 1000) {
			Net *sv = &saved[i];
			int on = cur_connected && !strcmp(sv->name, cur);
			double mw = 96, nw = DW - 2 * MARGIN - mw - 10;
			char nm[72], st[80];
			snprintf(nm, sizeof(nm), "%s", sv->name);
			fit_text(nm, sizeof(nm), SEMI, 11, nw - 40);
			if (on) snprintf(st, sizeof(st), "Connected \xc2\xb7 tap to reconnect");
			else if (joining[0] && !strcmp(joining, sv->name)) snprintf(st, sizeof(st), "Joining…");
			else if (sv->inrange) snprintf(st, sizeof(st), "In range \xc2\xb7 %s \xc2\xb7 tap to join", strength(sv->sig));
			else snprintf(st, sizeof(st), "Not in range");
			text_box(SEMI, 11, MARGIN, y + 6, nw, 40, LEFT, sv->inrange || on ? BLACK : GRAY, nm);
			double cw = text_w(SEMI, 11, nm);
			if (on) {
				double cx = MARGIN + cw + 24, cy = y + 26;
				line(cx - 10, cy, cx - 3, cy + 7, 4, BLACK), line(cx - 3, cy + 7, cx + 10, cy - 8, 4, BLACK);
			}
			text_box(SANS, 9, MARGIN, y + 44, nw, 30, LEFT, on ? BLACK : DARK, st);
			hot(HOT_ROW0 + i, MARGIN - 12, y + 3, nw + 12, ROW - 6, 14);
			double mx = DW - MARGIN - mw;
			round_frame(mx + 20, y + 12, mw - 20, ROW - 24, (ROW - 24) / 2, 2, LIGHT);
			text_box(SEMI, 15, mx + 20, y + 8, mw - 20, ROW - 24, CENTRE, BLACK, "\xe2\x80\xba");
			hot(HOT_MORE0 + i, mx, y + 3, mw + 12, ROW - 6, 14);
			hline(MARGIN, DW - MARGIN, y + ROW, 1.5, LIGHT);
		} else {
			Net *o = &near_[i - 1000];
			char nm[72], st[80];
			snprintf(nm, sizeof(nm), "%s", o->name);
			fit_text(nm, sizeof(nm), SANS, 11, DW - 2 * MARGIN - 40);
			if (joining[0] && !strcmp(joining, o->name)) snprintf(st, sizeof(st), "Joining…");
			else snprintf(st, sizeof(st), "%s \xc2\xb7 %s \xc2\xb7 tap to join", o->secured ? security(o) : "Open", strength(o->sig));
			text_box(SANS, 11, MARGIN, y + 6, DW - 2 * MARGIN - 40, 40, LEFT, BLACK, nm);
			text_box(SANS, 9, MARGIN, y + 44, DW - 2 * MARGIN - 40, 30, LEFT, DARK, st);
			text_box(SEMI, 13, DW - MARGIN - 30, y + 8, 30, ROW - 16, RIGHT, GRAY, "\xe2\x80\xba");
			hot(HOT_NEAR0 + i - 1000, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, ROW - 6, 14);
			hline(MARGIN, DW - MARGIN, y + ROW, 1.5, LIGHT);
		}
		y += item_h(i);
	}
	pager(DH - 76, pg, np);
}
static void own_end_yes(void *ctx) {
	(void)ctx;
	WifiOwn o;
	if (!status_wifi_own || !status_wifi_own(&o) || !o.end) return;
	logm("wifi: %s's network ended (Settings \xe2\x80\xba Wi-Fi)", o.who);
	o.end();
	redraw(RD_FAST);
}
static void radio_tap(double tap_y) {
	WifiOwn o;
	if (status_wifi_own && status_wifi_own(&o)) {
		if (o.screen) {
			if (!stack_has(o.screen)) push(o.screen);
			return;
		}
		if (o.end) {
			char body[220];
			snprintf(body, sizeof(body), "%s is using it. The slate goes back to its Wi-Fi.", o.who);
			logm("wifi: Settings \xe2\x80\xba Wi-Fi asks before ending %s's network", o.who);
			ui_confirm(tap_y, "End the slate's network?", body, "End it", own_end_yes, NULL);
			return;
		}
	}
	if (radio) {
		wifi_off("Wi-Fi's switch");
		net_user_switch(0);
	} else {
		if (held_say()) return;
		net_user_switch(1);
		wifi_on("Wi-Fi's switch");
	}
	radio = !radio, joining[0] = 0, working_until = now_ms() + 15000;
	wifi_note_joining(0);
}
static void event(const Ev *e) {
	int it[2 * MAXN + 6], first[2 * MAXN + 8], n = items(it), np = page_of(it, n, first);
	if (pager_event(e, &pg, np, PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_RADIO && have) { radio_tap(e->y); redraw(RD_FAST); return; }
	else if (e->hot >= HOT_ROW0 && e->hot < HOT_ROW0 + nsaved) {
		Net *sv = &saved[e->hot - HOT_ROW0];
		if (cur_connected && !strcmp(sv->name, cur)) reconnect(sv);
		else join(sv);
	} else if (e->hot >= HOT_MORE0 && e->hot < HOT_MORE0 + nsaved) {
		snprintf(page_net, sizeof(page_net), "%s", saved[e->hot - HOT_MORE0].name);
		push(&wifinet_screen);
		return;
	} else if (e->hot >= HOT_NEAR0 && e->hot < HOT_NEAR0 + nnear) {
		Net *o = &near_[e->hot - HOT_NEAR0];
		if (o->secured) { ask_password(o->name); return; }
		create(o->name, NULL);
	} else if (e->hot == HOT_OTHER) {
		apps_field("Other network", "Its name, exactly (a hidden network's too).", "", other_name_done);
		return;
	} else return;
	redraw(RD_FAST);
}
static void enter(void) {
	have = 0, joining[0] = 0, note[0] = 0, pg = 0;
	wifi_note_joining(0);
	ask();
	if (nsaved > 0) scanned_at = now_ms() - 57000;
	else scan();
}
static void refresh(void) {
	double t = now_ms();
	char a[32];
	if (joining[0] && os_net_ip(a, sizeof(a))) join_ip = 1;
	if (joining[0] && t - joining_at > 30000) {
		logm("wifi: %s didn't join in 30 s%s", joining, join_ip ? ": it gave an address, but its internet didn't answer" : "");
		snprintf(note, sizeof(note), join_ip ? "%s connects, but its internet doesn't answer" : "%s didn't join", joining);
		note_at = t, joining[0] = 0, wifi_note_joining(0), redraw(RD_FAST);
	}
	if (note[0] && t - note_at >= 8000 && t - note_at < 9000) redraw(RD_FAST);
	if (t - scanned_at > 60000) scan();
	if (t - asked_at > (t < working_until ? 3000 : 15000)) ask();
}
static void tick(void) { refresh(); }
static void resume(void) { redraw(RD_FAST); }
Screen wifinets_screen = {.name = "wifi", .enter = enter, .resume = resume, .draw = draw, .event = event, .tick = tick};

/* ---- a saved network's detail page ----------------------------------------------------------------------------------- */
enum { HOT_NJOIN = 1, HOT_NFORGET = 2, HOT_NHOTSPOT = 3 };
/* A network marked as a phone's hotspot (config/wifi-hotspots, "SSID\t1|0" a line): cyberslate-netd keeps the link busy
 * on it, so the phone doesn't stop serving a slate that sits quiet in standby. -1: not marked either way (the daemon
 * then goes by the address a phone hands out). */
static void hs_path(char *p, size_t n) { cfg_path(p, n, "wifi-hotspots"); }
static int hs_get(const char *ssid) {
	char p[600], b[4096];
	hs_path(p, sizeof(p));
	if (read_file(p, b, sizeof(b)) <= 0) return -1;
	size_t sl = strlen(ssid);
	for (char *l = b; *l; ) {
		char *e = strchr(l, '\n');
		if (!strncmp(l, ssid, sl) && l[sl] == '\t') return l[sl + 1] == '1';
		if (!e) break;
		l = e + 1;
	}
	return -1;
}
static void hs_set(const char *ssid, int on) {   /* its line replaced, or added */
	char p[600], b[4096] = "", o[4200] = "";
	hs_path(p, sizeof(p));
	read_file(p, b, sizeof(b));
	size_t sl = strlen(ssid), k = 0;
	for (char *l = b; *l; ) {
		char *e = strchr(l, '\n');
		size_t ll = e ? (size_t)(e - l) : strlen(l);
		if (ll && !(!strncmp(l, ssid, sl) && l[sl] == '\t') && k + ll + 2 < sizeof(o) - 80) memcpy(o + k, l, ll), k += ll, o[k++] = '\n';
		if (!e) break;
		l = e + 1;
	}
	snprintf(o + k, sizeof(o) - k, "%s\t%d\n", ssid, on ? 1 : 0);
	write_file(p, o);
	logm("wifi: %s is %s a phone's hotspot", ssid, on ? "marked as" : "marked as not");
}
static int hs_on(const Net *nt, int connected) {   /* what the switch shows: as marked; unmarked, as the daemon will guess */
	int m = hs_get(nt->name);
	if (m >= 0) return m;
	return connected && (!strncmp(ip, "172.20.10.", 10) || !strncmp(ip, "192.168.43.", 11));
}
static Net *page_net_now(void) { return find(saved, nsaved, page_net); }
static double info_row(double y, const char *k, const char *v) {
	text_box(SEMI, 10.5, MARGIN, y, 240, 66, LEFT, BLACK, k);
	char vv[120];
	snprintf(vv, sizeof(vv), "%s", v);
	fit_text(vv, sizeof(vv), SANS, 10, DW - 2 * MARGIN - 240);
	text_box(SANS, 10, MARGIN + 240, y, DW - 2 * MARGIN - 240, 66, RIGHT, DARK, vv);
	hline(MARGIN, DW - MARGIN, y + 66, 1.5, LIGHT);
	return y + 68;
}
static void net_draw(void) {
	clear_screen(WHITE);
	Net *nt = page_net_now();
	header(page_net, NULL, 0);
	if (!nt) {
		text_box(SANS, 11, MARGIN, HEADER_H + 60, DW - 2 * MARGIN, 60, CENTRE, DARK, "Not saved on this slate");
		return;
	}
	int on = cur_connected && !strcmp(nt->name, cur), jn = joining[0] && !strcmp(joining, nt->name);
	char st[120], sg[40];
	if (on) snprintf(st, sizeof(st), "Connected%s%s", ip[0] ? " \xc2\xb7 " : "", ip);
	else if (jn) snprintf(st, sizeof(st), "Joining…");
	else snprintf(st, sizeof(st), "%s", nt->inrange ? "In range" : "Not in range");
	if (on && sigtxt[0]) snprintf(sg, sizeof(sg), "%s", sigtxt);
	else if (nt->inrange) snprintf(sg, sizeof(sg), "%d/5 \xc2\xb7 %s", nt->sig, strength(nt->sig));
	else snprintf(sg, sizeof(sg), "\xe2\x80\x94");
	double y = HEADER_H + 20;
	y = info_row(y, "Status", st);
	y = info_row(y, "Signal", sg);
	y = info_row(y, "Security", security(nt)[0] ? security(nt) : "\xe2\x80\x94");
	y = info_row(y, "Joins by itself", "When in range");
	y = setting_switch(y, HOT_NHOTSPOT, "A phone's hotspot", "Keeps the link busy, so the phone doesn't stop serving it in standby",
			   hs_on(nt, on));
	y += 14;
	button(HOT_NJOIN, MARGIN, y, DW - 2 * MARGIN, 72, on ? "Reconnect" : jn ? "Joining\xe2\x80\xa6" : "Join", !on && nt->inrange);
	y += 86;
	if (on) text_wrap(SANS, 9.5, MARGIN, y + 6, DW - 2 * MARGIN, 2, 0, CENTRE, GRAY,
			  "The network you're on can't be forgotten: join another one first.");
	else button(HOT_NFORGET, MARGIN, y, DW - 2 * MARGIN, 72, "Forget this network", 0);
	text_wrap(SANS, 8.5, MARGIN, y + 86, DW - 2 * MARGIN, 2, 0, LEFT, GRAY,
		  "CyberSlate joins saved networks automatically when in range. To stop joining this one, forget it; "
		  "joining it again will ask for its password.");
}
static void forget_yes(void *ctx) {
	(void)ctx;
	Net *nt = page_net_now();
	if (!nt) return;
	net_id_cmd("forget", nt->netid);
	logm("wifi: forgot %s (netid %d)", nt->name, nt->netid);
	int i = (int)(nt - saved);
	memmove(&saved[i], &saved[i + 1], sizeof(Net) * (size_t)(nsaved - i - 1)), nsaved--;
	working_until = now_ms() + 6000;
	pop();
}
static void net_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	Net *nt = page_net_now();
	if (e->hot == HOT_BACK) { pop(); return; }
	if (!nt) return;
	int on = cur_connected && !strcmp(nt->name, cur);
	if (e->hot == HOT_NHOTSPOT) hs_set(nt->name, !hs_on(nt, on));
	else if (e->hot == HOT_NJOIN) on ? reconnect(nt) : join(nt);
	else if (e->hot == HOT_NFORGET && !on) {
		ui_confirm(e->y, "Forget this network?", "Joining it again will ask for its password.", "Forget", forget_yes, NULL);
		return;
	} else return;
	redraw(RD_FAST);
}
static void net_enter(void) {
	const char *e = getenv("CYBERSLATE_WIFINET");
	if (getenv("CYBERSLATE_PREVIEW") && e)
		for (int i = 0; i < nsaved; i++)
			if (saved[i].netid == atoi(e)) snprintf(page_net, sizeof(page_net), "%s", saved[i].name);
}
Screen wifinet_screen = {.name = "wifinet", .enter = net_enter, .draw = net_draw, .event = net_event, .tick = refresh};
