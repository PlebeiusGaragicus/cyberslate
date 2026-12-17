/*
 * shell.c — main process, X window over Amazon's UI, event loop, and sleep/wake lifecycle.
 *
 * Program-specific hooks (folder, subcommands, root screen, settings) come from shell.h's prog_*
 * (cyberslate.c for rossini, chit/src/bitchit_main.c for Bitchit).
 *
 * Helper children feeding the UI FIFO:
 *   input    — X button/motion events (`CS down|move|up ...`) and Expose (`CS wake`)
 *   power    — powerd goingToScreenSaver/outOfScreenSaver (`CS power 1|0`)
 *   powerkey — HAL powerButtonPressed while preventScreenSaver is held (`CS powerkey 1`)
 *   hwkbd    — Bluetooth keyboard / page-turn keys (`kbd`, `type`, `key`)
 *
 * Env: CYBERSLATE_DIR (default /mnt/us/cyberslate), CYBERSLATE_HOME, CYBERSLATE_LIBRARY, CYBERSLATE_DM.
 */
#include <errno.h>
#include <fcntl.h>
#ifdef __linux__
#include <linux/fs.h>
#endif
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include "cfg.h"
#include "plat.h"
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "abook.h"
#include "pod.h"
#include "qrcodegen.h"
#include "dict.h"
#include "player_ui.h"
#include "reader/reader.h"
#include "cyberslate.h"
#include "shell.h"
#include "editor.h"
#include "keyboard.h"
#include "x11.h"
#ifdef __linux__
#include <linux/input.h>   /* (after ui.h, as hwkbd.c: its EV_KEY macro would break ui.h's enum; below it, EV_KEY is the kernel's) */
#endif

/* Whether opening APP turns Wi-Fi on (from app_apps.c's table, rapp()). Offline apps (Calendar/Today, Reader,
 * Audiobooks, etc.) leave Wi-Fi off; Bitcoin turns it on only when refreshing stale data, and SSH manages its own. */
int needs_net(const char *app) {   /* (shell.h) */
	const RApp *a = rapp(app);
	return a && a->net;
}
/* a QR code of TEXT in a BOX square at (CX, Y) (Add audiobooks' address; as White Noise's My code) */
void qr_draw(const char *text, double cx, double y, double box) {   /* (cyberslate.h) */
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
	if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true)) return;
	int n = qrcodegen_getSize(qr), m = px(box) / (n + 8);   /* (whole device pixels per module, a 4-module margin) */
	int side = m * n, dx = (int)(X(cx) - side / 2.0), dy = (int)(Y(y + box / 2) - side / 2.0);
	double d = m / U;
	for (int r = 0; r < n; r++)
		for (int c = 0; c < n; c++)
			if (qrcodegen_getModule(qr, c, r)) fill_rect(ux(dx + c * m), uy(dy + r * m), d, d, BLACK);
}
static void on_wifi_changed(void) {
	rapps_online();
	ed_mic_show();
	/* While asleep, `rossini sleep-sync` turns Wi-Fi on and runs app syncs in sequence; skip duplicate online syncs here. */
	if (cyberslate_awake()) {
		pyapp_online();
		agent_sync_pending();
	}
}
char self_exe[512];   /* for the chat's `rossini bookchat-turn` */
extern uint32_t xwin;
extern int x_direct;   /* xfbink.c: we draw on the framebuffer ourselves (CYBERSLATE_DRAW=direct) */
extern double cyberslate_t0;
void x_rename(void);
void rb_x_damage_all(void);
void rb_x_events(void);   /* xfbink.c: winmgr's wake triggers met (its flash now, not after 5 s) */
int x_show(void);
int rb_panel_inverted(void);   /* (xfbink.c: Amazon's dark mode inverts the panel now) */
static int from_library;   /* CYBERSLATE_LIBRARY: started from a Library item, before the Library is back in front */

/* Toolkit hooks */
/* Run CMD as we return to Amazon's UI (e.g. Books' Read in Kindle): Amazon's UI stays running underneath our window,
 * so launch CMD now and exit (the book opens in Amazon's reader as our window closes). */
void after_exit(const char *cmd) {
	logm("after exit: %s", cmd);
	run_bg(cmd);
	quit = 1;
}
/* Set while asleep under the sleep screen (Start up › Apps). On wake, redraw with GL16 rather than GC16 to avoid a
 * full-panel flash; the toolkit's periodic flash every FLASH_EVERY redraws clears any residual ghosting. */
static int slept;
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
void rb_watch(int on);
long rb_watch_check(int *x0, int *y0, int *x1, int *y1);
void rb_watch_dump(const char *seen, const char *ours);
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
extern int rb_hold_refresh, rb_held, rb_cover_hold, rb_cover_held;   /* (xfbink.c: held while asleep or covered) */
extern double rb_last_refresh_at;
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
static int get_power_state(char *st, size_t n) {
	if (powerd_active()) return powerd_state(st, n);
	return lipc_get_str("com.lab126.powerd", "state", st, n);
}
static void power0_missed_tick(void) {
	if (!power0_due || now_ms() < power0_due) return;
	power0_due = 0;
	if (!power0_owed) return;
	char st[32] = "";
	get_power_state(st, sizeof(st));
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
}
/* the app in front, for the battery's log (battlog.c reads /tmp/cyberslate/front): the one opened last, or Apps while
 * Apps (or its Settings/Experiments folder) is on top; an overlay (a card, a menu) doesn't change it */
