/*
 * app_bluetooth.c — Bluetooth: radio toggle, dual-headset routing, paired device management, and pairing
 * (audio headsets and HID keyboards) via cyberslate-btd.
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
static double ne_armed;

void icon_bluetooth(double cx, double cy, double s, int g) {
	double t = s * 0.075, h = s * 0.36, w = s * 0.19;
	line(cx, cy - h, cx, cy + h, t, g);
	line(cx, cy - h, cx + w, cy - h / 2, t, g);
	line(cx + w, cy - h / 2, cx - w, cy + h / 2, t, g);
	line(cx, cy + h, cx + w, cy + h / 2, t, g);
	line(cx + w, cy + h / 2, cx - w, cy - h / 2, t, g);
}

/* ---- state (synced from cyberslate-btd) ------------------------------------------------------------------------- */
#define MAXDEV 8
typedef struct { char addr[20], name[64]; int connected, cod, hid, slot, pin_slot, batt, chg; } BtDev;
static int st = -1;
static char cname[64];
static BtDev dev[MAXDEV];
static int ndev = -1;
static BtDev found[MAXDEV];
static int nfound;
static BtdSlot btd_sl[2];
static int btd_route = 3;
static int btd_sco = 0;
static int btd_nconn = 0;
static int btd_pin = -1;
static double scan_at;
enum { PK_NONE, PK_AUDIO };
static int pk;
static char pairing[20], pairing_name[64];
static double pairing_at, answered_at, return_at;
#define SCAN_MS 20000.0
#define WAIT_MS 20000.0
#define PAIR_MS 65000.0
static int want = -1;
static char acting[20];
static int acting_conn;
static double asked_at, want_at, acting_at;

int bt_keyboards = 1;
int bt_events;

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
	ndev = 0;
	if (read_file(p, b, sizeof(b)) <= 0) return;
	for (char *sv, *l = strtok_r(b, "\n", &sv); l && ndev < MAXDEV; l = strtok_r(NULL, "\n", &sv)) {
		char *sp = strchr(l, ' ');
		if (!sp) continue;
		*sp = 0;
		BtDev *d = &dev[ndev++];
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
	for (int i = 0; i < ndev; i++)
		snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s %s\n", dev[i].addr, dev[i].name);
	cache_path(p, sizeof(p));
	write_file(p, b);
}

