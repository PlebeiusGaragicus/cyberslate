/*
 * app_bluetooth.c — Bluetooth: radio toggle, connection status, paired device management, and pairing for audio
 * devices (btfd discovery) and keyboards (bt-keyboard.sh), without leaving for Amazon's Settings. Status bar / Today
 * reads bt_state, bt_name, and icon_bluetooth.
 *
 * All audio control goes through acsbtfd's LIPC (com.lab126.btfd):
 *   BTstate (r Int)            0 off, 1 on (not connected), 2 connected
 *   BTconnectedDevName (r Str) connected device name
 *   ListPaired (Has)           bd_name, bd_address, is_connected per device; EMPTY while Bluetooth is off, so the
 *                              last list seen is cached in CYBERSLATE_HOME/cache/bt-paired ("ADDRESS NAME" lines)
 *   BTenable (w Str)           "1:6" on, "0:6" off (6 is the flag Amazon's Settings sends); works in airplane mode,
 *                              and the last-connected headphones reconnect automatically if powered on (~3 s)
 *   Connect / Disconnect (w Str) device address (~1.5 s)
 *   DiscoverA2DP (w Int)       1 starts one discovery round (~10 s; BtService:SetBtDiscover), 0 stops it.
 *                              Never use triggerBTscan: it launches Amazon's VoiceView pairing wizard (BTCH), a
 *                              pillow dialog over our window that retries every 10 s for ~5 min (ignoring its 3-try
 *                              limit)
 *   ListDiscovered (Has)       discovered devices: bd_name, bd_address, is_connected, is_paired
 *   Bond (w Str)               device address; PairUserConfirmation (w Int) 1 accepts a pairing request
 * Polled in one background shell (spawn): every 2 s on this screen, every 1 s while an action or scan is in flight
 * (status bar polls slower when bt_events is set). BT_POLL overrides the poll command for tests.
 *
 * Pairing new headphones runs three discovery rounds (~35 s) and lists unpaired devices; Pair runs PAIR_CMD (stop
 * scan, Bond, accept confirmation, auto-connect or Connect) in one background shell.
 * Listen's No-headphones card (Reader) uses bt_listen_open (auto-closes once headphones connect), bt_last_name, and
 * bt_connect_last (turns Bluetooth on if off, then connects the last-used headphones).
 */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "abook.h"
#include "cfg.h"
#include "icons.h"
#include "cyberslate.h"

/* Boondocking: a tent, its door open (Control Center tile icon) */
void icon_tent(double cx, double cy, double s, int g) {
	double w = s * 0.62, h = s * 0.48, t = s * 0.07, x0 = cx - w / 2, yb = cy + h / 2, yt = cy - h / 2;
	line(x0, yb, cx, yt, t, g), line(cx, yt, x0 + w, yb, t, g), line(x0 - t, yb, x0 + w + t, yb, t, g);
	line(cx, yt + h * 0.35, cx - w * 0.14, yb, t * 0.8, g), line(cx, yt + h * 0.35, cx + w * 0.14, yb, t * 0.8, g);
}
static int bt_idle_on(void) {
	char p[600];
	cfg_path(p, sizeof(p), "radio.conf");
	return cfg_int(p, "bt_idle_min", 15) > 0;
}
static int bt_sounding(void) { return ab_state() == 1 || reader_listen_state() == 1 || pinknoise_playing(); }
static double ne_armed;   /* No emissions tapped once while audio plays: second tap within 4 s */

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
typedef struct { char addr[20], name[64]; int connected, cod, hid, slot, pin_slot, batt, chg; } BtDev;
static int st = -1;           /* BTstate; -1 not known yet */
static char cname[64];        /* BTconnectedDevName */
static BtDev dev[MAXDEV];
static int ndev = -1;         /* -1: not read yet (the cache, then btfd/btd) */
static BtDev found[MAXDEV];   /* found by a search, not paired */
static int nfound;
static BtdSlot btd_sl[2];     /* cyberslate-btd live slot #1 and #2 state */
static int btd_route = 3;     /* 1=slot1, 2=slot2, 3=both */
static int btd_sco = 0;       /* active SCO mic slot (0/1/2) */
static int btd_nconn = 0;     /* connected audio headsets */
static int btd_pin = -1;      /* active SSP keyboard passkey (-1 none) */
static int use_btd(void) { return !getenv("BT_POLL") && btd_active(); }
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
static void last_path(char *p, size_t n) { snprintf(p, n, "%s/cache/bt-last", cs_home); }

