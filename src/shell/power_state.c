/*
 * power_state.c — sleep/wake lifecycle, wake framebuffer watch, missed power-0 recovery,
 * radio suspension across sleep, X11 visibility handling, and power/radio/headset dispatch.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "player_ui.h"
#include "shell_int.h"

/* Set while asleep under the sleep screen (Start up › Apps). On wake, redraw with GL16 rather than GC16 to avoid a
 * full-panel flash; the toolkit's periodic flash every FLASH_EVERY redraws clears any residual ghosting. */
static int slept;
static int pending_rot = -1;   /* accelerometer orientation seen while asleep: applied on wake */
/* Wake timing and touch-ready window: at every sleep the touch panel locks, and on wake its firmware boots with a
 * fixed 1001 ms wait (syslog: deviced unlocks ~0.1 s after outOfScreenSaver, `_pt_wait_for_fw_exit_boot_mode … sleep
 * 1001`, then "Exit FW BOOT Mode after 1001ms", so touch returns at ~1.2–1.4 s). Measured on the framebuffer: Expose
 * (`wake`) arrives ~0.15 s after the press, Amazon restores the pre-sleep frame at ~0.5 s, and our repaint lands at
 * ~0.9 s. waking_done fires WAKING_MIN_MS after repaint or WAKING_MS after Expose, whichever is later (~1.4 s), for
 * the first wake-watch check. Amazon's winmgr flashes the whole screen ~5 s after wake (flashTimeoutExpired). */
#define WAKING_MS 1300
#define WAKING_MIN_MS 500
static int waking;
static double waking_t0, waking_shown, power0_at;
static void waking_done(void);
/* The wake watch (xfbink.c rb_watch): detects whether something else overwrote our wake repaint. Checked at ~1.4 s
 * (waking_done), 3 s, and 8 s; any difference is logged with its bounding box, the first one dumped to
 * logs/wake-seen.gray and logs/wake-ours.gray (raw greys, stride x height), and the screen repainted (GC16) while
 * checks continue. After the final check, append a summary to logs/wakes.txt and save syslog from 5 s before wake to
 * logs/wake-syslog/DATE-TIME.txt (otherwise winmgr freeze dumps can rotate syslog away within minutes). */