static int look(void) {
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

static void btd_refresh(void) {
	char d[4096];
	if (!btd_active() || btd_dump(d, sizeof(d)) != 0) return;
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

void bt_tick(int every_ms) {
	if (ndev < 0) cache_load();
	if (!btd_active()) return;
	int scanning = scan_at > 0 && now_ms() - scan_at < SCAN_MS + 5000;
	if (want >= 0 || acting[0] || pairing[0] || scanning) every_ms = 500;
	if (now_ms() - asked_at < every_ms - 100) return;
	asked_at = now_ms();
	btd_refresh();
}

void bt_changed(int v) {
	if (v >= 0 && v <= 2 && v != st) logm("bluetooth: btd says %s (it was %d)", v == 2 ? "connected" : v == 1 ? "on" : "off", st);
	int was = st;
	if (v >= 0 && v <= 2) {
		st = v;
		if (want >= 0 && (want == 1) == (st > 0)) want = -1;
	}
	asked_at = 0;
	if (was > 0 && st == 0) headset_event(1);
}

int bt_state(void) { return want == 1 && st < 1 ? 3 : want == 0 && st > 0 ? 4 : st; }
int bt_connected_count(void) {
	if (getenv("CYBERSLATE_HEADSET2") && getenv("CYBERSLATE_HEADSET2")[0]) return 2;
	return btd_nconn;
}
const char *bt_name(void) { return st == 2 ? cname : ""; }
int bt_look(void) { return look(); }

void bt_listen_open(void) {
	return_at = now_ms();
	push(&bluetooth_screen);
}
const char *bt_last_name(void) {
	if (ndev < 0) cache_load();
	char p[600], b[32] = "";
	last_path(p, sizeof(p));
	read_file(p, b, sizeof(b));
	b[strcspn(b, "\n")] = 0;
	for (int i = 0; i < ndev; i++) if (!strcmp(dev[i].addr, b)) return dev[i].name[0] ? dev[i].name : dev[i].addr;
	return ndev > 0 ? (dev[0].name[0] ? dev[0].name : dev[0].addr) : "";
}
void bt_connect_last(void) {
	if (ndev < 0) cache_load();
	const char *name = bt_last_name();
	const char *a = "";
	for (int i = 0; i < ndev; i++) if (!strcmp(dev[i].name, name) || !strcmp(dev[i].addr, name)) { a = dev[i].addr; break; }
	if (!addr_ok(a)) return;
	if (bt_mode_held()) { logm("bluetooth: connect %s asked: %s holds Bluetooth off", name, bt_mode_held()); return; }
	logm("bluetooth: connect %s for Listen", name);
	if (btd_active()) {
		char cmd[64];
		btd_cmd("on", NULL, 0);
		snprintf(cmd, sizeof(cmd), "connect %s", a);
		btd_cmd(cmd, NULL, 0);
		asked_at = 0;
	}
}
static void bt_switch(int on) {
	if (on && bt_mode_held()) { logm("bluetooth: on asked: %s holds it off", bt_mode_held()); return; }
	logm("bluetooth: %s", on ? "on" : "off");
	if (btd_active()) btd_cmd(on ? "on" : "off", NULL, 0);
	want = on, want_at = now_ms(), asked_at = 0;
}
void bt_set(int on) { bt_switch(on); }

static void bt_scan(void) {
	logm("bluetooth: searching");
	if (btd_active()) btd_cmd("scan 15", NULL, 0);
	scan_at = now_ms(), nfound = 0, asked_at = 0;
}
static void bt_leave_scan(void) {
	if (btd_active()) btd_cmd("scan-stop", NULL, 0);
}
static void bt_pair(int i) {
	if (!addr_ok(found[i].addr)) return;
	const char *nm = found[i].name[0] ? found[i].name : found[i].addr;
	logm("bluetooth: pair %s (%s)", nm, found[i].addr);
	if (btd_active()) {
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "pair %s", found[i].addr);
		btd_cmd(cmd, NULL, 0);
	}
	snprintf(pairing, sizeof(pairing), "%s", found[i].addr);
	snprintf(pairing_name, sizeof(pairing_name), "%s", nm);
	scan_at = 0, pairing_at = now_ms(), asked_at = 0;
}
static int is_keyboard(int cod) { return ((cod >> 8) & 0x1f) == 5 && (cod & 0x40); }
static int dev_keyboard(const BtDev *d) { return is_keyboard(d->cod) || d->hid; }
static void bt_connect(int i, int conn) {
	logm("bluetooth: %s %s", conn ? "connect" : "disconnect", dev[i].name);
	if (btd_active() && addr_ok(dev[i].addr)) {
		char cmd[64];
		if (conn && dev[i].pin_slot > 0) snprintf(cmd, sizeof(cmd), "connect %s %d", dev[i].addr, dev[i].pin_slot);
		else snprintf(cmd, sizeof(cmd), "%s %s", conn ? "connect" : "disconnect", dev[i].addr);
		btd_cmd(cmd, NULL, 0);
	}
	snprintf(acting, sizeof(acting), "%s", dev[i].addr);
	acting_conn = conn, acting_at = now_ms(), asked_at = 0;
}
static void bt_forget(int i) {
	logm("bluetooth: forget %s (%s)", dev[i].name, dev[i].addr);
	if (btd_active() && addr_ok(dev[i].addr)) {
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "forget %s", dev[i].addr);
		btd_cmd(cmd, NULL, 0);
	}
	memmove(&dev[i], &dev[i + 1], sizeof(BtDev) * (size_t)(ndev - i - 1)), ndev--;
	cache_save();
	asked_at = 0;
}

