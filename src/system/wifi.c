/*
 * wifi.c — the Wi-Fi icon in the header of the Kindle Basic 2024's apps (status.c's slot in the toolkit's header,
 * ui.c header_extra_*; every header since 2026-11-10, before only the network screens), wifi_draw for anywhere else,
 * and who turns Wi-Fi on and off.
 *
 * WHEN WI-FI IS ON on the CyberSlate since 2026-11-14: wifi_need.c (docs/plan-smart-wifi.md), through the hooks below
 * (wifi_auto_on_hook, wifi_user_switch). What follows is Bitchit's, and was the CyberSlate's until then.
 * (The user, 2026-11-01: "wifi should turn on (if off) and stay on until we close out and return
 * back to the amazon side"): one rule for the whole `rossini` process, the session. It turns Wi-Fi on when something
 * needs it, if it's off (wifi_auto_on; main.c's needs_net: the Agent, Messages, Papers, Calendar/To-do as they open;
 * the Today page only for its sync, tapped or a day after the last, 2026-11-06; Bitcoin when its numbers are old; a
 * tap on this icon); once on it stays on while any of our screens is up, whichever
 * apps are opened and closed from the Today page; when the process ends (the Today page's ✕ or swipe up, the
 * power button, sleep) wifi_off_later turns it off again, but only if we turned it on: on when we started (a book
 * downloading, say) = left on, and never while SSH or another of our apps is up. (Until 2026-11-01 the Today page
 * turned it off as soon as its sync was done and again each time an app closed back to it, so the next app had to
 * connect again: 10–20 s each time.)
 *
 * The icon can only turn Wi-Fi ON (the user, 2026-10-29: never off): a tap when it's off sets com.lab126.cmd
 * wirelessEnable 1; a tap on "no internet" checks again; otherwise nothing. Looks (2026-11-01, more expressive):
 *   connected      black arcs, as many as wifid's signalStrength gives (5/5, 4/5: three; 3/5: two; less: one),
 *                  the others light grey: an address, and the internet answers;
 *   connecting     the arcs light up one by one, a step a second, never all three (that's connected): just turned
 *                  on, wifid CONNECTING/PENDING, or an address whose first checks haven't answered yet;
 *   on, no network grey arcs, still (on, no address, nothing being tried);
 *   no internet    grey arcs and a black "!" (an address but two checks in a row failed; the user, 2026-10-31;
 *                  Android's convention; a tap checks again);
 *   off            grey and struck through (airplane mode: com.lab126.cmd wirelessEnable 0, which turns Bluetooth
 *                  off too; wifid's own `enable 0` doesn't stick, cmd reconnects within seconds: 2026-11-06).
 * wifid (wirelessEnable, cmState, signalStrength: one background shell) was asked every second while it was
 * connecting and every 3 s otherwise, until 2026-11-11 (measured: ~60 ms of CPU per lipc-get-prop, ~2.6% of a core
 * all the time): now main.c's radio watcher passes their changes (lipc-wait-event: cmd's wirelessEnableChanged,
 * wifid's cmStateChange and signalStrength) to wifi_event, and wifid is asked only at the start, for an unknown
 * cmState, and every 5 minutes as a safety net (wifi_events = 0: the polls as before). The address (an ioctl, no
 * process) every second. A change redraws just the icon at once
 * and calls wifi_changed (Chat's Send, the Today page's row).
 *
 * "The internet answers": the check Amazon's own wifid makes (its kdb PROBE_HOST + PROBE_PATH):
 * http://spectrum.s3.amazonaws.com/kindle-wifi/wifistub-eink.html, whose page carries a fixed UUID, so a captive
 * portal's page can't pass for it (0.2 s, 419 bytes). Nobody new learns anything: the Kindle fetches it itself on
 * every connection. Made as an address appears; a first failure tries again 2 s later before showing "!" (DNS is
 * often not ready the moment DHCP answers: 2026-11-01's log); then every 60 s while it answers (10 s while it
 * doesn't), only while the icon is on screen (wifi_icon_visible), in a background curl (spawn). wifi_note_online:
 * an app has just reached the internet itself (White Noise's relays, a calendar sync), which counts as an answer.
 * WIFI_PROBE / WIFI_RADIO replace the commands (the Mac harness). The last proof's time goes in /tmp/rossini-net-ok,
 * so the next of our apps to open starts black when it's under a minute old.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ui.h"

enum { W_OFF, W_SEARCHING, W_ON, W_NOINET };
static int state = W_SEARCHING, radio = -1, radio_busy, want_on;   /* radio: wirelessEnable, -1 unknown */
static char want_why[32] = "opening";   /* (what wanted it on: the log's) */
void (*wifi_user_switch)(int on);   /* (the user's own switch: the CyberSlate's wifi_need.c; below) */
const char *(*radio_hold_hook)(int which);   /* (rossini.h) */
const char *wifi_mode_held(void) { return radio_hold_hook ? radio_hold_hook(1) : NULL; }   /* (rossini.h; 1: RADIO_WIFI) */
const char *wifi_off_say(const char *otherwise) {   /* (apps.h) */
	static char b[64];
	if (!wifi_mode_held()) return otherwise;
	snprintf(b, sizeof(b), "%s: Wi-Fi is off", wifi_mode_held());
	return b;
}
const char *bt_mode_held(void) { return radio_hold_hook ? radio_hold_hook(2) : NULL; }     /* (… 2: RADIO_BT) */
static int bars = 3;          /* wifid's signalStrength as arcs, 1–3 */
static char cm[24];           /* wifid's cmState: CONNECTED, CONNECTING, PENDING, NA… ("" unknown) */
static int turned_on;         /* we turned it on (it was off): so it goes off again when we close */
static int net = -1, fails, probe_busy;   /* the internet: -1 not checked yet (this address), 0 no answer, 1 answered */
static double probed_at, proven_at, asked_at;   /* the last check; the last proof; the last question to wifid */
void (*wifi_changed)(void);
int (*wifi_icon_visible)(void);   /* NULL = always: checks are made only while it returns 1 */
static double working_since, lx, ly, lw, lh;
int wifi_events;   /* main.c's radio watcher is up: wifid is told about, not asked (every 5 min, a safety net) */
#define SAFETY_MS 300000.0
static const char *const CMS[] = {"NA", "READY", "PENDING", "CONNECTING", "CONNECTED"};
static int shown_look = -1;   /* what the header's icon shows (wifi_look) */