static void cache_path(char *p, size_t n) { snprintf(p, n, "%s/cache/bt-paired", cs_home); }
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
	snprintf(p, sizeof(p), "%s/cache", cs_home);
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
	unsigned h = (unsigned)(st + 2) * 7 + (unsigned)(want + 2) * 131 + (acting[0] ? 977 : 0) +
		     (unsigned)btd_route * 29 + (unsigned)btd_nconn * 43 + (unsigned)btd_sco * 17 +
		     (unsigned)(btd_pin + 2) * 19;
	for (const char *p = cname; *p; p++) h = h * 31 + (unsigned char)*p;
	for (int i = 0; i < ndev; i++) {
		h = h * 17 + (unsigned)dev[i].connected + (unsigned)dev[i].slot * 5 + (unsigned)dev[i].pin_slot * 11 +
		    (unsigned)(dev[i].batt + 2) * 3;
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
	if (nn || empty_on >= 2) {   /* keep cache while off; two consecutive empty polls while on clears the cache
				      * (e.g. after forgetting the last device) */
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
static void btd_refresh(void) {
	char d[4096];
	if (btd_dump(d, sizeof(d)) != 0) return;
	BtDev nd[MAXDEV], fd[MAXDEV];
	int nn = 0, nf = 0, s = -1, route = 3, sco = 0, pin_code = -1;
	BtdSlot sl[2];
	memset(sl, 0, sizeof(sl));
	sl[0].vol = sl[0].batt = -1;
	sl[1].vol = sl[1].batt = -1;

	for (char *sv, *l = strtok_r(d, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		if (l[0] == 'S' && l[1] == ' ') s = atoi(l + 2);
		else if (l[0] == 'D' && l[1] == ' ') route = !strcmp(l + 2, "1") ? 1 : !strcmp(l + 2, "2") ? 2 : 3;
		else if (l[0] == 'M' && l[1] == ' ') sco = atoi(l + 2);
		else if (l[0] == 'K' && l[1] == ' ') {
			char pa[24] = "";
			int pv = -1;
			if (sscanf(l + 2, "%23s %d", pa, &pv) == 2 && (!pairing[0] || !strcasecmp(pa, pairing))) pin_code = pv;
		} else if (l[0] == 'L' && l[1] == ' ') {
			int sid = 0, conn = 0, a2dp = 0, hfp = 0, vol = -1, batt = -1, chg = 0, off = 0;
			char addr[24] = "", pin[24] = "";
			if (sscanf(l + 2, "%d %23s %d %d %d %d %d %d %23s %n",
				   &sid, addr, &conn, &a2dp, &hfp, &vol, &batt, &chg, pin, &off) >= 9 &&
			    (sid == 1 || sid == 2)) {
				BtdSlot *sp = &sl[sid - 1];
				sp->connected = conn > 0;
				sp->a2dp = a2dp > 0;
				sp->hfp = hfp > 0;
				sp->vol = vol;
				sp->batt = batt;
				sp->chg = chg > 0;
				if (strcmp(addr, "-") != 0) snprintf(sp->addr, sizeof(sp->addr), "%s", addr);
				if (strcmp(pin, "-") != 0) snprintf(sp->pin, sizeof(sp->pin), "%s", pin);
				if (off > 0 && strcmp(l + 2 + off, "-") != 0)
					snprintf(sp->name, sizeof(sp->name), "%s", l + 2 + off);
			}
		} else if (l[0] == 'P' && l[1] == ' ' && nn < MAXDEV) {
			char addr[24] = "";
			unsigned cod = 0;
			int conn = 0, sid = 0, hid = 0, off = 0;
			if (sscanf(l + 2, "%23s %d %d %x %d %n", addr, &conn, &sid, &cod, &hid, &off) >= 5 && addr_ok(addr)) {
				BtDev *p = &nd[nn++];
				memset(p, 0, sizeof(*p));
				snprintf(p->addr, sizeof(p->addr), "%s", addr);
				p->connected = conn > 0;
				p->slot = (sid == 1 || sid == 2) ? sid : 0;
				p->cod = (int)cod;
				p->hid = hid > 0;
				p->batt = -1;
				if (off > 0 && strcmp(l + 2 + off, "-") != 0)
					snprintf(p->name, sizeof(p->name), "%s", l + 2 + off);
			}
		} else if (l[0] == 'F' && l[1] == ' ' && nf < MAXDEV) {
			char addr[24] = "";
			int rssi = -127, off = 0;
			unsigned cod = 0;
			if (sscanf(l + 2, "%23s %d %x %n", addr, &rssi, &cod, &off) >= 3 && addr_ok(addr)) {
				int known = 0;
				for (int k = 0; k < nn; k++) if (!strcasecmp(nd[k].addr, addr)) { known = 1; break; }
				if (!known) {
					BtDev *f = &fd[nf++];
					memset(f, 0, sizeof(*f));
					snprintf(f->addr, sizeof(f->addr), "%s", addr);
					f->cod = (int)cod;
					f->batt = -1;
					if (off > 0 && strcmp(l + 2 + off, "-") != 0)
						snprintf(f->name, sizeof(f->name), "%s", l + 2 + off);
				}
			}
		}
	}
	if (s < 0) return;

	memcpy(btd_sl, sl, sizeof(sl));
	btd_route = route;
	btd_sco = sco;
	btd_pin = pin_code;
	btd_nconn = (sl[0].connected ? 1 : 0) + (sl[1].connected ? 1 : 0);

	/* Attach per-slot pin, battery, and charging to paired device rows */
	for (int i = 0; i < nn; i++) {
		for (int k = 0; k < 2; k++) {
			if (sl[k].pin[0] && !strcasecmp(sl[k].pin, nd[i].addr)) nd[i].pin_slot = k + 1;
			if (sl[k].connected && sl[k].addr[0] && !strcasecmp(sl[k].addr, nd[i].addr)) {
				nd[i].slot = k + 1;
				nd[i].batt = sl[k].batt;
				nd[i].chg = sl[k].chg;
			}
		}
	}

	if (btd_nconn >= 2)
		snprintf(cname, sizeof(cname), "%s + %s", sl[0].name[0] ? sl[0].name : "#1", sl[1].name[0] ? sl[1].name : "#2");
	else if (sl[0].connected)
		snprintf(cname, sizeof(cname), "%s", sl[0].name[0] ? sl[0].name : sl[0].addr);
	else if (sl[1].connected)
		snprintf(cname, sizeof(cname), "%s", sl[1].name[0] ? sl[1].name : sl[1].addr);
	else
		cname[0] = 0;

	st = s;
	answered_at = now_ms();
	nfound = nf;
	if (nf > 0) memcpy(found, fd, sizeof(BtDev) * (size_t)nf);
	int same = nn == ndev;
	for (int i = 0; same && i < nn; i++) same = !strcmp(nd[i].addr, dev[i].addr) && !strcmp(nd[i].name, dev[i].name);
	memcpy(dev, nd, sizeof(BtDev) * (size_t)nn);
	ndev = nn;
	if (!same) cache_save();

	for (int i = 0; i < nn; i++)
		if (nd[i].connected && !nd[i].hid && addr_ok(nd[i].addr)) {
			char p[600], b[32] = "";
			last_path(p, sizeof(p));
			read_file(p, b, sizeof(b));
			b[strcspn(b, "\n")] = 0;
			if (strcmp(b, nd[i].addr)) snprintf(b, sizeof(b), "%s\n", nd[i].addr), write_file(p, b);
			break;
		}

	if (want >= 0 && ((want == 1) == (st > 0) || now_ms() - want_at > WAIT_MS)) want = -1;
	if (pairing[0]) {
		int paired_now = 0, conn_now = 0;
		for (int i = 0; i < ndev; i++)
			if (!strcasecmp(dev[i].addr, pairing)) { paired_now = 1; conn_now = dev[i].connected; break; }
		if (conn_now || now_ms() - pairing_at > PAIR_MS) {
			pairing[0] = 0, pairing_name[0] = 0;
			if (paired_now) pk = PK_NONE, scan_at = 0, nfound = 0;
		}
	}
	if (acting[0]) {
		int done = now_ms() - acting_at > WAIT_MS;
		for (int i = 0; i < ndev; i++)
			if (!strcasecmp(dev[i].addr, acting) && dev[i].connected == acting_conn) done = 1;
		if (done) acting[0] = 0;
	}
}
void bt_tick(int every_ms) {   /* ask btd/btfd if it's time (every second while something tapped is under way) */
	if (ndev < 0) cache_load();
	if (use_btd()) {
		int scanning = scan_at > 0 && now_ms() - scan_at < SCAN_MS + 5000;
		if (want >= 0 || acting[0] || pairing[0] || scanning) every_ms = 500;
		if (now_ms() - asked_at < every_ms - 100) return;
		asked_at = now_ms();
		btd_refresh();
		return;
	}
	if (busy) return;
	int scanning = scan_at > 0 && now_ms() - scan_at < SCAN_MS + 5000;
	if (want >= 0 || acting[0] || pairing[0] || scanning || kpair[0]) every_ms = 1000;
	if (now_ms() - asked_at < every_ms - 100) return;
	busy = 1, asked_at = now_ms();
	spawn(env_or("BT_POLL", scanning || pairing[0] ? POLL_SCAN : POLL_DEFAULT), got, NULL);
}
/* Called on btfd's BTstateChanged event from main.c's radio watcher: updates state immediately and triggers a full
 * poll on the next tick (with bt_events set, the status bar polls every 30 s instead of every 3 s). */
int bt_events;
void bt_changed(int v) {
	if (v >= 0 && v <= 2 && v != st) logm("bluetooth: btfd says %s (it was %d)", v == 2 ? "connected" : v == 1 ? "on" : "off", st);
	int was = st;
	if (v >= 0 && v <= 2) {
		st = v;
		if (want >= 0 && (want == 1) == (st > 0)) want = -1;
	}
	asked_at = 0;
	if (was > 0 && st == 0) headset_event(1);   /* (Bluetooth off: the headset is gone with it, says no event of its own) */
}
int bt_state(void) { return want == 1 && st < 1 ? 3 : want == 0 && st > 0 ? 4 : st; }   /* 3 turning on, 4 turning off */
int bt_connected_count(void) {
	if (getenv("CYBERSLATE_HEADSET2") && getenv("CYBERSLATE_HEADSET2")[0]) return 2;
	if (use_btd()) return btd_nconn;
	int n = 0;
	for (int i = 0; i < ndev; i++) if (dev[i].connected && !dev[i].hid) n++;
	return n;
}
const char *bt_name(void) { return st == 2 ? cname : ""; }
int bt_look(void) { return look(); }
/* Connect $a (an address; $P is btfd) in a shell. Bonding connects A2DP via Bluedroid's connect_all_profiles; sending
 * Connect on top fails immediately with "No Profiles To Connect" (btfd error 14), leaving the A2DP link up while btfd
 * reports BTstate 1 and rejects all subsequent Connects. When that error appears in syslog, Disconnect then Connect. */
#define CONNECT_SH \
	"M=/var/log/messages; n=$(grep -c 'No Profiles To Connect' $M 2>/dev/null); lipc-set-prop $P Connect $a; echo 'Connect sent'; sleep 2; " \
	"if [ \"$(grep -c 'No Profiles To Connect' $M 2>/dev/null)\" -gt \"${n:-0}\" ] 2>/dev/null; then " \
	"echo 'btfd: No Profiles To Connect: Disconnect, then Connect again'; " \
	"lipc-set-prop $P Disconnect $a; sleep 3; lipc-set-prop $P Connect $a; fi;"
/* Wrap Connect with diagnostics logged via bt_said ("bluetooth: connect NAME: …"): record initial BTstate and syslog
 * line count, wait up to 10 s for BTstate 2, and on failure append recent Bluetooth daemon error lines from syslog
 * since the attempt started. */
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
	if (use_btd()) {
		char cmd[64];
		btd_cmd("on", NULL, 0);
		snprintf(cmd, sizeof(cmd), "connect %s", a);
		btd_cmd(cmd, NULL, 0);
		asked_at = 0;
		return;
	}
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
	if (use_btd()) btd_cmd(on ? "on" : "off", NULL, 0);
	else lipc_set_str_bg("com.lab126.btfd", "BTenable", on ? "1:6" : "0:6");
	want = on, want_at = now_ms(), asked_at = 0;
}
void bt_set(int on) { bt_switch(on); }
static void bt_scan(void) {   /* three rounds of discovery (each ~10 s) */
	logm("bluetooth: searching");
	if (use_btd()) btd_cmd("scan 15", NULL, 0);
	else run_bg("echo $$ > /tmp/cyberslate/btscan.pid; for i in 1 2 3; do lipc-set-prop com.lab126.btfd DiscoverA2DP 1; sleep 12; done; "
		    "rm -f /tmp/cyberslate/btscan.pid");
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
	"if [ -f /tmp/cyberslate/btscan.pid ]; then kill $(cat /tmp/cyberslate/btscan.pid) 2>/dev/null; rm -f /tmp/cyberslate/btscan.pid; " \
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
	if (use_btd()) {
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "pair %s", found[i].addr);
		btd_cmd(cmd, NULL, 0);
	} else {
		char c[2800];
		snprintf(c, sizeof(c), PAIR_CMD, found[i].addr);
		snprintf(pair_said_name, sizeof(pair_said_name), "%s", nm);
		if (spawn(c, pair_said, NULL) < 0) logm("bluetooth: pair %s: not started", nm);
	}
	snprintf(pairing, sizeof(pairing), "%s", found[i].addr);
	snprintf(pairing_name, sizeof(pairing_name), "%s", nm);
	scan_at = 0, pairing_at = now_ms(), asked_at = 0;
}
static int is_keyboard(int cod) { return ((cod >> 8) & 0x1f) == 5 && (cod & 0x40); }   /* (Peripheral, keyboard bit) */
static int dev_keyboard(const BtDev *d) { return is_keyboard(d->cod) || d->hid; }
static void bt_connect(int i, int conn) {
	logm("bluetooth: %s %s", conn ? "connect" : "disconnect", dev[i].name);
	if (use_btd() && addr_ok(dev[i].addr)) {
		char cmd[64];
		if (conn && dev[i].pin_slot > 0) snprintf(cmd, sizeof(cmd), "connect %s %d", dev[i].addr, dev[i].pin_slot);
		else snprintf(cmd, sizeof(cmd), "%s %s", conn ? "connect" : "disconnect", dev[i].addr);
		btd_cmd(cmd, NULL, 0);
	} else if (dev_keyboard(&dev[i]) && addr_ok(dev[i].addr)) {   /* (btfd's are A2DP only: cyberslate-bt asks btmanagerd's HID host) */
		char c[700];
		snprintf(c, sizeof(c), "%s/bin/cyberslate-bt hid-%s %s > /dev/null 2>> %s/logs/bt-keyboard.txt", cs_dir,
			 conn ? "connect" : "disconnect", dev[i].addr, cs_home);
		run_bg(c);
	} else if (conn && addr_ok(dev[i].addr)) {
		char c[2000];
		snprintf(c, sizeof(c), "a=%s; P=com.lab126.btfd; " WATCH_START_SH CONNECT_SH " " WATCH_END_SH, dev[i].addr);
		connect_watched(dev[i].name[0] ? dev[i].name : dev[i].addr, c);
	} else
		lipc_set_str_bg("com.lab126.btfd", "Disconnect", dev[i].addr);
	snprintf(acting, sizeof(acting), "%s", dev[i].addr);
	acting_conn = conn, acting_at = now_ms(), asked_at = 0;
}
static int forget_idx = -1;   /* the ✕ tapped on this paired device: "Forget this device?" is up */
static void bt_forget(int i) {
	logm("bluetooth: forget %s (%s)", dev[i].name, dev[i].addr);
	if (use_btd() && addr_ok(dev[i].addr)) {
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "forget %s", dev[i].addr);
		btd_cmd(cmd, NULL, 0);
	} else {
		lipc_set_str_bg("com.lab126.btfd", "Unbond", dev[i].addr);
	}
	memmove(&dev[i], &dev[i + 1], sizeof(BtDev) * (size_t)(ndev - i - 1)), ndev--;   /* (gone from ours now, and from the
		cache: btfd's list says so too at the next poll; while it's off, the cache was all that kept it) */
	cache_save();
	asked_at = 0;
}

