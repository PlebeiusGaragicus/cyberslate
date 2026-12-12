/*
 * wifi_need.c — demand-based Wi-Fi management for CyberSlate.
 *
 * Wi-Fi stays on only while something needs it; once all needs and linger timers expire, wifi_off turns Wi-Fi off
 * (entering airplane mode and restoring Bluetooth if it was on). Needs:
 *   foreground networked app (Apps table's `net`: Bot, White Noise, Papers, Quizme, Storytime, Photos): while open,
 *     plus LINGER_APP (5 min) after;
 *   sync (statusrow.c): while running, plus LINGER_SYNC after (Podcasts downloads keep their own need below);
 *   Podcasts fetching (feed, artwork, episode): while active, plus 1 min after;
 *   app request (wifi_auto_on: stale Bitcoin data, Hotspot Hunt, Add audiobooks…): LINGER_APP;
 *   manual turn-on (control center switch, Wi-Fi screen, header icon): USER_ON (15 min);
 *   already on externally (startup, Amazon's UI, wake): GRACE (10 min) before counting as idle.
 * Never turns Wi-Fi off while SSH is running, while audio/calls/recordings are active (dropping Wi-Fi interrupts
 * Bluetooth for ~6 s and cuts BT SCO audio), or while asleep (shell.c manages radios across sleep).
 *
 * Manual hold-off (`config/wifi.conf hold=1`): turning Wi-Fi off manually suppresses automatic turn-ons until turned
 * back on manually (automatic needs are still recorded, but Wi-Fi stays off). Explicit manual actions (sync, download,
 * search) and brief sleep-screen syncs (sleepscreen.c) still connect while keeping the hold. Turning Wi-Fi off
 * manually also stops SSH and prevents wake-time SSH restart while held (manual SSH start still works).
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "abook.h"
#include "agent.h"
#include "apps.h"
#include "call.h"
#include "cfg.h"
#include "rossini.h"
#include "shell.h"
#include "speak.h"

#define LINGER_APP (5 * 60000.0)
#define LINGER_SYNC 60000.0
#define USER_ON (15 * 60000.0)
#define GRACE (10 * 60000.0)
#define MAXN 12
typedef struct { char who[24]; int open, user; double linger, until; } Need;
static Need nd[MAXN];
static int nn, held = -1, radio_was = -1, asleep_was;
static char live[32];          /* the app in front that lives on the internet ("" none) */
static double ours_at;         /* when we last turned it on (an "on" by something else is one we didn't) */
static double off_at;          /* when we last turned it off (it takes a moment to read 0) */

/* every time here × KAPPS_WIFI_SCALE (tests: tools/wifi-need-test.py, minutes as seconds) */
static double S(double ms) {
	static double k = -1;
	if (k < 0) k = getenv("KAPPS_WIFI_SCALE") ? atof(getenv("KAPPS_WIFI_SCALE")) : 1, k = k > 0 ? k : 1;
	return ms * k;
}
static void conf(char *p, size_t n) { cfg_path(p, n, "wifi.conf"); }
int wifi_held(void) {
	if (held < 0) {
		char p[700];
		conf(p, sizeof(p));
		held = cfg_int(p, "hold", 0) == 1;
	}
	return held;
}
static void hold(int h) {
	char p[700];
	if (wifi_held() == h) return;
	held = h;
	conf(p, sizeof(p));
	cfg_seti(p, "hold", h);
	logm("wifi: %s", h ? "held off (the user's off): nothing automatic turns it on" : "no longer held off");
}
static Need *slot(const char *who) {
	for (int i = 0; i < nn; i++)
		if (!strcmp(nd[i].who, who)) return &nd[i];
	for (int i = 0; i < nn; i++)   /* (a finished one's place) */
		if (!nd[i].open && nd[i].until < now_ms()) { memset(&nd[i], 0, sizeof(Need)); snprintf(nd[i].who, sizeof(nd[0].who), "%s", who); return &nd[i]; }
	if (nn == MAXN) return &nd[MAXN - 1];
	memset(&nd[nn], 0, sizeof(Need));
	snprintf(nd[nn].who, sizeof(nd[0].who), "%s", who);
	return &nd[nn++];
}
static void turn_on(const char *who, int user) {
	if (wifi_mode_held()) {   /* Boondocking / No emissions block all Wi-Fi turn-ons, including manual taps (radio.c) */
		static double said;
		if (now_ms() - said > 60000) said = now_ms(), logm("wifi: %s would use it, but %s holds it off", who, wifi_mode_held());
		return;
	}
	if (wifi_held() && !user) {
		static double said;
		if (now_ms() - said > 60000) said = now_ms(), logm("wifi: %s would use it, but it's held off", who);
		return;
	}
	if (wifi_radio() == 1) {
		if (!wifi_online()) wifi_ensure(who);
		return;
	}
	ours_at = now_ms();
	wifi_on_if_off(who);
}
void wifi_need_on(const char *who, int user, double linger_ms) {
	Need *n = slot(who);
	if (!n->open) logm("wifi: needed by %s%s", who, user ? " (the user's)" : "");
	n->open = 1, n->user = user, n->linger = S(linger_ms);
	turn_on(who, user);
}
void wifi_need_off(const char *who) {
	for (int i = 0; i < nn; i++)
		if (!strcmp(nd[i].who, who) && nd[i].open) {
			nd[i].open = 0, nd[i].until = now_ms() + nd[i].linger;
			logm("wifi: %s is done with it (%.0f s more)", who, nd[i].linger / 1000);
		}
}
void wifi_need_for(const char *who, double ms, int user) {
	Need *n = slot(who);
	if (n->until < now_ms() + S(ms)) n->until = now_ms() + S(ms);
	n->user = n->user || user;
	turn_on(who, user);
}
static void keep(const char *who, double ms) {   /* needed this long more, without turning it on */
	Need *n = slot(who);
	if (n->until < now_ms() + S(ms)) n->until = now_ms() + S(ms);
}
static const char *needed(void) {   /* the first need still standing, NULL none */
	double t = now_ms();
	for (int i = 0; i < nn; i++)
		if (nd[i].open || nd[i].until > t) return nd[i].who;
	return NULL;
}
static int sound(void) {
	return ab_state() == 1 || reader_listen_state() == 1 || speak_busy() || pinknoise_playing() ||
	       call_busy() || (pyapp_sound_busy() & 1);
}   /* includes Pink Noise, voice calls, and live recordings: Wi-Fi off cuts BT SCO audio and kills the session */
static int ssh_up(void) {
	char b[32];
	return read_file("/var/run/kssh.pid", b, sizeof(b)) > 0 && atoi(b) > 0 && kill(atoi(b), 0) == 0;
}

