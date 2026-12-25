/*
 * btstate.c — Bluetooth as the shell knows it: what cyberslate-btd last said (the radio, the paired devices, the two
 * headsets' slots, what a search found), and what was asked of it and is not done yet. The status bar, the control
 * center, the players and Settings › Bluetooth (app_bluetooth.c) read it here and ask through it; the daemon decides.
 *
 * cache/bt-paired ("ADDRESS NAME" a line) is the list before the daemon answers; cache/bt-last the headphones last
 * connected.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "btstate.h"
#include "call.h"
#include "cfg.h"
#include "cyberslate.h"

#define SCAN_MS 20000.0
#define WAIT_MS 20000.0
#define PAIR_MS 65000.0

static BtView bt = {.st = -1, .ndev = -1, .route = 3, .pin = -1};
static int btd_sco;
static double pairing_at;
static int want = -1;   /* the radio as asked, until it is: 1 on, 0 off (-1: nothing asked) */
static double asked_at, want_at, acting_at;
int bt_events;

const BtView *bt_view(void) { return &bt; }

static int addr_ok(const char *a) {
	if (!*a) return 0;
	for (; *a; a++) if (!(*a == ':' || (*a >= '0' && *a <= '9') || (*a >= 'A' && *a <= 'F') || (*a >= 'a' && *a <= 'f'))) return 0;
	return 1;
}
static void last_path(char *p, size_t n) { snprintf(p, n, "%s/cache/bt-last", cs_home); }
static void cache_path(char *p, size_t n) { snprintf(p, n, "%s/cache/bt-paired", cs_home); }

static void cache_load(void) {
	char p[600], b[1024];
	cache_path(p, sizeof(p));
	bt.ndev = 0;
	if (read_file(p, b, sizeof(b)) <= 0) return;
	for (char *sv, *l = strtok_r(b, "\n", &sv); l && bt.ndev < BT_MAXDEV; l = strtok_r(NULL, "\n", &sv)) {
		char *sp = strchr(l, ' ');
		if (!sp) continue;
		*sp = 0;
		BtDev *d = &bt.dev[bt.ndev++];
		memset(d, 0, sizeof(*d));
		snprintf(d->addr, sizeof(d->addr), "%s", l);
		snprintf(d->name, sizeof(d->name), "%s", sp + 1);
		d->batt = -1;
	}
}
static void cache_save(void) {
	char p[600], b[1024] = "";
	snprintf(p, sizeof(p), "%s/cache", cs_home);
	mkdir(p, 0755);
	for (int i = 0; i < bt.ndev; i++)
		snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s %s\n", bt.dev[i].addr, bt.dev[i].name);
	cache_path(p, sizeof(p));
	write_file(p, b);
}

int bt_look(void) {   /* everything shown, as one number */
	unsigned h = (unsigned)(bt.st + 2) * 7 + (unsigned)(want + 2) * 131 + (bt.acting[0] ? 977 : 0) +
		     (unsigned)bt.route * 29 + (unsigned)bt.nconn * 43 + (unsigned)btd_sco * 17 +
		     (unsigned)(bt.pin + 2) * 19;
	for (const char *p = bt.name; *p; p++) h = h * 31 + (unsigned char)*p;
	for (int i = 0; i < bt.ndev; i++) {
		h = h * 17 + (unsigned)bt.dev[i].connected + (unsigned)bt.dev[i].slot * 5 + (unsigned)bt.dev[i].pin_slot * 11 +
		    (unsigned)(bt.dev[i].batt + 2) * 3;
		for (const char *p = bt.dev[i].addr; *p; p++) h = h * 31 + (unsigned char)*p;
	}
	return (int)(h & 0x7fffffff);
}