static double wk_t0;
static int wk_step = 3;        /* checks done: 0 none yet (waking_done's), 1, 2; 3: over (none due) */
static time_t wk_wall, wk_slept_at;   /* the wake line's time, the sleep's */
static int wk_suspended;       /* powerd's suspend countdown came in this sleep */
static double wk_repaint;      /* ms from the wake line to our repaint */
static char wk_seen[240];      /* the differences found, "" none */
static void wake_record(double t) {
	const char *h = getenv("CYBERSLATE_HOME");
	char p[300], when[32], name[32], from[32], line[600], cmd[700];
	struct tm lt, ut;
	time_t from_t = wk_wall - 5;
	localtime_r(&wk_wall, &lt), localtime_r(&from_t, &ut);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &lt);
	strftime(name, sizeof(name), "%Y%m%d-%H%M%S", &lt);
	strftime(from, sizeof(from), "%y%m%d:%H%M%S", &ut);   /* (the syslog's stamps: local time, YYMMDD:HHMMSS.mmm) */
	long a = wk_slept_at ? (long)(wk_wall - wk_slept_at) : -1;
	snprintf(line, sizeof(line), "%s  asleep %s%ldm%02lds, %s; repaint %.0f ms after the wake line; to %.1f s: %s; syslog wake-syslog/%s.txt\n",
		 when, a < 0 ? "?" : "", a < 0 ? 0 : a / 60, a < 0 ? 0 : a % 60, wk_suspended ? "suspended" : "not suspended",
		 wk_repaint, t, wk_seen[0] ? wk_seen : "the frame held", name);
	snprintf(p, sizeof(p), "%s/logs/wakes.txt", h);
	FILE *f = fopen(p, "a");
	if (f) fputs(line, f), fclose(f);
	snprintf(cmd, sizeof(cmd), "D=%s/logs/wake-syslog; mkdir -p $D; awk -v s=%s 'f || substr($0, 1, 13) >= s { f = 1; print }' "
		 "/var/log/messages > $D/%s.txt; ls -1 $D | sort -r | tail -n +11 | while read x; do rm -f \"$D/$x\"; done", h, from, name);
	char *trim = strstr(cmd, "; ls -1 $D");
	if (logs_keep && trim) *trim = 0;   /* (logs_keep: keep every wake's syslog under the monthly folder, sys.c's logs_month;
		trimmed to the last 10 otherwise, e.g. Bitchit) */
	run_bg(cmd);
	logm("wake: %s (checked to %.1f s)", wk_seen[0] ? "the screen had changed under us: see logs/wakes.txt" : "the frame held", t);
}
static void wake_check(void) {
	int x0, y0, x1, y1;
	long n = rb_watch_check(&x0, &y0, &x1, &y1);
	double t = (now_ms() - wk_t0) / 1000;
	wk_step++;
	if (n) {
		const char *h = getenv("CYBERSLATE_HOME");
		if (!wk_seen[0]) {
			char a[300], b[300];
			snprintf(a, sizeof(a), "%s/logs/wake-seen.gray", h), snprintf(b, sizeof(b), "%s/logs/wake-ours.gray", h);
			rb_watch_dump(a, b);
		}
		size_t l = strlen(wk_seen);
		snprintf(wk_seen + l, sizeof(wk_seen) - l, "%sCHANGED by %.1f s: %ld px in x %d-%d, y %d-%d (of %dx%d), repainted",
			 l ? "; " : "", t, n, x0, x1, y0, y1, W, H);
		logm("wake: the screen changed under us by %.1f s: %ld px in x %d-%d, y %d-%d; repainted (logs/wake-*.gray)", t, n, x0,
		     x1, y0, y1);
		redraw(RD_FULL);   /* (its refresh updates the watch's copy: the later checks go on from it) */
	}
	if (wk_step >= 3) {
		wake_record(t);
		rb_watch(0);
	}
}
static void wake_watch_tick(void) {   /* (ui_tick_hook) the 3 and 8 s checks */
	if (wk_step == 1 && now_ms() - wk_t0 >= 3000) wake_check();
	else if (wk_step == 2 && now_ms() - wk_t0 >= 8000) wake_check();
}
static void waking_draw(void) {
	if (!waking) return;
	int first = !waking_shown;
	if (first) {   /* (the first draw: the timer from now) */
		waking_shown = now_ms();
		double left = WAKING_MS - (waking_shown - waking_t0);
		ui_after(left > WAKING_MIN_MS ? left : WAKING_MIN_MS, waking_done);
		wk_repaint = waking_shown - waking_t0;
		wk_wall = time(NULL) - (time_t)((now_ms() - waking_t0) / 1000);
		logm("wake: repaint %.0f ms after the wake line (power 0 %s%.0f ms before it)", wk_repaint, power0_at ? "" : "? ",
		     power0_at ? waking_t0 - power0_at : 0);
	}
	if (first) {
		rb_x_damage_all();   /* (tell winmgr the screen is drawn so its flash happens now, not 5 s later) */
		rb_watch(1), wk_t0 = waking_t0, wk_step = 0, wk_seen[0] = 0;   /* (snapshot the fb as drawn) */
	}
}
static void waking_done(void) {
	if (wk_step == 0) wake_check();
	waking = 0;
}
static double cover_refresh_due, cover_xrefresh_at, cover_batt_at;
static void hold_release(const char *why) {
	if (!rb_hold_refresh) return;
	rb_hold_refresh = 0;
	if (rb_held) logm("awake (%s): %d refresh%s held back while asleep", why, rb_held, rb_held == 1 ? "" : "es");
}
int cyberslate_awake(void) { return !slept; }
/* Recovery for a missed `power 0`: after suspend, our lipc listener occasionally misses outOfScreenSaver even though
 * powerd emitted it. Without `power 0`, powermenu.c stays asleep (leaving the power button with powerd), the lock's
 * 10 s timeout never starts, and the radios aren't restored. When X Expose arrives while power0_owed is set, poll
 * powerd's state POWER0_LATE_MS later and synthesize `power 0` if it reports "active". */