static char front_app[32];
static void front_check(void) {
	static char shown[32];
	Screen *t = top();
	if (!t || t->overlay) return;
	const char *a = prog_is_apps(t) ? "apps" : front_app;
	if (strcmp(a, shown)) snprintf(shown, sizeof(shown), "%s", a), front_set(a);
	static Screen *named;   /* the top screen's name too, for a deploy to come back to it */
	if (t != named) named = t, write_file("/tmp/cyberslate/screen", t->name ? t->name : "");
}
void cyberslate_front(const char *app) { snprintf(front_app, sizeof(front_app), "%s", app); }
const char *cyberslate_front_now(void) {   /* (cyberslate.h) */
	Screen *t = top();
	return t && prog_is_apps(t) ? "apps" : front_app;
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
	get_power_state(st, sizeof(st));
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
#define WOKE_MARK "/tmp/cyberslate/woke"   /* the last power 0 (seconds, CLOCK_MONOTONIC): the input process reads it */
#define LATE_SS_S 6                     /* covered this soon after a wake: Amazon's sleep screen's window, late */
int x_vis = -1;   /* (cyberslate.h) our window's last VisibilityNotify: -1 none yet (the Mac: always) */
int x_covered(void) { return x_vis == 2; }
int x_obscured(void) { return x_vis == 1 || x_vis == 2; }
static int pk_ceded;   /* powerkey_cede (below): the button powerd's till the next wake, whoever wants it */
void on_power(const char *what, int value) {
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
			if (pk_ceded) pk_ceded = 0, logm("power button: ours again after the wake (it was powerd's since the HAL went quiet)");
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

static pid_t input_pid, power_pid, kbd_pid, main_pid, radio_pid, hp_pid, extra_pid;
static double hp_t0;   /* when the headphones' button watcher last started */
void (*prog_headphones)(int button);   /* (shell.h) */
void (*prog_watch_main)(void (*tell)(const char *what, int value));   /* (shell.h) */
void (*prog_told)(const char *what, int value);
void (*prog_sleeping)(void);           /* (shell.h) */
void (*prog_woke)(void);               /* (shell.h) */
void (*prog_resumed)(int secs);        /* (shell.h) */
int shell_wake_src = -1;               /* (shell.h) */
#define COVERED_MS 2000   /* our window covered entirely this long by another: we close (input_main) */
#define COVERED_WAKE_MS 5000   /* ... and after a wake (Apps mode), still covered this long once powerd is active: we close */
static char fifo[64];

/* Recovery from a stuck app in Apps mode: because Apps mode keeps the process alive through sleep and the gesture
 * watcher ignores swipes over our window, a blocked event loop (which ui.c's 30 s CPU timer does not catch) would
 * otherwise hold the screen. The loop increments live->beat in shared memory every tick; on goingToScreenSaver,
 * hang_watch checks whether it advances within HANG_MS and terminates the process (SIGTERM, then SIGKILL after 2 s)
 * if not. Setting live->hung skips startup_leave so the next wake reopens Apps (power button twice recovers a freeze). */
#define HANG_MS 5000
typedef struct { volatile unsigned beat; volatile int hung; } Live;
static Live *live;   /* (MAP_SHARED, made before the children; NULL: no watch) */
static void hang_watch(void) {   /* (a child of the power watcher, one per goingToScreenSaver) */
	unsigned b0 = live->beat;
	for (int i = 0; i < HANG_MS / 250; i++) {
		usleep(250000);
		if (live->beat != b0 || kill(main_pid, 0) != 0) _exit(0);
	}
	logm("power 1: the app's loop hasn't turned for %d ms: stuck. Closing it (the wake opens Apps again)", HANG_MS);
	live->hung = 1;
	kill(main_pid, SIGTERM);
	sleep(2);
	if (kill(main_pid, 0) == 0) {
		logm("power 1: still there 2 s after SIGTERM: SIGKILL");
		kill(main_pid, SIGKILL);
	}
	_exit(0);
}

static void child_setup(void) {   /* die with the app */
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != main_pid) _exit(0);
	signal(SIGTERM, SIG_DFL), signal(SIGINT, SIG_DFL), signal(SIGHUP, SIG_DFL);
}

/* (Apps mode) still asleep as far as is known: powerd's state is anything other than "active", or unreadable. While
 * powerd enters suspend/hibernation it stops answering lipc-get-prop; treat unreadable as still asleep up to
 * UNKNOWN_MAX consecutive checks (~2 min) so the app does not close itself while sleeping, then treat as awake. */
#define UNKNOWN_MAX 24
#define NO_WAKE_MAX 12
static int asleep_still(const char **st_out) {
	static char st[32];
	static int unknown;
	if (!startup_on()) return 0;
	if (get_power_state(st, sizeof(st)) != 0) {
		snprintf(st, sizeof(st), "not read");
		*st_out = st;
		return ++unknown <= UNKNOWN_MAX;
	}
	unknown = 0, *st_out = st;
	return strcmp(st, "active") != 0;
}

static void input_main(void) {
	child_setup();
	XConn c;
	int out = open(fifo, O_WRONLY);
	uint32_t mask = XM_BUTTON_PRESS | XM_BUTTON_RELEASE | XM_POINTER_MOTION | (x_direct ? XM_EXPOSURE : 0) | XM_VISIBILITY;
	if (out < 0 || x_open(&c) < 0 || x_select_input(&c, xwin, mask) < 0) _exit(1);
	int down = 0, reshown = 0, reshown_wake = 0, r, vis = -1, stayed = 0;   /* (stayed: 1 asleep, 2 awake and timing COVERED_WAKE_MS) */
	double t_shown = now_ms(), covered_at = 0, stay_at = 0;   /* (stay_at: when the sleep's staying began, seconds) */
	int no_wake = 0;
	uint8_t ev[32];
	/* Full coverage by another window (e.g. Amazon's reader launched over us) for COVERED_MS: drawing directly to
	 * /dev/fb0 would paint over Amazon's UI, so emit `cover 1` to save and exit (dialogs and Quick Settings only
	 * partially cover the window).
	 * During sleep in Apps mode, the sleep screen covers us completely: stay alive, polling powerd every
	 * COVERED_WAKE_MS until awake (and `power 0` is heard). Once awake, if X still hasn't uncovered our window after
	 * COVERED_WAKE_MS, emit `cover 1` so we never keep drawing invisibly underneath Amazon's UI. Also forward every
	 * visibility change (`vis N`: 0 visible, 1 partial, 2 full) so the lock screen neither draws nor sleeps while
	 * fully covered. */
	while ((r = x_next_event(&c, ev, covered_at > 0 ? 250 : -1)) >= 0) {
		if (covered_at > 0 && now_ms() - covered_at >= (stayed ? COVERED_WAKE_MS : COVERED_MS)) {
			char s[64];
			int n = snprintf(s, sizeof(s), "%ld cover 1 0 0 0\n", boot_cs());
			const char *st = "";
			if (asleep_still(&st)) {
				if (stayed != 1) logm("covered while %s: staying (Start up: Apps)", st), stay_at = now_ms() / 1000, no_wake = 0;
				stayed = 1, covered_at = now_ms();   /* (looked at again in COVERED_WAKE_MS) */
				continue;
			}
			if (stayed == 1) {   /* (awake now: X has COVERED_WAKE_MS from here to give our window back) */
				/* ... once the wake was heard too (`power 0` since the sleep: WOKE_MARK), not on powerd's word alone;
				 * NO_WAKE_MAX looks (~1 min) "active" with none: taken as awake */
				char wb[32] = "";
				if ((read_file(WOKE_MARK, wb, sizeof(wb)) <= 0 || atof(wb) < stay_at - 1) && ++no_wake <= NO_WAKE_MAX) {
					if (no_wake == 1) logm("covered, powerd %s but no wake heard: staying", st);
					covered_at = now_ms();
					continue;
				}
				stayed = 2, covered_at = now_ms();
				continue;
			}
			if (stayed) logm("still covered %d ms after the wake: closing (X didn't give our window back)", COVERED_WAKE_MS);
			else logm("covered by another window for %d ms: closing", COVERED_MS);
			if (write(out, s, (size_t)n) < 0) _exit(1);
			covered_at = 0, stayed = 0;
		}
		if (r == 0) continue;   /* (the timeout: covered_at's check) */
		int code = ev[0] & 0x7f;
		if (code == XE_VISIBILITY) {
			/* (from a Library item) covered entirely just after showing: show it again */
			if (from_library && ev[8] == 2 && reshown < 2 && now_ms() - t_shown < 4000) {
				reshown++;
				logm("covered %.0f ms after showing: shown again", now_ms() - t_shown);
				x_unmap(&c, xwin), x_map(&c, xwin), x_sync(&c);
				continue;
			}
			if (ev[8] == 2 && covered_at <= 0) {
				covered_at = now_ms();
				/* Check sleep state immediately on full coverage rather than waiting COVERED_MS: a sleep and
				 * quick wake within 2 s would otherwise look "active" at COVERED_MS and close the app. */
				char wb[32] = "";
				const char *st = "";
				if (asleep_still(&st)) {
					logm("covered while %s: staying (Start up: Apps)", st);
					stayed = 1, stay_at = now_ms() / 1000, no_wake = 0;
				} else if (startup_on() && read_file(WOKE_MARK, wb, sizeof(wb)) > 0 && now_ms() / 1000 - atof(wb) < LATE_SS_S
					   && reshown_wake < 2) {
					/* Amazon's sleep screen window can arrive late over ours right after a quick wake;
					 * re-map ours instead of closing. */
					reshown_wake++;
					logm("covered %.1f s after a wake: Amazon's sleep screen, late: ours shown again", now_ms() / 1000 - atof(wb));
					x_unmap(&c, xwin), x_map(&c, xwin), x_sync(&c);
					stayed = 2;   /* (X has COVERED_WAKE_MS to give it back) */
				}
			}
			else if (ev[8] != 2) covered_at = 0, stayed = 0, reshown_wake = 0;
			if (ev[8] != vis) {   /* (to the app: the lock) */
				vis = ev[8];
				char s[48];
				int n = snprintf(s, sizeof(s), "%ld vis %d 0 0 0\n", boot_cs(), vis);
				if (write(out, s, (size_t)n) < 0) _exit(1);
			}
			continue;
		}
		if (code == XE_ERROR) {   /* (BadAccess here = another client owns the button presses) */
			char s[64];
			int n = snprintf(s, sizeof(s), "%ld xerror %u %u 0 0\n", boot_cs(), ev[1], ev[10]);
			if (write(out, s, (size_t)n) < 0) _exit(1);
			continue;
		}
		if (code == XE_EXPOSE) {   /* X never draws our window: redraw what it uncovered (once per burst) */
			if (x_g16(ev + 16)) continue;
			char s[40];
			int n = snprintf(s, sizeof(s), "%ld wake\n", boot_cs());
			if (write(out, s, (size_t)n) < 0) _exit(1);
			continue;
		}
		if (code != XE_BUTTON_PRESS && code != XE_BUTTON_RELEASE && code != XE_MOTION) continue;
		if (code != XE_MOTION && ev[1] != 1) continue;   /* X's gesture buttons (3–6 = swipes) */
		if (code == XE_MOTION && !down) continue;
		const char *what = code == XE_BUTTON_PRESS ? "down" : code == XE_BUTTON_RELEASE ? "up" : "move";
		if (code == XE_BUTTON_PRESS) down = 1;
		if (code == XE_BUTTON_RELEASE) {
			if (!down) continue;
			down = 0;
		}
		int x = (int16_t)x_g16(ev + 24), y = (int16_t)x_g16(ev + 26);
		char s[96];   /* (the last field, X's own time of the event in ms, is for the touch recorder: ui.c doesn't parse it) */
		int n = snprintf(s, sizeof(s), "%ld %s %d %d %d %d %u\n", boot_cs(), what, x, y, x, y, x_g32(ev + 4));
		if (write(out, s, (size_t)n) < 0) _exit(1);
	}
	_exit(0);
}

static void fifo_tell(const char *fmt, ...) {
	int out = open(fifo, O_WRONLY | O_NONBLOCK);
	if (out < 0) return;
	char s[96];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	if (n > 0 && write(out, s, (size_t)n) < 0) {}
	close(out);
}
static void power_main_sock(int sfd) {
	signal(SIGCHLD, SIG_IGN);
	char buf[1024];
	size_t len = 0;
	for (;;) {
		if (getppid() != main_pid) break;
		fd_set rfds;
		FD_ZERO(&rfds);
		FD_SET(sfd, &rfds);
		struct timeval tv = {0, 500000};
		int sr = select(sfd + 1, &rfds, NULL, NULL, &tv);
		if (sr < 0) { if (errno == EINTR) continue; break; }
		if (sr == 0) continue;
		ssize_t n = read(sfd, buf + len, sizeof(buf) - 1 - len);
		if (n <= 0) break;
		len += (size_t)n;
		buf[len] = 0;
		char *start = buf, *nl;
		while ((nl = strchr(start, '\n')) != NULL) {
			*nl = 0;
			if (nl > start && nl[-1] == '\r') nl[-1] = 0;
			int stay = startup_on();
			if (!strcmp(start, "event powerkey")) {
				fifo_tell("%ld powerkey 1 0 0 0\n", boot_cs());
			} else if (!strncmp(start, "event resumed ", 14)) {
				if (stay && prog_resumed) fifo_tell("%ld resumed %d 0 0 0\n", boot_cs(), atoi(start + 14));
			} else if (!strncmp(start, "event readyToSuspend", 20)) {
				if (stay) fifo_tell("%ld power 2 0 0 0\n", boot_cs());
			} else if (!strncmp(start, "event sleep", 11)) {
				fifo_tell("%ld power 1 0 0 0\n", boot_cs());
				if (stay) {
					if (live && fork() == 0) hang_watch();
				} else {
					sleep(3);
					if (kill(main_pid, 0) == 0) kill(main_pid, SIGTERM);
					sleep(2);
					if (kill(main_pid, 0) == 0) kill(main_pid, SIGKILL);
					close(sfd);
					_exit(0);
				}
			} else if (!strncmp(start, "event wake", 10)) {
				if (stay) {
					int src = strstr(start, "cover") ? 6 : 1;
					if (prog_resumed) fifo_tell("%ld wakesrc %d 0 0 0\n", boot_cs(), src);
					fifo_tell("%ld power 0 0 0 0\n", boot_cs());
					fifo_tell("%ld wake\n", boot_cs());   /* (X11-free redraw on wake) */
				}
			}
			start = nl + 1;
		}
		size_t rem = strlen(start);
		if (rem >= sizeof(buf) - 1) rem = 0;
		if (rem > 0) memmove(buf, start, rem);
		len = rem;
	}
	close(sfd);
	_exit(0);
}
static void power_main(void) {
	child_setup();
	if (powerd_active()) {   /* (cyberslate-powerd's socket is there: its events or none, never Amazon's) */
		int sfd = powerd_subscribe_fd();
		if (sfd >= 0) power_main_sock(sfd);
		sleep(1);   /* (it is being started again: the loop starts this watcher again and it asks once more) */
		_exit(0);
	}
	int p[2];
	if (pipe(p) < 0) _exit(1);
	pid_t me = getpid(), w = fork();
	if (w == 0) {
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		if (getppid() != me) _exit(0);
		dup2(p[1], 1);
		close(p[0]), close(p[1]);
		/* (subscribe to wakeupFromSuspend only when the program defines prog_resumed) */
		execlp("lipc-wait-event", "lipc-wait-event", "-m", "com.lab126.powerd",
		       prog_resumed ? "goingToScreenSaver,outOfScreenSaver,readyToSuspend,wakeupFromSuspend"
				    : "goingToScreenSaver,outOfScreenSaver,readyToSuspend", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	signal(SIGCHLD, SIG_IGN);   /* (hang_watch's children: no zombies; after the fork above, so lipc-wait-event doesn't inherit it) */
	FILE *in = fdopen(p[0], "r");
	char line[256];
	while (in && fgets(line, sizeof(line), in)) {
		/* Start up › Apps (startup.c; the file, not startup_stay: this child's copy wouldn't see a change): told, not
		 * closed, the wake too (`power 0`: Wi-Fi and Bluetooth as they were), and the suspend's countdown (`power 2`) */
		int stay = startup_on(), going = strstr(line, "goingToScreenSaver") != NULL, ready = strstr(line, "readyToSuspend") != NULL;
		/* Log wake reason (Apps mode only; nothing acts on `resumed`): `resumed N` from wakeupFromSuspend N (seconds
		 * suspended, for both button wakes and alarm wakes under the sleep screen), and `wakesrc N` before `power 0`
		 * from outOfScreenSaver (on Basic: 1 = power button, 6 = cover opened). */
		int arg = -1, resumed = !strncmp(line, "wakeupFromSuspend", 17), woke = !strncmp(line, "outOfScreenSaver", 16);
		if (stay && prog_resumed && (resumed || woke) && sscanf(line, "%*s %d", &arg) == 1 && arg >= 0) {
			int o = open(fifo, O_WRONLY | O_NONBLOCK);
			if (o >= 0) {
				char s[64];
				int n = snprintf(s, sizeof(s), "%ld %s %d 0 0 0\n", boot_cs(), resumed ? "resumed" : "wakesrc", arg);
				if (write(o, s, (size_t)n) < 0) {}
				close(o);
			}
		}
		if (!going && !(stay && (ready || strstr(line, "outOfScreenSaver")))) continue;
		if (ready) going = 2;   /* (`power 2`: the suspend's countdown, Apps mode only: the radios' deferred off) */
		int out = open(fifo, O_WRONLY | O_NONBLOCK);
		if (out >= 0) {
			char s[64];
			int n = snprintf(s, sizeof(s), "%ld power %d 0 0 0\n", boot_cs(), going);
			if (write(out, s, (size_t)n) < 0) logm("power watcher: `power %d` not written (%s)", going, strerror(errno));
			close(out);
		} else logm("power watcher: `power %d` not passed on: the fifo didn't open (%s)", going, strerror(errno));
		if (stay) {
			if (going == 1 && live && fork() == 0) hang_watch();   /* (staying: unless its loop is stuck) */
			continue;
		}
		sleep(3);
		if (kill(main_pid, 0) == 0) kill(main_pid, SIGTERM);
		sleep(2);
		if (kill(main_pid, 0) == 0) kill(main_pid, SIGKILL);
		break;
	}
	if (w > 0) kill(w, SIGTERM);
	_exit(0);
}

/* Radio change notifications: three lipc-wait-event children blocked on events (no polling CPU; lipc-get-prop costs
 * ~60 ms each) multiplexed into one pipe — cmd's wirelessEnableChanged N, wifid's cmStateChange "WORD" and
 * signalStrength "N/5", and btfd's BTstateChanged N — forwarded as `radio K`: K = 100 + on, 200 + signal,
 * 300 + wifi_cm_code, 400 + BTstate. */
static int radio_code(const char *l) {
	const char *q = strchr(l, '"');
	if (!strncmp(l, "wirelessEnableChanged ", 22)) return 100 + (atoi(l + 22) ? 1 : 0);
	if (!strncmp(l, "signalStrength", 14) && q) return 200 + atoi(q + 1) % 100;
	if (!strncmp(l, "cmStateChange", 13) && q) return 300 + wifi_cm_code(q + 1);
	if (!strncmp(l, "BTstateChanged ", 15)) return 400 + atoi(l + 15) % 100;
	return -1;
}
static int netd_event_code(const char *l) {
	if (!strncmp(l, "event radio ", 12)) return 100 + (atoi(l + 12) ? 1 : 0);
	if (!strncmp(l, "event signal ", 13)) return 200 + atoi(l + 13) % 100;
	if (!strncmp(l, "event state ", 12)) return 300 + wifi_cm_code(l + 12);
	return -1;
}
static int btd_event_code(const char *l) {
	if (!strncmp(l, "event state ", 12)) {
		const char *s = l + 12;
		if (!strncmp(s, "CONNECTED", 9)) return 402;
		if (!strncmp(s, "ON", 2)) return 401;
		if (!strncmp(s, "OFF", 3)) return 400;
	}
	return -1;
}
static void radio_tell(int k) {
	if (k < 0) return;
	fifo_tell("%ld radio %d 0 0 0\n", boot_cs(), k);
}
static void btd_dispatch_line(const char *l) {
	radio_tell(btd_event_code(l));
	if (prog_watch_main) {
		if (!strncmp(l, "event slot ", 11) || !strncmp(l, "event headset ", 14) ||
		    !strncmp(l, "event state ", 12) || !strncmp(l, "event sco ", 10))
			fifo_tell("%ld headset 1 0 0 0\n", boot_cs());
		else if (!strncmp(l, "event button ", 13) && strstr(l, " voice"))
			fifo_tell("%ld headset 2 0 0 0\n", boot_cs());
	}
	if (prog_headphones) {
		int sid = 0;
		char op[24] = "";
		if (sscanf(l, "event media %d %23s", &sid, op) == 2) {
			int code = !strcmp(op, "play") ? 0 : !strcmp(op, "pause") ? 1
				 : !strcmp(op, "stop") ? 2 : !strcmp(op, "next") ? 3
				 : !strcmp(op, "prev") ? 4 : -1;
			if (code >= 0) fifo_tell("%ld hpbutton %d 0 0 0\n", boot_cs(), code);
		}
	}
}
static void radio_main_daemons(int nfd, int bfd) {
	int bt_fd = -1;
	pid_t bt_w = -1;
#ifdef __linux__
	if (bfd < 0 && !btd_active()) {
		int p[2];
		if (pipe(p) == 0) {
			pid_t me = getpid();
			bt_w = fork();
			if (bt_w == 0) {
				prctl(PR_SET_PDEATHSIG, SIGTERM);
				if (getppid() != me) _exit(0);
				dup2(p[1], 1);
				close(p[0]), close(p[1]);
				execlp("lipc-wait-event", "lipc-wait-event", "-m", "com.lab126.btfd", "BTstateChanged", (char *)NULL);
				_exit(127);
			}
			close(p[1]);
			if (bt_w > 0) bt_fd = p[0];
			else close(p[0]);
		}
	}
#endif
	char nbuf[1024], bbuf[512], bdbuf[1024];
	size_t nlen = 0, blen = 0, bdlen = 0;
	for (;;) {
		if (getppid() != main_pid) break;
		if (nfd < 0 && netd_active()) nfd = netd_subscribe_fd();
		if (bfd < 0 && btd_active()) bfd = btd_subscribe_fd();
		fd_set rfds;
		FD_ZERO(&rfds);
		int maxfd = -1;
		if (nfd >= 0) { FD_SET(nfd, &rfds); if (nfd > maxfd) maxfd = nfd; }
		if (bfd >= 0) { FD_SET(bfd, &rfds); if (bfd > maxfd) maxfd = bfd; }
		if (bt_fd >= 0) { FD_SET(bt_fd, &rfds); if (bt_fd > maxfd) maxfd = bt_fd; }
		struct timeval tv = {0, 500000};
		int sr = select(maxfd + 1, &rfds, NULL, NULL, &tv);
		if (sr < 0) { if (errno == EINTR) continue; break; }
		if (sr == 0) continue;
		if (nfd >= 0 && FD_ISSET(nfd, &rfds)) {
			ssize_t n = read(nfd, nbuf + nlen, sizeof(nbuf) - 1 - nlen);
			if (n <= 0) { close(nfd); nfd = -1; nlen = 0; }
			else {
				nlen += (size_t)n;
				nbuf[nlen] = 0;
				char *s = nbuf, *nl;
				while ((nl = strchr(s, '\n')) != NULL) {
					*nl = 0;
					if (nl > s && nl[-1] == '\r') nl[-1] = 0;
					radio_tell(netd_event_code(s));
					s = nl + 1;
				}
				size_t rem = strlen(s);
				if (rem >= sizeof(nbuf) - 1) rem = 0;
				if (rem > 0) memmove(nbuf, s, rem);
				nlen = rem;
			}
		}
		if (bfd >= 0 && FD_ISSET(bfd, &rfds)) {
			ssize_t n = read(bfd, bdbuf + bdlen, sizeof(bdbuf) - 1 - bdlen);
			if (n <= 0) { close(bfd); bfd = -1; bdlen = 0; }
			else {
				bdlen += (size_t)n;
				bdbuf[bdlen] = 0;
				char *s = bdbuf, *nl;
				while ((nl = strchr(s, '\n')) != NULL) {
					*nl = 0;
					if (nl > s && nl[-1] == '\r') nl[-1] = 0;
					btd_dispatch_line(s);
					s = nl + 1;
				}
				size_t rem = strlen(s);
				if (rem >= sizeof(bdbuf) - 1) rem = 0;
				if (rem > 0) memmove(bdbuf, s, rem);
				bdlen = rem;
			}
		}
		if (bt_fd >= 0 && FD_ISSET(bt_fd, &rfds)) {
			ssize_t n = read(bt_fd, bbuf + blen, sizeof(bbuf) - 1 - blen);
			if (n <= 0) { close(bt_fd); bt_fd = -1; }
			else {
				blen += (size_t)n;
				bbuf[blen] = 0;
				char *s = bbuf, *nl;
				while ((nl = strchr(s, '\n')) != NULL) {
					*nl = 0;
					radio_tell(radio_code(s));
					s = nl + 1;
				}
				size_t rem = strlen(s);
				if (rem >= sizeof(bbuf) - 1) rem = 0;
				if (rem > 0) memmove(bbuf, s, rem);
				blen = rem;
			}
		}
	}
	if (nfd >= 0) close(nfd);
	if (bfd >= 0) close(bfd);
	if (bt_fd >= 0) close(bt_fd);
	if (bt_w > 0) kill(bt_w, SIGTERM);
	_exit(0);
}
static void radio_main(void) {
	static const char *const W[3][2] = {{"com.lab126.cmd", "wirelessEnableChanged"},
					    {"com.lab126.wifid", "cmStateChange,signalStrength"},
					    {"com.lab126.btfd", "BTstateChanged"}};
	child_setup();
	if (netd_active() || btd_active()) {
		int nfd = netd_active() ? netd_subscribe_fd() : -1;
		int bfd = btd_active() ? btd_subscribe_fd() : -1;
		if (nfd >= 0 || bfd >= 0) radio_main_daemons(nfd, bfd);
	}
	int p[2];
	if (pipe(p) < 0) _exit(1);
	pid_t me = getpid(), w[3];
	for (int i = 0; i < 3; i++) {
		w[i] = fork();
		if (w[i] == 0) {
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			if (getppid() != me) _exit(0);
			dup2(p[1], 1);
			close(p[0]), close(p[1]);
			execlp("lipc-wait-event", "lipc-wait-event", "-m", W[i][0], W[i][1], (char *)NULL);
			_exit(127);
		}
	}
	close(p[1]);
	FILE *in = fdopen(p[0], "r");
	char line[256];
	while (in && fgets(line, sizeof(line), in)) {
		int k = radio_code(line);
		if (k < 0) continue;
		int out = open(fifo, O_WRONLY | O_NONBLOCK);
		if (out >= 0) {
			char s[64];
			int n = snprintf(s, sizeof(s), "%ld radio %d 0 0 0\n", boot_cs(), k);
			if (write(out, s, (size_t)n) < 0) {}
			close(out);
		}
	}
	for (int i = 0; i < 3; i++) if (w[i] > 0) kill(w[i], SIGTERM);
	_exit(0);
}

/* the program's own watcher (prog_watch_main; the CyberSlate's: the headset's battery, volume and voice button, told by
 * our Bluetooth stack's log): its body says `WHAT VALUE`, which reaches the loop as the others' lines do */
static void extra_tell(const char *what, int value) {
	int out = open(fifo, O_WRONLY | O_NONBLOCK);
	if (out < 0) return;
	char s[64];
	int n = snprintf(s, sizeof(s), "%ld %s %d 0 0 0\n", boot_cs(), what, value);
	if (write(out, s, (size_t)n) < 0) {}
	close(out);
}
static void extra_main(void) {
	child_setup();
	prog_watch_main(extra_tell);
	_exit(0);
}

/* Power-button capture (powerkey_take): powerd ignores the button while preventScreenSaver is 1, while the HAL's
 * powerButtonPressed still arrives. This helper writes `CS powerkey 1` for a tap. A hold triggers Amazon's restart
 * menu (~4 s late), distinguished via the key input device. PK_MARK (our pid) tells sshd.sh's button watcher to
 * leave taps to us and its stop to leave the hold. Started on first take; if we exit holding it, it releases the hold. */
#define PK_MARK "/var/run/cyberslate/powerkey"
#define PK_TAP_MS 1500
/* Power-button debouncing and HAL stall recovery:
 * - The HAL can emit repeated powerButtonPressed events (~0.15 s apart) for a single physical press, so each tap
 *   requires a fresh key-down event from the input device.
 * - A third or subsequent tap within PK_RUN_MS of the previous one is ignored until the button is quiet for PK_RUN_MS
 *   (two taps are allowed for the sleep double-tap; prevents pocket mashing).
 * - After Amazon's hold menu, the HAL can stop reporting powerButtonPressed for minutes while preventScreenSaver stays
 *   held. If a key press occurs within PK_CEDE_WINDOW_MS of a hold and the HAL stays silent for PK_CEDE_MS, cede the
 *   button back to powerd until the next wake (`CS powerkey 2`, powerkey_cede). */
#define PK_RUN_MS 1000
#define PK_CEDE_MS 6000            /* (a hold's own event comes ~4 s after the press) */
#define PK_CEDE_WINDOW_MS 600000
/* Headphone AVRCP buttons: loops `receive-broadcast com.lab126.btfd.media:BTavrcpCommand` (blocks up to 10 min with no
 * CPU) and forwards each event as `CS hpbutton N` to prog_headphones. Started only when prog_headphones is set. */
static void hp_main(void) {
	child_setup();
	if (btd_active()) {
		char buf[1024];
		for (;;) {
			if (getppid() != main_pid) _exit(0);
			int s = btd_subscribe_fd();
			if (s < 0) { sleep(1); continue; }
			size_t len = 0;
			for (;;) {
				ssize_t n = read(s, buf + len, sizeof(buf) - 1 - len);
				if (n <= 0) break;
				len += (size_t)n;
				buf[len] = 0;
				char *nl;
				while ((nl = strchr(buf, '\n')) != NULL) {
					*nl = 0;
					int sid = 0;
					char op[24] = "";
					if (sscanf(buf, "event media %d %23s", &sid, op) == 2) {
						int code = !strcmp(op, "play") ? 0 : !strcmp(op, "pause") ? 1
							 : !strcmp(op, "stop") ? 2 : !strcmp(op, "next") ? 3
							 : !strcmp(op, "prev") ? 4 : -1;
						if (code >= 0) {
							int out = open(fifo, O_WRONLY | O_NONBLOCK);
							if (out >= 0) {
								char msg[64];
								int m = snprintf(msg, sizeof(msg), "%ld hpbutton %d 0 0 0\n", boot_cs(), code);
								if (write(out, msg, (size_t)m) < 0) {}
								close(out);
							}
						}
					}
					size_t rem = len - (size_t)(nl - buf + 1);
					memmove(buf, nl + 1, rem);
					len = rem;
					buf[len] = 0;
				}
				if (len >= sizeof(buf) - 1) len = 0;
			}
			close(s);
			sleep(1);
		}
	}
	for (;;) {
		int p[2];
		if (pipe(p) < 0) _exit(1);
		pid_t w = fork();
		if (w == 0) {
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			dup2(p[1], 1);
			int dn = open("/dev/null", O_WRONLY);
			if (dn >= 0) dup2(dn, 2);
			close(p[0]), close(p[1]);
			execlp("receive-broadcast", "receive-broadcast", "com.lab126.btfd.media:BTavrcpCommand", "600000", (char *)NULL);
			_exit(127);
		}
		close(p[1]);
		if (w < 0) { close(p[0]); _exit(1); }
		char b[256];
		ssize_t n, k = 0;
		while (k < (ssize_t)sizeof(b) - 1 && (n = read(p[0], b + k, sizeof(b) - 1 - (size_t)k)) > 0) k += n;
		b[k] = 0;
		close(p[0]);
		int st = 0;
		if (waitpid(w, &st, 0) == w && WIFEXITED(st) && WEXITSTATUS(st) == 127) _exit(0);   /* (no receive-broadcast here) */
		char *nl = strchr(b, '\n');   /* "EVENT\nPAYLOAD\n" */
		if (nl && nl[1] >= '0' && nl[1] <= '9') {
			int out = open(fifo, O_WRONLY | O_NONBLOCK);
			if (out >= 0) {
				char s[64];
				int m = snprintf(s, sizeof(s), "%ld hpbutton %d 0 0 0\n", boot_cs(), atoi(nl + 1));
				if (write(out, s, (size_t)m) < 0) {}
				close(out);
			}
		} else if (!k) sleep(1);
	}
}
static pid_t pk_pid;
static int pk_held;
static double pk_kept_at, pk_quiet_till;   /* (powerkey_keep, powerkey_quiet: below) */
static volatile sig_atomic_t pk_stop;
static void pk_on_term(int s) { (void)s, pk_stop = 1; }
static void pk_orphaned(void) {   /* (the helper, its app gone) the mark was ours: the hold goes too, unless SSH's */
	char b[24] = "";
	if (read_file(PK_MARK, b, sizeof(b)) <= 0 || atoi(b) != (int)main_pid) return;
	unlink(PK_MARK);
	if (powerd_active()) { powerd_cmd("unhold powerkey", NULL, 0); return; }
	if (!exists("/var/run/kssh.pid") && system("lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null")) {}
}
#ifndef __linux__
static void powerkey_main(void) { _exit(0); }   /* (the Mac build: no key device) */
#else
static int pk_press(int key, struct input_event *ev, size_t evn) {   /* the key device read: 1 if it went down */
	ssize_t n = read(key, ev, evn);
	int down = 0;
	for (int i = 0; i < (int)(n / (ssize_t)sizeof(ev[0])); i++)
		if (ev[i].type == EV_KEY && ev[i].code == KEY_POWER && ev[i].value == 1) down = 1;   /* (1: down; 2 would be a repeat) */
	return down;
}
static void powerkey_main(void) {
	child_setup();
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = pk_on_term;   /* (no SA_RESTART: the poll returns, and the mark is looked at) */
	sigaction(SIGTERM, &sa, NULL);
	int p[2];
	if (pipe(p) < 0) _exit(1);
	pid_t me = getpid(), w = fork();
	if (w == 0) {
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		if (getppid() != me) _exit(0);
		dup2(p[1], 1);
		close(p[0]), close(p[1]);
		execlp("lipc-wait-event", "lipc-wait-event", "-m", "com.lab126.hal", "powerButtonPressed", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	/* the key that reports presses: the Basic's bd71828-pwrkey, the PW4's bd71827-power (its snvs-powerkey stays silent),
	 * the Oasis 3's max77796-key (its snvs-powerkey too) */
	int key = open(dev_input("PWRKEY_DEV", "bd71828-pwrkey bd71827-power max77796-key onkey pwrkey", "/dev/input/event0"),
		       O_RDONLY | O_NONBLOCK);   /* (read, never grabbed) */
	struct input_event ev[16];
	double pressed = -1e9;
	char line[256];
	int len = 0;
	double sent = 0;   /* a tap passed on: its time, till the loop has turned (the hang watch below) */
	unsigned beat0 = 0;
	double tap_down = -1;            /* the press (its `pressed`) the last tap passed on came with */
	double run_at = -1e9;            /* the last tap of a run (passed on or not) */
	int run_n = 0, same_said = 0;    /* taps in the run so far; "the same press" logged for this press */
	double held_at = -1e9, hal_at = -1e9;   /* the last hold (Amazon's), the last HAL event */
	int cede_said = 0;
	while (!pk_stop && getppid() == main_pid) {
		/* Hang check for taps while the power button is held (goingToScreenSaver never fires to trigger hang_watch):
		 * terminate if the event loop fails to advance within HANG_MS, and pk_orphaned restores the button to powerd. */
		if (sent > 0 && live && live->beat != beat0) sent = 0;
		if (sent > 0 && live && now_ms() - sent > HANG_MS) {
			logm("power button: the app's loop hasn't turned for %d ms since a tap: stuck. Closing it", HANG_MS);
			live->hung = 1, sent = 0;
			kill(main_pid, SIGTERM);
		}
		/* a press after Amazon's hold menu that the HAL never reported: cede the button to powerd */
		if (!cede_said && key >= 0 && now_ms() - held_at < PK_CEDE_WINDOW_MS && pressed > held_at && pressed > hal_at + 500 &&
		    now_ms() - pressed > PK_CEDE_MS) {
			cede_said = 1;
			logm("power button: pressed %.0f s ago and no word of it from the HAL (Amazon's hold menu %.0f s before): the button is powerd's till the next wake",
			     (now_ms() - pressed) / 1000, (pressed - held_at) / 1000);
			int out = open(fifo, O_WRONLY | O_NONBLOCK);
			if (out >= 0) {
				char s[64];
				int k = snprintf(s, sizeof(s), "%ld powerkey 2 0 0 0\n", boot_cs());
				if (write(out, s, (size_t)k) < 0) {}
				close(out);
			}
		}
		struct pollfd q[2] = {{p[0], POLLIN, 0}, {key, POLLIN, 0}};
		if (poll(q, key >= 0 ? 2 : 1, 1000) <= 0) continue;
		if (key >= 0 && q[1].revents && pk_press(key, ev, sizeof(ev))) pressed = now_ms(), same_said = 0;
		if (!q[0].revents) continue;
		ssize_t n = read(p[0], line + len, sizeof(line) - 1 - (size_t)len);
		if (n <= 0) break;   /* (lipc-wait-event gone: the tick starts this again) */
		len += (int)n, line[len] = 0;
		if (!strchr(line, '\n')) continue;
		len = 0;
		double gap = now_ms() - pressed, until = now_ms() + 300;
		while (key >= 0 && gap >= PK_TAP_MS && now_ms() < until) {   /* (the key's press may come just after the event) */
			struct pollfd k = {key, POLLIN, 0};
			if (poll(&k, 1, (int)(until - now_ms()) + 1) <= 0) break;
			if (pk_press(key, ev, sizeof(ev))) pressed = now_ms(), gap = 0, same_said = 0;
		}
		hal_at = now_ms();
		/* (no press seen at all: the key device opened after it, as the helper starts: a tap, not a hold) */
		if (key >= 0 && pressed > 0 && gap >= PK_TAP_MS) {
			logm("power button held (%.1f s): Amazon's", gap / 1000);
			held_at = now_ms(), cede_said = 0;
			continue;
		}
		if (key >= 0 && pressed > 0 && pressed == tap_down) {   /* (the HAL again, the key not down again) */
			if (!same_said++) logm("power button: the HAL again with no new press: not a tap");
			continue;
		}
		run_n = now_ms() - run_at < PK_RUN_MS ? run_n + 1 : 1, run_at = now_ms();
		if (run_n >= 3) {
			if (run_n == 3) logm("power button: a third press within %d ms of the last: not taps till it's quiet that long", PK_RUN_MS);
			continue;
		}
		tap_down = pressed;
		int out = open(fifo, O_WRONLY | O_NONBLOCK);
		if (out >= 0) {
			char s[64];
			int k = snprintf(s, sizeof(s), "%ld powerkey 1 0 0 0\n", boot_cs());
			if (write(out, s, (size_t)k) < 0) {}
			close(out);
		}
		if (live && sent <= 0) sent = now_ms(), beat0 = live->beat;
	}
	if (getppid() != main_pid) pk_orphaned();
	if (w > 0) kill(w, SIGTERM);
	_exit(0);
}
#endif
static pid_t start(void (*fn)(void));
/* Take or release the power button: write the mark first, then the hold (in this order so a quick take/release
 * cannot invert and leave powerd ignoring the button) */
void powerkey_take(int on) {   /* (shell.h) */
	if (on && pk_ceded) return;
	if (on == pk_held) return;
	pk_held = on;
	if (powerd_active()) {
		powerd_cmd(on ? "hold powerkey" : "unhold powerkey", NULL, 0);
		logm("power button: %s (cyberslate-powerd)", on ? "ours (prog_powerkey has its taps)" : "powerd's again");
		return;
	}
	if (on) {
		char b[24];
		pk_kept_at = now_ms();
		snprintf(b, sizeof(b), "%d\n", (int)main_pid);
		write_file(PK_MARK, b);
		run("lipc-set-prop com.lab126.powerd preventScreenSaver 1", NULL, 0);
#ifdef __linux__   /* (the Mac build has no key device: no helper) */
		if (pk_pid <= 0 || kill(pk_pid, 0) != 0) pk_pid = start(powerkey_main);
#endif
	} else {
		unlink(PK_MARK);
		if (!exists("/var/run/kssh.pid")) run("lipc-set-prop com.lab126.powerd preventScreenSaver 0", NULL, 0);
	}
	logm("power button: %s", on ? "ours (powerd ignores it: prog_powerkey has its taps)" : "powerd's again");
}
/* Other upstart jobs (acsbtfd, asr) clear powerd's preventScreenSaver on stop, which silently releases our hold
 * whenever the Bluetooth stack restarts. While held, re-check every PK_KEEP_MS and re-acquire if cleared (logged).
 * Suppressed during powerkey_quiet (set by player_sleep_kindle) so we don't re-acquire between releasing the hold and
 * requesting sleep. */
#define PK_KEEP_MS 5000
static void pk_kept(int status, const char *out, void *ctx) {
	(void)status, (void)ctx;
	if (out && strstr(out, "taken")) logm("power button: powerd's hold was gone (something else let it go): taken again");
}
void powerkey_quiet(void) { pk_quiet_till = now_ms() + 15000; }   /* (shell.h) */
void powerkey_keep(void) {   /* (shell.h) once a tick while awake */
	if (powerd_active()) return;
	double t = now_ms();
	if (!pk_held || pk_ceded || t < pk_quiet_till || t - pk_kept_at < PK_KEEP_MS) return;
	pk_kept_at = t;
	spawn("[ \"$(lipc-get-prop com.lab126.powerd preventScreenSaver 2>/dev/null)\" != 0 ] || "
	      "{ lipc-set-prop com.lab126.powerd preventScreenSaver 1 && echo taken; }", pk_kept, NULL);
}
/* (on_power, `powerkey 2`) the HAL tells of no press since Amazon's hold menu: the button powerd's, the helper (and
 * its state) stopped; the wake gives it back (on_power's power 0), and the next take starts a helper again */
void powerkey_cede(void) {
	if (!pk_held) return;
	powerkey_take(0);
	pk_ceded = 1;
	if (pk_pid > 0) kill(pk_pid, SIGTERM), pk_pid = 0;
}
/* (shell.h) the hold again after a sleep: the sleep let it go (player_sleep_kindle), the mark stayed */
void powerkey_rehold(void) {
	if (!pk_held) return;
	if (powerd_active()) { powerd_cmd("hold powerkey", NULL, 0); return; }
	char b[24];
	snprintf(b, sizeof(b), "%d\n", (int)main_pid);
	write_file(PK_MARK, b);
	run("lipc-set-prop com.lab126.powerd preventScreenSaver 1", NULL, 0);
#ifdef __linux__
	if (pk_pid <= 0 || kill(pk_pid, 0) != 0) pk_pid = start(powerkey_main);
#endif
}


static void kbd_main(void) {   /* (hwkbd.c: a Bluetooth keyboard's keys) */
	child_setup();
	int out = open(fifo, O_WRONLY);
	if (out < 0) _exit(1);
	hwkbd_run(out);
	_exit(0);
}
static void evdev_child_main(void) { evdev_input_main(fifo, W, H, main_pid); }

static pid_t start(void (*fn)(void)) {
	pid_t p = fork();
	if (p == 0) fn();
	return p;
}

/* once a second: input gone (it can't come back: its X connection) = close; power watcher gone = restart;
 * at 1 s and 3 s, rename the window so winmgr drops the draw mode Amazon's keyboard left (xfbink.c) */
void ui_tick_hook(void) {
	static int ticks;
	if (live) live->beat++;   /* (hang_watch: the loop turns) */
	int up = cyberslate_awake();   /* (asleep under the sleep screen: nothing of the header's is read or probed) */
	if (up) {
		static unsigned hb_seq;
		startup_heartbeat(live ? live->beat : ++hb_seq);
	}
	if (up) wifi_icon_tick();
	radio_tick();
	wake_watch_tick();
	power0_missed_tick();   /* (a wake without its power 0: above) */
	rb_x_events();       /* (winmgr's ping answered: xfbink.c) */
	if (cover_refresh_due > 0 && now_ms() >= cover_refresh_due) {
		cover_refresh_due = 0;
		if (x_vis == 1 && !slept) {
			cover_xrefresh_at = now_ms();
			logm("x11: re-exposing covering dialog (xrefresh)");
			run_bg("xrefresh -d :0.0 >/dev/null 2>&1");
		}
	}
	if (up) status_tick();
	if (up) front_check();
	prog_tick();         /* (the program's: the CyberSlate's Calendar sync arrows, Night Shift, its sync) */
	rapps_tick();        /* (the app table's ticks: Podcasts' downloads once it's closed, …) */
	if (!x_direct && (++ticks == 1 || ticks == 3)) {   /* (only winmgr's refreshes have the draw mode) */
		x_rename();
		redraw(RD_FULL);   /* and repaint what the stale mode may have dropped */
	}
	if (input_pid > 0 && (waitpid(input_pid, NULL, WNOHANG) == input_pid || kill(input_pid, 0) != 0)) {
		logm("input process gone: closing");
		input_pid = 0;
		quit = 1;
	}
	if (power_pid > 0 && (waitpid(power_pid, NULL, WNOHANG) == power_pid || kill(power_pid, 0) != 0)) {
		logm("power watcher gone: restarting it");
		power_pid = start(power_main);
		powerkey_rehold();   /* (its end is cyberslate-powerd's: one started again holds nothing for us) */
	}
	if (radio_pid > 0 && kill(radio_pid, 0) != 0) {
		logm("radio watcher gone: restarting it");
		radio_pid = start(radio_main);
		wifi_ask_now(), bt_changed(-1);   /* (what changed meanwhile) */
	}
	static double hp_gone;
	static int hp_said;   /* (one that ends at once, as where there's no receive-broadcast (the Oasis 3), is logged once) */
	if (hp_pid > 0 && kill(hp_pid, 0) != 0) {
		hp_pid = -1, hp_gone = now_ms();
		if (hp_gone - hp_t0 > 5000 || !hp_said++) logm("headphones' button watcher gone: again in a minute");
	}
	if (hp_pid < 0 && now_ms() - hp_gone > 60000) hp_pid = start(hp_main), hp_t0 = now_ms();   /* (no receive-broadcast: it ends at once, each minute) */
	if (extra_pid > 0 && kill(extra_pid, 0) != 0) {
		logm("the program's watcher gone: restarting it");
		extra_pid = start(extra_main);
	}
	if (kbd_pid > 0 && kill(kbd_pid, 0) != 0) {
		logm("keyboard reader gone: restarting it");
		kbd_pid = start(kbd_main);
	}
	if (pk_held && pk_pid > 0 && kill(pk_pid, 0) != 0) {
		logm("power button helper gone: restarting it");
		pk_pid = start(powerkey_main);
	}
}

/* from a Library item: the jailbreak's launcher is in front while we load; show the window once appmgrd has the
 * Library (KPPMainApp) in front again (≤ 4 s) + CYBERSLATE_SETTLE_MS, or the Library's raise lands over us */
static void wait_for_library(void) {
	double t = now_ms();
	char app[128] = "";
	while (now_ms() - t < 4000) {
		lipc_get_str("com.lab126.appmgrd", "activeApp", app, sizeof(app));
		if (!strncmp(app, "com.lab126.KPPMainApp", 21)) break;
		usleep(80000);
	}
	int settle = atoi(env_or("CYBERSLATE_SETTLE_MS", "0"));   /* (0: the Library is raised before activeApp reports it) */
	logm("library: %s after %.0f ms, then %d ms", strncmp(app, "com.lab126.KPPMainApp", 21) ? "not in front" : "in front",
	     now_ms() - t, settle);
	if (settle > 0) usleep((useconds_t)settle * 1000);
}
static double uptime_s(void) {   /* (to line the log up with launch.txt) */
	char b[64] = "";
	return read_file("/proc/uptime", b, sizeof(b)) > 0 ? atof(b) : 0;
}

/* `rossini pin|unpin FILE…`: the ext4 immutable flag on our Library items (their real files, /mnt/base-us/…; the
 * /mnt/us FUSE layer ignores permissions). The jailbreak's launcher utimes() a scriptlet each time it runs it, and
 * Amazon's scanner then deletes the item and adds it again under a new id; the Library keeps tapping the old one
 * ("Opening" forever) until it catches up. Pinned, the touch fails and nothing changes. */
static int pin_main(int argc, char **argv, int on) {
#ifndef __linux__
	(void)argc, (void)argv, (void)on;
	return 1;
#else
	int bad = 0;
	for (int i = 2; i < argc; i++) {
		int fd = open(argv[i], O_RDONLY | O_NONBLOCK), fl = 0;
		if (fd < 0 || ioctl(fd, FS_IOC_GETFLAGS, &fl) < 0) { perror(argv[i]); bad = 1; if (fd >= 0) close(fd); continue; }
		fl = on ? fl | FS_IMMUTABLE_FL : fl & ~FS_IMMUTABLE_FL;
		if (ioctl(fd, FS_IOC_SETFLAGS, &fl) < 0) perror(argv[i]), bad = 1;
		else printf("%s %s\n", on ? "pinned" : "unpinned", argv[i]);
		close(fd);
	}
	return bad;
#endif
}

void defenv(const char *k, const char *v) {   /* (shell.h) */
	if (!getenv(k) || !*getenv(k)) setenv(k, v, 1);
}

/* `rossini sleepscreen [MODE] [--force]`: the sleep screen drawn once on the panel, with one flashing GC16, no window
 * and no input (CYBERSLATE_NOWINDOW, CYBERSLATE_NO_INPUT): MODE today, blockclock or photo (default: Screensaver's choice; book
 * draws nothing). --png FILE: drawn into the fb only, saved there, the fb put back, nothing refreshed (any state). Only while powerd says the Kindle is asleep (checked again just before the refresh: a wake meanwhile
 * leaves Amazon's UI alone), unless --force (tests). Exit 0 drawn, 1 failed, 3 awake, 4 nothing to draw. */
int sleep_state_ok(void) {   /* (shell.h) */
	char s[64] = "";
	get_power_state(s, sizeof(s));
	return !strncmp(s, "screenSaver", 11) || !strncmp(s, "readyToSuspend", 14) || !strncmp(s, "suspended", 9);
}
int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);
static int sleepscreen_render(int argc, char **argv) {
	int force = 0, save = 0;   /* (--save: the frame for Amazon only, nothing inked: sleepscreen.c's under_pick) */
	const char *mode = NULL, *png = NULL;
	for (int i = 2; i < argc; i++)
		if (!strcmp(argv[i], "--force")) force = 1;
		else if (!strcmp(argv[i], "--save")) save = 1;
		else if (!strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i], force = 1;
		else mode = argv[i];
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600];
	snprintf(p, sizeof(p), "%s/logs/sleep.txt", getenv("CYBERSLATE_HOME"));
	defenv("CYBERSLATE_LOG", p);
	setenv("CYBERSLATE_NO_INPUT", "1", 1), setenv("CYBERSLATE_NOWINDOW", "1", 1);
	cs_home = getenv("CYBERSLATE_HOME");
	if (!force && !sleep_state_ok()) { logm("sleepscreen: awake: not drawn"); return 3; }
	ink_wait_estimated = 1;   /* (as the apps: a marker wait on HWTCON stalls 5 s) */
	if (ui_init() < 0) return 1;   /* (first: a Python app's face measures its text with the toolkit's fonts) */
	Screen *s = prog_sleep_screen(&mode);   /* (the program's: its default and its screens; NULL: none to draw) */
	if (!s) { ui_close(); return 4; }
	sleep_form = 1;
	push(s);
	size_t sz = (size_t)stride * H;
	unsigned char *was = malloc(sz);   /* what's on the panel: Amazon's sleep screen (our last frame), or ours */
	if (was) memcpy(was, fb, sz);
	ui_draw_now();
	if (save) {   /* (drawn into the fb, kept as Amazon's sleep image, the fb put back, nothing refreshed) */
		unsigned char *frame = malloc(sz);
		if (frame) memcpy(frame, fb, sz);
		if (was) memcpy(fb, was, sz);
		int w = W, h = H, st = stride;
		free(was), ui_close();
		int r = frame ? sleepscreen_save(frame, w, h, st) : -1;
		free(frame);
		return r ? 1 : 0;
	}
	if (png) {   /* (a capture: drawn into the fb, saved, the fb put back, nothing refreshed: Screensaver's cards) */
		int ok = stbi_write_png(png, W, H, 1, fb, stride);
		if (was) memcpy(fb, was, sz);
		free(was), ui_close();
		logm("sleepscreen: %s captured to %s (%s)", mode, png, ok ? "saved" : "failed");
		return ok ? 0 : 1;
	}
	if ((!force && !sleep_state_ok()) || quit) {   /* (Amazon's UI is back, or the daemon stopped us: its pixels back, unrefreshed) */
		logm("sleepscreen: awake while drawing: not shown");
		if (was) memcpy(fb, was, sz);
		free(was), ui_close();
		return 3;
	}
	/* only what changed: Amazon showed our last frame (sleepscreen.c), so usually just the clock and the now line,
	 * inked without a flash. A flash when most of it changed (Amazon's cover or wallpaper under it) and at the hour's
	 * first frame (the ghosts of a night's quarter hours) */
	long diff = 0;
	for (size_t i = 0; was && i < sz; i++) diff += abs((int)fb[i] - (int)was[i]) > 24;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	int flash = !was || diff * 4 > (long)W * H || tm.tm_min < 15;
	if (diff || !was) update_all(WF_GC16, flash);
	logm("sleepscreen: %ld pixels changed: %s", diff, !diff && was ? "nothing to ink" : flash ? "flashed" : "inked in place");
	free(was);
	unsigned char *frame = malloc(sz);   /* (kept for Amazon: sleepscreen_save, after the ink) */
	if (frame) memcpy(frame, fb, sz);
	int w = W, h = H, st = stride;
	ui_close();   /* (waits for the ink) */
	if (frame && !force && (diff || !was)) sleepscreen_save(frame, w, h, st);   /* (nothing changed: Amazon showed this
										     * frame, so it's saved already) */
	free(frame);
	return 0;
}

/* Configure shared screens (src/: Agent, Reader, Audiobooks, Podcasts, Bitchat, SSH, keyboard) and header slots after
 * ui_init and before pushing the first screen. When SHOT is set (`rossini shot`), Wi-Fi is left untouched. */
static void setup_hooks(const Start *st, int shot) {
	prog_setup(st, shot);   /* (the program's own: the CyberSlate's Agent, players …; its Apps' place) */
	kb_jump_steps = 3;   /* (a jump that keeps moving for 3 reports is a quick swipe here, not a second finger) */
	ink_wait_estimated = 1;   /* (HWTCON's marker store overflows; waiting on markers stalls the loop for 5 s) */
	kb_trail_pace = 1;   /* (keep the swipe trail off updates still inking, or keys along a swipe flash black) */
	kb_swipe_dist = 45;   /* (0.6 key from where it landed, over another letter: detects swipes at any speed) */
	ssh_script = "/mnt/us/sshd/sshd.sh", ssh_keys_file = "/mnt/us/sshd/authorized_keys";
	ssh_dropbear = "/mnt/us/sshd/dropbearmulti";
	{   /* the name sshd/kmdns answers for while SSH is on: /mnt/us/sshd/name, else cyberslate-<last4-of-/proc/usid>, else cyberslate */
		static char nm[48];
		char raw[64] = "";
		int k = 0;
		FILE *f = fopen("/mnt/us/sshd/name", "r");
		if (f) { if (!fgets(raw, 41, f)) raw[0] = 0; fclose(f); }
		for (char *p = raw; *p; p++)
			if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-') nm[k++] = *p;
		if (!k && (f = fopen("/proc/usid", "r"))) {
			char id[64] = "", clean[64];
			int n = 0;
			if (fgets(id, sizeof(id), f)) {
				for (char *p = id; *p && n < 63; p++) {
					if (*p >= 'A' && *p <= 'Z') clean[n++] = (char)(*p + ('a' - 'A'));
					else if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) clean[n++] = *p;
				}
			}
			fclose(f);
			if (n >= 4) {
				clean[n] = 0;
				k = snprintf(nm, sizeof(nm) - 7, "cyberslate-%s", clean + n - 4);
			}
		}
		snprintf(nm + k, sizeof(nm) - (size_t)k, "%s.local", k ? "" : "cyberslate");
		ssh_name = nm;
	}
	ssh_wake_file = "/mnt/us/sshd/on-wake";   /* (sleepscreen.c starts SSH at a wake while it exists) */
	wifi_icon_setup();
	status_setup();   /* (the slot: the Wi-Fi arcs above the battery, every header, and its panel; after wifi_icon_setup) */
	prog_setup_late();   /* (the program's header rules (✕ or ‹), its root's Back, and what hangs off the slot) */
	panel_inverted = rb_panel_inverted;   /* (book covers and photos stay as they are in dark mode) */
	if (!shot && needs_net(st->app)) wifi_auto_on();   /* (the session's: on until we close, wifi.c; not for Apps: its sync turns it
						 on when due, or tapped) */
	wifi_changed = on_wifi_changed;
}
/* `rossini shot APP OUT.png [WAIT_MS]`: APP's first screen (start_parse: any app or deep link) drawn once
 * into the framebuffer and saved, with no window, no input and no refresh; the fb is put back, so on the Kindle the
 * panel never shows it. On the Mac (tools/build.sh --host, tools/shots.sh) this is how every screen is
 * looked at and compared before and after a change. WAIT_MS (3000): how long its background jobs get to finish. */
int (*prog_goto)(const char *name);
static int shot_main(int argc, char **argv) {
	Start st;
	char names[256];
	snprintf(names, sizeof(names), "%s", argc > 2 ? argv[2] : "");
	char *more = strchr(names, '+');   /* APP+NAME+NAME: prog_inner_screen's, pushed in turn (with the CYBERSLATE_…
		settings of tools/shots.sh's header: a book open in the Reader, a player's cards, …) */
	if (more) *more++ = 0;
	if (argc < 4 || !prog_start_parse(names, &st)) {
		fprintf(stderr, "usage: %s shot APP[+SCREEN…] OUT.png [WAIT_MS]   (APP: as `%s APP`, or a deep link)\n", prog_exe, prog_exe);
		return 2;
	}
	main_pid = getpid();
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600];
	snprintf(p, sizeof(p), "%s/logs/shot.txt", getenv("CYBERSLATE_HOME"));
	defenv("CYBERSLATE_LOG", p);
	defenv("CYBERSLATE_UI_MODE", "pause");
	setenv("CYBERSLATE_NO_INPUT", "1", 1), setenv("CYBERSLATE_NOWINDOW", "1", 1);
	setenv("CYBERSLATE_SHOT", "1", 1);   /* (the chit's Pay, Load and Receive show previews then: a shot moves no money) */
	snprintf(front_app, sizeof(front_app), "%s", st.app);
	ink_wait_estimated = 1;
	if (ui_init() < 0) return 1;
	setup_hooks(&st, 1);
	size_t sz = (size_t)stride * H;
	unsigned char *was = malloc(sz);   /* (what the panel shows: put back after) */
	if (was) memcpy(was, fb, sz);
	double wait = argc > 4 ? atof(argv[4]) : 3000;
	prog_start_push(&st);
	ui_run_jobs(wait);
	char *save = NULL;   /* (strtok_r: a screen's enter may use strtok itself, as the Agent's does) */
	for (char *n = more ? strtok_r(more, "+", &save) : NULL; n; n = strtok_r(NULL, "+", &save)) {
		Screen *in = prog_inner_screen(n);
		if (!in && prog_goto && prog_goto(n)) { ui_run_jobs(wait); continue; }
		if (!in) { fprintf(stderr, "cyberslate shot: no screen '%s'\n", n); ui_close(); return 2; }
		push(in);
		ui_run_jobs(wait);
	}
	ui_draw_now();
	if (st.light) status_open(), ui_draw_now();   /* (apps:status: the panel hangs from the slot the first draw placed) */
	int ok = stbi_write_png(argv[3], W, H, 1, fb, stride);
	if (was) memcpy(fb, was, sz);
	free(was);
	quit = 1;
	while (depth() > 1) pop();
	ui_close();
	return ok ? 0 : 1;
}

/* `rossini splash [SUBTITLE] [--fifo PATH] [--timeout S] [--line TEXT]... [--png FILE]`: full-screen e-ink boot
 * console drawn directly on /dev/fb0 with no X11 window (boot, stock reader switch, and swipe-up reclaim). */
static int splash_main(int argc, char **argv) {
	const char *sub = NULL, *png = NULL, *fifo_path = NULL;
	const char *lines[32];
	int nlines = 0, timeout_s = 45;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i];
		else if (!strcmp(argv[i], "--fifo") && i + 1 < argc) fifo_path = argv[++i];
		else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) timeout_s = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--line") && i + 1 < argc) {
			if (nlines < 32) lines[nlines++] = argv[++i];
		} else if (!sub) sub = argv[i];
	}
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600];
	snprintf(p, sizeof(p), "%s/logs/splash.txt", getenv("CYBERSLATE_HOME"));
	defenv("CYBERSLATE_LOG", p);
	setenv("CYBERSLATE_NO_INPUT", "1", 1), setenv("CYBERSLATE_NOWINDOW", "1", 1);
	cs_home = getenv("CYBERSLATE_HOME");
	ink_wait_estimated = 1;
	if (ui_init() < 0) return 1;
	int rc = startup_splash_run(sub, fifo_path, timeout_s, lines, nlines, png);
	ui_close();
	return rc;
}