static void btd_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void btd_send(const char *fmt, ...) {
	if (!btd_active()) return;
	char cmd[96];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(cmd, sizeof(cmd), fmt, ap);
	va_end(ap);
	btd_cmd(cmd, NULL, 0);
}
static void btd_refresh(void) {
	char d[4096];
	if (!btd_active() || btd_dump(d, sizeof(d)) != 0) return;
	BtDev nd[BT_MAXDEV], fd[BT_MAXDEV];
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
			if (sscanf(l + 2, "%23s %d", pa, &pv) == 2 && (!bt.pairing[0] || !strcasecmp(pa, bt.pairing))) pin_code = pv;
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
		} else if (l[0] == 'P' && l[1] == ' ' && nn < BT_MAXDEV) {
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
		} else if (l[0] == 'F' && l[1] == ' ' && nf < BT_MAXDEV) {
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

	memcpy(bt.slot, sl, sizeof(sl));
	bt.route = route;
	btd_sco = sco;
	bt.pin = pin_code;
	bt.nconn = (sl[0].connected ? 1 : 0) + (sl[1].connected ? 1 : 0);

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

	if (bt.nconn >= 2)
		snprintf(bt.name, sizeof(bt.name), "%s + %s", sl[0].name[0] ? sl[0].name : "#1", sl[1].name[0] ? sl[1].name : "#2");
	else if (sl[0].connected)
		snprintf(bt.name, sizeof(bt.name), "%s", sl[0].name[0] ? sl[0].name : sl[0].addr);
	else if (sl[1].connected)
		snprintf(bt.name, sizeof(bt.name), "%s", sl[1].name[0] ? sl[1].name : sl[1].addr);
	else
		bt.name[0] = 0;

	bt.st = s;
	bt.answered_at = now_ms();
	bt.nfound = nf;
	if (nf > 0) memcpy(bt.found, fd, sizeof(BtDev) * (size_t)nf);
	int same = nn == bt.ndev;
	for (int i = 0; same && i < nn; i++) same = !strcmp(nd[i].addr, bt.dev[i].addr) && !strcmp(nd[i].name, bt.dev[i].name);
	memcpy(bt.dev, nd, sizeof(BtDev) * (size_t)nn);
	bt.ndev = nn;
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

	if (want >= 0 && ((want == 1) == (bt.st > 0) || now_ms() - want_at > WAIT_MS)) want = -1;
	if (bt.pairing[0]) {
		int paired_now = 0, conn_now = 0;
		for (int i = 0; i < bt.ndev; i++)
			if (!strcasecmp(bt.dev[i].addr, bt.pairing)) { paired_now = 1; conn_now = bt.dev[i].connected; break; }
		if (conn_now || now_ms() - pairing_at > PAIR_MS) {
			bt.pairing[0] = 0, bt.pairing_name[0] = 0;
			if (paired_now) bt.adding = 0, bt.scan_at = 0, bt.nfound = 0;
		}
	}
	if (bt.acting[0]) {
		int done = now_ms() - acting_at > WAIT_MS;
		for (int i = 0; i < bt.ndev; i++)
			if (!strcasecmp(bt.dev[i].addr, bt.acting) && bt.dev[i].connected == bt.acting_conn) done = 1;
		if (done) bt.acting[0] = 0;
	}
}

void bt_tick(int every_ms) {
	if (bt.ndev < 0) cache_load();
	if (!btd_active()) return;
	int scanning = bt.scan_at > 0 && now_ms() - bt.scan_at < SCAN_MS + 5000;
	if (want >= 0 || bt.acting[0] || bt.pairing[0] || scanning) every_ms = 500;
	if (now_ms() - asked_at < every_ms - 100) return;
	asked_at = now_ms();
	btd_refresh();
}

void bt_ask(void) {
	asked_at = 0;
	bt_tick(0);
}

void bt_changed(int v) {
	if (v >= 0 && v <= 2 && v != bt.st) logm("bluetooth: btd says %s (it was %d)", v == 2 ? "connected" : v == 1 ? "on" : "off", bt.st);
	int was = bt.st;
	if (v >= 0 && v <= 2) {
		bt.st = v;
		if (want >= 0 && (want == 1) == (bt.st > 0)) want = -1;
	}
	asked_at = 0;
	if (was > 0 && bt.st == 0) headset_event(1);
	/* A call has no microphone and no voice without its headset, and its helper is not told the link is gone (the
	 * daemon's socket stays open): left on, it stayed the standby for as long as it ran. */
	if (was == 2 && bt.st != 2 && call_busy()) logm("call: the headset has gone: the call ends"), call_end();
}

int bt_state(void) { return want == 1 && bt.st < 1 ? 3 : want == 0 && bt.st > 0 ? 4 : bt.st; }
int bt_connected_count(void) {
	if (getenv("CYBERSLATE_HEADSET2") && getenv("CYBERSLATE_HEADSET2")[0]) return 2;
	return bt.nconn;
}
const char *bt_name(void) { return bt.st == 2 ? bt.name : ""; }

const char *bt_last_name(void) {
	if (bt.ndev < 0) cache_load();
	char p[600], b[32] = "";
	last_path(p, sizeof(p));
	read_file(p, b, sizeof(b));
	b[strcspn(b, "\n")] = 0;
	for (int i = 0; i < bt.ndev; i++) if (!strcmp(bt.dev[i].addr, b)) return bt.dev[i].name[0] ? bt.dev[i].name : bt.dev[i].addr;
	return bt.ndev > 0 ? (bt.dev[0].name[0] ? bt.dev[0].name : bt.dev[0].addr) : "";
}
void bt_connect_last(void) {
	if (bt.ndev < 0) cache_load();
	const char *name = bt_last_name();
	const char *a = "";
	for (int i = 0; i < bt.ndev; i++) if (!strcmp(bt.dev[i].name, name) || !strcmp(bt.dev[i].addr, name)) { a = bt.dev[i].addr; break; }
	if (!addr_ok(a)) return;
	if (bt_mode_held()) { logm("bluetooth: connect %s asked: %s holds Bluetooth off", name, bt_mode_held()); return; }
	logm("bluetooth: connect %s for Listen", name);
	if (btd_active()) {
		btd_cmd("on", NULL, 0);
		btd_send("connect %s", a);
		asked_at = 0;
	}
}
void bt_set(int on) {
	if (on && bt_mode_held()) { logm("bluetooth: on asked: %s holds it off", bt_mode_held()); return; }
	logm("bluetooth: %s", on ? "on" : "off");
	if (btd_active()) btd_cmd(on ? "on" : "off", NULL, 0);
	want = on, want_at = now_ms(), asked_at = 0;
}

