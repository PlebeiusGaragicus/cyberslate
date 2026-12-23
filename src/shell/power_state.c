/*
 * power_state.c — sleep/wake lifecycle, in-shell screensaver & RTC wake sync, radio suspension across sleep,
 * and power/radio/headset dispatch.
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "player_ui.h"
#include "shell_int.h"

static int slept;        /* the daemon said a sleep and not yet the wake: the shell's one copy (cyberslate_awake) */
static int woke_asleep;  /* the wake being drawn found it asleep (ui_wake_hook) */
static int pending_rot = -1;
static int prep_rendered;
static int sync_running;

static void hold_release(const char *why) {
	if (!rb_hold_refresh) return;
	rb_hold_refresh = 0;
	if (rb_held) logm("awake (%s): %d refresh%s held back while asleep", why, rb_held, rb_held == 1 ? "" : "es");
}

int cyberslate_awake(void) { return !slept; }

int shell_power_state(char *st, size_t n) {
	if (powerd_active()) return powerd_state(st, n);
	if (st && n) st[0] = 0;
	return -1;
}

void ui_wake_hook(void) {
	hold_release("the wake");
	redraw(woke_asleep ? RD_FAST : RD_FULL);
	woke_asleep = 0;
	if (pending_rot >= 0) { int r = pending_rot; pending_rot = -1; ui_set_rotate(r); }
}

/* Radios across sleep: defer turning Wi-Fi and Bluetooth off until readyToSuspend (`power 2`) or RADIO_OFF_MS,
 * whichever comes first, so a quick accidental sleep + wake leaves them connected. */
#define RADIO_OFF_MS 100000.0
static int radio_wifi = -1, radio_bt = -1, radio_cut;
static double radio_off_at;

static void radios_off(const char *why) {
	if (!radio_off_at) return;
	radio_off_at = 0;
	char st[32] = "";
	if (shell_power_state(st, sizeof(st)) == 0 && !strcmp(st, "active")) return;
	int bt = radio_bt > 0;
	radio_cut = (radio_wifi == 1 ? 1 : 0) | (bt ? 2 : 0);
	if (radio_wifi == 1 && netd_active()) netd_cmd("off", NULL, 0);
	if (bt && btd_active()) btd_cmd("off", NULL, 0);
	logm("sleep: %s (%s)", radio_wifi == 1 ? (bt ? "Wi-Fi off, Bluetooth with it" : "Wi-Fi off") : "Bluetooth off", why);
}

static void radio_tick(void) {
	if (radio_off_at && now_ms() >= radio_off_at) radios_off("100 s asleep");
}

static void on_sleep_sync_done(int st, const char *out, void *ctx) {
	(void)out, (void)ctx;
	sync_running = 0;
	logm("sleep: the sleep face's fetch finished (rc=%d, %s)", st, cyberslate_awake() ? "awake now" : "still asleep");
	if (!cyberslate_awake() && !getenv("CYBERSLATE_NO_SLEEPSCREEN")) shell_render_sleepscreen("rtc_wake");
	if (powerd_active()) powerd_cmd("unhold sleep-sync", NULL, 0);
}

/* the sleep face's scheduled wake (the daemon's `rtc_wake`): its fetch, which needs no key, then the face again. Nothing
 * else is fetched asleep, and plugging a sleeping slate in fetches nothing (docs/device-contract.md) */
static void start_sleep_sync(void) {
	const char *what = "rtc_wake";
	if (cyberslate_awake() || sync_running) return;
	if (wifi_mode_held()) {
		logm("sleep: %s: skipped (%s holds Wi-Fi off)", what, wifi_mode_held());
		return;
	}
	if (powerd_active()) powerd_cmd("hold sleep-sync", NULL, 0);
	char q[600], cmd[700];
	sh_quote(q, sizeof(q), self_exe);
	snprintf(cmd, sizeof(cmd), "%s sleep-sync >/dev/null 2>&1", q);
	sync_running = 1;
	logm("sleep: %s: the sleep face's fetch", what);
	spawn(cmd, on_sleep_sync_done, NULL);
}