#define PROBE_OK_S 60    /* while the internet answers: check again after this */
#define PROBE_BAD_S 10   /* while it doesn't */
#define PROBE_RETRY_S 2  /* a first failure: again this soon, before "!" */
#define WORKING_MS 40000.0   /* after we turn it on: "connecting" at most this long without wifid saying so */
#define PROVEN_FILE "/tmp/rossini-net-ok"   /* the last proof's time, for the next of our apps (no grey flash as it opens) */
#define PROBE_DEFAULT \
	"curl -s -m 5 http://spectrum.s3.amazonaws.com/kindle-wifi/wifistub-eink.html 2>/dev/null | " \
	"grep -c 81ce4465-7167-4dcb-835b-dcc9e44c112a"
#define RADIO_DEFAULT \
	"for p in 'cmd wirelessEnable -i' 'wifid cmState -s' 'wifid signalStrength -s'; do set -- $p; " \
	"echo \"$(lipc-get-prop $3 com.lab126.$1 $2 2>/dev/null)\"; done"

/* (rossini.h) 1: the Kindle's Wi-Fi is its own network just now (the CyberSlate's Piggyback): nothing is connecting,
 * the arcs stay still (grey, the dot black) */
int (*wifi_own_net)(void);
static int own_net(void) { return wifi_own_net && wifi_own_net(); }
static int connecting(void) {   /* (the arcs light up in turn) */
	if (state != W_SEARCHING || radio == 0 || own_net()) return 0;
	char ip[32];
	if (wifi_ip(ip, sizeof(ip))) return 1;   /* (an address: its first checks are on their way) */
	if (working_since > 0) return 1;
	return !strncmp(cm, "CONNECTING", 10) || !strcmp(cm, "PENDING");
}
static int frame(void) { return (int)(now_ms() / 1000) % 3; }   /* 0–2 arcs lit (all three black = connected only) */
/* everything the icon's drawing depends on, as one number: a change = draw it again */
int wifi_look(void) { return state * 100 + (connecting() ? 10 + frame() : 0) + (state == W_ON ? bars : 0) + own_net() * 50; }