#define POWER0_LATE_MS 1500
static double power0_due;
static int power0_owed;   /* power 1 came, its power 0 not yet */
void on_power(const char *what, int value);
int shell_power_state(char *st, size_t n) {
	if (powerd_active()) return powerd_state(st, n);
	return lipc_get_str("com.lab126.powerd", "state", st, n);
}
static void power0_missed_tick(void) {
	if (!power0_due || now_ms() < power0_due) return;
	power0_due = 0;
	if (!power0_owed) return;
	char st[32] = "";
	shell_power_state(st, sizeof(st));
	if (strcmp(st, "active")) { logm("wake: no power 0, and powerd is %s: still asleep", st[0] ? st : "?"); return; }
	logm("wake: power 0 never came (powerd is active): the wake's work now");
	on_power("power", 0);
}
void ui_wake_hook(void) {
	hold_release("the wake");
	if (power0_owed) power0_due = now_ms() + POWER0_LATE_MS;   /* (any wake line: one under the sleep screen clears `slept` too) */
	if (rb_cover_hold) {
		slept = 0;   /* (covered by an Amazon modal/dialog: don't paint over it; vis 0 redraws once it's dismissed) */
		return;
	}
	redraw(slept ? RD_FAST : RD_FULL);
	if (slept) {
		waking = 1, waking_t0 = now_ms(), waking_shown = 0;
		ui_after_draw = waking_draw;
	}
	slept = 0;
	if (pending_rot >= 0) { int r = pending_rot; pending_rot = -1; ui_set_rotate(r); }
}

/* the radios over a sleep (Start up › Apps, on_power below): as they were at the tap, and whether we cut them */
#define RADIO_OFF_MS 100000.0
static int radio_wifi = -1, radio_bt = -1, radio_cut;   /* radio_cut: 1 Wi-Fi, 2 Bluetooth (bits) */
static double radio_off_at;   /* when the radios go off if still asleep; 0: nothing due */
/* What a sleep cuts: Wi-Fi if it was on, and Bluetooth if it was on and ours (cyberslate-btd: a radio left on draws
 * through the whole suspend). Amazon's Bluetooth goes off only with Wi-Fi (its airplane mode takes both). */
