/*
 * wifi.c — header Wi-Fi status icon (drawn in status.c's header slot via ui.c header_extra_*), standalone wifi_draw,
 * internet reachability probing, and radio on/off helpers.
 *
 * Wi-Fi policy: on CyberSlate, wifi_need.c decides when Wi-Fi stays on via wifi_auto_on_hook and wifi_user_switch.
 * When those hooks are unset, wifi.c falls back to session-wide management: turning Wi-Fi on when needed and turning
 * it back off on exit (wifi_off_later) if this process turned it on and neither SSH nor another app is running.
 *
 * The header icon can only turn Wi-Fi ON (never off): tapping when off sets com.lab126.cmd wirelessEnable 1; tapping
 * when on but disconnected nudges com.lab126.cmd ensureConnection wifi; tapping "no internet" re-probes immediately;
 * otherwise no-op. Visual states:
 *   connected      black arcs per wifid signalStrength (4–5/5: three; 3/5: two; less: one), remaining arcs light grey:
 *                  has an IP address and internet probe succeeded;
 *   connecting     arcs animate 0–2 one step per second (never all three): radio turning on, wifid CONNECTING/PENDING,
 *                  or IP acquired with initial probe still in flight;
 *   on, no network grey arcs, static (radio on, no IP, not connecting);
 *   no internet    grey arcs with a black "!" (has IP but two consecutive probes failed; tapping re-probes);
 *   off            grey arcs struck through (airplane mode: com.lab126.cmd wirelessEnable 0, which also drops
 *                  Bluetooth; wifid's own `enable 0` does not stick because cmd reconnects within seconds).
 *
 * Radio state updates are event-driven via main.c's radio watcher (lipc-wait-event on cmd wirelessEnableChanged and
 * wifid cmStateChange / signalStrength → wifi_event); wifid is queried via lipc-get-prop only at startup, on unknown
 * cmState, and every 5 minutes as a safety net (each lipc-get-prop call costs ~60 ms CPU, or ~2.6% of a core if
 * polled continuously; setting wifi_events = 0 enables fallback polling). The IP address is checked via ioctl once a
 * second. State changes repaint the icon and notify wifi_changed.
 *
 * Internet reachability probe: fetches Amazon wifid's own stub URL (kdb PROBE_HOST + PROBE_PATH:
 * http://spectrum.s3.amazonaws.com/kindle-wifi/wifistub-eink.html, 419 bytes, ~0.2 s) and checks its fixed UUID so
 * captive portals cannot spoof it. Triggered when an IP appears; a first failure retries after 2 s before showing "!"
 * (DNS is often not ready the instant DHCP finishes); then re-checked every 60 s while online (10 s while offline),
 * only while wifi_icon_visible, in a background curl (spawn). wifi_note_online() marks online immediately when an app
 * succeeds on its own. WIFI_PROBE and WIFI_RADIO override the commands for host tests. The last proof timestamp is
 * saved in /tmp/cyberslate/net-ok so a newly launched process starts connected without a grey flash if under 1 min old.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ui.h"
#include "cyberslate.h"

enum { W_OFF, W_SEARCHING, W_ON, W_NOINET };
static int state = W_SEARCHING, radio = -1, radio_busy, want_on;   /* radio: wirelessEnable, -1 unknown */
static char want_why[32] = "opening";   /* (what wanted it on: the log's) */
void (*wifi_user_switch)(int on);   /* hook notified on manual Wi-Fi toggle (wifi_need.c) */
const char *(*radio_hold_hook)(int which);   /* (cyberslate.h) */
const char *wifi_mode_held(void) { return radio_hold_hook ? radio_hold_hook(1) : NULL; }   /* (cyberslate.h; 1: RADIO_WIFI) */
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
static int awake = 1, was_online;
static double disc_since, ensure_at = -1e9, join_until;
static int ensure_tries;
int wifi_events;   /* main.c's radio watcher is up: wifid is told about, not asked (every 5 min, a safety net) */
#define SAFETY_MS 300000.0
static const char *const CMS[] = {"NA", "READY", "PENDING", "CONNECTING", "CONNECTED"};
static int shown_look = -1;   /* what the header's icon shows (wifi_look) */

