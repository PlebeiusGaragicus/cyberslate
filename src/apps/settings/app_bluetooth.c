/*
 * app_bluetooth.c — Bluetooth (2026-11-06, the user: "a bluetooth icon and app so that we can turn on bluetooth and
 * see connection status from the today page"; closing the page, or Amazon's airplane mode, turns all wireless off,
 * Bluetooth too, and Listen needs it back without a trip through Amazon's Settings). The Today page's bottom row
 * shows its state (bt_state, bt_name, icon_bluetooth) and a tap opens this screen: the switch, what it's connected
 * to, and the paired devices, each with Connect or Disconnect (a keyboard: Remove). Pair a device pairs headphones
 * (btfd's discovery, below) or a keyboard (bt-keyboard.sh, further down), without Amazon's Settings.
 *
 * All through acsbtfd's LIPC (com.lab126.btfd, tried on the Basic 2026-11-06, NOTES):
 *   BTstate (r Int)            0 off, 1 on (not connected), 2 connected
 *   BTconnectedDevName (r Str) the connected device's name
 *   ListPaired (Has)           bd_name, bd_address, is_connected per device; EMPTY while Bluetooth is off, so the
 *                              last list seen is kept in KAPPS_HOME/cache/bt-paired ("ADDRESS NAME" lines)
 *   BTenable (w Str)           "1:6" on, "0:6" off (6: what Amazon's Settings send); works in airplane mode, and the
 *                              last-connected headphones come back by themselves if they're on (~3 s)
 *   Connect / Disconnect (w Str) an address (~1.5 s)
 *   DiscoverA2DP (w Int)       1: one round of discovery (~10 s; BtService:SetBtDiscover), 0 stops it (2026-11-07).
 *                              NOT triggerBTscan: that starts Amazon's VoiceView pairing wizard (BTCH), a pillow dialog
 *                              "Searching for Bluetooth audio devices to pair with your Kindle VoiceView screen reader"
 *                              over our window, retrying every 10 s for ~5 min (it ignores its own 3-try limit)
 *   ListDiscovered (Has)       what it found: bd_name, bd_address, is_connected, is_paired (the same fields as ListPaired)
 *   Bond (w Str)               an address: pair with it; PairUserConfirmation (w Int) 1 accepts a pairing request
 * Asked in one background shell (spawn), every 3 s on the Today page, every 2 s here, every second while something
 * just tapped hasn't happened yet or a search is on. BT_POLL replaces the command (tests).
 *
 * New headphones (2026-11-07, the user: "if we could simply add the functionality of connecting to new devices"):
 * "Pair new headphones" searches (three rounds, ~35 s, the headphones in pairing mode), lists what isn't paired yet with Pair: Bond,
 * a pairing request accepted, then Connect, in one background shell (PAIR_CMD). Amazon's Settings isn't needed.
 * Listen's No-headphones card (the Reader) uses bt_listen_open (this screen, which closes itself once headphones
 * connect), bt_last_name and bt_connect_last (Bluetooth on if off, then Connect the headphones last connected).
 */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "icons.h"
#include "rossini.h"

/* the Bluetooth rune: a stem and two arrowheads on its right, crossing over to the left */
void icon_bluetooth(double cx, double cy, double s, int g) {
	double t = s * 0.075, h = s * 0.36, w = s * 0.19;
	line(cx, cy - h, cx, cy + h, t, g);
	line(cx, cy - h, cx + w, cy - h / 2, t, g);
	line(cx + w, cy - h / 2, cx - w, cy + h / 2, t, g);
	line(cx, cy + h, cx + w, cy + h / 2, t, g);
	line(cx + w, cy + h / 2, cx - w, cy - h / 2, t, g);
}

/* ---- the state -------------------------------------------------------------------------------------------------- */
#define MAXDEV 8
typedef struct { char addr[20], name[64]; int connected, cod, hid; } BtDev;   /* (cod: its class, 0 not known; hid: the HID service) */
static int st = -1;           /* BTstate; -1 not known yet */
static char cname[64];        /* BTconnectedDevName */
static BtDev dev[MAXDEV];
static int ndev = -1;         /* -1: not read yet (the cache, then btfd) */
static BtDev found[MAXDEV];    /* found by a search, not paired */
static int nfound;
static double scan_at;        /* a search started then (0: none) */
enum { PK_NONE, PK_CHOOSE, PK_AUDIO, PK_KBD };
static int pk;                /* pairing view: none, choose type, audio, or keyboard */
static char pairing[20];      /* Pair tapped for this address, not paired yet */
static char pairing_name[64]; /* its name, shown while Bond/Connect runs */
static double pairing_at;
static double answered_at;    /* btfd's last answer */
static double return_at;      /* opened by Listen's card then: closes itself once headphones connect (0: not) */
static char kpair[20];        /* a keyboard being paired (the keyboards' part, below) */
#define SCAN_MS 35000.0
static int busy, want = -1;   /* want: the switch tapped (0/1) and btfd not there yet */
static char acting[20];       /* Connect/Disconnect sent to this address, not done yet */
static int acting_conn;
static double asked_at, want_at, acting_at;
#define POLL_DEFAULT \
	"echo \"s=$(lipc-get-prop com.lab126.btfd BTstate 2>/dev/null)\"; " \
	"echo \"n=$(lipc-get-prop -s com.lab126.btfd BTconnectedDevName 2>/dev/null)\"; " \
	"lipc-hash-prop com.lab126.btfd ListPaired 2>/dev/null"
#define POLL_SCAN POLL_DEFAULT "; echo '@discovered'; lipc-hash-prop com.lab126.btfd ListDiscovered 2>/dev/null"
#define WAIT_MS 20000.0   /* a switch or a connection that hasn't happened by then: given up on */
#define PAIR_MS 65000.0   /* Pair: scan stop, Bond, confirmation, auto-connect or Connect */
static int addr_ok(const char *a) {   /* (an address goes into a shell command: hex digits and colons only) */
	if (!*a) return 0;
	for (; *a; a++) if (!(*a == ':' || (*a >= '0' && *a <= '9') || (*a >= 'A' && *a <= 'F') || (*a >= 'a' && *a <= 'f'))) return 0;
	return 1;
}
static void last_path(char *p, size_t n) { snprintf(p, n, "%s/cache/bt-last", kapps_home); }

static void cache_path(char *p, size_t n) { snprintf(p, n, "%s/cache/bt-paired", kapps_home); }
static void cache_load(void) {
	char p[600], b[1024];
	cache_path(p, sizeof(p));
	ndev = 0;
	if (read_file(p, b, sizeof(b)) <= 0) return;
	for (char *sv, *l = strtok_r(b, "\n", &sv); l && ndev < MAXDEV; l = strtok_r(NULL, "\n", &sv)) {
		char *sp = strchr(l, ' ');
		if (!sp) continue;
		*sp = 0;
		BtDev *d = &dev[ndev++];
		snprintf(d->addr, sizeof(d->addr), "%s", l);
		snprintf(d->name, sizeof(d->name), "%s", sp + 1);
		d->connected = 0;
	}
}
static void cache_save(void) {
	char p[600], b[1024] = "";
	snprintf(p, sizeof(p), "%s/cache", kapps_home);
	mkdir(p, 0755);
	for (int i = 0; i < ndev; i++)
		snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s %s\n", dev[i].addr, dev[i].name);
	cache_path(p, sizeof(p));
	write_file(p, b);
}
/* the class of each paired device, from Bluedroid's own list (its [aa:bb:…] sections): DevClass, and the HID service
 * (a keyboard bonded right after the search's restart is stored as 0x1F00, "uncategorized": its Service line has 1124) */