int main(int argc, char **argv) {
	cyberslate_t0 = now_ms();
	ensure_runtime_dirs();
	prog_init();   /* (the program's settings of the shared files: every process, the watcher's too) */
	const char *app = argc > 1 ? argv[1] : "";
	defenv("CYBERSLATE_DIR", prog_dir);   /* (the program's folder, /mnt/us/cyberslate or /mnt/us/chit: every default below follows it) */
	if (!strchr(argv[0], '/') || !realpath(argv[0], self_exe))
		snprintf(self_exe, sizeof(self_exe), "%s/bin/%s", getenv("CYBERSLATE_DIR"), prog_exe);
	if (!strcmp(app, "pin") || !strcmp(app, "unpin")) return pin_main(argc, argv, !strcmp(app, "pin"));
	if (!strcmp(app, "watch")) {   /* (no window: the gesture watcher, watch.c, and the sleep screen's, sleepscreen.c) */
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		char lp[600];
		snprintf(lp, sizeof(lp), "%s/logs", cs_home);
		mkdir(lp, 0755);
		setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
		tzset();
		if (!(argc > 2 && !strcmp(argv[2], "--dry"))) sleepd_start(self_exe);
		snprintf(lp, sizeof(lp), "%s/logs/watch.txt", cs_home);
		defenv("CYBERSLATE_LOG", lp);
		uhid_allow();   /* (at boot: the Bluetooth keyboard's input device) */
		if (!(argc > 2 && !strcmp(argv[2], "--dry"))) battlog_start();   /* (the battery's log: a child, logs/battery.tsv) */
		return watch_main(argc, argv);
	}
	if (!strcmp(app, "shot")) return shot_main(argc, argv);
	if (!strcmp(app, "has")) {   /* `rossini has APP`: 0 if APP opens (launch.sh asks before it closes what's running) */
		Start st;
		return argc > 2 && prog_start_parse(argv[2], &st) ? 0 : 1;
	}
	/* offline tools and tests (keyboard word decoder benchmarks, tools/futo-swipes.py) */
	if (!strcmp(app, "dict-bench")) return dict_bench_main(argc, argv);
	if (!strcmp(app, "dict-eval")) return dict_eval_main(argc, argv);
	if (!strcmp(app, "sleepscreen")) return sleepscreen_render(argc, argv);
	if (!strcmp(app, "splash")) return splash_main(argc, argv);
	{   /* the program's own commands: children with no window (the CyberSlate's chat turns, syncs …; Bitchit's pages) */
		int rc;
		if (prog_command(app, argc, argv, &rc)) return rc;
	}
	Start st;
	if (!prog_start_parse(app, &st)) {
		char ids[700];
		rapp_list(ids, sizeof(ids));
		fprintf(stderr, "usage: %s %s\n  | has APP | watch [--dry] | sleepscreen [MODE] [--force | --png FILE] | splash [TEXT] [--png FILE] | pin|unpin FILE…"
				" | shot APP[+SCREEN…] OUT.png [WAIT_MS]%s\n", prog_exe, ids, prog_usage);
		return 2;
	}
	app = st.app;
	main_pid = getpid();
	live = mmap(NULL, sizeof(*live), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (live == MAP_FAILED) live = NULL;
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600], name[200];
	snprintf(p, sizeof(p), "%s/logs", getenv("CYBERSLATE_HOME"));
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/logs/%s.txt", getenv("CYBERSLATE_HOME"), app);
	defenv("CYBERSLATE_LOG", p);
	defenv("CYBERSLATE_UI_MODE", "pause");   /* (the toolkit's sleep holds stay off: powerd decides) */
	const char *dm = getenv("CYBERSLATE_DM");
	snprintf(name, sizeof(name), "L:A_N:application_PC:N_ID:com.kindlehacking.%s_O:U%s%s", app, dm && *dm ? "_DM:" : "",
		 dm && *dm ? dm : "");
	setenv("CYBERSLATE_WINDOW", name, 1);
	int use_evdev = !strcmp(env_or("CYBERSLATE_EVDEV", "0"), "1");
	if (use_evdev) setenv("CYBERSLATE_NOWINDOW", "1", 1);
#ifdef __linux__
	int children = 1;
	int evdev_child = use_evdev;
#else   /* the Mac (cyberslate-host APP): no window and none of the children below unless CYBERSLATE_EVDEV=1
	   drives the evdev reader from CYBERSLATE_TOUCH; otherwise touches come from CYBERSLATE_INPUT if set */
	int children = 0;
	int evdev_child = use_evdev && !getenv("CYBERSLATE_INPUT");
	setenv("CYBERSLATE_NOWINDOW", "1", 1);
	if (!getenv("CYBERSLATE_INPUT") && !evdev_child) setenv("CYBERSLATE_NO_INPUT", "1", 1);
#endif
	if (children || evdev_child) {
		snprintf(fifo, sizeof(fifo), "/tmp/cyberslate/input.%d", (int)main_pid);
		unlink(fifo);
		if (mkfifo(fifo, 0600) != 0) { perror("mkfifo"); return 1; }
		setenv("CYBERSLATE_INPUT", fifo, 1);
	}

	from_library = !strcmp(env_or("CYBERSLATE_LIBRARY", "0"), "1");
	snprintf(front_app, sizeof(front_app), "%s", app);
	if (ui_init() < 0) { if (fifo[0]) unlink(fifo); return 1; }
	startup_stay = startup_on();   /* (Start up: Apps stays through sleep; must run after ui_init sets cs_home,
					* otherwise startup.conf isn't found and Apps closes at sleep) */
	logm("%s start (pid %d, uptime %.2f s; ui in %.0f ms)%s", app, (int)main_pid, uptime_s(), now_ms() - cyberslate_t0,
	     from_library ? ", from the Library" : "");
	startup_entered();   /* (one of ours is up: our side, until it closes on purpose) */
	secrets_move_all();  /* (cfg.h: keys off the USB storage, /var/local/cyberslate) */
	int btd_unified = btd_active();
	if (children || (evdev_child && powerd_active())) power_pid = start(power_main);
	if (children || (evdev_child && (netd_active() || btd_unified)))
		radio_pid = start(radio_main), wifi_events = 1, bt_events = children || btd_unified;   /* (the radios' changes, told: no polling) */
	uhid_allow();
	hw_keyboard = hwkbd_present();   /* (the first screen laid out without the on-screen keyboard; its `kbd 1` agrees) */
	if (children) kbd_pid = start(kbd_main);
	/* When cyberslate-btd is active, radio_main multiplexes radio, headset, and AVRCP media events over one socket. */
	if (children && !btd_unified && prog_headphones) hp_pid = start(hp_main), hp_t0 = now_ms();
	if (children && !btd_unified && prog_watch_main) extra_pid = start(extra_main);
	setup_hooks(&st, 0);
	if (use_evdev) {
		ui_dark_direct_get = rb_dark_get;
		ui_dark_direct_set = rb_dark_set;
	}
	ui_on_frame = startup_note_frame;
	ui_on_input = startup_note_input;
	prog_start_push(&st);
	if (getenv("CYBERSLATE_LOCK")) {   /* (startup.c: a wake found our app gone; not passed on to our children) */
		unsetenv("CYBERSLATE_LOCK");
		if (lock_wanted()) push(&lock_screen), lock_woke(), logm("lock: started locked (a wake)");
	}
	logm("loaded %.0f ms after start", now_ms() - cyberslate_t0);
	if (from_library) wait_for_library();
	if (!use_evdev) x_show();   /* (then the input process: X's Expose for the showing isn't a `wake`) */
	if (evdev_child) input_pid = start(evdev_child_main);
	else if (children) input_pid = start(input_main);
	ui_loop();
	if (live && live->hung) logm("closed by the hang watch: not on purpose (Apps again at the wake)");
	else startup_leave();   /* (in Apps mode, Amazon's side until Apps opens again) */

	/* save: leave every screen, top first (the editor saves the note in its leave) */
	prog_closing();   /* (the CyberSlate: if Chat has an answer coming, Wi-Fi goes, its message back in the draft) */
	while (depth() > 1) pop();
	Screen *t = top();
	if (t && t->leave) t->leave();
	logm("%s exit %d", app, exit_code);
	prog_closed();    /* (the CyberSlate: a background download stopped, its .part kept: it goes on at the next open) */
	light_closing();  /* (light.c: a fade under way doesn't go on after us) */
	wifi_off_later();   /* (only if one of ours turned it on: wifi.c) */
	powerkey_take(0);   /* (the player gave it back as it closed; this is for any way out) */
	if (input_pid > 0) kill(input_pid, SIGTERM);
	if (power_pid > 0) kill(power_pid, SIGTERM);
	if (kbd_pid > 0) kill(kbd_pid, SIGTERM);
	if (pk_pid > 0) kill(pk_pid, SIGTERM);
	if (radio_pid > 0) kill(radio_pid, SIGTERM);
	if (hp_pid > 0) kill(hp_pid, SIGTERM);
	if (extra_pid > 0) kill(extra_pid, SIGTERM);
	ui_close();   /* the window goes with the X connection */
	if (fifo[0]) unlink(fifo);
	return exit_code;
}