#define PROBE_OK_S 60    /* while the internet answers: check again after this */
#define PROBE_BAD_S 10   /* while it doesn't */
#define PROBE_RETRY_S 2  /* a first failure: again this soon, before "!" */
#define WORKING_MS 40000.0   /* after we turn it on: "connecting" at most this long without wifid saying so */
#define ENSURE_GAP_MS 15000.0   /* minimum interval between cmd ensureConnection wifi nudges */
#define ENSURE_IDLE_MS 4000.0   /* wait after READY/NA disconnect before first auto-nudge */
#define ENSURE_STALL_MS 15000.0 /* wait if stuck in PENDING/CONNECTING with no IP before nudging */
#define ENSURE_MAX 3            /* max automatic nudges per disconnect (stops if no saved network is in range) */
#define JOIN_GUARD_MS 35000.0   /* suppress generic ensure while app_wifinets.c joins a specific netid */
static double scale_ms(double ms) {   /* CYBERSLATE_WIFI_SCALE speeds up timers in host tests */
	static double k = -1;
	if (k < 0) k = getenv("CYBERSLATE_WIFI_SCALE") ? atof(getenv("CYBERSLATE_WIFI_SCALE")) : 1, k = k > 0 ? k : 1;
	return ms * k;
}
#define PROVEN_FILE run_path("net-ok")   /* the last proof's time, for the next of our apps (no grey flash as it opens) */
#define PROBE_DEFAULT \
	"(command -v curl >/dev/null 2>&1 && curl -s -m 5 http://spectrum.s3.amazonaws.com/kindle-wifi/wifistub-eink.html 2>/dev/null || " \
	"wget -qO- -T 5 http://spectrum.s3.amazonaws.com/kindle-wifi/wifistub-eink.html 2>/dev/null) | " \
	"grep -c 81ce4465-7167-4dcb-835b-dcc9e44c112a"
#define RADIO_DEFAULT \
	"for p in 'cmd wirelessEnable -i' 'wifid cmState -s' 'wifid signalStrength -s'; do set -- $p; " \
	"echo \"$(lipc-get-prop $3 com.lab126.$1 $2 2>/dev/null)\"; done"

/* (cyberslate.h) 1: the Kindle's Wi-Fi is its own network just now (the CyberSlate's Piggyback): nothing is connecting,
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
/* status.c owns the header slot (drawing the battery under the arcs): it draws the arcs with wifi_arcs and
 * repaints the slot when wifi_repaint is called */
void (*wifi_repaint)(void);
void wifi_arcs(double x, double y, double w, double h) { shown_look = wifi_look(); draw_icon_at(x, y, w, h); }
int wifi_bars(void) { return bars; }
int wifi_state(void) { return state == W_ON ? 2 : state == W_OFF ? 0 : state == W_NOINET ? 3 : 1; }
int wifi_connecting(void) { return connecting(); }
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
int wifi_online(void) {
	char ip[32];
	return wifi_ip(ip, sizeof(ip));
}
static int ensure_allowed(void) {
	if (!awake || radio != 1 || own_net() || wifi_mode_held()) return 0;
	if (join_until > 0 && now_ms() < join_until) return 0;
	if (wifi_online() || !strcmp(cm, "CONNECTED")) return 0;
	return 1;
}
/* Amazon runs wpa_supplicant with auto-connect disabled, so after a roam/deauth glitch or a wake-time PENDING stall,
 * wifid can remain idle in READY/PENDING indefinitely with wirelessEnable=1 until cmd ensureConnection wifi nudges it. */
