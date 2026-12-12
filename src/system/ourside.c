/*
 * ourside.c — "Our side first" on the Kindle Basic 2024. Apps › Settings › Start up saves
 * KAPPS_HOME/config/startup.conf as "start=apps|kindle" (default: kindle):
 *
 *   Kindle  The Kindle powers on into Amazon's UI, a swipe up opens Apps, and our app closes on sleep
 *           (main.c power_main), waking back to Amazon's side.
 *   Apps    - Power on opens Apps via the watcher's boot hook (`rossini watch`, ourside_boot).
 *           - Sleep keeps our app alive; on wake, X puts our window back on top and Expose redraws it (survives RAM
 *             suspend).
 *           - Wi-Fi and Bluetooth turn off (airplane mode) once sleep commits (powerd's first readyToSuspend or 100 s
 *             after the button press, so a quick re-wake cuts nothing); on wake, Wi-Fi, Bluetooth and SSH return to
 *             their pre-sleep state (main.c on_power; SSH via sshd.sh's kssh.resume, sleepscreen.c).
 *           - Closing our app on purpose (Return to Kindle, swipe up over Apps, etc.) leaves KINDLE_SIDE in RAM so
 *             Amazon's side stays up until Apps is opened again (a reboot clears it).
 *           - Amazon's Java framework stays running: powerd queries com.lab126.kaf frameworkStarted on every power
 *             button press, and if Java is frozen powerd logs "Splash screen is on. Ignoring power button".
 *
 * Amazon's UI stays running under our window at all times, so a crash falls back to it. If our app exits unexpectedly
 * (no KINDLE_SIDE), the watcher reopens Apps on the next wake.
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
	if (ourside_always) return 1;   /* Bitchit always stays through sleep: no way back to Amazon's side from it */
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
/* Launch Apps after DELAY_S if still awake, none of ours is running, and KINDLE_SIDE is absent (opening immediately on
 * wake lets Amazon's repaint land over our window and trigger the cover rule 5 s later). */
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
	struct stat st;   /* While ourside_boot is still waiting for Amazon's Home after boot, don't launch on wake: opening
		Apps before Home is up leaves X failing to raise our window so touches never reach the lock screen. */
	if (stat(BOOT_WAIT, &st) == 0 && time(NULL) - st.st_mtime < 200) { logm("wake: Home not up since the power-on yet: Apps opens with it"); return; }
	launch_apps("wake, no app of ours up", 3, lock_wanted());
}

/* ---- Apps › Settings › Start up ---------------------------------------------------------------------------------- */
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
		  lock_pin ? "What a wake asks for (none, a slide, a pattern or a PIN): Settings › Unlock."
			   : "What a wake asks for (none, a slide or a pattern): Settings › Unlock.");
	text_wrap(SANS, 9.5, MARGIN, DH - 160, DW - 2 * MARGIN, 3, 0, CENTRE, GRAY,
		  "Takes effect at the next power-on; sleep and the Kindle tile follow it at once.");
}
static void su_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot >= HOT_MODE0 && e->hot < HOT_MODE0 + 2) set_mode(e->hot - HOT_MODE0), redraw(RD_FAST);
}
Screen startup_screen = {.name = "startup", .draw = su_draw, .event = su_event};
