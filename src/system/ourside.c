/*
 * ourside.c — "Our side first" on the Kindle Basic 2024 (2026-11-11, the user: the Basic "is slowly becoming a
 * dedicated kindle"; plan and measurements in docs/proposal-stay-on-our-side.md). Apps › Settings › Start up, two
 * choices saved as KAPPS_HOME/config/startup.conf "start=apps|kindle" (Kindle when there's none: as before):
 *
 *   Kindle  as before 2026-11-11: the Kindle powers on into Amazon's UI, a swipe up opens Apps, and our app closes
 *           as the Kindle goes to sleep (main.c power_main), so it wakes to Amazon's side.
 *   Apps    the user's choices of 2026-11-11 (all four were the recommended ones):
 *           - power on → Apps (the watcher, `rossini watch`, a boot job since 2026-10-30: ourside_boot);
 *           - sleep doesn't close our app; the wake shows it where it was (X puts our window back on top and its
 *             Expose redraws it: tested 2026-11-11 through a 178 s RAM suspend and on a Read Along page);
 *           - Wi-Fi off once it's really going to sleep (Bluetooth with it: airplane mode): at powerd's first
 *             readyToSuspend or 100 s after the tap (a tap undone in time cuts nothing); at the wake Wi-Fi, Bluetooth and SSH as
 *             they were (main.c on_power; SSH: sshd.sh's kssh.resume, sleepscreen.c). (2026-11-11 11:16–11:40 Wi-Fi
 *             stayed off at a wake; the user: "it should return to its previous state - same with ssh and bluetooth".)
 *           - "Kindle" (Return to Kindle, or anything else that closes our app on purpose) stays on Amazon's side
 *             until the swipe up opens Apps again (the marker KINDLE_SIDE, RAM: a restart is our side again).
 *           Amazon's Java framework keeps running (the user asked for it frozen; NOT DONE: powerd asks its
 *           com.lab126.kaf frameworkStarted at every press of the power button, and with Java frozen it says
 *           "Splash screen is on. Ignoring power button": NOTES 2026-11-11. The user: leave it running, measure).
 *
 * The way back (AGENTS.md): Amazon's UI is always running under our window, so a crash shows it, and nothing of
 * Amazon's is stopped or paused. Our app gone without meaning to (no KINDLE_SIDE) is opened again at the next wake.
 */
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "rossini.h"
#include "shell.h"

/* (RAM) the program's markers, /tmp/rossini-… or /tmp/chit-… (prog_exe: its launch.sh's names) */
static const char *tmp_file(char *b, size_t n, const char *what) { snprintf(b, n, "/tmp/%s-%s", prog_exe, what); return b; }
static char ks_[64], bt_[64], ap_[64];
#define KINDLE_SIDE tmp_file(ks_, sizeof(ks_), "kindle-side")   /* closed on purpose: Amazon's side until Apps opens again */
#define BOOTED tmp_file(bt_, sizeof(bt_), "booted")             /* the watcher has run since this boot */
#define APP_PID tmp_file(ap_, sizeof(ap_), "app.pid")
static char bw_[64];
#define BOOT_WAIT tmp_file(bw_, sizeof(bw_), "boot-wait")   /* ourside_boot still waiting for Home (its mtime: since when) */

int ourside_always;   /* (rossini.h) Bitchit: 1 */
int ourside_stay;   /* this app process: Apps mode (read at start, and when Start up changes it) */

static void conf_path(char *p, size_t n) { snprintf(p, n, "%s/config/startup.conf", kapps_home); }
int ourside_on(void) {
	if (ourside_always) return 1;   /* (Bitchit always stays through sleep: no way back to Amazon's side from it, 2026-11-12) */
	char p[600], v[16];
	conf_path(p, sizeof(p));
	return cfg_get(p, "start", v, sizeof(v)) && !strcmp(v, "apps");
}

static int app_alive(void) {   /* one of our windowed apps is up (launch.sh's pid file) */
	char b[32] = "";
	if (read_file(APP_PID, b, sizeof(b)) <= 0) return 0;
	int p = atoi(b);
	return p > 0 && kill(p, 0) == 0;
}

/* the app closes on purpose (Return to Kindle, the swipe up over Apps, Read in Kindle, SIGTERM): in Apps mode
 * Amazon's side stays until Apps opens again */
void ourside_leave(void) {
	if (ourside_stay) close(open(KINDLE_SIDE, O_WRONLY | O_CREAT, 0644));
}
void ourside_entered(void) { unlink(KINDLE_SIDE); }   /* (one of our windowed apps opened: our side again) */

static void set_mode(int apps) {
	char p[600];
	snprintf(p, sizeof(p), "%s/config", kapps_home);
	mkdir(p, 0755);
	conf_path(p, sizeof(p));
	cfg_set(p, "start", apps ? "apps" : "kindle");
	ourside_stay = apps;
	logm("ourside: start up %s", apps ? "Apps" : "Kindle");
}

/* ---- the watcher's side (`rossini watch`: watch.c, sleepscreen.c) ------------------------------------------------ */
/* DELAY_S later, if still awake and still none of ours up and not on Amazon's side on purpose (at a wake, Amazon's own
 * repaint landed over a window opened at once, and the cover rule closed it 5 s later: 2026-11-11 09:51:45) */