/* ---- the screen ------------------------------------------------------------------------------------------------ */
enum { HOT_SWITCH = 1, HOT_SCAN, HOT_PAIRDEV, HOT_PK_CANCEL,
       HOT_ROUTE_BOTH, HOT_ROUTE_1, HOT_ROUTE_2, HOT_SWAP,
       HOT_BTIDLE, HOT_BOON, HOT_NOEMIT,
       HOT_DEV0 = 100, HOT_DISC0 = 200, HOT_FORGET0 = 400, HOT_PIN0 = 500 };
#define FORGET_W 56.0
#define BTN_W 184.0
#define BTN_H 56.0
#define ROW_BTNS (BTN_W + FORGET_W + 20)
#define CARD_Y (HEADER_H + 12)
#define CARD_H 114.0
#define SEC_Y (CARD_Y + CARD_H + 14)
#define SEC_H 68.0
#define ROW_H 92.0
static int shown = -1;
static int scanning(void) { return scan_at > 0 && now_ms() - scan_at < SCAN_MS; }
static int full_look(void) {
	unsigned h = (unsigned)look() * 7 + (unsigned)nfound * 3 + (unsigned)scanning() + (pairing[0] ? 911u : 0u) +
		     (unsigned)pk * 4099 +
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

static void bt_draw(void) {
	shown = full_look();
	clear_screen(WHITE);
	header("Bluetooth", NULL, 0);
	int s = bt_state(), on = s == 1 || s == 2 || s == 3;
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
	if (btd_nconn > nconn_audio) nconn_audio = btd_nconn;
	if (s < 0) snprintf(title, sizeof(title), "Asking…");
	else if (s == 3) snprintf(title, sizeof(title), "Turning on…");
	else if (s == 4) snprintf(title, sizeof(title), "Turning off…");
	else if (s == 2) {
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

	double sec_y = SEC_Y;
	if (nconn_audio >= 2 && pk == PK_NONE) {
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

	if (pk != PK_NONE && (s == 1 || s == 2)) {
		double y = section_bar(sec_y, "PAIR A DEVICE", HOT_PK_CANCEL, pairing[0] ? NULL : "Cancel");
		if (pairing[0]) {
			int paired_now = 0;
			for (int i = 0; i < ndev; i++)
				if (!strcasecmp(dev[i].addr, pairing)) { paired_now = 1; break; }
			char msg[160];
			snprintf(msg, sizeof(msg), paired_now ? "Paired with %s. Connecting…" : "Pairing with %s…",
				 pairing_name[0] ? pairing_name : pairing);
			fit_text(msg, sizeof(msg), SEMI, 13, DW - 2 * MARGIN);
			text_box(SEMI, 13, MARGIN, y + 12, DW - 2 * MARGIN, 52, LEFT, BLACK, msg);
			if (btd_pin >= 0 && !paired_now) {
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
				  "Searching… Put headphones or keyboard in pairing mode.");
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
			char sub[64];
			if (mine)
				snprintf(sub, sizeof(sub), "%s", acting_conn ? (kbd ? "Connecting\xe2\x80\xa6 press a key" : "Connecting\xe2\x80\xa6") : "Disconnecting\xe2\x80\xa6");
			else if (d->connected && !kbd && d->batt >= 0)
				snprintf(sub, sizeof(sub), "Connected \xc2\xb7 %d%%%s", d->batt, d->chg ? " charging" : "");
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
			if (!kbd && (s == 1 || s == 2))
				hot_plain(HOT_PIN0 + i, MARGIN, y, DW - MARGIN - ROW_BTNS - MARGIN, rh);
			if (s == 1 || s == 2) {
				small_button(HOT_DEV0 + i, DW - MARGIN - FORGET_W - BTN_W, y + (rh - BTN_H) / 2, BTN_W, BTN_H,
					     d->connected ? "Disconnect" : "Connect", !d->connected && !mine);
				double cx = DW - MARGIN - FORGET_W / 2 + 4, cy = y + rh / 2, r = 10;
				line(cx - r, cy - r, cx + r, cy + r, 3.2, DARK);
				line(cx - r, cy + r, cx + r, cy - r, 3.2, DARK);
				hot_shape(HOT_FORGET0 + i, cx - 32, cy - 32, 64, 64, cx - 22, cy - 22, 44, 44, 22);
			}
			hline(MARGIN, DW - MARGIN, y + rh - 2, 1, LIGHT);
		}
	}
	double ry = y + 4;
	text_box(SEMI, 9, MARGIN, ry + 6, DW - 2 * MARGIN, 32, LEFT, DARK, "POWER & RADIOS");
	hline(MARGIN, DW - MARGIN, ry + 40, 1.5, LIGHT);
	ry += 42;
	static const double sh_row = 70.0;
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
		double sx = DW - MARGIN - SWITCH_W, sy = ry + (sh_row - SWITCH_H) / 2;
		text_box(SEMI, 10.5, MARGIN, ry + 4, sx - MARGIN - 16, 36, LEFT, BLACK, rows[k].name);
		text_box(SANS, 9, MARGIN, ry + 36, sx - MARGIN - 16, 30, LEFT, GRAY, rows[k].sub);
		switch_pill(sx, sy, rows[k].on, BLACK);
		hot_shape(rows[k].hot, MARGIN - 12, ry + 2, DW - 2 * MARGIN + 24, sh_row - 4, sx, sy, SWITCH_W, SWITCH_H, SWITCH_H / 2);
		if (k < 2) hline(MARGIN, DW - MARGIN, ry + sh_row - 1, 1.5, LIGHT);
		ry += sh_row;
	}
}
static void bt_forget_yes(void *ctx) {
	int idx = (int)(intptr_t)ctx;
	int s = bt_state();
	if (idx >= 0 && idx < ndev && (s == 1 || s == 2)) bt_forget(idx);
	redraw(RD_FAST);
}
static void bt_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { return_at = 0; pop(); return; }
	if (e->type != EV_TAP) return;
	int s = bt_state(), on = s == 1 || s == 2;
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
	if (e->hot == HOT_PAIRDEV && on) { pk = PK_AUDIO; bt_scan(); redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_BOTH && btd_active()) { btd_cmd("route both", NULL, 0); btd_route = 3; asked_at = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_1 && btd_active()) { btd_cmd("route 1", NULL, 0); btd_route = 1; asked_at = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_2 && btd_active()) { btd_cmd("route 2", NULL, 0); btd_route = 2; asked_at = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_SWAP && btd_active()) { btd_cmd("swap", NULL, 0); asked_at = 0; btd_refresh(); redraw(RD_FAST); return; }
	if (e->hot >= HOT_PIN0 && e->hot < HOT_PIN0 + ndev && btd_active() && on) {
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
	if (e->hot == HOT_PK_CANCEL) {
		if (scanning()) bt_leave_scan();
		pk = PK_NONE, scan_at = 0, nfound = 0;
		redraw(RD_FAST);
		return;
	}
	if (e->hot >= HOT_FORGET0 && e->hot < HOT_FORGET0 + ndev && on) {
		int idx = e->hot - HOT_FORGET0;
		char note[180];
		const char *nm = dev[idx].name[0] ? dev[idx].name : dev[idx].addr;
		snprintf(note, sizeof(note), "%s — to use it again, you'll pair it again.", nm);
		ui_confirm(e->y, "Forget this device?", note, "Forget", bt_forget_yes, (void *)(intptr_t)idx);
		return;
	}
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
	if (return_at > 0 && top() == &bluetooth_screen && answered_at > return_at && st == 2) {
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
	bt_tick(0);
}
static void bt_leave(void) {
	if (scanning()) bt_leave_scan();
	scan_at = 0, nfound = 0, pk = PK_NONE, pairing[0] = 0, pairing_name[0] = 0;
}
Screen bluetooth_screen = {.name = "bluetooth", .enter = bt_enter, .leave = bt_leave, .draw = bt_draw, .event = bt_event,
			   .tick = bt_screen_tick};