/* ---- keyboards ---------------------------------------------------------------------------------------------------
 * btfd's discovery never lists HID devices (Amazon's Bluedroid filters to audio only), so bt-keyboard.sh enables
 * Bluedroid's HCI snoop log (restarting Bluetooth twice) and this code parses it as it grows for inquiry results
 * (0x02, 0x22 with RSSI, 0x2F with EIR name) with class Peripheral + keyboard bit. Pair kills the search process group
 * (disabling the log and restoring Bluetooth), then runs Bond and watches btfd events in KB_PAIRF for
 * btPairNumericPinToDisplay (passkey to type on the keyboard + Enter) and Bond_Result. btmanagerd auto-connects the
 * keyboard once bonded (hwkbd.c claims its input device). */
#define KB_SNOOP run_path("bt.snoop")
#define KB_PIDF run_path("btkbd.pid")
#define KB_STATEF run_path("btkbd.state")
#define KB_PAIRF run_path("btpair.txt")
#define KB_CONF_COPY "/var/local/zbluetooth/bt_stack.conf.cyberslate"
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
	snprintf(c, sizeof(c), "setsid sh %s/bt-keyboard.sh search < /dev/null > /dev/null 2>&1", cs_dir);
	unlink(KB_STATEF), unlink(KB_SNOOP);
	run_bg(c);
	ksearch_at = now_ms(), nkfound = 0, kpair[0] = 0, kpin = -1, kresult = -2, kstate[0] = 0;
}
static void kbd_stop(void) {   /* the search's whole process group (its trap puts Bluetooth back) */
	char c[420];
	snprintf(c, sizeof(c), "F='%s'; [ -f \"$F\" ] && kill -TERM -$(cat \"$F\") 2>/dev/null", KB_PIDF);
	run_bg(c);
}
static void kbd_pair(int i) {
	if (!addr_ok(kfound[i].addr)) return;
	logm("bluetooth: pair keyboard %s (%s)", kfound[i].name[0] ? kfound[i].name : "unnamed", kfound[i].addr);
	char c[1100];
	snprintf(c, sizeof(c),
		 "a=%s; S='%s'; F='%s'; : > \"$S\"; [ -f \"$F\" ] && kill -TERM -$(cat \"$F\") 2>/dev/null; i=0; "
		 "while [ -f \"$F\" ] && [ $i -lt 40 ]; do sleep 1; i=$((i+1)); done; echo ready >> \"$S\"; "
		 "(timeout 150 lipc-wait-event -m com.lab126.btfd '*' >> \"$S\" 2>/dev/null &); sleep 1; "
		 "lipc-set-prop com.lab126.btfd Bond $a",
		 kfound[i].addr, KB_PAIRF, KB_PIDF);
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
		if (event_fields(l, "Bond_Result", &v, nm, sizeof(nm), ad, sizeof(ad)) && !strcasecmp(ad, kpair)) {   /* name
			may be empty */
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
	if (use_btd()) { btd_cmd("scan-stop", NULL, 0); return; }
	run_bg("[ -f /tmp/cyberslate/btscan.pid ] && kill $(cat /tmp/cyberslate/btscan.pid) 2>/dev/null; rm -f /tmp/cyberslate/btscan.pid; "
	       "lipc-set-prop com.lab126.btfd DiscoverA2DP 0");
}

/* ---- the screen ------------------------------------------------------------------------------------------------
 * Compact top status card with radio switch, optional dual-headset Audio route/Swap bar when 2 headsets are connected,
 * PAIRED header with "+ Pair" at top right, and tightened paired rows with #1/#2 slot pills, Connect/Disconnect, and ✕. */
enum { HOT_SWITCH = 1, HOT_SCAN, HOT_PAIRDEV, HOT_PK_AUDIO, HOT_PK_KBD, HOT_PK_CANCEL, HOT_KSEARCH, HOT_KDONE,
       HOT_FORGET_YES, HOT_FORGET_NO, HOT_ROUTE_BOTH, HOT_ROUTE_1, HOT_ROUTE_2, HOT_SWAP,
       HOT_BTIDLE, HOT_BOON, HOT_NOEMIT,
       HOT_DEV0 = 100, HOT_DISC0 = 200, HOT_KFOUND0 = 300, HOT_FORGET0 = 400, HOT_PIN0 = 500 };
#define FORGET_W 56.0   /* a paired row's ✕, right of its Connect / Disconnect */
#define BTN_W 184.0
#define BTN_H 56.0
#define ROW_BTNS (BTN_W + FORGET_W + 20)
/* + Pair: what kind (headphones or a speaker: audio discovery; a keyboard: keyboard pairing) */
int bt_keyboards = 1;   /* (cyberslate.h) 0: + Pair goes straight to headphones and speakers */
#define CARD_Y (HEADER_H + 12)
#define CARD_H 114.0
#define SEC_Y (CARD_Y + CARD_H + 14)
#define SEC_H 68.0
#define ROW_H 92.0
static int shown = -1;   /* the look last drawn */
static int scanning(void) { return scan_at > 0 && now_ms() - scan_at < SCAN_MS; }
static int full_look(void) {
	unsigned h = (unsigned)look() * 7 + (unsigned)nfound * 3 + (unsigned)scanning() + (pairing[0] ? 911u : 0u) +
		     (unsigned)pk * 4099 + (unsigned)(forget_idx + 2) * 37 + (pk == PK_KBD ? (unsigned)kbd_look() : 0u) +
		     (unsigned)(headset_battery() + 2) * 19 + (unsigned)headset_battery_charging() * 53 +
		     (unsigned)radio_mode() * 13 + (unsigned)bt_idle_on() * 29 +
		     (unsigned)(ne_armed > 0 && now_ms() - ne_armed < 4000) * 61;
	for (int i = 0; i < nfound; i++) {
		for (const char *p = found[i].addr; *p; p++) h = h * 31 + (unsigned char)*p;
		for (const char *p = found[i].name; *p; p++) h = h * 31 + (unsigned char)*p;
	}
	if (pairing[0])
		for (int i = 0; i < ndev; i++)
			if (!strcasecmp(dev[i].addr, pairing)) h = h * 17 + 1 + (unsigned)dev[i].connected;
	return (int)(h & 0x7fffffff);
}
static double section_bar(double y, const char *title, int right_hot, const char *right_label) {
	double rw = right_label ? 168.0 : 0;
	text_box(SEMI, 9, MARGIN, y + 10, DW - 2 * MARGIN - rw - (right_label ? 12 : 0), 44, LEFT, DARK, title);
	if (right_label) small_button(right_hot, DW - MARGIN - rw, y + 4, rw, 52, right_label, 0);
	hline(MARGIN, DW - MARGIN, y + SEC_H - 4, 1.5, LIGHT);
	return y + SEC_H;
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
	for (int i = 0; i < nkfound && y + ROW_H <= DH - 24; i++, y += ROW_H) {
		const BtKbd *k = &kfound[i];
		char nm[64], sub[64];
		snprintf(nm, sizeof(nm), "%s", k->name[0] ? k->name : k->cod & 0x80 ? "Keyboard and mouse" : "Keyboard");
		fit_text(nm, sizeof(nm), SANS, 12.5, w - BTN_W - 20);
		snprintf(sub, sizeof(sub), "%s%s", k->addr, signal_word(k->rssi));
		text_box(SANS, 12.5, MARGIN, y + 8, w - BTN_W - 20, 44, LEFT, BLACK, nm);
		text_box(SANS, 9.5, MARGIN, y + 50, w - BTN_W - 20, 34, LEFT, DARK, sub);
		small_button(HOT_KFOUND0 + i, DW - MARGIN - BTN_W, y + (ROW_H - BTN_H) / 2, BTN_W, BTN_H, "Pair", 1);
		hline(MARGIN, DW - MARGIN, y + ROW_H - 2, 1, LIGHT);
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
	/* Compact summary card matching Wi-Fi's layout: active connection status on left, radio switch on right. */
	round_frame(MARGIN, CARD_Y, DW - 2 * MARGIN, CARD_H, 18, 2, BLACK);
	double tx = MARGIN + 24, tw = DW - 2 * MARGIN - 48 - SWITCH_W - 20;
	char title[96], sub[128];
	sub[0] = 0;
	int nconn = 0, nconn_audio = 0;
	for (int i = 0; i < ndev; i++) {
		if (dev[i].connected) {
			nconn++;
			if (!dev_keyboard(&dev[i])) nconn_audio++;
		}
	}
	if (use_btd() && btd_nconn > nconn_audio) nconn_audio = btd_nconn;
	if (ksearching()) {
		snprintf(title, sizeof(title), "Searching keyboards");
		snprintf(sub, sizeof(sub), "Bluetooth restarts while searching");
	} else if (s < 0) {
		snprintf(title, sizeof(title), "Asking…");
	} else if (s == 3) {
		snprintf(title, sizeof(title), "Turning on…");
	} else if (s == 4) {
		snprintf(title, sizeof(title), "Turning off…");
	} else if (s == 2) {
		int hb = headset_battery(), hc = headset_battery_charging();
		if (nconn_audio >= 2) {
			snprintf(title, sizeof(title), "2 headsets connected");
			snprintf(sub, sizeof(sub), "#1 %s \xc2\xb7 #2 %s",
				 btd_sl[0].name[0] ? btd_sl[0].name : "Headset 1",
				 btd_sl[1].name[0] ? btd_sl[1].name : "Headset 2");
		} else if (nconn >= 2) {
			snprintf(title, sizeof(title), "%d devices connected", nconn);
			snprintf(sub, sizeof(sub), "Audio and input active");
		} else {
			snprintf(title, sizeof(title), "%s", cname[0] ? cname : "Connected");
			if (hb >= 0) snprintf(sub, sizeof(sub), "Connected \xc2\xb7 %d%%%s", hb, hc ? " charging" : "");
			else snprintf(sub, sizeof(sub), "Connected");
		}
	} else if (s == 1) {
		snprintf(title, sizeof(title), "Not connected");
		snprintf(sub, sizeof(sub), ndev > 0 ? "Tap a device below, or + Pair" : "Tap + Pair to add headphones or keyboard");
	} else {
		snprintf(title, sizeof(title), "Off");
		snprintf(sub, sizeof(sub), "Toggle switch to turn on");
	}
	fit_text(title, sizeof(title), SEMI, 15, tw);
	text_box(SEMI, 15, tx, CARD_Y + (sub[0] ? 16 : (CARD_H - 48) / 2), tw, 48, LEFT, s == 2 ? BLACK : DARK, title);
	if (sub[0]) {
		fit_text(sub, sizeof(sub), SANS, 10, tw);
		text_box(SANS, 10, tx, CARD_Y + 66, tw, 36, LEFT, DARK, sub);
	}
	double sx = DW - MARGIN - 24 - SWITCH_W, sy = CARD_Y + (CARD_H - SWITCH_H) / 2;
	switch_pill(sx, sy, on, s >= 3 || s < 0 ? GRAY : BLACK);
	hot_shape(HOT_SWITCH, MARGIN, CARD_Y, DW - 2 * MARGIN, CARD_H, sx, sy, SWITCH_W, SWITCH_H, SWITCH_H / 2);

	/* When 2 audio headsets are connected on cyberslate-btd, show a compact Audio routing + Swap bar directly under the card. */
	double sec_y = SEC_Y;
	if (use_btd() && nconn_audio >= 2 && pk == PK_NONE) {
		double ry = CARD_Y + CARD_H + 12, rh = 50, rr = rh / 2;
		text_box(SEMI, 9.5, MARGIN, ry, 106, rh, LEFT, DARK, "AUDIO");
		double px = MARGIN + 110;
		static const struct { int hot, val; double w; const char *lbl; } pills[3] = {
			{HOT_ROUTE_BOTH, 3, 110, "Both"},
			{HOT_ROUTE_1,    1,  80, "#1"},
			{HOT_ROUTE_2,    2,  80, "#2"},
		};
		for (int k = 0; k < 3; k++) {
			int act = btd_route == pills[k].val;
			if (act) round_rect(px, ry, pills[k].w, rh, rr, BLACK);
			else { round_rect(px, ry, pills[k].w, rh, rr, WHITE); round_frame(px, ry, pills[k].w, rh, rr, 2, BLACK); }
			text_box(SEMI, 10, px, ry, pills[k].w, rh, CENTRE, act ? WHITE : BLACK, pills[k].lbl);
			hot(pills[k].hot, px, ry, pills[k].w, rh, rr);
			px += pills[k].w + 10;
		}
		double sw = 128;
		small_button(HOT_SWAP, DW - MARGIN - sw, ry, sw, rh, "Swap", 0);
		sec_y = ry + rh + 12;
	}

	/* Pairing takes over below the summary card so a long paired list never pushes discovered devices off screen. */
	if (pk != PK_NONE && (s == 1 || s == 2 || pk == PK_KBD)) {
		if (pk == PK_CHOOSE) {
			double y = section_bar(sec_y, "PAIR A DEVICE", HOT_PK_CANCEL, "Cancel");
			text_box(SANS, 11.5, MARGIN, y + 6, DW - 2 * MARGIN, 44, LEFT, DARK, "What are you pairing?");
			button(HOT_PK_AUDIO, MARGIN, y + 62, DW - 2 * MARGIN, 82, "Headphones or speaker", 0);
			button(HOT_PK_KBD, MARGIN, y + 158, DW - 2 * MARGIN, 82, "Keyboard", 0);
			return;
		}
		if (pk == PK_KBD) {
			int busy_k = ksearching() || (kpair[0] && kresult == -2);
			double y = section_bar(sec_y, "NEW KEYBOARD", HOT_PK_CANCEL, ksearching() ? "Stop" : busy_k ? NULL : "Cancel");
			draw_kbd(y + 8);
			return;
		}
		double y = section_bar(sec_y, use_btd() ? "PAIR A DEVICE" : "NEW HEADPHONES", HOT_PK_CANCEL, pairing[0] ? NULL : "Cancel");
		if (pairing[0]) {
			int paired_now = 0;
			for (int i = 0; i < ndev; i++)
				if (!strcasecmp(dev[i].addr, pairing)) { paired_now = 1; break; }
			char msg[160];
			snprintf(msg, sizeof(msg), paired_now ? "Paired with %s. Connecting…" : "Pairing with %s…",
				 pairing_name[0] ? pairing_name : pairing);
			fit_text(msg, sizeof(msg), SEMI, 13, DW - 2 * MARGIN);
			text_box(SEMI, 13, MARGIN, y + 12, DW - 2 * MARGIN, 52, LEFT, BLACK, msg);
			if (use_btd() && btd_pin >= 0 && !paired_now) {
				char ptxt[16];
				snprintf(ptxt, sizeof(ptxt), "%06d", btd_pin);
				text_wrap(SANS, 11, MARGIN, y + 68, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
					  "Type this code on the keyboard, then press Enter:");
				round_frame(MARGIN, y + 148, DW - 2 * MARGIN, 144, 18, 3, BLACK);
				text_box(BOLD, 40, MARGIN, y + 148, DW - 2 * MARGIN, 144, CENTRE, BLACK, ptxt);
			} else {
				text_wrap(SANS, 11, MARGIN, y + 68, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
					  paired_now ? "Finishing the connection…" : "Keep the device in pairing mode.");
			}
			return;
		}
		if (scanning()) {
			text_wrap(SANS, 10.5, MARGIN, y + 8, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
				  "Searching… Put headphones in pairing mode (often: hold power until the light flashes).");
			y += 108;
		} else {
			small_button(HOT_SCAN, MARGIN, y + 10, 280, 56, scan_at > 0 ? "Search again" : "Search", 0);
			if (scan_at > 0 && !nfound)
				text_box(SANS, 10, MARGIN + 300, y + 10, DW - 2 * MARGIN - 300, 56, LEFT, DARK, "None found");
			y += 80;
		}
		for (int i = 0; i < nfound && y + ROW_H <= DH - 20; i++, y += ROW_H) {
			const BtDev *d = &found[i];
			char nm[64];
			snprintf(nm, sizeof(nm), "%s", d->name[0] ? d->name : d->addr);
			fit_text(nm, sizeof(nm), SANS, 12.5, DW - 2 * MARGIN - BTN_W - 20);
			text_box(SANS, 12.5, MARGIN, y + 10, DW - 2 * MARGIN - BTN_W - 20, 44, LEFT, BLACK, nm);
			text_box(SANS, 9.5, MARGIN, y + 52, DW - 2 * MARGIN - BTN_W - 20, 32, LEFT, DARK, d->addr);
			small_button(HOT_DISC0 + i, DW - MARGIN - BTN_W, y + (ROW_H - BTN_H) / 2, BTN_W, BTN_H, "Pair", 1);
			hline(MARGIN, DW - MARGIN, y + ROW_H - 2, 1, LIGHT);
		}
		return;
	}
	char hdr[48];
	if (ndev > 0) snprintf(hdr, sizeof(hdr), "PAIRED \xc2\xb7 %d", ndev);
	else snprintf(hdr, sizeof(hdr), "PAIRED DEVICES");
	double y = section_bar(sec_y, hdr, HOT_PAIRDEV, (s == 1 || s == 2) ? "+ Pair" : NULL);
	/* Reserve room at the bottom for Bluetooth power & radio switches (256 px total) while keeping ROW_H=92 for up to 5 devices. */
	const double RADIOS_H = 256.0;
	if (ndev <= 0) {
		text_box(SANS, 11.5, MARGIN, y + 12, DW - 2 * MARGIN, 52, LEFT, GRAY, on ? "None paired yet" : "Turn Bluetooth on to see them");
		y += 80;
	} else {
		double list_bottom = DH - 12 - RADIOS_H, rh = ROW_H;
		if (y + ndev * rh > list_bottom) rh = (list_bottom - y) / ndev;
		if (rh < 64) rh = 64;
		for (int i = 0; i < ndev && y + rh <= list_bottom + 0.5; i++, y += rh) {
			const BtDev *d = &dev[i];
			int mine = acting[0] && !strcmp(acting, d->addr), kbd = dev_keyboard(d), audio = !kbd && ((d->cod >> 8) & 0x1f) == 4;
			int slot_tag = d->slot ? d->slot : d->pin_slot;
			int batt = use_btd() ? d->batt : (d->connected && !kbd ? headset_battery() : -1);
			int chg  = use_btd() ? d->chg  : (d->connected && !kbd ? headset_battery_charging() : 0);
			char sub[64];
			if (mine)
				snprintf(sub, sizeof(sub), "%s", acting_conn ? (kbd ? "Connecting\xe2\x80\xa6 press a key" : "Connecting\xe2\x80\xa6") : "Disconnecting\xe2\x80\xa6");
			else if (d->connected && !kbd && batt >= 0)
				snprintf(sub, sizeof(sub), "Connected \xc2\xb7 %d%%%s", batt, chg ? " charging" : "");
			else if (d->connected)
				snprintf(sub, sizeof(sub), "Connected");
			else if (d->pin_slot > 0 && !kbd)
				snprintf(sub, sizeof(sub), "Pinned as #%d", d->pin_slot);
			else
				snprintf(sub, sizeof(sub), "%s", kbd ? "Keyboard" : audio ? "Headphones" : "");
			double left_x = MARGIN;
			if (slot_tag > 0 && !kbd) {
				double pw = 42, ph = 32, py = y + (rh - ph) / 2;
				if (d->slot > 0) round_rect(left_x, py, pw, ph, 9, BLACK);
				else { round_rect(left_x, py, pw, ph, 9, WHITE); round_frame(left_x, py, pw, ph, 9, 2, BLACK); }
				char tb[8];
				snprintf(tb, sizeof(tb), "#%d", slot_tag);
				text_box(BOLD, 9.5, left_x, py, pw, ph, CENTRE, d->slot > 0 ? WHITE : BLACK, tb);
				left_x += pw + 12;
			}
			char nm[64];
			double tw = DW - MARGIN - left_x - ((s == 1 || s == 2) ? ROW_BTNS : 0);
			snprintf(nm, sizeof(nm), "%s", d->name[0] ? d->name : d->addr);
			fit_text(nm, sizeof(nm), d->connected ? SEMI : SANS, 12.5, tw);
			if (sub[0]) fit_text(sub, sizeof(sub), SANS, 9.5, tw);
			if (sub[0]) {
				double gap = rh < 80 ? 2 : rh < 86 ? 4 : 8;
				text_box(d->connected ? SEMI : SANS, 12.5, left_x, y + gap, tw, 40, LEFT, BLACK, nm);
				text_box(SANS, 9.5, left_x, y + gap + 34, tw, 30, LEFT, d->connected ? BLACK : DARK, sub);
			} else {
				text_box(SANS, 12.5, left_x, y + (rh - 42) / 2, tw, 42, LEFT, BLACK, nm);
			}
			if (use_btd() && !kbd && (s == 1 || s == 2))
				hot_plain(HOT_PIN0 + i, MARGIN, y, DW - MARGIN - ROW_BTNS - MARGIN, rh);
			if (s == 1 || s == 2) {
				small_button(HOT_DEV0 + i, DW - MARGIN - FORGET_W - BTN_W, y + (rh - BTN_H) / 2, BTN_W, BTN_H,
					     d->connected ? "Disconnect" : "Connect", !d->connected && !mine);
				double cx = DW - MARGIN - FORGET_W / 2 + 4, cy = y + rh / 2, r = 10;   /* ✕: Forget this device? */
				line(cx - r, cy - r, cx + r, cy + r, 3.2, DARK);
				line(cx - r, cy + r, cx + r, cy - r, 3.2, DARK);
				hot(HOT_FORGET0 + i, cx - 32, cy - 32, 64, 64, 32);
			}
			hline(MARGIN, DW - MARGIN, y + rh - 2, 1, LIGHT);
		}
	}
	/* Bluetooth power & radio modes (consolidated from retired Settings › Power) */
	double ry = y + 4;
	text_box(SEMI, 9, MARGIN, ry + 6, DW - 2 * MARGIN, 32, LEFT, DARK, "POWER & RADIOS");
	hline(MARGIN, DW - MARGIN, ry + 40, 1.5, LIGHT);
	ry += 42;
	static const double sh_row = 70.0, sw_w = 92.0, sw_h = 48.0;
	int rm = radio_mode();
	char boon_sub[120];
	if (rm == RADIO_BOONDOCKING) {
		time_t t = (time_t)radio_mode_since();
		char d[40] = "";
		if (t) strftime(d, sizeof(d), " \xc2\xb7 since %b %e", localtime(&t));
		snprintf(boon_sub, sizeof(boon_sub), "Wi-Fi off, whatever asks%s", d);
	} else snprintf(boon_sub, sizeof(boon_sub), "Wi-Fi off, whatever asks; Bluetooth works");
	int armed = ne_armed > 0 && now_ms() - ne_armed < 4000;
	const struct { int hot; const char *name, *sub; int on; } rows[3] = {
		{HOT_BTIDLE, "Bluetooth off when unused", "After 15 min on with nothing connected", bt_idle_on()},
		{HOT_BOON,   "Boondocking",               boon_sub, rm == RADIO_BOONDOCKING},
		{HOT_NOEMIT, "No emissions",              armed ? "Tap again: the sound stops with Bluetooth"
								: "No Wi-Fi, no Bluetooth, no sound", rm == RADIO_NO_EMISSIONS},
	};
	for (int k = 0; k < 3; k++) {
		double sx = DW - MARGIN - sw_w, sy = ry + (sh_row - sw_h) / 2, r = sw_h / 2;
		text_box(SEMI, 10.5, MARGIN, ry + 4, sx - MARGIN - 16, 36, LEFT, BLACK, rows[k].name);
		text_box(SANS, 9, MARGIN, ry + 36, sx - MARGIN - 16, 30, LEFT, GRAY, rows[k].sub);
		if (rows[k].on) round_rect(sx, sy, sw_w, sw_h, r, BLACK);
		else round_frame(sx, sy, sw_w, sw_h, r, 3, BLACK);
		disc(rows[k].on ? sx + sw_w - r : sx + r, sy + r, r - 7, rows[k].on ? WHITE : BLACK);
		hot(rows[k].hot, MARGIN - 12, ry + 2, DW - 2 * MARGIN + 24, sh_row - 4, 14);
		if (k < 2) hline(MARGIN, DW - MARGIN, ry + sh_row - 1, 1.5, LIGHT);
		ry += sh_row;
	}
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
	if (e->hot == HOT_BTIDLE) {
		char p[600];
		cfg_path(p, sizeof(p), "radio.conf");
		cfg_seti(p, "bt_idle_min", bt_idle_on() ? 0 : 15);
		logm("bluetooth: Bluetooth off when unused: %s", bt_idle_on() ? "after 15 min" : "never");
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_BOON) {
		radio_mode_set(radio_mode() == RADIO_BOONDOCKING ? RADIO_NORMAL : RADIO_BOONDOCKING, "Settings \xe2\x80\xba Bluetooth");
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_NOEMIT) {
		int is_on = radio_mode() == RADIO_NO_EMISSIONS;
		if (!is_on && bt_sounding() && !(ne_armed > 0 && now_ms() - ne_armed < 4000)) {
			ne_armed = now_ms();
			redraw(RD_FAST);
			return;
		}
		ne_armed = 0;
		radio_mode_set(is_on ? RADIO_NORMAL : RADIO_NO_EMISSIONS, "Settings \xe2\x80\xba Bluetooth");
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_PAIRDEV && on && (!bt_keyboards || use_btd())) { pk = PK_AUDIO; bt_scan(); redraw(RD_FAST); return; }
	if (e->hot == HOT_PAIRDEV && on) { pk = PK_CHOOSE; redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_BOTH && use_btd()) { btd_cmd("route both", NULL, 0); btd_route = 3; asked_at = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_1 && use_btd()) { btd_cmd("route 1", NULL, 0); btd_route = 1; asked_at = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_2 && use_btd()) { btd_cmd("route 2", NULL, 0); btd_route = 2; asked_at = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_SWAP && use_btd()) { btd_cmd("swap", NULL, 0); asked_at = 0; btd_refresh(); redraw(RD_FAST); return; }
	if (e->hot >= HOT_PIN0 && e->hot < HOT_PIN0 + ndev && use_btd() && on) {
		int idx = e->hot - HOT_PIN0;
		if (addr_ok(dev[idx].addr)) {
			char cmd[64];
			if (dev[idx].pin_slot == 0) snprintf(cmd, sizeof(cmd), "pin 1 %s", dev[idx].addr);
			else if (dev[idx].pin_slot == 1) snprintf(cmd, sizeof(cmd), "pin 2 %s", dev[idx].addr);
			else snprintf(cmd, sizeof(cmd), "pin %d none", dev[idx].pin_slot);
			btd_cmd(cmd, NULL, 0);
			btd_refresh();
			redraw(RD_FAST);
		}
		return;
	}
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
		snprintf(c, sizeof(c), "setsid sh %s/bt-keyboard.sh restore < /dev/null > /dev/null 2>&1", cs_dir);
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