static void draw_icon_at(double x, double y, double w, double h) {
	fill_rect(x, y, w, h, WHITE);
	int anim = connecting(), lit = state == W_ON ? bars : anim ? frame() : 0;
	double cx = x + w / 2 - (state == W_NOINET ? 6 : 0), cy = y + h * 0.72;
	for (int i = 1; i <= 3; i++) {   /* (degrees clockwise from east) */
		int g = state == W_ON || anim ? (i <= lit ? BLACK : LIGHT) : GRAY;
		arc(cx, cy, 7.5 * i + 2, 3.6, 225, 315, g);
	}
	disc(cx, cy, 3.8, state == W_ON || state == W_NOINET || anim || own_net() ? BLACK : GRAY);
	if (state == W_OFF && !own_net()) line(cx - 17, cy - 30, cx + 17, cy + 2, 3.6, BLACK);
	if (state == W_NOINET) {   /* "!" to the right of the arcs */
		double ex = cx + 27;
		line(ex, cy - 27, ex, cy - 10, 4.2, BLACK);
		disc(ex, cy - 2.5, 2.7, BLACK);
	}
}
static void draw_icon(double x, double y, double w, double h) {   /* the header's slot (remembered for repaint) */
	lx = x, ly = y, lw = w, lh = h;
	shown_look = wifi_look();
	draw_icon_at(x, y, w, h);
}
/* the same icon anywhere (the Today page's bottom row), and its state: 0 off, 1 on but not connected (yet),
 * 2 connected, 3 an address but no internet */
void wifi_draw(double x, double y, double w, double h) { draw_icon_at(x, y, w, h); }
/* the header's slot is status.c's (2026-11-08: the battery under the arcs): it draws the arcs with wifi_arcs and
 * repaints the slot when wifi_repaint is called */
void (*wifi_repaint)(void);
void wifi_arcs(double x, double y, double w, double h) { shown_look = wifi_look(); draw_icon_at(x, y, w, h); }
int wifi_bars(void) { return bars; }
int wifi_state(void) { return state == W_ON ? 2 : state == W_OFF ? 0 : state == W_NOINET ? 3 : 1; }
static int now_state(void) {
	char ip[32];
	if (wifi_ip(ip, sizeof(ip))) return net == 1 ? W_ON : net == 0 && fails >= 2 ? W_NOINET : W_SEARCHING;
	net = -1, fails = 0;   /* (a new address gets new checks) */
	if (working_since > 0 && now_ms() - working_since < WORKING_MS) return W_SEARCHING;
	working_since = 0;
	return radio == 0 ? W_OFF : W_SEARCHING;
}
static void repaint(void) {   /* just the header's icon, if the screen in front has it (not the Today page: its own row) */
	if (wifi_repaint) { wifi_repaint(); return; }
	Rect r = header_extra_rect();
	if (rect_empty(r) || lw <= 0 || (header_extra_show && !header_extra_show()) || redraw_pending()) return;
	draw_icon(lx, ly, lw, lh);
	update(r, WF_GL16, 0);
}
static void refresh_state(void) {   /* the state now; a change: repaint and tell; a new frame: repaint */
	int s = now_state();
	if (s == W_ON || s == W_NOINET) working_since = 0;
	if (s != state) {
		state = s;
		repaint();
		if (wifi_changed) wifi_changed();
	} else if (wifi_look() != shown_look) repaint();
}
static void turn_on(const char *why) {
	const char *h = wifi_mode_held();
	if (h) { logm("wifi: on asked (%s): %s holds Wi-Fi off", why, h); return; }
	logm("wifi: on (%s)", why);
	lipc_set_bg("com.lab126.cmd", "wirelessEnable", "1");
	radio = 1, working_since = now_ms(), state = W_SEARCHING, turned_on = 1, cm[0] = 0;
	repaint();
	if (wifi_changed) wifi_changed();
}
static void got_radio(int st, const char *out, void *ctx) {   /* wirelessEnable \n cmState \n signalStrength ("4/5") */
	(void)st, (void)ctx;
	radio_busy = 0;
	char l[3][24] = {"", "", ""};
	for (int i = 0; i < 3 && out && *out; i++) {
		size_t n = strcspn(out, "\n");
		snprintf(l[i], sizeof(l[i]), "%.*s", (int)n, out);
		out += n + (out[n] == '\n');
	}
	radio = l[0][0] == '1' ? 1 : l[0][0] == '0' ? 0 : -1;
	snprintf(cm, sizeof(cm), "%s", l[1]);
	int sig = atoi(l[2]);   /* (of 5) */
	if (l[2][0]) bars = sig >= 4 ? 3 : sig == 3 ? 2 : 1;
	if (want_on) {
		want_on = 0;
		if (radio == 0) turn_on(want_why);
	}
	refresh_state();
}
static void ask_radio(void) {
	if (radio_busy) return;
	radio_busy = 1, asked_at = now_ms();
	spawn(env_or("WIFI_RADIO", RADIO_DEFAULT), got_radio, NULL);
}
static void proven(int ok) {   /* remembered for the next of our apps to open (a new process) */
	const char *f = env_or("WIFI_PROVEN_FILE", PROVEN_FILE);
	if (!ok) { unlink(f); return; }
	char t[32];
	snprintf(t, sizeof(t), "%lld", (long long)time(NULL));
	write_file(f, t);
}
static void got_probe(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	probe_busy = 0;
	int ok = out && atoi(out) > 0;
	char ip[32];
	if (!wifi_ip(ip, sizeof(ip))) return;   /* (the address went meanwhile: that says it all) */
	fails = ok ? 0 : fails + 1;
	if (ok != net && (ok || fails >= 2))
		logm("wifi: the internet %s", ok ? "answers" : "doesn't answer (an address, but no internet)");
	net = ok;
	if (ok) proven_at = now_ms();
	proven(ok);
	refresh_state();
}
static void probe(void) {
	if (probe_busy) return;
	probe_busy = 1, probed_at = now_ms();
	spawn(env_or("WIFI_PROBE", PROBE_DEFAULT), got_probe, NULL);
}
void wifi_tap(void) {   /* only ever on; "no internet": check again */
	if (state == W_NOINET) {
		probe();
		return;
	}
	if (state != W_OFF && radio != 0) return;
	if (wifi_user_switch) wifi_user_switch(1);   /* (the user's own on: the CyberSlate's needs hear it) */
	turn_on("tapped");
}
/* an app reached the internet just now (White Noise: relays connected; the Today page: a calendar or White Noise
 * sync): as good as a check that answered */
