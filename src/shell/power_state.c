/*
 * power_state.c — sleep/wake lifecycle, radio suspension across sleep, and power/radio/headset dispatch.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "player_ui.h"
#include "shell_int.h"

static int slept;
static int pending_rot = -1;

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
	redraw(slept ? RD_FAST : RD_FULL);
	slept = 0;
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

void on_power(const char *what, int value) {
	if (!strcmp(what, "rot")) {
		if (value == 1 || value == 3) {
			if (cyberslate_awake()) pending_rot = -1, ui_set_rotate(value);
			else pending_rot = value;
		}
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
		if (powerd_active()) powerd_cmd("sleep_ready", NULL, 0);
		return;
	}
	if (!strcmp(what, "power")) {
		if (value == 1) {
			slept = 1;
			wifi_sleeping();
			light_sleeping();
			if (prog_sleeping) prog_sleeping();
			lock_arm();
			rb_hold_refresh = 1, rb_held = 0;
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
		} else {
			radio_off_at = 0;
			hold_release("power 0");
			light_woke();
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
			logm("power 0: awake; %s",
			     wifi_back ? (bt_back ? "Wi-Fi and Bluetooth back on" : "Wi-Fi back on")
				       : bt_back ? "Bluetooth back on"
				       : radio_cut ? "the radios stay off (a mode holds them)"
				       : radio_wifi == 1 ? "Wi-Fi never went off (woken in time)" : "Wi-Fi left as it was");
			radio_wifi = radio_bt = -1, radio_cut = 0;
		}
		return;
	}
	logm("%s %d: saving and closing", what, value);
	quit = 1;
}

void power_state_tick(void) {
	radio_tick();
}