static int ensure_now(const char *why) {
	if (!ensure_allowed()) return 0;
	double t = now_ms();
	if (t - ensure_at < scale_ms(ENSURE_GAP_MS)) return 0;
	ensure_at = t, working_since = t;
	logm("wifi: ensure (%s; cm=%s)", why, cm[0] ? cm : "?");
	if (netd_active()) netd_cmd("ensure", NULL, 0);
	else lipc_set_str_bg("com.lab126.cmd", "ensureConnection", "wifi");
	state = W_SEARCHING;
	repaint();
	if (wifi_changed) wifi_changed();
	return 1;
}
static void turn_on(const char *why) {
	const char *h = wifi_mode_held();
	if (h) { logm("wifi: on asked (%s): %s holds Wi-Fi off", why, h); return; }
	logm("wifi: on (%s)", why);
	if (netd_active()) netd_cmd("on", NULL, 0);
	else lipc_set_bg("com.lab126.cmd", "wirelessEnable", "1");
	radio = 1, working_since = now_ms(), disc_since = now_ms(), ensure_tries = 0, state = W_SEARCHING, turned_on = 1, cm[0] = 0;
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
		else if (radio == 1 && ensure_now(want_why)) ensure_tries = 1;
	}
	refresh_state();
}
static void ask_radio(void) {
	if (radio_busy) return;
	asked_at = now_ms();
	if (!getenv("WIFI_RADIO") && netd_active()) {
		int r = -1, sig = 0;
		char st[24] = "", b[96];
		if (netd_status(&r, st, sizeof(st), &sig, NULL, 0, NULL, 0) == 0) {
			snprintf(b, sizeof(b), "%d\n%s\n%d/5\n", r, st, sig);
			got_radio(0, b, NULL);
			return;
		}
	}
	radio_busy = 1;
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
void wifi_tap(void) {   /* only ever on; disconnected: nudge reconnect; "no internet": check again */
	if (state == W_NOINET) {
		probe();
		return;
	}
	if (radio == 1 && !wifi_online() && !own_net()) {
		if (wifi_mode_held()) return;
		if (wifi_user_switch) wifi_user_switch(1);
		ensure_at = -1e9, ensure_tries = 0;
		if (cm[0] && strcmp(cm, "CONNECTED") != 0) {
			if (ensure_now("tapped")) ensure_tries = 1;
		} else {
			snprintf(want_why, sizeof(want_why), "tapped");
			want_on = 1;
			if (!radio_busy) ask_radio();
		}
		return;
	}
	if (state != W_OFF && radio != 0) return;
	if (wifi_user_switch) wifi_user_switch(1);   /* notify manual turn-on hook (wifi_need.c) */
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
	double t = now_ms();
	int busy = state == W_SEARCHING || state == W_NOINET || working_since > 0;
	if (t - asked_at >= (wifi_events ? SAFETY_MS : busy ? 1000 : 3000) - 100) ask_radio();
	refresh_state();
	char ip[32];
	int online = wifi_ip(ip, sizeof(ip));
	if (online) {
		was_online = 1, disc_since = 0, ensure_tries = 0;
		if (probe_busy || (wifi_icon_visible && !wifi_icon_visible())) return;
		double since = t - (net == 1 ? (proven_at > probed_at ? proven_at : probed_at) : probed_at);
		double gap = net == 1 ? PROBE_OK_S : fails == 1 ? PROBE_RETRY_S : PROBE_BAD_S;
		if (net < 0 || since >= gap * 1000.0) probe();
		return;
	}
	if (was_online) {   /* IP dropped: refresh wifid state in case cmStateChange was missed */
		was_online = 0, disc_since = t, ensure_tries = 0;
		if (!strcmp(cm, "CONNECTED")) ask_radio();
	}
	if (!ensure_allowed()) {
		if (radio == 0 || !awake) disc_since = 0;
		return;
	}
	if (disc_since <= 0) disc_since = t;
	if (ensure_tries < ENSURE_MAX) {
		static const double RETRY_MS[ENSURE_MAX] = {ENSURE_IDLE_MS, 20000.0, 60000.0};
		int pending = !cm[0] || !strcmp(cm, "PENDING") || !strncmp(cm, "CONNECTING", 10);
		double wait = ensure_tries == 0 && pending ? scale_ms(ENSURE_STALL_MS) : scale_ms(RETRY_MS[ensure_tries]);
		double ref = ensure_tries == 0 ? disc_since : ensure_at;
		if (t - ref >= wait && ensure_now(pending ? "stalled" : "reconnect")) ensure_tries++;
	}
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
		if (v == 1 && !wifi_online()) working_since = now_ms(), disc_since = now_ms(), ensure_tries = 0;
		else if (v == 0) working_since = 0, disc_since = 0, ensure_tries = 0;
	} else if (kind == 2) {
		if (v > 0) bars = v >= 4 ? 3 : v == 3 ? 2 : 1;
	} else if (kind == 3) {
		if (v > 4) { ask_radio(); return; }   /* (a word we don't know: its string from wifid) */
		if (strcmp(cm, CMS[v])) logm("wifi: %s (event)", CMS[v]);
		snprintf(cm, sizeof(cm), "%s", CMS[v]);
		/* wifid emits CONNECTED only after activating DNS and passing its own internet probe; re-probe immediately
		 * so an early pre-DNS failure does not hold "No internet" / "Connecting…" for up to PROBE_BAD_S. */
		if (v == 4 && wifi_online() && net != 1 && !probe_busy) fails = 0, probe();
		else if (v <= 1 && radio == 1 && !wifi_online() && disc_since <= 0) disc_since = now_ms(), ensure_tries = 0;
	}
	refresh_state();
}
void wifi_ask_now(void) { ask_radio(); }   /* (the watcher restarted: what it missed) */
void wifi_sleeping(void) { awake = 0, disc_since = 0; }
void wifi_woke(void) {
	awake = 1, disc_since = 0, ensure_tries = 0;
	ask_radio();
}
void wifi_note_joining(int active) { join_until = active ? now_ms() + JOIN_GUARD_MS : 0; }
void wifi_ensure(const char *why) {
	if (wifi_mode_held() || own_net() || wifi_online()) return;
	if (now_ms() - ensure_at >= scale_ms(ENSURE_GAP_MS)) ensure_tries = 0;
	if (radio == 1 && cm[0] && strcmp(cm, "CONNECTED") != 0) {
		if (ensure_now(why)) ensure_tries = 1;
		return;
	}
	snprintf(want_why, sizeof(want_why), "%s", why);
	want_on = 1;
	if (!radio_busy) ask_radio();
}
/* Hooks for demand-based Wi-Fi management (wifi_need.c): wifi_auto_on routes app requests to wifi_auto_on_hook, and
 * manual switches notify wifi_user_switch. When unset, Wi-Fi stays on for the session. */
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
	if (!turned_on || wifi_user_switch) {
		logm("wifi: left as it was");
		return;
	}
	char cmd[900];
	snprintf(cmd, sizeof(cmd),
		 "sleep 2; i=0; while [ $i -lt 45 ] && { pidof curl >/dev/null || "
		 "{ k=$(cat /var/run/wnkit.pid 2>/dev/null) && [ -n \"$k\" ] && [ -d /proc/$k ]; }; }; do sleep 1; i=$((i + 1)); done; "
		 "for f in /tmp/cyberslate/app.pid /var/run/kssh.pid; do p=$(cat $f 2>/dev/null); "
		 "[ -n \"$p\" ] && [ \"$p\" != %d ] && kill -0 \"$p\" 2>/dev/null && exit 0; done; "
		 "%s",
		 (int)getpid(),
		 netd_active() ? "/mnt/us/cyberslate/bin/cyberslate-netd --cmd off 2>/dev/null"
			       : "lipc-set-prop com.lab126.cmd wirelessEnable 0");
	logm("wifi: off in 2 s (closing), once curl and wnkit are done, unless SSH or another of our apps is up by then");
	run_bg(cmd);
}
/* Turn Wi-Fi off while preserving Bluetooth: turning Wi-Fi off requires airplane mode (wifid's enable 0 does not
 * stick), which also drops Bluetooth. If btfd reports BTstate 1 or 2 just beforehand, re-enable Bluetooth 2 s later
 * via BTenable 1:6 (which works in airplane mode) and retry at 6 s if still off; paired headphones reconnect in ~6 s.
 * When wifi_off_keeps_bt is set, callers rely on this to keep Bluetooth running. */