/* the hooks (cyberslate.c's prog_init sets them) */
static void auto_on(void) { wifi_need_for("an app", LINGER_APP, 0); }   /* (wifi_auto_on) */
static void user_switch(int on) {   /* (the control center's switch, Wi-Fi's, the header's icon) */
	if (on) hold(0), wifi_need_for("you", USER_ON, 1);
	else {
		hold(1);
		for (int i = 0; i < nn; i++) nd[i].open = 0, nd[i].until = 0;   /* (nothing left wanting it back) */
		live[0] = 0, off_at = now_ms();
		if (ssh_up()) {   /* stop SSH when Wi-Fi is turned off: unusable without Wi-Fi, and its keep-awake hold
				     would prevent idle sleep; a plain stop is not restarted on wake */
			logm("wifi: off by the user: SSH stopped too");
			run_bg("sh /mnt/us/sshd/sshd.sh stop > /dev/null 2>&1");
		}
	}
}
static int ssh_may_start(void) {   /* (sleepscreen.c, at a wake, in the watcher's long-lived daemon: wifi.conf read now) */
	char p[700];
	conf(p, sizeof(p));
	return cfg_int(p, "hold", 0) != 1;
}
void wifi_need_init(void) {
	wifi_auto_on_hook = auto_on;
	wifi_user_switch = user_switch;
	sleep_ssh_may_start = ssh_may_start;   /* (no log, no config read here: prog_init runs before KAPPS_HOME is known, in every
					     process; the hold is read at its first use) */
}
/* each second (prog_tick) */
void wifi_need_tick(void) {
	double t = now_ms();
	int awake = rossini_awake();
	if (!awake) { asleep_was = 1; return; }
	int r = wifi_radio();
	/* the app in front: a live one is a need while it's there (also when Agent/Voice mode is pushed over an offline app like Journal) */
	Screen *tb = top_base();
	const char *f = (tb == &agent_screen || tb == &agent_call_screen || tb == &agent_home_screen) ? "chat" : rossini_front_now();
	int is_live = f && *f && needs_net(f);
	if (is_live && strcmp(live, f)) {
		if (live[0]) wifi_need_off(live);
		snprintf(live, sizeof(live), "%s", f);
		wifi_need_on(live, 0, LINGER_APP);
	} else if (!is_live && live[0]) wifi_need_off(live), live[0] = 0;
	if (call_busy()) keep("a call", LINGER_APP);
	if (pyapp_sound_busy() & 1) keep("a recording", 60000);
	if (podcasts_net_busy()) keep("podcasts", 60000);
	if (pyapp_net_busy()) keep("an app's request", 60000);   /* (a download going on after its app closed: YouTube's) */
	/* on by something we didn't do (as we start, Amazon's side, a wake): a grace before it counts as idle */
	if (r == 1 && (radio_was != 1 || asleep_was) && t - ours_at > S(15000)) keep("on already", GRACE);
	radio_was = r, asleep_was = 0;
	if (r != 1 || t - off_at < S(10000)) return;
	if (needed() || ssh_up() || sound()) return;
	logm("wifi: nothing needs it: off");
	off_at = t;
	wifi_off("nothing needs it");
}