static void read_classes(BtDev *d, int n) {
	char b[16384], sec[24] = "";
	if (read_file("/var/local/zbluetooth/bt_config.conf", b, sizeof(b)) <= 0) return;
	for (char *sv, *l = strtok_r(b, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		int c;
		if (l[0] == '[') snprintf(sec, sizeof(sec), "%.*s", (int)strcspn(l + 1, "]"), l + 1);
		for (int i = 0; i < n; i++) {
			if (strcasecmp(d[i].addr, sec)) continue;
			if (sscanf(l, "DevClass = %d", &c) == 1) d[i].cod = c;
			if ((!strncmp(l, "Service", 7) && strstr(l, "00001124-")) || !strncmp(l, "HidAttrMask", 11)) d[i].hid = 1;
		}
	}
}
static int quoted(const char *l, const char *key, char *out, size_t n) {   /* `key = "VALUE"` */
	const char *k = strstr(l, key);
	if (!k) return 0;
	const char *q = strchr(k, '"');
	if (!q) return 0;
	const char *e = strrchr(q + 1, '"');
	snprintf(out, n, "%.*s", (int)(e ? e - q - 1 : (long)strlen(q + 1)), q + 1);
	return 1;
}
static int look(void) {   /* everything drawn from the state, as one number (a change: redraw) */
	unsigned h = (unsigned)(st + 2) * 7 + (unsigned)(want + 2) * 131 + (acting[0] ? 977 : 0);
	for (const char *p = cname; *p; p++) h = h * 31 + (unsigned char)*p;
	for (int i = 0; i < ndev; i++) {
		h = h * 17 + (unsigned)dev[i].connected;
		for (const char *p = dev[i].addr; *p; p++) h = h * 31 + (unsigned char)*p;
	}
	return (int)(h & 0x7fffffff);
}
static void got(int status, const char *out, void *ctx) {
	(void)status, (void)ctx;
	busy = 0;
	BtDev nd[MAXDEV], fd[MAXDEV];
	int nn = 0, nf = 0, s = -1, got_found = 0, paired = 0;
	BtDev *L = nd;
	int *ln = &nn;
	char l[256];
	for (const char *p = out ? out : ""; *p;) {
		size_t n = strcspn(p, "\n");
		snprintf(l, sizeof(l), "%.*s", (int)n, p);
		p += n + (p[n] == '\n');
		if (!strncmp(l, "s=", 2)) s = l[2] >= '0' && l[2] <= '9' ? atoi(l + 2) : -1;
		else if (!strncmp(l, "n=", 2)) snprintf(cname, sizeof(cname), "%s", l + 2);
		else if (!strcmp(l, "@discovered")) L = fd, ln = &nf, got_found = 1;
		else if (strstr(l, "Hash Index") && *ln < MAXDEV) memset(&L[(*ln)++], 0, sizeof(BtDev));
		else if (*ln && quoted(l, "bd_name", L[*ln - 1].name, sizeof(nd[0].name))) {}
		else if (*ln && quoted(l, "bd_address", L[*ln - 1].addr, sizeof(nd[0].addr))) {}
		else if (*ln && strstr(l, "is_connected")) L[*ln - 1].connected = strstr(l, "(1)") != NULL;
		else if (*ln && L == fd && strstr(l, "is_paired")) paired |= (strstr(l, "(1)") != NULL) << (*ln - 1);
	}
	if (s < 0) return;   /* (no answer from btfd: as we were) */
	st = s, answered_at = now_ms();
	if (got_found) {   /* (a search's finds: those not paired already, with a name) */
		nfound = 0;
		for (int i = 0; i < nf; i++) {
			int known = (paired >> i) & 1;
			for (int k = 0; k < nn && !known; k++) known = !strcasecmp(nd[k].addr, fd[i].addr);
			if (!known && addr_ok(fd[i].addr)) found[nfound++] = fd[i];
		}
	}
	for (int i = 0; i < nn; i++)   /* (the headphones last connected: Listen's Connect) */
		if (nd[i].connected && addr_ok(nd[i].addr)) {
			char p[600], b[32] = "";
			last_path(p, sizeof(p));
			read_file(p, b, sizeof(b));
			b[strcspn(b, "\n")] = 0;
			if (strcmp(b, nd[i].addr)) snprintf(b, sizeof(b), "%s\n", nd[i].addr), write_file(p, b);
		}
	static int empty_on;   /* (polls in a row that found Bluetooth on and nothing paired) */
	empty_on = !nn && st > 0 ? empty_on + 1 : 0;
	if (nn || empty_on >= 2) {   /* (empty while off: the last list stays; empty while on, twice: nothing is paired, as
				      * on the Oasis 3 after a forget, 2026-11-14: the cached list kept showing it) */
		read_classes(nd, nn);
		int same = nn == ndev;
		for (int i = 0; same && i < nn; i++) same = !strcmp(nd[i].addr, dev[i].addr) && !strcmp(nd[i].name, dev[i].name);
		memcpy(dev, nd, sizeof(BtDev) * (size_t)nn), ndev = nn;
		if (!same) cache_save();
	} else
		for (int i = 0; i < ndev; i++) dev[i].connected = 0;
	if (want >= 0 && ((want == 1) == (st > 0) || now_ms() - want_at > WAIT_MS)) want = -1;
	if (pairing[0]) {
		int paired_now = 0, conn_now = 0;
		for (int i = 0; i < ndev; i++)
			if (!strcasecmp(dev[i].addr, pairing)) { paired_now = 1, conn_now = dev[i].connected; break; }
		if (conn_now || now_ms() - pairing_at > PAIR_MS) {
			pairing[0] = 0, pairing_name[0] = 0;
			if (paired_now && pk == PK_AUDIO) pk = PK_NONE, scan_at = 0, nfound = 0;
		}
	}
	if (acting[0]) {
		int done = now_ms() - acting_at > WAIT_MS;
		for (int i = 0; i < ndev; i++)
			if (!strcmp(dev[i].addr, acting) && dev[i].connected == acting_conn) done = 1;
		if (done) acting[0] = 0;
	}
}
void bt_tick(int every_ms) {   /* ask btfd if it's time (every second while something tapped is under way) */
	if (ndev < 0) cache_load();
	if (busy) return;
	int scanning = scan_at > 0 && now_ms() - scan_at < SCAN_MS + 5000;
	if (want >= 0 || acting[0] || pairing[0] || scanning || kpair[0]) every_ms = 1000;
	if (now_ms() - asked_at < every_ms - 100) return;
	busy = 1, asked_at = now_ms();
	spawn(env_or("BT_POLL", scanning || pairing[0] ? POLL_SCAN : POLL_DEFAULT), got, NULL);
}
/* btfd's BTstateChanged, from main.c's radio watcher (2026-11-11): the state at once, the rest (names, the list) at
 * the next tick of whatever shows Bluetooth (the panel asks every 30 s now, not 3 s: bt_events) */
int bt_events;
void bt_changed(int v) {
	if (v >= 0 && v <= 2 && v != st) logm("bluetooth: btfd says %s (it was %d)", v == 2 ? "connected" : v == 1 ? "on" : "off", st);
	int was = st;
	if (v >= 0 && v <= 2) st = v;
	asked_at = 0;
	if (was > 0 && st == 0) headset_event(1);   /* (Bluetooth off: the headset is gone with it, says no event of its own) */
}
int bt_state(void) { return want == 1 && st < 1 ? 3 : want == 0 && st > 0 ? 4 : st; }   /* 3 turning on, 4 turning off */
const char *bt_name(void) { return st == 2 ? cname : ""; }
int bt_look(void) { return look(); }
/* Connect $a (an address; $P is btfd), in a shell. Bonding connects the stack's A2DP by itself (Bluedroid's
 * connect_all_profiles), and a Connect sent on top of that fails at once ("No Profiles To Connect", btfd's error 14)
 * and leaves btfd saying "not connected" while the A2DP link is up: BTstate 1, so Listen's No-headphones card, and
 * every later Connect fails the same way (the car, 2026-11-13, NOTES). That failure is in the syslog at once: then
 * Disconnect it and Connect again. */
#define CONNECT_SH \
	"M=/var/log/messages; n=$(grep -c 'No Profiles To Connect' $M 2>/dev/null); lipc-set-prop $P Connect $a; echo 'Connect sent'; sleep 2; " \
	"if [ \"$(grep -c 'No Profiles To Connect' $M 2>/dev/null)\" -gt \"${n:-0}\" ] 2>/dev/null; then " \
	"echo 'btfd: No Profiles To Connect: Disconnect, then Connect again'; " \
	"lipc-set-prop $P Disconnect $a; sleep 3; lipc-set-prop $P Connect $a; fi;"
/* A Connect watched (2026-11-28, the user: "add the logging such that we can catch any future issues"; 11-27 10:46,
 * after 3 h hibernated, Listen's Connect did nothing twice, Bluetooth on by hand did nothing, a restart did: what btfd
 * said wasn't known, the Connect ran with its output thrown away). Before it: BTstate and the syslog's length; after
 * it: up to 10 s for BTstate 2, then connected or not, and when not, the Bluetooth daemons' errors since the start
 * (btmanagerd said "connect_remote_profile(): Invalid Parameter - Device Not Found" that morning). Its lines go to the
 * app's log through bt_said: "bluetooth: connect NAME: …" */
#define WATCH_START_SH \
	"L=$(wc -l < /var/log/messages 2>/dev/null); L=${L:-0}; t0=$(date +%%s); echo \"BTstate $(lipc-get-prop $P BTstate 2>/dev/null) at the start\"; "
#define WATCH_END_SH \
	"i=0; while [ $i -lt 10 ] && [ \"$(lipc-get-prop $P BTstate 2>/dev/null)\" != 2 ]; do sleep 1; i=$((i+1)); done; " \
	"s=$(lipc-get-prop $P BTstate 2>/dev/null); if [ \"$s\" = 2 ]; then echo \"connected: BTstate 2, $(( $(date +%%s) - t0 )) s from the start\"; " \
	"else echo \"NOT connected $(( $(date +%%s) - t0 )) s from the start: BTstate ${s:-?}\"; " \
	"tail -n +$((L+1)) /var/log/messages 2>/dev/null | grep -E 'btfd|btmanagerd|bluetooth|ACEBT' | " \
	"grep -iE ' E |error|fail|not found|refused|timeout' | tail -n 5 | cut -c1-220 | sed 's/^/syslog: /'; fi"
static char said_name[64];
static void bt_said(int st, const char *out, void *ctx) {   /* (a watched Connect's lines, into the log) */
	(void)st, (void)ctx;
	char line[260];
	for (const char *p = out ? out : ""; *p;) {
		size_t n = strcspn(p, "\n");
		snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) - 1 ? n : sizeof(line) - 1), p);
		if (line[0]) logm("bluetooth: connect %s: %s", said_name, line);
		p += n + (p[n] == '\n');
	}
}
static void connect_watched(const char *name, const char *cmd) {
	snprintf(said_name, sizeof(said_name), "%s", name);
	if (spawn(cmd, bt_said, NULL) < 0) logm("bluetooth: connect %s: not started", name);
}