void wifi_note_online(void) {
	char ip[32];
	if (!wifi_ip(ip, sizeof(ip))) return;
	if (net != 1) logm("wifi: the internet answers (an app reached it)");
	net = 1, fails = 0, proven_at = now_ms();
	proven(1);
	refresh_state();
}
/* an app couldn't reach what it needs (White Noise: no relay): check the internet now, unless just done */
void wifi_check_soon(void) {
	if (now_ms() - probed_at > 5000) probe();
}

void wifi_icon_tick(void) {   /* from ui_tick_hook, once a second */
	int busy = state == W_SEARCHING || state == W_NOINET || working_since > 0;
	if (now_ms() - asked_at >= (wifi_events ? SAFETY_MS : busy ? 1000 : 3000) - 100) ask_radio();
	refresh_state();
	char ip[32];
	if (!wifi_ip(ip, sizeof(ip)) || probe_busy || (wifi_icon_visible && !wifi_icon_visible())) return;
	double since = now_ms() - (net == 1 ? (proven_at > probed_at ? proven_at : probed_at) : probed_at);
	double gap = net == 1 ? PROBE_OK_S : fails == 1 ? PROBE_RETRY_S : PROBE_BAD_S;
	if (net < 0 || since >= gap * 1000.0) probe();
}
/* the radio watcher's codes (main.c): cmStateChange's word → 0–4 (CMS), 9 any other */
int wifi_cm_code(const char *s) {
	for (int i = 0; i < 5; i++) {
		size_t n = strlen(CMS[i]);
		if (!strncmp(s, CMS[i], n) && (s[n] == '"' || s[n] == 0 || s[n] == '\n')) return i;
	}
	return 9;
}
/* a change, as it happens: 1 wirelessEnable (0/1), 2 signalStrength (of 5), 3 cmState (wifi_cm_code) */
void wifi_event(int kind, int v) {
	if (kind == 1) {
		if (radio != v) logm("wifi: radio %s (event)", v ? "on" : "off");
		radio = v;
	} else if (kind == 2) {
		if (v > 0) bars = v >= 4 ? 3 : v == 3 ? 2 : 1;
	} else if (kind == 3) {
		if (v > 4) { ask_radio(); return; }   /* (a word we don't know: its string from wifid) */
		if (strcmp(cm, CMS[v])) logm("wifi: %s (event)", CMS[v]);
		snprintf(cm, sizeof(cm), "%s", CMS[v]);
	}
	refresh_state();
}
void wifi_ask_now(void) { ask_radio(); }   /* (the watcher restarted: what it missed) */
int wifi_online(void) {
	char ip[32];
	return wifi_ip(ip, sizeof(ip));
}
/* The CyberSlate (2026-11-14, docs/plan-smart-wifi.md): its wifi_need.c decides when Wi-Fi is on; wifi_auto_on (an
 * app that wants the internet: Bitcoin's stale numbers, Hotspot Hunt, Add audiobooks…) goes to its hook, and the
 * user's own switch (the control center's, Wi-Fi's) tells wifi_user_switch. Bitchit sets neither: on for the session */
