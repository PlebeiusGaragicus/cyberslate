/*
 * wifi_need.c — manual Wi-Fi policy for CyberSlate.
 *
 * Wi-Fi stays in whatever state the user put it in while awake (never auto-turned-off when idle, and never
 * auto-turned-on behind the user's back when they turned it off). Sleep/wake radio handling lives in shell.c
 * (turns Wi-Fi off 100 s after sleep and restores it on wake if it was on).
 *
 * Manual hold-off (`config/wifi.conf hold=1`): turning Wi-Fi off manually sets hold=1 so background auto-syncs and
 * wake-time SSH restart stay quiet until the user turns Wi-Fi back on. Explicit user actions (tapping Sync,
 * Transcribe, Piggyback, Ownnet) still turn Wi-Fi on unless blocked by a radio mode (Boondocking / No emissions).
 * Turning Wi-Fi off manually also stops SSH so its keep-awake hold does not prevent idle sleep.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agent.h"
#include "apps.h"
#include "cfg.h"
#include "cyberslate.h"
#include "shell.h"

static int held = -1;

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
	logm("wifi: %s", h ? "off by the user: stays off until turned on" : "on by the user");
}

static void nudge_or_on(const char *who, int user) {
	if (wifi_mode_held()) {
		static double said;
		if (now_ms() - said > 60000) said = now_ms(), logm("wifi: %s would use it, but %s holds it off", who, wifi_mode_held());
		return;
	}
	if (wifi_radio() == 1) {
		if (!wifi_online()) wifi_ensure(who);
		return;
	}
	if (!user) return;
	wifi_on_if_off(who);
}

void wifi_need_on(const char *who, int user, double linger_ms) {
	(void)linger_ms;
	nudge_or_on(who, user);
}

void wifi_need_off(const char *who) {
	(void)who;
}

void wifi_need_for(const char *who, double ms, int user) {
	(void)ms;
	nudge_or_on(who, user);
}

static int ssh_up(void) {
	char b[32];
	return read_file("/var/run/kssh.pid", b, sizeof(b)) > 0 && atoi(b) > 0 && kill(atoi(b), 0) == 0;
}

/* hooks installed by cyberslate.c's prog_init */
static void auto_on(void) {
	if (wifi_radio() == 1 && !wifi_online() && !wifi_mode_held()) wifi_ensure("an app");
}

static void user_switch(int on) {
	if (on) {
		hold(0);
	} else {
		hold(1);
		if (ssh_up()) {
			logm("wifi: off by the user: SSH stopped too");
			run_bg("sh /mnt/us/sshd/sshd.sh stop > /dev/null 2>&1");
		}
	}
}

static int ssh_may_start(void) {
	char p[700];
	conf(p, sizeof(p));
	return cfg_int(p, "hold", 0) != 1;
}

void wifi_need_init(void) {
	wifi_auto_on_hook = auto_on;
	wifi_user_switch = user_switch;
	sleep_ssh_may_start = ssh_may_start;
}

/* Manual Wi-Fi while awake: never turn Wi-Fi off when idle. */
void wifi_need_tick(void) {
	if (!cyberslate_awake()) return;
	if (wifi_radio() == 1 && !wifi_online() && !wifi_mode_held()) {
		Screen *tb = top_base();
		const char *f = (tb == &agent_screen || tb == &agent_call_screen || tb == &agent_home_screen) ? "chat" : cyberslate_front_now();
		if (f && *f && needs_net(f)) wifi_ensure(f);
	}
}