/* Listen's No-headphones card (the Reader's hooks, set in main.c) */
void bt_listen_open(void) {
	return_at = now_ms();
	push(&bluetooth_screen);
}
const char *bt_last_name(void) {   /* the headphones last connected, else the first paired */
	if (ndev < 0) cache_load();
	char p[600], b[32] = "";
	last_path(p, sizeof(p));
	read_file(p, b, sizeof(b));
	b[strcspn(b, "\n")] = 0;
	for (int i = 0; i < ndev; i++) if (!strcmp(dev[i].addr, b)) return dev[i].name[0] ? dev[i].name : dev[i].addr;
	return ndev > 0 ? (dev[0].name[0] ? dev[0].name : dev[0].addr) : "";
}
void bt_connect_last(void) {   /* Bluetooth on if it's off (its last headphones come back by themselves), else Connect */
	if (ndev < 0) cache_load();
	const char *name = bt_last_name();
	const char *a = "";
	for (int i = 0; i < ndev; i++) if (!strcmp(dev[i].name, name) || !strcmp(dev[i].addr, name)) { a = dev[i].addr; break; }
	if (!addr_ok(a)) return;
	if (bt_mode_held()) { logm("bluetooth: connect %s asked: %s holds Bluetooth off", name, bt_mode_held()); return; }
	logm("bluetooth: connect %s for Listen", name);
	char c[2400];
	snprintf(c, sizeof(c),
		 "a=%s; P=com.lab126.btfd; " WATCH_START_SH
		 "if [ \"$(lipc-get-prop $P BTstate)\" = 0 ]; then lipc-set-prop $P BTenable 1:6; i=0; "
		 "while [ $i -lt 10 ] && [ \"$(lipc-get-prop $P BTstate)\" = 0 ]; do sleep 1; i=$((i+1)); done; "
		 "echo \"Bluetooth was off: on asked; BTstate $(lipc-get-prop $P BTstate) after $i s\"; sleep 4; fi; "
		 "if [ \"$(lipc-get-prop $P BTstate)\" = 2 ]; then echo 'connected already (BTstate 2)'; else " CONNECT_SH " " WATCH_END_SH "; fi",
		 a);
	connect_watched(name, c);
}
static void bt_switch(int on) {
	if (on && bt_mode_held()) { logm("bluetooth: on asked: %s holds it off", bt_mode_held()); return; }
	logm("bluetooth: %s", on ? "on" : "off");
	lipc_set_bg("com.lab126.btfd", "BTenable", on ? "1:6" : "0:6");
	want = on, want_at = now_ms(), asked_at = 0;
}
void bt_set(int on) { bt_switch(on); }
static void bt_scan(void) {   /* three rounds of discovery (each ~10 s) */
	logm("bluetooth: searching");
	run_bg("echo $$ > /tmp/rossini-btscan.pid; for i in 1 2 3; do lipc-set-prop com.lab126.btfd DiscoverA2DP 1; sleep 12; done; "
	       "rm -f /tmp/rossini-btscan.pid");
	scan_at = now_ms(), nfound = 0, asked_at = 0;
}
static char pair_said_name[64];
static void pair_said(int status, const char *out, void *ctx) {   /* (a watched Pair's lines, into the log) */
	(void)status, (void)ctx;
	char line[260];
	int done_fail = 0, done_paired = 0;
	for (const char *p = out ? out : ""; *p;) {
		size_t n = strcspn(p, "\n");
		snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) - 1 ? n : sizeof(line) - 1), p);
		if (line[0]) {
			logm("bluetooth: pair %s: %s", pair_said_name, line);
			if (!strncmp(line, "NOT paired", 10)) done_fail = 1;
			else if (!strncmp(line, "paired, NOT connected", 21)) done_paired = 1;
		}
		p += n + (p[n] == '\n');
	}
	if (done_fail || done_paired) {
		pairing[0] = 0, pairing_name[0] = 0;
		if (done_paired && pk == PK_AUDIO) pk = PK_NONE, scan_at = 0, nfound = 0;
	}
	asked_at = 0;
}
/* Pair: stop any active scan first so another DiscoverA2DP round doesn't collide with Bond, then Bond, accept
 * a pairing confirmation if btfd asks, wait up to 6 s for Bluedroid's auto-connect, else Connect (CONNECT_SH). */