void (*wifi_auto_on_hook)(void);
int wifi_radio(void) { return radio; }   /* wirelessEnable: 1 on, 0 off, -1 not known yet */
void wifi_on_if_off(const char *why) {   /* on, if it's off (asked first: the answer turns it on) */
	snprintf(want_why, sizeof(want_why), "%s", why);
	want_on = 1;
	if (!radio_busy) ask_radio();
}
void wifi_auto_on(void) {   /* (after wifi_icon_setup: its question about the radio answers this too) */
	if (wifi_auto_on_hook) { wifi_auto_on_hook(); return; }
	wifi_on_if_off("opening");
}
/* the session ends (the process exits): if we turned Wi-Fi on, off from a detached shell, 2 s later, after any curl
 * of ours (an event being saved, a calendar sync) and wnkit (White Noise sending what's still pending as it stops:
 * ≤ 15 s, ≤ 45 s in all) are done, unless by then one of our apps is up (launch.sh closes one to start another: its
 * pid file names the new one; ours is gone) or SSH is on (it needs Wi-Fi). On already when we started (or we never
 * heard whether it was): left as it was */
void wifi_off_later(void) {
	if (!turned_on) {
		logm("wifi: left as it was (we didn't turn it on)");
		return;
	}
	char cmd[800];
	snprintf(cmd, sizeof(cmd),
		 "sleep 2; i=0; while [ $i -lt 45 ] && { pidof curl >/dev/null || "
		 "{ k=$(cat /var/run/wnkit.pid 2>/dev/null) && [ -n \"$k\" ] && [ -d /proc/$k ]; }; }; do sleep 1; i=$((i + 1)); done; "
		 "for f in /tmp/rossini-app.pid /var/run/kssh.pid; do p=$(cat $f 2>/dev/null); "
		 "[ -n \"$p\" ] && [ \"$p\" != %d ] && kill -0 \"$p\" 2>/dev/null && exit 0; done; "
		 "lipc-set-prop com.lab126.cmd wirelessEnable 0",
		 (int)getpid());
	logm("wifi: off in 2 s (closing), once curl and wnkit are done, unless SSH or another of our apps is up by then");
	run_bg(cmd);
}
/* Wi-Fi off that keeps Bluetooth (2026-11-14, the user: "If we turn off wifi but have a bluetooth device connected we
 * should get bluetooth to auto turn back on"): off is airplane mode (wifid's own off doesn't stick), which takes
 * Bluetooth down; if it was on (btfd's BTstate read just before: the screen asking may not know it yet) it is turned
 * on again 2 s later (BTenable 1:6, as Amazon's Settings send; it runs in airplane mode), once more at 6 s if it's
 * still off: the last headphones reconnect by themselves (~6 s). The CyberSlate's (wifi_off_keeps_bt, its
 * prog_init); Bitchit's panel keeps its "Tap again: Bluetooth too" */
int wifi_off_keeps_bt;
void wifi_off(const char *why) {
	turned_on = 0;   /* (off now: nothing for wifi_off_later to do) */
	if (bt_mode_held()) {   /* (No emissions: Bluetooth stays down with it) */
		logm("wifi: off (%s); Bluetooth held off too (%s)", why, bt_mode_held());
		run_bg("lipc-set-prop com.lab126.cmd wirelessEnable 0 2>/dev/null");
		return;
	}
	logm("wifi: off (%s); Bluetooth on again if it was on", why);
	run_bg("b=$(lipc-get-prop com.lab126.btfd BTstate 2>/dev/null); lipc-set-prop com.lab126.cmd wirelessEnable 0 2>/dev/null; "
	       "[ \"$b\" = 1 ] || [ \"$b\" = 2 ] || exit 0; sleep 2; lipc-set-prop com.lab126.btfd BTenable 1:6 2>/dev/null; "
	       "i=0; while [ $i -lt 8 ]; do sleep 1; i=$((i+1)); s=$(lipc-get-prop com.lab126.btfd BTstate 2>/dev/null); "
	       "[ -n \"$s\" ] && [ \"$s\" != 0 ] && exit 0; [ $i = 4 ] && lipc-set-prop com.lab126.btfd BTenable 1:6 2>/dev/null; done");
}
void wifi_icon_setup(void) {
	header_extra_w = 64;
	header_extra_draw = draw_icon;
	header_extra_tap = wifi_tap;
	ask_radio();
	char t[32], ip[32];   /* (proven in the last minute by one of ours, and still an address: connected, no grey flash) */
	if (wifi_ip(ip, sizeof(ip)) && read_file(env_or("WIFI_PROVEN_FILE", PROVEN_FILE), t, sizeof(t)) > 0) {
		long long age = (long long)time(NULL) - atoll(t);
		if (age >= 0 && age < PROBE_OK_S) net = 1, proven_at = now_ms() - age * 1000.0;
	}
	state = now_state();
}