void on_power(const char *what, int value) {
	if (!strcmp(what, "rot")) {
		/* Landscape-first: ignore accelerometer tilt auto-rotation so walking never flips the UI. */
		(void)pending_rot;
		return;
	}
	if (!strcmp(what, "radio")) {
		if (value >= 400) bt_changed(value - 400), status_slot_now();
		else wifi_event(value / 100, value % 100);
		return;
	}
	if (!strcmp(what, "powerkey")) {
		prog_powerkey();
		return;
	}
	if (!strcmp(what, "wakesrc")) { shell_wake_src = value; return; }
	if (!strcmp(what, "resumed")) {
		if (prog_resumed) prog_resumed(value);
		return;
	}
	if (!strcmp(what, "headset")) {
		if (prog_told) prog_told(what, value);
		return;
	}
	if (!strcmp(what, "hpbutton")) {
		if (prog_headphones) prog_headphones(value);
		return;
	}
	if (!strcmp(what, "sleep_prepare")) {
		/* Lock Cashu vault & close any .secure screen BEFORE screensaver grab/render so secrets never appear. */
		Screen *before = top();
		standby_sleeping();
		prog_closing();
		if (top() != before) ui_draw_now();
		if (!getenv("CYBERSLATE_NO_SLEEPSCREEN")) shell_render_sleepscreen("sleep_prepare");
		rb_hold_refresh = 1, rb_held = 0;
		prep_rendered = 1;
		if (powerd_active()) powerd_cmd("sleep_ready", NULL, 0);
		return;
	}
	if (!strcmp(what, "rtc_wake")) {
		start_sleep_sync();
		return;
	}
	if (!strcmp(what, "charger_wake")) return;   /* (plugged in asleep: nothing; the keys are forgotten) */
	if (!strcmp(what, "power")) {
		if (value == 1) {
			standby_sleeping();   /* (a sleep with no sleep_prepare before it) */
			slept = 1;
			ui_input_set_off(1);   /* (a sleeping slate is off: a finger, the pen and a keyboard do nothing to it, in the
						 * seconds before the suspend and while a job holds it up; the power button is the daemon's) */
			rb_hold_refresh = 1, rb_held = 0;
			int afd = open(run_path("asleep"), O_WRONLY | O_CREAT | O_TRUNC, 0644);
			if (afd >= 0) close(afd);
			wifi_sleeping();
			light_sleeping();
			if (prog_sleeping) prog_sleeping();
			lock_arm();
			prep_rendered = 0;
			radio_wifi = -1, radio_bt = -1;
			if (netd_active() && netd_status(&radio_wifi, NULL, 0, NULL, NULL, 0, NULL, 0) != 0) radio_wifi = -1;
			if (btd_active() && btd_status(NULL, &radio_bt, NULL, NULL, 0, NULL) != 0) radio_bt = -1;
			radio_cut = 0;
			radio_off_at = (radio_wifi == 1 || radio_bt > 0) ? now_ms() + RADIO_OFF_MS : 0;
			logm("power 1: sleeping; Wi-Fi %s, Bluetooth %s",
			     radio_wifi == 1 ? "off in 100 s if still asleep" : "was off",
			     radio_bt > 0 ? "off in 100 s if still asleep" : "was off");
		} else if (value == 2) {
			radios_off("the suspend's countdown");
			int wake_s = sleep_next_wake_s();
			if (wake_s > 0 && powerd_active()) {
				char cmd[64];
				snprintf(cmd, sizeof(cmd), "rtc +%d", wake_s);
				if (powerd_cmd(cmd, NULL, 0) == 0)
					logm("sleep: wake in %d s (cyberslate-powerd rtc)", wake_s);
				else
					logm("sleep: rtc +%d refused (cyberslate-powerd)", wake_s);
			}
		} else {
			woke_asleep = slept, slept = 0;
			if (!slate_standby()) ui_input_set_off(0);
			unlink(run_path("asleep"));
			prep_rendered = 0;
			if (sync_running && powerd_active()) powerd_cmd("unhold sleep-sync", NULL, 0);
			radio_off_at = 0;
			hold_release("power 0");
			lock_woke();
			if (prog_woke) prog_woke();
			int wifi_back = radio_cut & 1, bt_back = radio_cut & 2;
			if (wifi_back && wifi_mode_held()) {
				logm("power 0: %s holds Wi-Fi off: not put back", wifi_mode_held());
				wifi_back = 0;
			}
			if (bt_back && bt_mode_held()) bt_back = 0;
			if (wifi_back && netd_active()) netd_cmd("on", NULL, 0);
			if (bt_back && btd_active()) btd_cmd("on", NULL, 0);
			wifi_woke();
			wifi_retry("the wake");
			sleep_ssh_resume_on_wake();
			logm("power 0: awake; %s",
			     wifi_back ? (bt_back ? "Wi-Fi and Bluetooth back on" : "Wi-Fi back on")
				       : bt_back ? "Bluetooth back on"
				       : radio_cut ? "the radios stay off (a mode holds them)"
				       : radio_wifi == 1 ? "Wi-Fi never went off (woken in time)"
				       : wifi_radio() == 1 ? "Wi-Fi on (nothing holds it off)" : "Wi-Fi left as it was");
			radio_wifi = radio_bt = -1, radio_cut = 0;
		}
		return;
	}
	logm("%s %d: saving and closing", what, value);
	quit = 1;
}

/* (watchers.c) The power daemon is there again after going (an update, a crash). The state is its own, and it has
 * started with none of what it was: awake, whatever the slate was. The shell takes the state it has now, so that the
 * two never differ: a shell left asleep under an awake daemon would hear no `power 0` ever (the daemon wakes from no
 * sleep), with its input closed and the power button's press refused. */
void power_daemon_back(void) {
	char st[64] = "";
	if (!powerd_active() || powerd_state(st, sizeof(st)) != 0) return;
	int asleep = !strncmp(st, "screenSaver", 11) || !strncmp(st, "readyToSuspend", 14) || !strncmp(st, "suspended", 9);
	if (slept && !asleep) {
		logm("power: asleep here, and the power daemon started again is %s: awake", st);
		on_power("power", 0), ui_inject_wake();   /* (as its `wake` would have been taken: watchers.c) */
	} else if (!slept && asleep) {
		logm("power: the slate sleeps as the power daemon comes back");
		on_power("power", 1);
	}
	standby_daemon_back(st);
}

void power_state_tick(void) {
	radio_tick();
}