#define PAIR_CMD \
	"a=%s; P=com.lab126.btfd; " \
	"if [ -f /tmp/rossini-btscan.pid ]; then kill $(cat /tmp/rossini-btscan.pid) 2>/dev/null; rm -f /tmp/rossini-btscan.pid; " \
	"lipc-set-prop $P DiscoverA2DP 0; sleep 1; fi; " \
	"L=$(wc -l < /var/log/messages 2>/dev/null); L=${L:-0}; t0=$(date +%%s); " \
	"lipc-set-prop $P Bond $a; echo 'Bond sent'; i=0; while [ $i -lt 40 ]; do sleep 1; i=$((i+1)); " \
	"lipc-hash-prop $P ListPaired 2>/dev/null | grep -qi \"$a\" && break; " \
	"[ $i = 2 -o $i = 6 -o $i = 12 ] && lipc-set-prop $P PairUserConfirmation 1; done; " \
	"if ! lipc-hash-prop $P ListPaired 2>/dev/null | grep -qi \"$a\"; then " \
	"echo \"NOT paired $(( $(date +%%s) - t0 )) s from the start\"; " \
	"tail -n +$((L+1)) /var/log/messages 2>/dev/null | grep -E 'btfd|btmanagerd|bluetooth|ACEBT' | " \
	"grep -iE ' E |error|fail|reject|timeout|bond|pair' | tail -n 5 | cut -c1-220 | sed 's/^/syslog: /'; exit 0; fi; " \
	"echo \"paired after $(( $(date +%%s) - t0 )) s\"; i=0; " \
	"while [ $i -lt 6 ]; do lipc-hash-prop $P ListPaired 2>/dev/null | grep -i -A1 \"$a\" | grep -q 'is_connected = (1)' && " \
	"{ echo \"connected by bond after $(( $(date +%%s) - t0 )) s\"; exit 0; }; sleep 1; i=$((i+1)); done; " \
	CONNECT_SH " i=0; while [ $i -lt 10 ]; do lipc-hash-prop $P ListPaired 2>/dev/null | grep -i -A1 \"$a\" | grep -q 'is_connected = (1)' && break; " \
	"sleep 1; i=$((i+1)); done; " \
	"if lipc-hash-prop $P ListPaired 2>/dev/null | grep -i -A1 \"$a\" | grep -q 'is_connected = (1)'; then " \
	"echo \"connected $(( $(date +%%s) - t0 )) s from the start\"; else " \
	"echo \"paired, NOT connected $(( $(date +%%s) - t0 )) s from the start\"; " \
	"tail -n +$((L+1)) /var/log/messages 2>/dev/null | grep -E 'btfd|btmanagerd|bluetooth|ACEBT' | " \
	"grep -iE ' E |error|fail|not found|refused|timeout' | tail -n 5 | cut -c1-220 | sed 's/^/syslog: /'; fi"
static void bt_pair(int i) {
	if (!addr_ok(found[i].addr)) return;
	const char *nm = found[i].name[0] ? found[i].name : found[i].addr;
	logm("bluetooth: pair %s (%s)", nm, found[i].addr);
	char c[2800];
	snprintf(c, sizeof(c), PAIR_CMD, found[i].addr);
	snprintf(pair_said_name, sizeof(pair_said_name), "%s", nm);
	if (spawn(c, pair_said, NULL) < 0) logm("bluetooth: pair %s: not started", nm);
	snprintf(pairing, sizeof(pairing), "%s", found[i].addr);
	snprintf(pairing_name, sizeof(pairing_name), "%s", nm);
	scan_at = 0, pairing_at = now_ms(), asked_at = 0;
}
static int is_keyboard(int cod) { return ((cod >> 8) & 0x1f) == 5 && (cod & 0x40); }   /* (Peripheral, keyboard bit) */
static int dev_keyboard(const BtDev *d) { return is_keyboard(d->cod) || d->hid; }
static void bt_connect(int i, int conn) {
	logm("bluetooth: %s %s", conn ? "connect" : "disconnect", dev[i].name);
	if (dev_keyboard(&dev[i]) && addr_ok(dev[i].addr)) {   /* (btfd's are A2DP only: rossini-bt asks btmanagerd's HID host) */
		char c[700];
		snprintf(c, sizeof(c), "%s/bin/rossini-bt hid-%s %s > /dev/null 2>> %s/logs/bt-keyboard.txt", kapps_dir,
			 conn ? "connect" : "disconnect", dev[i].addr, kapps_home);
		run_bg(c);
	} else if (conn && addr_ok(dev[i].addr)) {
		char c[2000];
		snprintf(c, sizeof(c), "a=%s; P=com.lab126.btfd; " WATCH_START_SH CONNECT_SH " " WATCH_END_SH, dev[i].addr);
		connect_watched(dev[i].name[0] ? dev[i].name : dev[i].addr, c);
	} else
		lipc_set_bg("com.lab126.btfd", "Disconnect", dev[i].addr);
	snprintf(acting, sizeof(acting), "%s", dev[i].addr);
	acting_conn = conn, acting_at = now_ms(), asked_at = 0;
}
static int forget_idx = -1;   /* the ✕ tapped on this paired device: "Forget this device?" is up */
static void bt_forget(int i) {
	logm("bluetooth: forget %s (%s)", dev[i].name, dev[i].addr);
	lipc_set_bg("com.lab126.btfd", "Unbond", dev[i].addr);
	memmove(&dev[i], &dev[i + 1], sizeof(BtDev) * (size_t)(ndev - i - 1)), ndev--;   /* (gone from ours now, and from the
		cache: btfd's list says so too at the next poll; while it's off, the cache was all that kept it) */
	cache_save();
	asked_at = 0;
}

/* ---- keyboards (2026-11-08, the user: "add a Pair device button and allow selection for which device I'm trying to
 * pair.. keyboard or audio") ---------------------------------------------------------------------------------------
 * btfd's discovery never lists one (Amazon's Bluedroid reports only audio devices), so the search is
 * rossini/bt-keyboard.sh: Bluedroid's HCI log on while it looks (two restarts of Bluetooth), read here as it grows:
 * inquiry results (0x02, 0x22 with the signal, 0x2F with a name if the keyboard sends one) of class Peripheral with
 * the keyboard bit. Pair ends the search (its process group killed: the log off again, Bluetooth restarted), then
 * Bond; btfd's events go to a file: btPairNumericPinToDisplay (the passkey to type on the keyboard, then Enter) and
 * Bond_Result. btmanagerd connects the keyboard by itself once it's bonded (hwkbd.c makes it ours). */