int wifi_off_keeps_bt;
void wifi_off(const char *why) {
	turned_on = 0, working_since = 0, disc_since = 0, ensure_tries = ENSURE_MAX;   /* (suppress ensure while shutting down) */
	if (netd_active()) {
		/* Under cyberslate-netd, Wi-Fi powers down independently of Bluetooth (no airplane-mode bounce needed). */
		logm("wifi: off (%s; via cyberslate-netd, Bluetooth untouched)", why);
		netd_cmd("off", NULL, 0);
		radio = 0, cm[0] = 0;
		refresh_state();
		return;
	}
	if (bt_mode_held()) {   /* (No emissions: Bluetooth stays down with it) */
		logm("wifi: off (%s); Bluetooth held off too (%s)", why, bt_mode_held());
		run_bg("lipc-set-prop -i com.lab126.cmd wirelessEnable 0 2>/dev/null");
		return;
	}
	logm("wifi: off (%s); Bluetooth on again if it was on", why);
	run_bg("b=$(lipc-get-prop -i com.lab126.btfd BTstate 2>/dev/null); lipc-set-prop -i com.lab126.cmd wirelessEnable 0 2>/dev/null; "
	       "[ \"$b\" = 1 ] || [ \"$b\" = 2 ] || exit 0; sleep 2; lipc-set-prop -s com.lab126.btfd BTenable 1:6 2>/dev/null; "
	       "i=0; while [ $i -lt 8 ]; do sleep 1; i=$((i+1)); s=$(lipc-get-prop -i com.lab126.btfd BTstate 2>/dev/null); "
	       "[ -n \"$s\" ] && [ \"$s\" != 0 ] && exit 0; [ $i = 4 ] && lipc-set-prop -s com.lab126.btfd BTenable 1:6 2>/dev/null; done");
}
void wifi_icon_setup(void) {
	header_extra_w = 64;
	header_extra_draw = draw_icon;
	header_extra_tap = wifi_tap;
	ask_radio();
	char t[32], ip[32];   /* (proven in the last minute by one of ours, and still an address: connected, no grey flash) */
	was_online = wifi_ip(ip, sizeof(ip));
	if (was_online && read_file(env_or("WIFI_PROVEN_FILE", PROVEN_FILE), t, sizeof(t)) > 0) {
		long long age = (long long)time(NULL) - atoll(t);
		if (age >= 0 && age < PROBE_OK_S) net = 1, proven_at = now_ms() - age * 1000.0;
	}
	state = now_state();
}
