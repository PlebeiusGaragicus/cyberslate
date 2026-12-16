/*
 * app_wifinets.c — Settings › Wi-Fi on the CyberSlate: switch networks, manage saved profiles, and join new or hidden
 * networks. Bitchit uses app_wifi.c instead (status.c opens wifi_app_screen, set to this screen by cyberslate.c)
 * because scanning nearby SSIDs parses untrusted names.
 *
 *   Top card: active network ("Connected · ADDRESS · signal N/5", connecting, or off) and Wi-Fi switch.
 *   SAVED ON THIS KINDLE: saved wifid profiles (in range or not); tapping joins (or reconnects the current one); ›
 *     opens wifinet_screen (status, signal, security, Join, and Forget with confirmation — never for the active
 *     network, matching Amazon's rule).
 *   NEARBY, NOT SAVED: scanned networks not yet saved; tapping joins (prompting for password via field.c if secured),
 *     plus "Other network…" to join a hidden SSID by name.
 *
 * Joining a saved network sends com.lab126.cmd ensureConnection "wifi:NETID" (the profile's integer netid, matching
 * Amazon's wifi_wizard_scan_list.js connectToProfile / resolveWifiSsidFromNetid). Passing "wifi:ESSID" does not
 * switch away from an already-connected network.
 * wifid only reports CONNECTED after its own internet check (DNS + Amazon probe page) passes: a network that assigns
 * an IP without working internet connects and drops every ~20 s. When an IP appears during a join without CONNECTED,
 * the UI distinguishes "Joined: checking the internet…" / "… connects, but its internet doesn't answer" from "didn't
 * join".
 * New networks call wifid createProfile with { essid, secured, psk, store_nw_user_pref } fed from a 0600 file in the
 * secrets folder (deleted immediately so passwords never appear on a command line or in logs), then join by netid once
 * listed.
 *
 * LIPC interface (com.lab126.wifid / com.lab126.cmd):
 *   profileData (hash array with netid, essid, key_mgmt, and psk — ASK filters out passwords in the shell so none
 *     reach this process or its logs), scanList (essid, signal 0–5, known, secured, key_mgmt), currentEssid;
 *   `scan` starts a scan; ensureConnection "wifi:NETID" joins a saved profile; deleteProfile NETID (Int) removes one.
 * Polled in one background shell on enter, every 3 s while working (scan/join/switch), and every 15 s idle; scans on
 * enter and every 60 s while open.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "apps.h"
#include "cfg.h"
#include "icons.h"
#include "cyberslate.h"

#define MAXN 32
typedef struct { char name[72], km[32]; int netid, inrange, sig, secured; } Net;
static Net saved[MAXN], near_[MAXN];
static int nsaved, nnear, have, busy, radio, cur_connected;
static char cur[72], cm[24], sigtxt[16], ip[32];
static char joining[72];              /* a join asked for: its name ("" none) */
static int join_ip;                   /* … an address came while it was tried (wifid joined, its internet check failed) */
static double joining_at, asked_at, scanned_at, working_until;
static char page_net[72];             /* the network page's (wifinet_screen) */
static char made[72];                 /* a new profile asked for: joined by its netid once wifid lists it ("" none) */
static char note[120];                /* a line over the list for a while (a refused password) */
static double made_at, note_at;
static int pg;

/* ---- asking wifid (the passwords stay in the shell: only these lines come out) ------------------------------------ */
#define SED_ESSID "s/^[[:space:]]*essid = \"\\(.*\\)\"$/E \\1/p"
static const char *ASK =
	"echo \"R $(lipc-get-prop -i com.lab126.cmd wirelessEnable 2>/dev/null)\";"
	"echo \"C $(lipc-get-prop -s com.lab126.wifid cmState 2>/dev/null)\";"
	"echo \"Q $(lipc-get-prop -s com.lab126.wifid signalStrength 2>/dev/null | head -n 1)\";"
	"echo '{}' | lipc-hash-prop com.lab126.wifid currentEssid 2>/dev/null | sed -n "
	"'s/^[[:space:]]*essid = \"\\(.*\\)\"$/N \\1/p; s/^[[:space:]]*connected = \"\\(.*\\)\"$/Y \\1/p';"
	"echo '{}' | lipc-hash-prop com.lab126.wifid profileData 2>/dev/null | sed -n "
	"'s/^Hash Index.*/P/p; s/^[[:space:]]*netid = (\\(-*[0-9]*\\))$/I \\1/p; " SED_ESSID "; "
	"s/^[[:space:]]*key_mgmt = \"\\(.*\\)\"$/M \\1/p';"
	"echo '{}' | lipc-hash-prop com.lab126.wifid scanList 2>/dev/null | sed -n "
	"'s/^Hash Index.*/S/p; " SED_ESSID "; s/^[[:space:]]*signal = (\\([0-9]*\\))$/G \\1/p; "
	"s/^[[:space:]]*known = \"\\(.*\\)\"$/K \\1/p; s/^[[:space:]]*secured = \"\\(.*\\)\"$/L \\1/p; "
	"s/^[[:space:]]*key_mgmt = \"\\(.*\\)\"$/M \\1/p'";