/* ---- adding a device: a search, then a pairing with one it found ----------------------------------------------------- */
int bt_scanning(void) { return bt.scan_at > 0 && now_ms() - bt.scan_at < SCAN_MS; }
void bt_scan(void) {
	logm("bluetooth: searching");
	if (btd_active()) btd_cmd("scan 15", NULL, 0);
	bt.adding = 1, bt.scan_at = now_ms(), bt.nfound = 0, asked_at = 0;
}
void bt_scan_end(void) {
	if (bt_scanning() && btd_active()) btd_cmd("scan-stop", NULL, 0);
	bt.adding = 0, bt.scan_at = 0, bt.nfound = 0;
}
void bt_add_end(void) {
	bt_scan_end();
	bt.pairing[0] = 0, bt.pairing_name[0] = 0;
}
void bt_pair(int i) {
	if (i < 0 || i >= bt.nfound || !addr_ok(bt.found[i].addr)) return;
	const char *nm = bt.found[i].name[0] ? bt.found[i].name : bt.found[i].addr;
	logm("bluetooth: pair %s (%s)", nm, bt.found[i].addr);
	btd_send("pair %s", bt.found[i].addr);
	snprintf(bt.pairing, sizeof(bt.pairing), "%s", bt.found[i].addr);
	snprintf(bt.pairing_name, sizeof(bt.pairing_name), "%s", nm);
	bt.scan_at = 0, pairing_at = now_ms(), asked_at = 0;
}
void bt_connect(int i, int conn) {
	if (i < 0 || i >= bt.ndev) return;
	logm("bluetooth: %s %s", conn ? "connect" : "disconnect", bt.dev[i].name);
	if (addr_ok(bt.dev[i].addr)) {
		if (conn && bt.dev[i].pin_slot > 0) btd_send("connect %s %d", bt.dev[i].addr, bt.dev[i].pin_slot);
		else if (conn) btd_send("connect %s", bt.dev[i].addr);
		else btd_send("disconnect %s", bt.dev[i].addr);
	}
	snprintf(bt.acting, sizeof(bt.acting), "%s", bt.dev[i].addr);
	bt.acting_conn = conn, acting_at = now_ms(), asked_at = 0;
}
void bt_forget(int i) {
	if (i < 0 || i >= bt.ndev) return;
	logm("bluetooth: forget %s (%s)", bt.dev[i].name, bt.dev[i].addr);
	if (addr_ok(bt.dev[i].addr)) btd_send("forget %s", bt.dev[i].addr);
	memmove(&bt.dev[i], &bt.dev[i + 1], sizeof(BtDev) * (size_t)(bt.ndev - i - 1)), bt.ndev--;
	cache_save();
	asked_at = 0;
}

/* ---- two headsets: which one plays, and which is #1 ------------------------------------------------------------------ */
void bt_route(int to) {   /* 1, 2, or 3: both */
	btd_send("route %s", to == 1 ? "1" : to == 2 ? "2" : "both");
	bt.route = to, asked_at = 0;
}
void bt_swap(void) {
	if (btd_active()) btd_cmd("swap", NULL, 0);
	asked_at = 0;
	btd_refresh();
}
void bt_pin(int i) {   /* pinned as #1, then as #2, then not */
	if (i < 0 || i >= bt.ndev || !addr_ok(bt.dev[i].addr)) return;
	if (bt.dev[i].pin_slot == 0) btd_send("pin 1 %s", bt.dev[i].addr);
	else if (bt.dev[i].pin_slot == 1) btd_send("pin 2 %s", bt.dev[i].addr);
	else btd_send("pin %d none", bt.dev[i].pin_slot);
	btd_refresh();
}

/* ---- off when unused (config/radio.conf bt_idle_min, which cyberslate-btd and radio.c read) --------------------------- */
int bt_idle_on(void) {
	char p[600];
	cfg_path(p, sizeof(p), "radio.conf");
	return cfg_int(p, "bt_idle_min", 15) > 0;
}
void bt_idle_set(int on) {
	char p[600];
	cfg_path(p, sizeof(p), "radio.conf");
	cfg_seti(p, "bt_idle_min", on ? 15 : 0);
	logm("bluetooth: Bluetooth off when unused: %s", bt_idle_on() ? "after 15 min" : "never");
}