#define KB_SNOOP "/tmp/rossini-bt.snoop"
#define KB_PIDF "/tmp/rossini-btkbd.pid"
#define KB_STATEF "/tmp/rossini-btkbd.state"
#define KB_PAIRF "/tmp/rossini-btpair.txt"
#define KB_CONF_COPY "/var/local/zbluetooth/bt_stack.conf.rossini"
#define KB_PAIR_MS 120000.0
typedef struct { char addr[20], name[64]; int cod, rssi; } BtKbd;
static BtKbd kfound[MAXDEV];
static int nkfound;
static double ksearch_at;           /* a keyboard search started then (0: none yet) */
static char kstate[32];             /* the script's progress (KB_STATEF) */
static char kpair[20], kname[64];   /* Pair tapped for this keyboard; its name (from btfd's events) */
static double kpair_at;
static int kpin = -1, kready, kresult = -2;   /* the passkey (-1 none yet); the search ended; Bond_Result (-2 none yet) */
static int ksearching(void) {
	char b[32] = "";
	return read_file(KB_PIDF, b, sizeof(b)) > 0 && atoi(b) > 0 && kill(atoi(b), 0) == 0;
}
static int paired_addr(const char *a) {
	for (int i = 0; i < ndev; i++) if (!strcasecmp(dev[i].addr, a)) return 1;
	return 0;
}
static void kfound_add(const unsigned char *a, int cod, int rssi, const char *name) {
	char s[20];
	snprintf(s, sizeof(s), "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
	int i = 0;
	while (i < nkfound && strcmp(kfound[i].addr, s)) i++;
	if (i == nkfound) {
		if ((cod >= 0 && !is_keyboard(cod)) || paired_addr(s) || nkfound == MAXDEV) return;
		if (cod < 0) return;   /* (a name for a device we haven't seen the class of) */
		memset(&kfound[i], 0, sizeof(BtKbd));
		snprintf(kfound[i].addr, sizeof(kfound[i].addr), "%s", s);
		kfound[i].rssi = -127, nkfound++;
	}
	if (cod >= 0) kfound[i].cod = cod;
	if (rssi > -127) kfound[i].rssi = rssi;
	if (name && *name) snprintf(kfound[i].name, sizeof(kfound[i].name), "%s", name);
}
static void eir_name(const unsigned char *e, int n, char *o, size_t on) {
	o[0] = 0;
	for (int i = 0; i + 1 < n && e[i];) {
		int l = e[i], t = e[i + 1];
		if (i + 1 + l > n) break;
		if (t == 8 || t == 9) { snprintf(o, on, "%.*s", l - 1, (const char *)e + i + 2); return; }
		i += 1 + l;
	}
}
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void kbd_read_log(void) {   /* the HCI log as it is now (H4 btsnoop): the keyboards it saw */
	FILE *f = fopen(KB_SNOOP, "rb");
	if (!f) return;
	static unsigned char *d;
	if (!d && !(d = malloc(4 << 20))) { fclose(f); return; }
	size_t n = fread(d, 1, 4 << 20, f);
	fclose(f);
	if (n < 16 || memcmp(d, "btsnoop", 7)) return;
	uint32_t dl = be32(d + 12);
	for (size_t o = 16; o + 24 <= n;) {
		uint32_t il = be32(d + o + 4), fl = be32(d + o + 8);
		const unsigned char *p = d + o + 24;
		o += 24 + il;
		if (o > n || il < 3) break;
		if (dl == 1002) {   /* (H4: a type byte first; 4 = an event) */
			if (p[0] != 4) continue;
			p++, il--;
		} else if (!(fl & 2)) continue;
		int ev = p[0], len = p[1], nr = p[2];
		const unsigned char *b = p + 2;
		if (len + 2 > (int)il) continue;
		char nm[64];
		if ((ev == 0x02 && len >= 1 + 14 * nr) || (ev == 0x22 && len >= 1 + 14 * nr))
			for (int k = 0; k < nr; k++) {   /* (the fields as arrays, one entry per response) */
				int cod_at = ev == 0x02 ? 1 + 9 * nr + 3 * k : 1 + 8 * nr + 3 * k;
				const unsigned char *c = b + cod_at;
				kfound_add(b + 1 + 6 * k, c[0] | c[1] << 8 | c[2] << 16, ev == 0x22 ? (signed char)b[1 + 13 * nr + k] : -127, NULL);
			}
		else if (ev == 0x2F && len >= 15) {
			eir_name(b + 15, len - 15, nm, sizeof(nm));
			kfound_add(b + 1, b[9] | b[10] << 8 | b[11] << 16, (signed char)b[14], nm);
		} else if (ev == 0x07 && len >= 7 && b[0] == 0) {   /* (a remote name, if Bluedroid asked) */
			snprintf(nm, sizeof(nm), "%.*s", len - 7 < 63 ? len - 7 : 63, (const char *)b + 7);
			kfound_add(b + 1, -1, -127, nm);
		}
	}
}
static void kbd_search(void) {
	char c[700];
	logm("bluetooth: looking for keyboards (bt-keyboard.sh: the HCI log on, Bluetooth restarted twice)");
	snprintf(c, sizeof(c), "setsid sh %s/bt-keyboard.sh search < /dev/null > /dev/null 2>&1", kapps_dir);
	unlink(KB_STATEF), unlink(KB_SNOOP);
	run_bg(c);
	ksearch_at = now_ms(), nkfound = 0, kpair[0] = 0, kpin = -1, kresult = -2, kstate[0] = 0;
}
static void kbd_stop(void) {   /* the search's whole process group (its trap puts Bluetooth back) */
	run_bg("F=" KB_PIDF "; [ -f $F ] && kill -TERM -$(cat $F) 2>/dev/null");
}
static void kbd_pair(int i) {
	if (!addr_ok(kfound[i].addr)) return;
	logm("bluetooth: pair keyboard %s (%s)", kfound[i].name[0] ? kfound[i].name : "unnamed", kfound[i].addr);
	char c[900];
	snprintf(c, sizeof(c),
		 "a=%s; S=" KB_PAIRF "; F=" KB_PIDF "; : > $S; [ -f $F ] && kill -TERM -$(cat $F) 2>/dev/null; i=0; "
		 "while [ -f $F ] && [ $i -lt 40 ]; do sleep 1; i=$((i+1)); done; echo ready >> $S; "
		 "(timeout 150 lipc-wait-event -m com.lab126.btfd '*' >> $S 2>/dev/null &); sleep 1; "
		 "lipc-set-prop com.lab126.btfd Bond $a",
		 kfound[i].addr);
	unlink(KB_PAIRF);
	run_bg(c);
	snprintf(kpair, sizeof(kpair), "%s", kfound[i].addr);
	snprintf(kname, sizeof(kname), "%s", kfound[i].name);
	kpair_at = now_ms(), kpin = -1, kready = 0, kresult = -2, asked_at = 0;
}
/* an event line `NAME N "TEXT" "ADDRESS"` (TEXT may be empty) */
static int event_fields(const char *l, const char *name, int *v, char *nm, size_t nn, char *ad, size_t an) {
	size_t k = strlen(name);
	if (strncmp(l, name, k) || l[k] != ' ') return 0;
	char *e;
	*v = (int)strtol(l + k + 1, &e, 10);
	const char *q1 = strchr(e, '"'), *q2 = q1 ? strchr(q1 + 1, '"') : NULL, *q3 = q2 ? strchr(q2 + 1, '"') : NULL,
		   *q4 = q3 ? strchr(q3 + 1, '"') : NULL;
	if (!q4) return 0;
	snprintf(nm, nn, "%.*s", (int)(q2 - q1 - 1), q1 + 1);
	snprintf(ad, an, "%.*s", (int)(q4 - q3 - 1), q3 + 1);
	return 1;
}
static void kbd_read_pair(void) {   /* btfd's events since Pair */
	char b[8192];
	if (read_file(KB_PAIRF, b, sizeof(b)) <= 0) return;
	for (char *sv, *l = strtok_r(b, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		if (!strcmp(l, "ready")) kready = 1;
		int v;
		char nm[64], ad[24];
		if (event_fields(l, "btPairNumericPinToDisplay", &v, nm, sizeof(nm), ad, sizeof(ad)) && !strcasecmp(ad, kpair)) {
			kpin = v;
			if (nm[0]) snprintf(kname, sizeof(kname), "%s", nm);
		}
		if (event_fields(l, "Bond_Result", &v, nm, sizeof(nm), ad, sizeof(ad)) && !strcasecmp(ad, kpair)) {   /* (its name
			may be "": 2026-11-08) */
			if (kresult != v) logm("bluetooth: keyboard %s: Bond_Result %d", kname, v);
			kresult = v;
			if (nm[0]) snprintf(kname, sizeof(kname), "%s", nm);
		}
	}
	if (kresult == -2 && now_ms() - kpair_at > KB_PAIR_MS) kresult = -1;   /* (given up on) */
}
static int kbd_look(void) {
	unsigned h = (unsigned)nkfound * 13 + (unsigned)(kpin + 7) * 101 + (unsigned)(kresult + 3) * 7 + (unsigned)kready * 3 +
		     (unsigned)ksearching() * 5 + (unsigned)hw_keyboard * 11 + (kpair[0] ? 17 : 0);
	for (const char *p = kstate; *p; p++) h = h * 31 + (unsigned char)*p;
	for (int i = 0; i < nkfound; i++) h = h * 17 + (unsigned)(kfound[i].rssi + 200) + (unsigned)kfound[i].name[0];
	return (int)(h & 0x7fffffff);
}

static void bt_leave_scan(void) {
	run_bg("[ -f /tmp/rossini-btscan.pid ] && kill $(cat /tmp/rossini-btscan.pid) 2>/dev/null; rm -f /tmp/rossini-btscan.pid; "
	       "lipc-set-prop com.lab126.btfd DiscoverA2DP 0");
}

/* ---- the screen ------------------------------------------------------------------------------------------------
 * The switch; one line of state; PAIRED DEVICES, each with Connect/Disconnect; NEW HEADPHONES: Pair new headphones
 * (a search), then what it finds, each with Pair. No notes at the foot (the user, 2026-11-07: removed; the status's
 * hint ran into the list) */
enum { HOT_SWITCH = 1, HOT_SCAN, HOT_PAIRDEV, HOT_PK_AUDIO, HOT_PK_KBD, HOT_PK_CANCEL, HOT_KSEARCH, HOT_KDONE,
       HOT_FORGET_YES, HOT_FORGET_NO, HOT_DEV0 = 100, HOT_DISC0 = 200, HOT_KFOUND0 = 300, HOT_FORGET0 = 400 };
#define FORGET_W 64.0   /* a paired row's ✕, right of its Connect / Disconnect */
#define ROW_BTNS (196 + FORGET_W + 24)
/* PAIR A DEVICE: Pair a device → what kind (headphones or a speaker: btfd's discovery; a keyboard: bt-keyboard.sh) */
int bt_keyboards = 1;   /* (rossini.h) 0: Pair a device goes straight to headphones and speakers */
#define SW_Y (HEADER_H + 40)
#define SW_H 96.0
#define ROW_H 112.0
static int shown = -1;   /* the look last drawn */
static int scanning(void) { return scan_at > 0 && now_ms() - scan_at < SCAN_MS; }
static int full_look(void) {
	unsigned h = (unsigned)look() * 7 + (unsigned)nfound * 3 + (unsigned)scanning() + (pairing[0] ? 911u : 0u) +
		     (unsigned)pk * 4099 + (unsigned)(forget_idx + 2) * 37 + (pk == PK_KBD ? (unsigned)kbd_look() : 0u) +
		     (unsigned)(headset_battery() + 2) * 19 + (unsigned)headset_battery_charging() * 53;
	for (int i = 0; i < nfound; i++) {
		for (const char *p = found[i].addr; *p; p++) h = h * 31 + (unsigned char)*p;
		for (const char *p = found[i].name; *p; p++) h = h * 31 + (unsigned char)*p;
	}
	if (pairing[0])
		for (int i = 0; i < ndev; i++)
			if (!strcasecmp(dev[i].addr, pairing)) h = h * 17 + 1 + (unsigned)dev[i].connected;
	return (int)(h & 0x7fffffff);
}
static double section(double y, const char *title, int rule) {
	if (rule) hline(MARGIN, DW - MARGIN, y, 1.5, LIGHT);
	text_box(SEMI, 9, MARGIN, y + 10, DW - 2 * MARGIN, 44, LEFT, DARK, title);
	return y + 60;
}
static double section_x(double y, const char *title, int rule, const char *cancel) {   /* with Cancel / Stop at its right */
	double b = section(y, title, rule);
	if (cancel) small_button(HOT_PK_CANCEL, DW - MARGIN - 150, y + 4, 150, 52, cancel, 0);
	return b;
}
static const char *signal_word(int rssi) { return rssi <= -127 ? "" : rssi >= -60 ? " · strong signal" : rssi >= -75 ? " · good signal" : " · weak signal"; }
static void draw_kbd(double y) {
	double w = DW - 2 * MARGIN;
	if (kpair[0]) {   /* Pair tapped: the passkey, then the result */
		char t[160];
		if (kresult == 0) {
			snprintf(t, sizeof(t), "Paired with %s.", kname[0] ? kname : "the keyboard");
			fit_text(t, sizeof(t), SEMI, 13, w);
			text_box(SEMI, 13, MARGIN, y, w, 56, LEFT, BLACK, t);
			text_wrap(SANS, 11, MARGIN, y + 60, w, 2, 0, LEFT, DARK,
				  hw_keyboard ? "Connected. Try typing in Agent or the Journal." : "Press a key on it to connect.");
			small_button(HOT_KDONE, MARGIN, y + 150, 200, 64, "Done", 1);
		} else if (kresult != -2) {
			text_wrap(SANS, 11, MARGIN, y, w, 3, 0, LEFT, DARK,
				  "It didn't pair: the code may not have been typed in time, or the keyboard left pairing mode.");
			small_button(HOT_KSEARCH, MARGIN, y + 130, 260, 64, "Try again", 0);
		} else if (kpin >= 0) {
			snprintf(t, sizeof(t), "Type this on %s, then press Enter:", kname[0] ? kname : "the keyboard");
			text_wrap(SANS, 12, MARGIN, y, w, 2, 0, LEFT, BLACK, t);
			snprintf(t, sizeof(t), "%06d", kpin);
			round_frame(MARGIN, y + 100, w, 150, 18, 3, BLACK);
			text_box(BOLD, 40, MARGIN, y + 100, w, 150, CENTRE, BLACK, t);
		} else
			text_wrap(SANS, 11, MARGIN, y, w, 2, 0, LEFT, DARK,
				  kready ? "Pairing… the code to type appears here." : "Putting Bluetooth back first (a few seconds)…");
		return;
	}
	int searching = ksearching();
	if (!ksearch_at) {
		text_wrap(SANS, 11, MARGIN, y, w, 5, 0, LEFT, DARK,
			  "Hold the keyboard's Bluetooth (pairing) key until its light blinks fast, then Search. Bluetooth restarts "
			  "twice while it looks (about a minute): headphones drop and come back.");
		small_button(HOT_KSEARCH, MARGIN, y + 190, 200, 64, "Search", 1);
		return;
	}
	const char *st_t = !searching ? (nkfound ? "Found:" : "No keyboard found. Is its light blinking fast?")
			   : !strncmp(kstate, "searching", 9) ? "Looking for keyboards… keep its light blinking."
			   : !strcmp(kstate, "restoring") ? "Putting Bluetooth back…" : "Restarting Bluetooth to look…";
	text_box(SANS, 11, MARGIN, y, w, 48, LEFT, DARK, st_t);
	y += 56;
	for (int i = 0; i < nkfound && y + ROW_H <= DH - 90; i++, y += ROW_H) {
		const BtKbd *k = &kfound[i];
		char nm[64], sub[64];
		snprintf(nm, sizeof(nm), "%s", k->name[0] ? k->name : k->cod & 0x80 ? "Keyboard and mouse" : "Keyboard");
		fit_text(nm, sizeof(nm), SANS, 13, w - 220);
		snprintf(sub, sizeof(sub), "%s%s", k->addr, signal_word(k->rssi));
		text_box(SANS, 13, MARGIN, y + 8, w - 220, 52, LEFT, BLACK, nm);
		text_box(SANS, 10, MARGIN, y + 56, w - 220, 40, LEFT, DARK, sub);
		small_button(HOT_KFOUND0 + i, DW - MARGIN - 196, y + 22, 196, 64, "Pair", 1);
		hline(MARGIN, DW - MARGIN, y + ROW_H - 4, 1, LIGHT);
	}
	if (!searching) small_button(HOT_KSEARCH, MARGIN, y + 8, 260, 64, "Search again", 0);
}
static void bt_draw_main(void);
static void draw_forget(void) {   /* "Forget this device?": a card over the screen */
	const BtDev *d = &dev[forget_idx];
	double x = MARGIN, w = DW - 2 * MARGIN, y = 330, h = 330;
	fill_rect(x - 8, y - 8, w + 16, h + 16, WHITE);
	round_rect(x, y, w, h, 24, WHITE);
	round_frame(x, y, w, h, 24, 3, BLACK);
	text_box(SEMI, 15, x + 36, y + 30, w - 72, 60, LEFT, BLACK, "Forget this device?");
	char nm[64];
	snprintf(nm, sizeof(nm), "%s", d->name[0] ? d->name : d->addr);
	fit_text(nm, sizeof(nm), SANS, 13, w - 72);
	text_box(SANS, 13, x + 36, y + 96, w - 72, 52, LEFT, BLACK, nm);
	text_wrap(SANS, 11, x + 36, y + 152, w - 72, 2, 0, LEFT, DARK, "To use it again, you'll pair it again.");
	double bw = (w - 72 - 24) / 2;
	button(HOT_FORGET_NO, x + 36, y + h - 110, bw, 80, "Cancel", 0);
	button(HOT_FORGET_YES, x + 36 + bw + 24, y + h - 110, bw, 80, "Forget", 1);
}
static void bt_draw(void) {
	bt_draw_main();
	if (forget_idx >= 0 && forget_idx < ndev) draw_forget();
	else forget_idx = -1;
}
static void bt_draw_main(void) {
	shown = full_look();
	clear_screen(WHITE);
	header("Bluetooth", NULL, 0);
	int s = bt_state(), on = s == 1 || s == 2 || s == 3;
	double ix = MARGIN + 44, cy = SW_Y + SW_H / 2;
	tile_dark_begin();   /* (dark mode: as in light, tiles.c) */
	if (s == 2) icon_tile(ix, cy, 80), icon_bluetooth(ix, cy, 80 * 0.78, WHITE);
	else round_frame(ix - 40, cy - 40, 80, 80, 80 * 0.24, 3, on ? BLACK : GRAY), icon_bluetooth(ix, cy, 80 * 0.78, on ? BLACK : GRAY);
	tile_dark_end(ix, cy, 80, s != 2);
	text_box(SEMI, 16, ix + 64, SW_Y, 360, SW_H, LEFT, BLACK, "Bluetooth");
	switch_pill(DW - MARGIN - SWITCH_W, cy - 30, on, s >= 3 || s < 0 ? GRAY : BLACK);
	hot_shape(HOT_SWITCH, MARGIN - 12, SW_Y, DW - 2 * MARGIN + 24, SW_H, DW - MARGIN - SWITCH_W, cy - 30, SWITCH_W, SWITCH_H, SWITCH_H / 2);   /* (the row taps; the switch inverts) */
	char t[128];
	if (ksearching()) snprintf(t, sizeof(t), "Looking for keyboards (Bluetooth restarts)");
	else if (s < 0) snprintf(t, sizeof(t), "Asking…");
	else if (s == 3) snprintf(t, sizeof(t), "Turning on…");
	else if (s == 4) snprintf(t, sizeof(t), "Turning off…");
	else if (s == 2) {
		int hb = headset_battery(), hc = headset_battery_charging();
		if (hb >= 0) snprintf(t, sizeof(t), "Connected to %s \xc2\xb7 %d%%%s", cname[0] ? cname : "headphones", hb, hc ? " charging" : "");
		else snprintf(t, sizeof(t), "Connected to %s", cname[0] ? cname : "headphones");
	}
	else if (s == 1) snprintf(t, sizeof(t), "On · not connected");
	else snprintf(t, sizeof(t), "Off");
	fit_text(t, sizeof(t), SANS, 12, DW - 2 * MARGIN);
	text_box(SANS, 12, MARGIN, SW_Y + SW_H + 16, DW - 2 * MARGIN, 48, LEFT, s == 2 ? BLACK : DARK, t);
	double sec_y = SW_Y + SW_H + 84;
	/* Pairing takes over below the status line so PAIRED DEVICES never pushes discovered devices or keyboard pairing
	 * off the bottom of the screen (4+ paired devices previously left 0 rows for NEW HEADPHONES, 2026-12-10). */
	if (pk != PK_NONE && (s == 1 || s == 2 || pk == PK_KBD)) {
		if (pk == PK_CHOOSE) {
			double y = section_x(sec_y, "PAIR A DEVICE", 1, "Cancel");
			text_box(SANS, 12, MARGIN, y, DW - 2 * MARGIN, 52, LEFT, DARK, "What are you pairing?");
			button(HOT_PK_AUDIO, MARGIN, y + 64, DW - 2 * MARGIN, 84, "Headphones or speaker", 0);
			button(HOT_PK_KBD, MARGIN, y + 164, DW - 2 * MARGIN, 84, "Keyboard", 0);
			return;
		}
		if (pk == PK_KBD) {
			int busy_k = ksearching() || (kpair[0] && kresult == -2);
			double y = section_x(sec_y, "NEW KEYBOARD", 1, ksearching() ? "Stop" : busy_k ? NULL : "Cancel");
			draw_kbd(y);
			return;
		}
		double y = section_x(sec_y, "NEW HEADPHONES", 1, pairing[0] ? NULL : "Cancel");
		if (pairing[0]) {
			int paired_now = 0;
			for (int i = 0; i < ndev; i++)
				if (!strcasecmp(dev[i].addr, pairing)) { paired_now = 1; break; }
			char msg[160];
			snprintf(msg, sizeof(msg), paired_now ? "Paired with %s. Connecting…" : "Pairing with %s…",
				 pairing_name[0] ? pairing_name : pairing);
			fit_text(msg, sizeof(msg), SEMI, 13, DW - 2 * MARGIN);
			text_box(SEMI, 13, MARGIN, y + 8, DW - 2 * MARGIN, 56, LEFT, BLACK, msg);
			text_wrap(SANS, 11, MARGIN, y + 68, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
				  paired_now ? "Finishing the audio connection…" : "Keep the headphones in pairing mode.");
			return;
		}
		if (scanning()) {
			text_wrap(SANS, 11, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
				  "Searching… Put the headphones in pairing mode (often: hold the power button until a light flashes).");
			y += 128;
		} else {
			small_button(HOT_SCAN, MARGIN, y, 330, 64, scan_at > 0 ? "Search again" : "Pair new headphones", 0);
			if (scan_at > 0 && !nfound)
				text_box(SANS, 10, MARGIN + 350, y, DW - 2 * MARGIN - 350, 64, LEFT, DARK, "None found");
			y += 88;
		}
		for (int i = 0; i < nfound && y + ROW_H <= DH - 10; i++, y += ROW_H) {
			const BtDev *d = &found[i];
			char nm[64];
			snprintf(nm, sizeof(nm), "%s", d->name[0] ? d->name : d->addr);
			fit_text(nm, sizeof(nm), SANS, 13, DW - 2 * MARGIN - 220);
			text_box(SANS, 13, MARGIN, y + 8, DW - 2 * MARGIN - 220, 52, LEFT, BLACK, nm);
			text_box(SANS, 10, MARGIN, y + 56, DW - 2 * MARGIN - 220, 40, LEFT, DARK, "Not paired");
			small_button(HOT_DISC0 + i, DW - MARGIN - 196, y + 22, 196, 64, "Pair", 1);
			hline(MARGIN, DW - MARGIN, y + ROW_H - 4, 1, LIGHT);
		}
		return;
	}
	double y = section(sec_y, "PAIRED DEVICES", 1);
	if (ndev <= 0) text_box(SANS, 12, MARGIN, y, DW - 2 * MARGIN, 56, LEFT, GRAY, on ? "None paired yet" : "Turn Bluetooth on to see them"), y += 72;
	/* the rows: up to six fit (shorter rows), above "Pair a device" */
	double below = 156, rh = ROW_H;
	if (ndev > 0 && y + ndev * rh > DH - below) rh = (DH - below - y) / ndev;
	if (rh < 82) rh = 82;
	for (int i = 0; i < ndev && y + rh <= DH - below + 0.5; i++, y += rh) {
		const BtDev *d = &dev[i];
		int mine = acting[0] && !strcmp(acting, d->addr), kbd = dev_keyboard(d), audio = !kbd && ((d->cod >> 8) & 0x1f) == 4;
		char sub[64];
		if (!mine && d->connected && !kbd && headset_battery() >= 0)
			snprintf(sub, sizeof(sub), "%sConnected \xc2\xb7 %d%%%s", audio ? "Headphones \xc2\xb7 " : "",
				 headset_battery(), headset_battery_charging() ? " charging" : "");
		else
			snprintf(sub, sizeof(sub), "%s%s", kbd ? "Keyboard \xc2\xb7 " : audio ? "Headphones \xc2\xb7 " : "",
				 mine ? (acting_conn ? (kbd ? "Connecting\xe2\x80\xa6 press a key on it" : "Connecting\xe2\x80\xa6") : "Disconnecting\xe2\x80\xa6")
				 : d->connected ? "Connected" : "Not connected");
		char nm[64];
		double tw = DW - 2 * MARGIN - ROW_BTNS;
		snprintf(nm, sizeof(nm), "%s", d->name[0] ? d->name : d->addr);
		fit_text(nm, sizeof(nm), SANS, 13, tw);
		fit_text(sub, sizeof(sub), SANS, 10, tw);
		double sh = ROW_H - rh;   /* (a shorter row: the two lines closer, and up) */
		text_box(SANS, 13, MARGIN, y + 8 - sh / 3, tw, 52, LEFT, BLACK, nm);
		text_box(SANS, 10, MARGIN, y + 56 - sh / 2, tw, 40, LEFT, d->connected ? BLACK : DARK, sub);
		if (s == 1 || s == 2) {
			small_button(HOT_DEV0 + i, DW - MARGIN - FORGET_W - 196, y + (rh - 68) / 2, 196, 64, d->connected ? "Disconnect" : "Connect",
				     !d->connected && !mine);
			double cx = DW - MARGIN - FORGET_W / 2 + 6, cy = y + rh / 2 - 2, r = 11;   /* ✕: Forget this device? */
			line(cx - r, cy - r, cx + r, cy + r, 3.5, DARK);
			line(cx - r, cy + r, cx + r, cy - r, 3.5, DARK);
			hot(HOT_FORGET0 + i, cx - 36, cy - 36, 72, 72, 36);
		}
		hline(MARGIN, DW - MARGIN, y + rh - 4, 1, LIGHT);
	}
	if (!(s == 1 || s == 2)) return;
	y = section(y + 24, "PAIR A DEVICE", ndev <= 0);
	small_button(HOT_PAIRDEV, MARGIN, y, 330, 64, "Pair a device", 0);
}
static void bt_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { return_at = 0; pop(); return; }
	if (e->type != EV_TAP) return;
	int s = bt_state(), on = s == 1 || s == 2;
	if (forget_idx >= 0) {   /* the card: Forget, or anything else closes it */
		if (e->hot == HOT_FORGET_YES && forget_idx < ndev && on) bt_forget(forget_idx);
		forget_idx = -1;
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_PAIRDEV && on && !bt_keyboards) { pk = PK_AUDIO; bt_scan(); redraw(RD_FAST); return; }
	if (e->hot == HOT_PAIRDEV && on) { pk = PK_CHOOSE; redraw(RD_FAST); return; }
	if (e->hot == HOT_PK_AUDIO && on) { pk = PK_AUDIO; bt_scan(); redraw(RD_FAST); return; }
	if (e->hot == HOT_PK_KBD && on) { pk = PK_KBD, ksearch_at = 0, nkfound = 0, kpair[0] = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_PK_CANCEL) {
		if (ksearching()) { kbd_stop(); return; }   /* (Stop: the search ends; Cancel shows once Bluetooth is back) */
		if (scanning()) bt_leave_scan();
		pk = PK_NONE, scan_at = 0, nfound = 0, kpair[0] = 0;
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_KSEARCH && on && !ksearching()) { kbd_search(); redraw(RD_FAST); return; }
	if (e->hot >= HOT_KFOUND0 && e->hot < HOT_KFOUND0 + nkfound && !kpair[0]) { kbd_pair(e->hot - HOT_KFOUND0); redraw(RD_FAST); return; }
	if (e->hot == HOT_KDONE) { pk = PK_NONE, kpair[0] = 0; redraw(RD_FAST); return; }
	if (e->hot >= HOT_FORGET0 && e->hot < HOT_FORGET0 + ndev && on) { forget_idx = e->hot - HOT_FORGET0; redraw(RD_FAST); return; }
	if (e->hot == HOT_SWITCH && s >= 0 && s < 3) {
		if (s != 0) {
			if (scanning()) bt_leave_scan();
			pk = PK_NONE, scan_at = 0, nfound = 0, pairing[0] = 0, pairing_name[0] = 0;
		}
		bt_switch(s == 0), redraw(RD_FAST);
	}
	else if (e->hot == HOT_SCAN && (s == 1 || s == 2) && !scanning()) bt_scan(), redraw(RD_FAST);
	else if (e->hot >= HOT_DEV0 && e->hot < HOT_DEV0 + ndev && !acting[0] && (s == 1 || s == 2))
		bt_connect(e->hot - HOT_DEV0, !dev[e->hot - HOT_DEV0].connected), redraw(RD_FAST);
	else if (e->hot >= HOT_DISC0 && e->hot < HOT_DISC0 + nfound && !pairing[0] && (s == 1 || s == 2))
		bt_pair(e->hot - HOT_DISC0), redraw(RD_FAST);
}
static void bt_screen_tick(void) {
	bt_tick(2000);
	if (pk == PK_KBD) {
		if (read_file(KB_STATEF, kstate, sizeof(kstate)) > 0) kstate[strcspn(kstate, "\n")] = 0;
		if (ksearch_at > 0 && !kpair[0]) kbd_read_log();
		if (kpair[0]) kbd_read_pair();
	}
	if (return_at > 0 && top() == &bluetooth_screen && answered_at > return_at && st == 2) {   /* (Listen's: they're on) */
		logm("bluetooth: connected: back to Listen");
		return_at = 0;
		pop();
		return;
	}
	if (full_look() != shown && !redraw_pending()) redraw(RD_FAST);
}
static void bt_enter(void) {
	asked_at = 0;
	pk = PK_NONE;
	if (exists(KB_CONF_COPY) && !ksearching()) {   /* (a keyboard search cut off: Bluetooth's settings put back) */
		char c[600];
		logm("bluetooth: a keyboard search's copy of bt_stack.conf is still there: restoring it");
		snprintf(c, sizeof(c), "setsid sh %s/bt-keyboard.sh restore < /dev/null > /dev/null 2>&1", kapps_dir);
		run_bg(c);
	}
	bt_tick(0);
}
static void bt_leave(void) {   /* (a search still on: its rounds and the discovery stopped; a keyboard search ended) */
	if (scanning()) bt_leave_scan();
	if (ksearching()) kbd_stop();
	scan_at = 0, nfound = 0, pk = PK_NONE, nkfound = 0, kpair[0] = 0, pairing[0] = 0, pairing_name[0] = 0, forget_idx = -1;
}
Screen bluetooth_screen = {.name = "bluetooth", .enter = bt_enter, .leave = bt_leave, .draw = bt_draw, .event = bt_event,
			   .tick = bt_screen_tick};