static Net *find(Net *a, int n, const char *name) {
	for (int i = 0; i < n; i++)
		if (!strcmp(a[i].name, name)) return &a[i];
	return NULL;
}
static void got(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	busy = 0;
	int ns = 0, nn = 0, sect = 0;   /* sect: 1 profiles, 2 the scan */
	Net sv[MAXN], nr[MAXN], sc = {0};
	int have_sc = 0, known = 0;
	char name[72] = "", conn[8] = "";
	radio = 0, cm[0] = sigtxt[0] = 0;
	memset(sv, 0, sizeof(sv)), memset(nr, 0, sizeof(nr));
	/* a scan entry is done at the next S (or the end): saved and in range, or nearby */
#define SCAN_DONE() do { \
		if (have_sc && sc.name[0]) { \
			Net *s = find(sv, ns, sc.name); \
			if (s) { \
				s->inrange = 1, s->sig = sc.sig > s->sig ? sc.sig : s->sig; \
				if (!s->km[0]) snprintf(s->km, sizeof(s->km), "%s", sc.km); \
			} \
			else if (!known) { \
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
	int k = 0;   /* (a profile without a name or netid: left out) */
	for (int i = 0; i < ns; i++)
		if (sv[i].name[0] && sv[i].netid >= 0) sv[k++] = sv[i];
	ns = k;
	for (int i = 1; i < nn; i++)   /* nearby: the strongest first */
		for (int j = i; j > 0 && nr[j].sig > nr[j - 1].sig; j--) { Net t = nr[j]; nr[j] = nr[j - 1], nr[j - 1] = t; }
	memcpy(saved, sv, sizeof(sv)), nsaved = ns;
	memcpy(near_, nr, sizeof(nr)), nnear = nn;
	cur_connected = radio && !strcmp(conn, "yes") && !strcmp(cm, "CONNECTED");
	snprintf(cur, sizeof(cur), "%s", cur_connected ? name : "");
	if (!wifi_ip(ip, sizeof(ip))) ip[0] = 0;
	if (joining[0] && cur_connected && !strcmp(cur, joining)) logm("wifi: joined %s", joining), joining[0] = 0, wifi_note_joining(0);
	if (made[0]) {   /* (a new profile: once wifid lists it, joined by its number, unless wifid joined it already) */
		Net *m = find(saved, nsaved, made);
		if (m && !(cur_connected && !strcmp(cur, made))) {
			char cmd[200];
			snprintf(cmd, sizeof(cmd), "lipc-set-prop -s com.lab126.cmd ensureConnection \"wifi:%d\"", m->netid);
			run_bg(cmd);
			logm("wifi: %s saved (netid %d): joining it", made, m->netid);
			made[0] = 0;
		} else if (m) logm("wifi: %s saved and joined", made), made[0] = 0;
		else if (now_ms() - made_at > 20000) {
			logm("wifi: %s wasn't saved (wifid didn't list it in 20 s)", made);
			snprintf(note, sizeof(note), "%s wasn't saved: check its password", made), note_at = now_ms();
			made[0] = 0, joining[0] = 0, wifi_note_joining(0);
		}
	}
	have = 1;
	redraw(RD_FAST);
}
static void ask(void) {
	if (busy) return;
	asked_at = now_ms();
	if (netd_active()) {
		static char buf[16384];
		if (netd_dump(buf, sizeof(buf)) == 0) {
			got(0, buf, NULL);
			return;
		}
	}
	busy = 1;
	spawn(ASK, got, NULL);
}
static void scan(void) {
	scanned_at = now_ms();
	if (joining[0] || !strcmp(cm, "CONNECTING") || !strcmp(cm, "PENDING")) return;
	if (radio || !have) {
		if (netd_active()) netd_cmd("scan", NULL, 0);
		else lipc_set_str_bg("com.lab126.wifid", "scan", "");
	}
	working_until = now_ms() + 10000;
}

/* ---- joining ---------------------------------------------------------------------------------------------------- */
static int held_say(void) {   /* a radio mode holds Wi-Fi off (radio.c): the tap does nothing but say so */
	const char *h = wifi_mode_held();
	if (!h) return 0;
	snprintf(note, sizeof(note), "%s holds Wi-Fi off (Settings \xe2\x80\xba Power)", h);
	note_at = now_ms();
	logm("wifi: on asked (Wi-Fi's screen): %s holds it off", h);
	redraw(RD_FAST);
	return 1;
}
static void join(const Net *n) {   /* a saved network, by its number (as Amazon's settings) */
	char cmd[560];
	if (held_say()) return;
	if (wifi_user_switch) wifi_user_switch(1);   /* explicit manual turn-on: clears hold-off and registers a temporary need */
	if (netd_active()) {
		snprintf(cmd, sizeof(cmd), "join %d", n->netid);
		netd_cmd(cmd, NULL, 0);
	} else {
		/* Turn radio on only if off (waiting briefly for wifid to leave NA), wait for any in-flight scan to finish
		 * so ensureConnection does not collide with iwmtk's genericScan socket, then join the saved profile by netid. */
		snprintf(cmd, sizeof(cmd),
			 "%si=0; while [ $i -lt 5 ]; do s=$(lipc-get-prop -s com.lab126.wifid scanState 2>/dev/null); "
			 "[ \"$s\" = Scanning ] || [ \"$s\" = scanning ] || break; sleep 1; i=$((i + 1)); done; "
			 "lipc-set-prop -s com.lab126.cmd ensureConnection \"wifi:%d\"",
			 !radio ? "lipc-set-prop -i com.lab126.cmd wirelessEnable 1; "
				  "i=0; while [ $i -lt 4 ]; do c=$(lipc-get-prop -s com.lab126.wifid cmState 2>/dev/null); "
				  "[ -n \"$c\" ] && [ \"$c\" != NA ] && break; sleep 1; i=$((i + 1)); done; "
				: "",
			 n->netid);
		run_bg(cmd);
	}
	snprintf(joining, sizeof(joining), "%s", n->name);
	joining_at = now_ms(), working_until = now_ms() + 30000, join_ip = 0;
	wifi_note_joining(1);
	logm("wifi: join %s (netid %d)", n->name, n->netid);
}
static void reconnect(const Net *n) {   /* disconnect and re-join without toggling wirelessEnable (preserves Bluetooth) */
	char cmd[300];
	if (held_say()) return;
	logm("wifi: reconnect %s (netid %d)", n->name, n->netid);
	if (wifi_user_switch) wifi_user_switch(1);
	if (netd_active()) {
		snprintf(cmd, sizeof(cmd), "reconnect %d", n->netid);
		netd_cmd(cmd, NULL, 0);
	} else {
		snprintf(cmd, sizeof(cmd),
			 "lipc-set-prop -s com.lab126.wifid cmDisconnect '' 2>/dev/null; sleep 1; "
			 "lipc-set-prop -s com.lab126.cmd ensureConnection \"wifi:%d\"",
			 n->netid);
		run_bg(cmd);
	}
	snprintf(joining, sizeof(joining), "%s", n->name);
	joining_at = now_ms(), working_until = now_ms() + 25000, join_ip = 0;
	wifi_note_joining(1);
}
static void hash_str(char *o, size_t n, const char *v) {   /* "V" for lipc's hash: \ and " escaped */
	size_t k = 0;
	if (k + 1 < n) o[k++] = '"';
	for (; *v && k + 3 < n; v++) {
		if (*v == '"' || *v == '\\') o[k++] = '\\';
		o[k++] = *v;
	}
	if (k + 1 < n) o[k++] = '"';
	o[k] = 0;
}
static char new_name[72];
/* a network not saved: its profile made (PSK NULL or "": open), then joined (got(): by its netid once listed) */
static void create(const char *name, const char *psk) {
	if (held_say()) return;
	if (netd_active()) {
		char p[1300], body[320], cmd[1400], rep[128];
		snprintf(body, sizeof(body), "%s\n%d\n%s\n", name, (psk && *psk) ? 1 : 0, (psk && *psk) ? psk : "");
		secret_path(p, sizeof(p), "wifi-new");
		int ok = write_file(p, body) == 0;
		memset(body, 0, sizeof(body));
		if (!ok) { logm("wifi: couldn't write the new network's file"); return; }
		chmod(p, 0600);
		if (wifi_user_switch) wifi_user_switch(1);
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
		return;
	}
	char p[1300], h[600], e[200], k[400] = "", cmd[1500], q[1300];
	hash_str(e, sizeof(e), name);
	if (psk && *psk) hash_str(k, sizeof(k), psk);
	if (k[0]) snprintf(h, sizeof(h), "{ essid = %s, secured = \"yes\", psk = %s, store_nw_user_pref = (1) }\n", e, k);
	else snprintf(h, sizeof(h), "{ essid = %s, secured = \"no\", store_nw_user_pref = (1) }\n", e);
	secret_path(p, sizeof(p), "wifi-new");
	int ok = write_file(p, h) == 0;
	memset(h, 0, sizeof(h)), memset(k, 0, sizeof(k));
	if (!ok) { logm("wifi: couldn't write the new network's file"); return; }
	chmod(p, 0600);
	if (held_say()) { unlink(p); return; }
	if (wifi_user_switch) wifi_user_switch(1);
	sh_quote(q, sizeof(q), p);
	snprintf(cmd, sizeof(cmd),
		 "%slipc-hash-prop com.lab126.wifid createProfile < %s > /dev/null 2>&1;"
		 " rm -f %s; lipc-set-prop -s com.lab126.wifid scan ''",
		 !radio ? "lipc-set-prop -i com.lab126.cmd wirelessEnable 1; sleep 2; " : "", q, q);
	run_bg(cmd);
	snprintf(made, sizeof(made), "%s", name), snprintf(joining, sizeof(joining), "%s", name);
	made_at = joining_at = now_ms(), working_until = now_ms() + 30000;
	wifi_note_joining(1);
	logm("wifi: a new network, %s (%s)", name, psk && *psk ? "a password" : "open");
}
static void pw_done(const char *pw) {
	if (!*pw) { snprintf(note, sizeof(note), "No password: %s wasn't joined", new_name), note_at = now_ms(); return; }
	if (strlen(pw) < 8) { snprintf(note, sizeof(note), "A Wi-Fi password has 8 letters at least"), note_at = now_ms(); return; }
	create(new_name, pw);
}
static void ask_password(const char *name) {
	char hint[200];
	snprintf(new_name, sizeof(new_name), "%s", name);
	snprintf(hint, sizeof(hint), "The password of %s. It's kept by the Kindle's Wi-Fi, as Amazon's settings keep it.", name);
	apps_field("Password", hint, "", pw_done);
}
static void other_pw_done(const char *pw) { create(new_name, pw); }   /* (empty: an open network) */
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
static const char *security(const Net *n) {   /* key_mgmt in words */
	if (!n->km[0]) return n->secured ? "Password" : "";
	int sae = strstr(n->km, "SAE") != NULL, psk = strstr(n->km, "PSK") != NULL;
	return sae && psk ? "WPA2/WPA3" : sae ? "WPA3" : psk ? "WPA2" : strstr(n->km, "NONE") ? "Open" : n->km;
}
/* the list as items: -1 the saved header, -2 the nearby header, -4 Other network…, -3 the note, i ≥ 0 saved i, i ≥ 1000
 * nearby i - 1000 */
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
static int page_of(const int *it, int n, int *first) {   /* the pages; FIRST[p]: page p's first item */
	int p = 0;
	double y = LIST_Y;
	first[0] = 0;
	for (int k = 0; k < n; k++) {
		int head_alone = (it[k] == -1 || it[k] == -2) && k + 1 < n && y + item_h(it[k]) + ROW > LIST_BOTTOM;   /* (a header with its first row) */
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
static void card_draw(void) {   /* the network now */
	round_frame(MARGIN, CARD_Y, DW - 2 * MARGIN, CARD_H, 18, 2, BLACK);
	double tx = MARGIN + 24, tw = DW - 2 * MARGIN - 48 - SWITCH_W - 20;
	char title[96], sub[140];
	if (!have) snprintf(title, sizeof(title), "…"), sub[0] = 0;
	else if (!radio) snprintf(title, sizeof(title), "Wi-Fi is off"),
		snprintf(sub, sizeof(sub), "%s%s", wifi_mode_held() ? wifi_mode_held() : "",
			 wifi_mode_held() ? ": held off, whatever asks" : wifi_held() ? "Kept off: no app turns it on by itself" : "On when an app needs it");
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
	switch_pill(DW - MARGIN - 24 - SWITCH_W, CARD_Y + (CARD_H - SWITCH_H) / 2, have ? radio : 1, have && !wifi_mode_held() ? BLACK : GRAY);
	hot_shape(HOT_RADIO, DW - MARGIN - 24 - SWITCH_W - 16, CARD_Y + 8, SWITCH_W + 32, CARD_H - 16, DW - MARGIN - 24 - SWITCH_W, CARD_Y + (CARD_H - SWITCH_H) / 2, SWITCH_W, SWITCH_H, SWITCH_H / 2);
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
			snprintf(t, sizeof(t), "SAVED ON THIS KINDLE \xc2\xb7 %d", nsaved);
			section(y, t);
		} else if (i == -2) section(y, "NEARBY, NOT SAVED");
		else if (i == -4) {   /* a hidden one, by its name */
			text_box(SANS, 11, MARGIN, y + 4, DW - 2 * MARGIN - 40, 60, LEFT, BLACK, "Other network\xe2\x80\xa6");
			text_box(SEMI, 13, DW - MARGIN - 30, y + 4, 30, 60, RIGHT, BLACK, "\xe2\x80\xba");
			hot(HOT_OTHER, MARGIN - 12, y + 3, DW - 2 * MARGIN + 24, 64, 14);
			hline(MARGIN, DW - MARGIN, y + 70, 1.5, LIGHT);
		} else if (i == -3) {
			text_wrap(SANS, 8.5, MARGIN, y + 12, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
				  "Wi-Fi comes on when an app needs it and off when nothing does; your off keeps it off. A saved "
				  "network's \xe2\x80\xba: its details, and Forget, so the Kindle stops joining it by itself.");
		} else if (i < 1000) {   /* a saved network: a tap joins it, its › its page */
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
			if (on) {   /* (a check after its name) */
				double cx = MARGIN + cw + 24, cy = y + 26;
				line(cx - 10, cy, cx - 3, cy + 7, 4, BLACK), line(cx - 3, cy + 7, cx + 10, cy - 8, 4, BLACK);
			}
			text_box(SANS, 9, MARGIN, y + 44, nw, 30, LEFT, on ? BLACK : DARK, st);
			hot(HOT_ROW0 + i, MARGIN - 12, y + 3, nw + 12, ROW - 6, 14);
			double mx = DW - MARGIN - mw;   /* (its page: a › in a round box) */
			round_frame(mx + 20, y + 12, mw - 20, ROW - 24, (ROW - 24) / 2, 2, LIGHT);
			text_box(SEMI, 15, mx + 20, y + 8, mw - 20, ROW - 24, CENTRE, BLACK, "\xe2\x80\xba");
			hot(HOT_MORE0 + i, mx, y + 3, mw + 12, ROW - 6, 14);
			hline(MARGIN, DW - MARGIN, y + ROW, 1.5, LIGHT);
		} else {   /* nearby: a tap joins it */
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
	if (np > 1) pager(DH - 76, pg, np);
}
static void radio_tap(void) {
	if (radio) {   /* (Bluetooth on again, if it was; held off: wifi_need.c) */
		wifi_off("Wi-Fi's switch");
		if (wifi_user_switch) wifi_user_switch(0);
	} else {
		if (held_say()) return;
		if (wifi_user_switch) wifi_user_switch(1);
		if (netd_active()) logm("wifi: on (cyberslate-netd)"), netd_cmd("on", NULL, 0);
		else logm("wifi: wirelessEnable 1"), lipc_set_bg("com.lab126.cmd", "wirelessEnable", "1");
	}
	radio = !radio, joining[0] = 0, working_until = now_ms() + 15000;
	wifi_note_joining(0);
}
static void event(const Ev *e) {
	int it[2 * MAXN + 6], first[2 * MAXN + 8], n = items(it), np = page_of(it, n, first);
	if (pager_event(e, &pg, np, PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_RADIO && have) radio_tap();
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
	have = 0, joining[0] = 0, made[0] = 0, note[0] = 0, pg = 0;
	wifi_note_joining(0);
	unsigned m = spawn_mark();
	ask();
	ui_run_since(m, 800);   /* (drawn once, complete) */
	/* Defer the initial scan briefly when saved profiles are already listed so tapping one right after opening
	 * does not collide with an in-flight iwmtk scan. */
	if (nsaved > 0) scanned_at = now_ms() - 57000;
	else scan();
}
static void refresh(void) {   /* (each second, from the list's tick or its page's) */
	double t = now_ms();
	char a[32];
	if (joining[0] && wifi_ip(a, sizeof(a))) join_ip = 1;
	if (joining[0] && t - joining_at > 30000) {
		/* An IP was assigned, so Wi-Fi associated, but wifid's internet probe failed and dropped the link. */
		logm("wifi: %s didn't join in 30 s%s", joining, join_ip ? ": it gave an address, but its internet didn't answer" : "");
		snprintf(note, sizeof(note), join_ip ? "%s connects, but its internet doesn't answer" : "%s didn't join", joining);
		note_at = t, joining[0] = 0, wifi_note_joining(0), redraw(RD_FAST);
	}
	if (note[0] && t - note_at >= 8000 && t - note_at < 9000) redraw(RD_FAST);   /* (the note gone) */
	if (t - scanned_at > 60000) scan();
	if (t - asked_at > (t < working_until ? 3000 : 15000)) ask();
}
static void tick(void) { refresh(); }
static void resume(void) { redraw(RD_FAST); }
Screen wifinets_screen = {.name = "wifi", .enter = enter, .resume = resume, .draw = draw, .event = event, .tick = tick};

/* ---- a saved network's detail page ----------------------------------------------------------------------------------- */
enum { HOT_NJOIN = 1, HOT_NFORGET = 2 };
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
	if (!nt) {   /* (forgotten, or gone from wifid's list) */
		text_box(SANS, 11, MARGIN, HEADER_H + 60, DW - 2 * MARGIN, 60, CENTRE, DARK, "Not saved on this Kindle");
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
	y = info_row(y, "Joins by itself", netd_active() ? "When in range" : "When in range (wifid's choice)");
	y += 30;
	button(HOT_NJOIN, MARGIN, y, DW - 2 * MARGIN, 84, on ? "Reconnect" : jn ? "Joining\xe2\x80\xa6" : "Join", !on && nt->inrange);
	y += 104;
	if (on) text_wrap(SANS, 9.5, MARGIN, y + 6, DW - 2 * MARGIN, 3, 0, CENTRE, GRAY,
			  "The network you're on can't be forgotten: join another one first.");
	else button(HOT_NFORGET, MARGIN, y, DW - 2 * MARGIN, 84, "Forget this network", 0);
	text_wrap(SANS, 8.5, MARGIN, DH - 140, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
		  "The Kindle joins its saved networks by itself when one is in range (Amazon's Wi-Fi decides which). To stop it "
		  "joining this one, forget it; joining it again then asks for its password.");
}
static void forget_yes(void *ctx) {
	(void)ctx;
	Net *nt = page_net_now();
	if (!nt) return;
	char cmd[120];
	if (netd_active()) {
		snprintf(cmd, sizeof(cmd), "forget %d", nt->netid);
		netd_cmd(cmd, NULL, 0);
	} else {
		snprintf(cmd, sizeof(cmd), "lipc-set-prop -i com.lab126.wifid deleteProfile %d", nt->netid);
		run_bg(cmd);
	}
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
	if (e->hot == HOT_NJOIN) on ? reconnect(nt) : join(nt);
	else if (e->hot == HOT_NFORGET && !on) {
		ui_confirm(e->y, "Forget this network?", "Joining it again will ask for its password.", "Forget", forget_yes, NULL);
		return;
	} else return;
	redraw(RD_FAST);
}
static void net_enter(void) {
	const char *e = getenv("CYBERSLATE_WIFINET");   /* (shots: a saved network's page, by its netid) */
	if (getenv("CYBERSLATE_PREVIEW") && e)
		for (int i = 0; i < nsaved; i++)
			if (saved[i].netid == atoi(e)) snprintf(page_net, sizeof(page_net), "%s", saved[i].name);
}
Screen wifinet_screen = {.name = "wifinet", .enter = net_enter, .draw = net_draw, .event = net_event, .tick = refresh};