static void launch_apps(const char *why, int delay_s, int locked) {   /* LOCKED: it starts on the lock screen */
	logm("ourside: %s: opening Apps%s%s", why, delay_s ? " in a moment" : "", locked ? ", locked" : "");
	if (fork() == 0) {
		setsid();
		if (locked) setenv("ROSSINI_LOCK", "1", 1);
		if (delay_s) {
			sleep((unsigned)delay_s);
			char st[32] = "";
			lipc_get_str("com.lab126.powerd", "state", st, sizeof(st));
			if (strcmp(st, "active") || app_alive() || access(KINDLE_SIDE, F_OK) == 0) _exit(0);
		}
		unsetenv("KAPPS_LOG");
		char l[600];
		snprintf(l, sizeof(l), "%s/launch.sh", env_or("KAPPS_DIR", "/mnt/us/rossini"));
		execl("/bin/sh", "sh", l, "apps", "checked", (char *)NULL);
		_exit(127);
	}
}
/* the watcher starts: the first time since this boot (BOOTED, RAM) and in Apps mode, Apps once Amazon's Home is up
 * (appmgrd's activeApp is KPPMainApp; ≤ 180 s), in a child so the watcher goes on */
void ourside_boot(void) {
	if (access(BOOTED, F_OK) == 0) return;   /* (a respawned watcher: not a boot) */
	close(open(BOOTED, O_WRONLY | O_CREAT, 0644));
	if (!ourside_on()) return;
	if (fork() != 0) return;
	close(open(BOOT_WAIT, O_WRONLY | O_CREAT | O_TRUNC, 0644));
	char a[128] = "";
	double t = now_ms();
	while (now_ms() - t < 180000) {
		lipc_get_str("com.lab126.appmgrd", "activeApp", a, sizeof(a));
		if (!strncmp(a, "com.lab126.KPPMainApp", 21)) break;
		sleep(1);
	}
	sleep(2);   /* (Home's first paint) */
	if (!app_alive() && access(KINDLE_SIDE, F_OK) != 0) {
		char why[64];
		snprintf(why, sizeof(why), "power-on (Home after %.0f s)", (now_ms() - t) / 1000);
		launch_apps(why, 0, 0);   /* (power-on: not locked, it takes a long hold) */
	}
	unlink(BOOT_WAIT);
	_exit(0);
}
/* the wake (sleepscreen.c, outOfScreenSaver): in Apps mode, if our app is gone without meaning to, open Apps */
void ourside_wake(void) {
	if (!ourside_on() || app_alive() || access(KINDLE_SIDE, F_OK) == 0) return;
	struct stat st;   /* (2026-11-13: a wake 108 s after a forced restart, before Amazon's Home was up, opened Apps locked; X
		never put our window on top, and no touch reached the lock. Power-on is ourside_boot's: it waits for Home) */
	if (stat(BOOT_WAIT, &st) == 0 && time(NULL) - st.st_mtime < 200) { logm("wake: Home not up since the power-on yet: Apps opens with it"); return; }
	launch_apps("wake, no app of ours up", 3, lock_wanted());
}

/* ---- Apps › Utilities › Start up --------------------------------------------------------------------------------- */
void icon_startup(double cx, double cy, double s, int g) {   /* the power symbol */
	arc(cx, cy + s * 0.04, s * 0.27, s * 0.075, -60, 240, g);
	line(cx, cy - s * 0.34, cx, cy + s * 0.02, s * 0.075, g);
}
static const struct { const char *name, *what; } MODES[] = {
	{"Kindle", "Turns on into Amazon's Kindle. A swipe up opens Apps; they close when it sleeps."},
	{"Apps", "Turns on into Apps and stays: it wakes where you left off. The Kindle tile goes to Amazon's side until "
		 "you swipe up."},
};
enum { HOT_MODE0 = 10 };
#define CARD_Y (HEADER_H + 96)
#define CARD_H 190.0
static void su_draw(void) {
	clear_screen(WHITE);
	header("Start up", NULL, 0);
	text_box(SANS, 10.5, MARGIN, HEADER_H + 20, DW - 2 * MARGIN, 56, LEFT, DARK, "What the Kindle turns on into");
	int cur = ourside_on();
	for (int i = 0; i < 2; i++) {
		double y = CARD_Y + i * (CARD_H + 20), x = MARGIN, w = DW - 2 * MARGIN;
		int on = cur == i;
		round_frame(x, y, w, CARD_H, 20, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 46, y + 48, 16, 3, BLACK);
		if (on) disc(x + 46, y + 48, 9, BLACK);
		text_box(SEMI, 13, x + 84, y + 18, w - 110, 60, LEFT, BLACK, MODES[i].name);
		text_wrap(SANS, 9.5, x + 84, y + 76, w - 110, 4, 0, LEFT, DARK, MODES[i].what);
		hot(HOT_MODE0 + i, x, y, w, CARD_H, 20);
	}
	text_wrap(SANS, 9.5, MARGIN, CARD_Y + 2 * (CARD_H + 20) + 20, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
		  "What a wake asks for (none, a slide or a pattern): Settings › Unlock.");
	text_wrap(SANS, 9.5, MARGIN, DH - 160, DW - 2 * MARGIN, 3, 0, CENTRE, GRAY,
		  "Takes effect at the next power-on; sleep and the Kindle tile follow it at once.");
}
static void su_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot >= HOT_MODE0 && e->hot < HOT_MODE0 + 2) set_mode(e->hot - HOT_MODE0), redraw(RD_FAST);
}
Screen startup_screen = {.name = "startup", .draw = su_draw, .event = su_event};