static int radio_cuts_bt(void) { return radio_bt > 0 && (radio_wifi == 1 || btd_active()); }
static void radios_off(const char *why) {
	if (!radio_off_at) return;
	radio_off_at = 0;
	char st[32] = "";
	shell_power_state(st, sizeof(st));
	if (!strcmp(st, "active")) return;   /* (awake after all: power 0 is on its way) */
	int bt = radio_cuts_bt();
	radio_cut = (radio_wifi == 1 ? 1 : 0) | (bt ? 2 : 0);
	if (radio_wifi == 1) {
		if (netd_active()) netd_cmd("off", NULL, 0);
		else run_bg("lipc-set-prop -i com.lab126.cmd wirelessEnable 0 2>/dev/null");   /* (airplane mode: Amazon's Bluetooth too) */
	}
	if (bt) {
		if (btd_active()) btd_cmd("off", NULL, 0);
		else if (netd_active()) run_bg("lipc-set-prop -s com.lab126.btfd BTenable 0:6 2>/dev/null");
	}
	logm("sleep: %s (%s)", radio_wifi == 1 ? (bt ? "Wi-Fi off, Bluetooth with it" : "Wi-Fi off") : "Bluetooth off", why);
}
static void radio_tick(void) {   /* (ui_tick_hook) the 100 s, if the countdown hasn't come first */
	if (radio_off_at && now_ms() >= radio_off_at) radios_off("100 s asleep");
}
int x_vis = -1;   /* (cyberslate.h) our window's last VisibilityNotify: -1 none yet (the Mac: always) */
int x_covered(void) { return x_vis == 2; }
int x_obscured(void) { return x_vis == 1 || x_vis == 2; }
void on_power(const char *what, int value) {
	if (!strcmp(what, "rot")) {
		if (value == 1 || value == 3) {
			if (cyberslate_awake()) pending_rot = -1, ui_set_rotate(value);
			else pending_rot = value;
		}
		return;
	}
	if (!strcmp(what, "radio")) {   /* (radio_main below: K = kind * 100 + value) */
		if (value >= 400) bt_changed(value - 400), status_slot_now();   /* (the header's rune at once, not at the next second) */
		else wifi_event(value / 100, value % 100);
		return;
	}
	if (!strcmp(what, "powerkey")) {
		if (value == 2) powerkey_cede();   /* (powerkey_main: the HAL went silent after Amazon's hold menu) */
		else prog_powerkey();
		return;
	}
	if (!strcmp(what, "wakesrc")) { shell_wake_src = value; return; }   /* (power_main: outOfScreenSaver's number, before its `power 0`) */
	if (!strcmp(what, "resumed")) {   /* (power_main: powerd's wakeupFromSuspend, the seconds it was suspended) */
		if (prog_resumed) prog_resumed(value);
		return;
	}
	if (!strcmp(what, "vis")) {   /* (input_main: our window's visibility, X's 0 seen · 1 partly · 2 entirely covered) */
		int prev = x_vis;
		if (value != x_vis) logm("x11: our window %s", value == 0 ? "seen" : value == 1 ? "partly covered" : "covered entirely");
		x_vis = value;
		if (value == 0) {
			int was = rb_cover_hold, n = rb_cover_held;
			rb_cover_hold = 0, rb_cover_held = 0, ui_hold_draw = 0, cover_refresh_due = 0;
			if (was && n) logm("x11: seen again (%d refresh%s held back while covered)", n, n == 1 ? "" : "es");
			if (was && !slept) redraw(lock_showing() ? RD_FULL : RD_FAST);
		} else if (value == 1 || value == 2) {
			if (!rb_cover_hold) rb_cover_held = 0;
			rb_cover_hold = 1, ui_hold_draw = 1;
			/* An Amazon modal (pillowAlert, power-hold Restart/Turn Off dialog, etc.) appeared over us while
			 * awake: stop drawing to /dev/fb0 immediately so the dialog stays visible and tappable. If we drew
			 * right before vis 1 arrived, trigger a one-shot xrefresh shortly so the dialog paints on top.
			 * Also auto-dismiss ONLY Amazon's redundant low-battery alerts by exact alertId (never touching the
			 * power-hold Restart/Turn Off dialog or any other system modal). */
			if (value == 1 && !slept && prev != 1) {
				double now = now_ms();
				if (rb_last_refresh_at > 0 && now - rb_last_refresh_at < 2000 && now - cover_xrefresh_at > 5000)
					cover_refresh_due = now + 300;
				int pct = 0, chg = 0;
				if (battery_now(&pct, &chg) && !chg && pct <= 15 && now - cover_batt_at > 10000) {
					cover_batt_at = now;
					logm("x11: partly covered at %d%% battery: dismissing Amazon low-battery alert if shown", pct);
					run_bg("lipc-set-prop com.lab126.pillow pillowAlert "
					       "'{\"clientParams\":{\"alertId\":\"primaryBattPercentLowAlert\",\"hide\":true}}' 2>/dev/null; "
					       "lipc-set-prop com.lab126.pillow pillowAlert "
					       "'{\"clientParams\":{\"alertId\":\"primaryBattPercentVeryLowAlert\",\"hide\":true}}' 2>/dev/null");
				}
			}
		}
		return;
	}
	if (!strcmp(what, "headset")) {   /* (extra_main: the program's own watcher) */
		if (prog_told) prog_told(what, value);
		return;
	}
	if (!strcmp(what, "hpbutton")) {   /* (hp_main) */
		if (prog_headphones) prog_headphones(value);
		return;
	}
	/* Start up › Apps (startup.c): stay running through sleep, turning Wi-Fi and Bluetooth off (radios_off: which,
	 * and how under Amazon's daemons) and restoring both to their pre-sleep state on wake (SSH is restored by sshd.sh's kssh.resume +
	 * sleepscreen.c; BTenable works in airplane mode and the last headphones reconnect automatically). Run in the
	 * background because system() blocks the loop while cmd works.
	 * Defer cutting radios until powerd's first readyToSuspend (`power 2`, ~100 s after sleep) or RADIO_OFF_MS,
	 * whichever comes first, so an accidental sleep followed by an immediate wake leaves them untouched. Never defer
	 * past readyToSuspend: a timer firing after resume would cut Wi-Fi in the middle of an alarm wake's sleep-sync. */
	if (startup_stay && !strcmp(what, "power")) {
		if (value == 1) {
			if (wk_step < 3) wake_record((now_ms() - wk_t0) / 1000), wk_step = 3, rb_watch(0);   /* (asleep again first) */
			slept = 1, power0_at = 0, wk_slept_at = time(NULL), wk_suspended = 0;
			power0_due = 0, power0_owed = 1;
			wifi_sleeping();
			light_sleeping();   /* (light.c: no fade loop under the sleep screen) */
			if (prog_sleeping) prog_sleeping();   /* (Bitchit: the wallet, whatever was open) */
			lock_arm();   /* (lockscreen.c: what the wake shows) */
			rb_hold_refresh = 1, rb_held = 0;   /* (xfbink.c: nothing of ours over the sleep screen) */
			if (netd_active()) {
				if (netd_status(&radio_wifi, NULL, 0, NULL, NULL, 0, NULL, 0) != 0) radio_wifi = -1;
			} else {
				radio_wifi = lipc_get_int("com.lab126.cmd", "wirelessEnable", -1);
			}
			if (btd_active()) {
				if (btd_status(NULL, &radio_bt, NULL, NULL, 0, NULL) != 0) radio_bt = -1;
			} else {
				radio_bt = lipc_get_int("com.lab126.btfd", "BTstate", -1);
			}
			radio_cut = 0;
			radio_off_at = radio_wifi == 1 || radio_cuts_bt() ? now_ms() + RADIO_OFF_MS : 0;
			logm("power 1: staying (Start up: Apps); Wi-Fi %s, Bluetooth %s", radio_wifi == 1 ? "off in 100 s if still asleep" : "was off",
			     radio_bt > 0 ? (radio_cuts_bt() ? (radio_wifi == 1 ? "with it" : "off in 100 s if still asleep") : "left on") : "was off");
		} else if (value == 2) {
			wk_suspended = 1;
			radios_off("the suspend's countdown");
		} else {
			radio_off_at = 0;
			power0_at = now_ms(), power0_owed = 0;
			{
				char b[32];
				snprintf(b, sizeof(b), "%.0f\n", now_ms() / 1000);
				write_file(WOKE_MARK, b);
			}
			hold_release("power 0");
			if (powerkey_clear_cede()) logm("power button: ours again after the wake (it was powerd's since the HAL went quiet)");
			light_woke();   /* (light.c: a fade the sleep stopped, its level now) */
			lock_woke();
			if (prog_woke) prog_woke();
			int wifi_back = radio_cut & 1, bt_back = radio_cut & 2;
			if (wifi_back && wifi_mode_held()) {   /* (a mode came on meanwhile) */
				logm("power 0: %s holds Wi-Fi off: not put back", wifi_mode_held());
				wifi_back = 0;
			}
			if (bt_back && bt_mode_held()) bt_back = 0;
			if (wifi_back) {
				if (netd_active()) {
					netd_cmd("on", NULL, 0);
				} else {   /* (Amazon's: out of airplane mode, then its Bluetooth if that didn't come by itself) */
					char cmd[440];
					snprintf(cmd, sizeof(cmd),
						 "lipc-set-prop -i com.lab126.cmd wirelessEnable 1 2>/dev/null; if [ %d -gt 0 ]; then i=0; while [ $i -lt 8 ]; do sleep 1; i=$((i+1)); "
						 "s=$(lipc-get-prop -i com.lab126.btfd BTstate 2>/dev/null); [ -n \"$s\" ] && [ \"$s\" != 0 ] && exit 0; [ $i = 3 ] && "
						 "lipc-set-prop -s com.lab126.btfd BTenable 1:6 2>/dev/null; done; fi",
						 (bt_back && !btd_active()) ? radio_bt : 0);
					run_bg(cmd);
				}
			}
			if (bt_back) {
				if (btd_active()) btd_cmd("on", NULL, 0);
				else if (netd_active()) run_bg("lipc-set-prop -s com.lab126.btfd BTenable 1:6 2>/dev/null");
			}
			wifi_woke();   /* refresh radio/cmState after sleep and allow reconnect recovery if disconnected */
			logm("power 0: awake; %s", wifi_back ? (bt_back ? "Wi-Fi and Bluetooth back on" : "Wi-Fi back on")
							   : bt_back ? "Bluetooth back on"
							   : radio_cut ? "the radios stay off (a mode holds them)"
							   : radio_wifi == 1 ? "Wi-Fi never went off (woken in time)" : "Wi-Fi left as it was");
			radio_wifi = radio_bt = -1, radio_cut = 0;
		}
		return;
	}
	if (!strcmp(what, "power") && value == 1) light_sleeping();   /* (closing for the sleep: no fade loop left lighting it) */
	logm("%s %d: saving and closing", what, value);
	quit = 1;
}

void power_state_tick(void) {
	radio_tick();
	wake_watch_tick();
	power0_missed_tick();
	if (cover_refresh_due > 0 && now_ms() >= cover_refresh_due) {
		cover_refresh_due = 0;
		if (x_vis == 1 && !slept) {
			cover_xrefresh_at = now_ms();
			logm("x11: re-exposing covering dialog (xrefresh)");
			run_bg("xrefresh -d :0.0 >/dev/null 2>&1");
		}
	}
}
