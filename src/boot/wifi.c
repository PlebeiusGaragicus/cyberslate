/*
 * wifi.c — header Wi-Fi status icon, internet reachability probing, and radio on/off helpers via cyberslate-netd.
 *
 * Wi-Fi policy: wifi_need.c decides when Wi-Fi stays on via wifi_auto_on_hook and wifi_user_switch.
 * The header icon can only turn Wi-Fi ON (never off): tapping when off turns on Wi-Fi via cyberslate-netd; tapping
 * when on but disconnected nudges `ensure`; tapping "no internet" re-probes immediately.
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
static int state = W_SEARCHING, radio = -1, radio_busy, want_on;
static char want_why[32] = "opening";
void (*wifi_user_switch)(int on);
const char *(*radio_hold_hook)(int which);
const char *wifi_mode_held(void) { return radio_hold_hook ? radio_hold_hook(1) : NULL; }
const char *wifi_off_say(const char *otherwise) {
	static char b[64];
	if (!wifi_mode_held()) return otherwise;
	snprintf(b, sizeof(b), "%s: Wi-Fi is off", wifi_mode_held());
	return b;
}
const char *bt_mode_held(void) { return radio_hold_hook ? radio_hold_hook(2) : NULL; }
static int bars = 3;
static char cm[24];
static int turned_on;
static int net = -1, fails, probe_busy;
static double probed_at, proven_at, asked_at;
void (*wifi_changed)(void);
int (*wifi_icon_visible)(void);
static double working_since, lx, ly, lw, lh;
static int awake = 1, was_online;
static double disc_since, ensure_at = -1e9, join_until;
static int ensure_tries;
int wifi_events;
#define SAFETY_MS 300000.0
static const char *const CMS[] = {"NA", "READY", "PENDING", "CONNECTING", "CONNECTED"};
static int shown_look = -1;

#define PROBE_OK_S 60
#define PROBE_BAD_S 10
#define PROBE_RETRY_S 2
#define WORKING_MS 40000.0
#define ENSURE_GAP_MS 15000.0
#define ENSURE_IDLE_MS 4000.0
#define ENSURE_STALL_MS 15000.0
#define ENSURE_MAX 3
#define JOIN_GUARD_MS 35000.0
static double scale_ms(double ms) {
	static double k = -1;
	if (k < 0) k = getenv("CYBERSLATE_WIFI_SCALE") ? atof(getenv("CYBERSLATE_WIFI_SCALE")) : 1, k = k > 0 ? k : 1;
	return ms * k;
}
#define PROVEN_FILE run_path("net-ok")
#define PROBE_DEFAULT \
	"(command -v curl >/dev/null 2>&1 && curl -s -m 5 http://connectivitycheck.gstatic.com/generate_204 -w '%{http_code}' -o /dev/null 2>/dev/null || " \
	"wget -qS --spider -T 5 http://connectivitycheck.gstatic.com/generate_204 2>&1) | grep -c '204'"

int (*wifi_own_net)(void);
static int own_net(void) { return wifi_own_net && wifi_own_net(); }
static int connecting(void) {
	if (state != W_SEARCHING || radio == 0 || own_net()) return 0;
	char ip[32];
	if (wifi_ip(ip, sizeof(ip))) return 1;
	if (working_since > 0) return 1;
	return !strncmp(cm, "CONNECTING", 10) || !strcmp(cm, "PENDING");
}
static int frame(void) { return (int)(now_ms() / 1000) % 3; }
int wifi_look(void) { return state * 100 + (connecting() ? 10 + frame() : 0) + (state == W_ON ? bars : 0) + own_net() * 50; }

static void draw_icon_at(double x, double y, double w, double h) {
	fill_rect(x, y, w, h, WHITE);
	int anim = connecting(), lit = state == W_ON ? bars : anim ? frame() : 0;
	double cx = x + w / 2 - (state == W_NOINET ? 6 : 0), cy = y + h * 0.72;
	for (int i = 1; i <= 3; i++) {
		int g = state == W_ON || anim ? (i <= lit ? BLACK : LIGHT) : GRAY;
		arc(cx, cy, 7.5 * i + 2, 3.6, 225, 315, g);
	}
	disc(cx, cy, 3.8, state == W_ON || state == W_NOINET || anim || own_net() ? BLACK : GRAY);
	if (state == W_OFF && !own_net()) line(cx - 17, cy - 30, cx + 17, cy + 2, 3.6, BLACK);
	if (state == W_NOINET) {
		double ex = cx + 27;
		line(ex, cy - 27, ex, cy - 10, 4.2, BLACK);
		disc(ex, cy - 2.5, 2.7, BLACK);
	}
}
static void draw_icon(double x, double y, double w, double h) {
	lx = x, ly = y, lw = w, lh = h;
	shown_look = wifi_look();
	draw_icon_at(x, y, w, h);
}
void (*wifi_repaint)(void);
void wifi_arcs(double x, double y, double w, double h) { shown_look = wifi_look(); draw_icon_at(x, y, w, h); }
int wifi_state(void) { return state == W_ON ? 2 : state == W_OFF ? 0 : state == W_NOINET ? 3 : 1; }
int wifi_connecting(void) { return connecting(); }
static int now_state(void) {
	char ip[32];
	if (wifi_ip(ip, sizeof(ip))) return net == 1 ? W_ON : net == 0 && fails >= 2 ? W_NOINET : W_SEARCHING;
	net = -1, fails = 0;
	if (working_since > 0 && now_ms() - working_since < WORKING_MS) return W_SEARCHING;
	working_since = 0;
	return radio == 0 ? W_OFF : W_SEARCHING;
}
static void repaint(void) {
	if (wifi_repaint) { wifi_repaint(); return; }
	Rect r = header_extra_rect();
	if (rect_empty(r) || lw <= 0 || (header_extra_show && !header_extra_show()) || redraw_pending()) return;
	draw_icon(lx, ly, lw, lh);
	update(r, WF_GL16, 0);
}
static void refresh_state(void) {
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
static int ensure_now(const char *why) {
	if (!ensure_allowed()) return 0;
	double t = now_ms();
	if (t - ensure_at < scale_ms(ENSURE_GAP_MS)) return 0;
	ensure_at = t, working_since = t;
	logm("wifi: ensure (%s; cm=%s)", why, cm[0] ? cm : "?");
	if (netd_active()) netd_cmd("ensure", NULL, 0);
	state = W_SEARCHING;
	repaint();
	if (wifi_changed) wifi_changed();
	return 1;
}
static void turn_on(const char *why) {
	const char *h = wifi_mode_held();
	if (h) { logm("wifi: on asked (%s): %s holds Wi-Fi off", why, h); return; }
	/* (the daemon may refuse: it is hosting the slate's own network. Then nothing is on, and nothing here says it is) */
	if (netd_active() && netd_cmd("on", NULL, 0) != 0) { logm("wifi: on asked (%s): the Wi-Fi daemon refused", why); return; }
	logm("wifi: on (%s)", why);
	radio = 1, working_since = now_ms(), disc_since = now_ms(), ensure_tries = 0, state = W_SEARCHING, turned_on = 1, cm[0] = 0;
	repaint();
	if (wifi_changed) wifi_changed();
}
static void got_radio(int st, const char *out, void *ctx) {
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
	int sig = atoi(l[2]);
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
	const char *ov = getenv("WIFI_RADIO");
	if (ov && *ov) {
		radio_busy = 1;
		spawn(ov, got_radio, NULL);
		return;
	}
	if (netd_active()) {
		int r = -1, sig = 0;
		char st[24] = "", b[96];
		if (netd_status(&r, st, sizeof(st), &sig, NULL, 0, NULL, 0) == 0) {
			snprintf(b, sizeof(b), "%d\n%s\n%d/5\n", r, st, sig);
			got_radio(0, b, NULL);
		}
	}
}
static void proven(int ok) {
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
	if (!wifi_ip(ip, sizeof(ip))) return;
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
void wifi_tap(void) {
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
	if (wifi_user_switch) wifi_user_switch(1);
	turn_on("tapped");
}
void wifi_note_online(void) {
	char ip[32];
	if (!wifi_ip(ip, sizeof(ip))) return;
	if (net != 1) logm("wifi: the internet answers (an app reached it)");
	net = 1, fails = 0, proven_at = now_ms();
	proven(1);
	refresh_state();
}
void wifi_check_soon(void) {
	if (now_ms() - probed_at > 5000) probe();
}

void wifi_icon_tick(void) {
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
	if (was_online) {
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
int wifi_cm_code(const char *s) {
	for (int i = 0; i < 5; i++) {
		size_t n = strlen(CMS[i]);
		if (!strncmp(s, CMS[i], n) && (s[n] == '"' || s[n] == 0 || s[n] == '\n')) return i;
	}
	return 9;
}
/* The daemon gave up looking for a network (15 minutes with none joined: its `gaveup`) and switched the radio off.
 * Awake and in standby Wi-Fi is on, so whatever switched it off, it is asked for again at the charger, at a wake,
 * when the slate comes back to awake, and when the owner asks: wifi_retry. Why it is off is the daemon's to know and
 * nothing is kept of it here; what holds it off (Boondocking, the owner's own switch) is asked each time. */
void wifi_gave_up(void) { logm("wifi: no network found in 15 minutes: off until the charger, a wake or a tap"); }
void wifi_retry(const char *why) {
	if (!awake) return;   /* (a sleeping slate is off: the charger plugged in under the sleep screen switches nothing on) */
	if (wifi_mode_held() || wifi_held()) return;   /* (Boondocking, or switched off by hand: stays off) */
	if (radio == 0) logm("wifi: looking again (%s)", why);
	wifi_on_if_off(why);
}
void wifi_event(int kind, int v) {
	if (kind == 1) {
		if (radio != v) logm("wifi: radio %s (event)", v ? "on" : "off");
		radio = v;
		if (v == 1 && !wifi_online()) working_since = now_ms(), disc_since = now_ms(), ensure_tries = 0;
		else if (v == 0) working_since = 0, disc_since = 0, ensure_tries = 0;
	} else if (kind == 2) {
		if (v > 0) bars = v >= 4 ? 3 : v == 3 ? 2 : 1;
	} else if (kind == 3) {
		if (v > 4) { ask_radio(); return; }
		if (strcmp(cm, CMS[v])) logm("wifi: %s (event)", CMS[v]);
		snprintf(cm, sizeof(cm), "%s", CMS[v]);
		if (v == 4 && wifi_online() && net != 1 && !probe_busy) fails = 0, probe();
		else if (v <= 1 && radio == 1 && !wifi_online() && disc_since <= 0) disc_since = now_ms(), ensure_tries = 0;
	}
	refresh_state();
}
void wifi_ask_now(void) { ask_radio(); }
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
void (*wifi_auto_on_hook)(void);
int wifi_radio(void) { return radio; }
void wifi_on(const char *why) { turn_on(why); }
void wifi_on_if_off(const char *why) {
	snprintf(want_why, sizeof(want_why), "%s", why);
	want_on = 1;
	if (!radio_busy) ask_radio();
}
void wifi_auto_on(void) {
	if (wifi_auto_on_hook) { wifi_auto_on_hook(); return; }
	wifi_on_if_off("opening");
}
void wifi_off_later(void) {
	if (!turned_on || wifi_user_switch) {
		logm("wifi: left as it was");
		return;
	}
	if (netd_active()) {
		char cmd[900];
		snprintf(cmd, sizeof(cmd),
			 "sleep 2; i=0; while [ $i -lt 45 ] && { pidof curl >/dev/null || "
			 "{ k=$(cat /var/run/wnkit.pid 2>/dev/null) && [ -n \"$k\" ] && [ -d /proc/$k ]; }; }; do sleep 1; i=$((i + 1)); done; "
			 "for f in /tmp/cyberslate/app.pid /var/run/kssh.pid; do p=$(cat $f 2>/dev/null); "
			 "[ -n \"$p\" ] && [ \"$p\" != %d ] && kill -0 \"$p\" 2>/dev/null && exit 0; done; "
			 "%s/bin/cyberslate-netd --cmd off 2>/dev/null",
			 (int)getpid(), cs_dir);
		logm("wifi: off in 2 s (closing), once curl and wnkit are done, unless SSH or another app is up");
		run_bg(cmd);
	}
}
int wifi_off_keeps_bt = 1;
void wifi_off(const char *why) {
	turned_on = 0, working_since = 0, disc_since = 0, ensure_tries = ENSURE_MAX;
	want_on = 0;   /* (an on asked for and not yet answered is not done after this) */
	logm("wifi: off (%s; via cyberslate-netd, Bluetooth untouched)", why);
	if (netd_active()) netd_cmd("off", NULL, 0);
	radio = 0, cm[0] = 0;
	refresh_state();
}
void wifi_icon_setup(void) {
	header_extra_w = 64;
	header_extra_draw = draw_icon;
	header_extra_tap = wifi_tap;
	ask_radio();
	char t[32], ip[32];
	was_online = wifi_ip(ip, sizeof(ip));
	if (was_online && read_file(env_or("WIFI_PROVEN_FILE", PROVEN_FILE), t, sizeof(t)) > 0) {
		long long age = (long long)time(NULL) - atoll(t);
		if (age >= 0 && age < PROBE_OK_S) net = 1, proven_at = now_ms() - age * 1000.0;
	}
	state = now_state();
}
