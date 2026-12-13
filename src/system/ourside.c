/*
 * ourside.c — Startup modes and boot-once failsafe on the Kindle Basic 2024.
 * Apps › Settings › Start up saves KAPPS_HOME/config/startup.conf as "start=kindle|apps|only" (default: kindle):
 *
 *   Kindle           The Kindle powers on into Amazon's UI; a swipe up opens Apps, and our app closes on sleep
 *                    (shell.c power_main), waking back to Amazon's side.
 *   Apps             - Power on opens Apps over Amazon's UI via the watcher's boot hook (`rossini watch`, ourside_boot).
 *                    - Sleep keeps our app alive; on wake, X puts our window back on top and Expose redraws it.
 *                    - Wi-Fi and Bluetooth turn off once sleep commits (~100 s or readyToSuspend) and return on wake.
 *                    - Closing our app on purpose (Settings › Kindle, etc.) leaves KINDLE_SIDE in RAM so Amazon's side
 *                      stays up until Apps is opened again.
 *   CyberSlate only  - Installs /etc/upstart/rossini-ourside.conf (`ourside.sh on`) to hold back lab126_gui and
 *                      framework at boot, launching rossini-kaf + watcher + Apps + heartbeat guard directly.
 *                    - Boot-once failsafe: `ourside.sh boot` writes /var/local/rossini/boot-arming (+ sync) before
 *                      holding back Amazon; `rossini` unlinks it only after presenting a live frame AND handling the
 *                      first real user touch, key, or power-button press. A 40 s power-hold reboot before then
 *                      recovers straight into untouched stock Kindle UI.
 *                    - Settings › Kindle starts Amazon's UI on demand; returning to CyberSlate stops lab126_gui and
 *                      framework cleanly again (`ourside.sh reclaim`) to reclaim RAM immediately.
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

/* (RAM) runtime markers, /tmp/rossini-… or /tmp/chit-… (prog_exe: its launch.sh's names) */
static const char *tmp_file(char *b, size_t n, const char *what) { snprintf(b, n, "/tmp/%s-%s", prog_exe, what); return b; }
static char ks_[64], bt_[64], ap_[64], bw_[64];
#define KINDLE_SIDE env_or("ROSSINI_KINDLE_SIDE", tmp_file(ks_, sizeof(ks_), "kindle-side"))
#define BOOTED tmp_file(bt_, sizeof(bt_), "booted")             /* the watcher has run since this boot */
#define APP_PID env_or("ROSSINI_APP_PID", tmp_file(ap_, sizeof(ap_), "app.pid"))
#define BOOT_WAIT tmp_file(bw_, sizeof(bw_), "boot-wait")       /* ourside_boot still waiting for Home */

enum { SU_KINDLE = 0, SU_APPS = 1, SU_ONLY = 2 };

int ourside_stay;   /* this app process: Apps or CyberSlate-only mode (read at start, and when Start up changes it) */
static int kindle_opening;   /* Settings › Kindle was tapped: intentional handoff to Amazon's UI */

static const char *arming_path(void) { return env_or("ROSSINI_BOOT_ARMING", "/var/local/rossini/boot-arming"); }
static const char *armed_path(void) { return env_or("ROSSINI_OURSIDE_ARMED", "/tmp/rossini-ourside-armed"); }
static const char *chosen_path(void) { return env_or("ROSSINI_KINDLE_CHOSEN", "/tmp/rossini-kindle-chosen"); }
static const char *heartbeat_path(void) { return env_or("ROSSINI_HEARTBEAT", "/tmp/rossini-heartbeat"); }
static void upstart_job_path(char *p, size_t n) {
	snprintf(p, n, "%s/rossini-ourside.conf", env_or("ROSSINI_UPSTART_DIR", "/etc/upstart"));
}
static void ourside_script(char *p, size_t n) {
	const char *ov = getenv("ROSSINI_OURSIDE_SH");
	if (ov && *ov) snprintf(p, n, "%s", ov);
	else snprintf(p, n, "%s/ourside.sh", env_or("KAPPS_DIR", "/mnt/us/rossini"));
}

static void conf_path(char *p, size_t n) { snprintf(p, n, "%s/config/startup.conf", kapps_home); }
static int startup_mode(void) {
	char p[600], v[24];
	conf_path(p, sizeof(p));
	if (!cfg_get(p, "start", v, sizeof(v))) return SU_KINDLE;
	if (!strcmp(v, "only")) return SU_ONLY;
	if (!strcmp(v, "apps")) return SU_APPS;
	return SU_KINDLE;
}
int ourside_on(void) { return startup_mode() != SU_KINDLE; }
int ourside_only_on(void) { return startup_mode() == SU_ONLY; }
int ourside_only_active(void) {
	return access(armed_path(), F_OK) == 0 && access(chosen_path(), F_OK) != 0;
}

static int app_alive(void) {   /* one of our windowed apps is up (launch.sh's pid file) */
	char b[32] = "";
	if (read_file(APP_PID, b, sizeof(b)) <= 0) return 0;
	int p = atoi(b);
	return p > 0 && kill(p, 0) == 0;
}

/* ---- boot-once failsafe & runtime heartbeat ---------------------------------------------------------------------- */
static int arm_drawn, arm_input, arm_cleared;
static void arm_maybe_clear(void) {
	if (arm_cleared || !arm_drawn || !arm_input) return;
	const char *p = arming_path();
	if (access(p, F_OK) == 0) {
		if (unlink(p) == 0) {
			/* sync parent directory so the unlink survives a hard power-button reset */
			char dir[512];
			snprintf(dir, sizeof(dir), "%s", p);
			char *sl = strrchr(dir, '/');
			if (sl && sl > dir) {
				*sl = 0;
				int dfd = open(dir, O_RDONLY);
				if (dfd >= 0) { fsync(dfd); close(dfd); }
			}
			logm("ourside: boot confirmed (frame + user input): cleared %s", p);
		}
	}
	arm_cleared = 1;
}
void ourside_note_frame(void) { if (!arm_drawn) arm_drawn = 1, arm_maybe_clear(); }
void ourside_note_input(void) { if (!arm_input) arm_input = 1, arm_maybe_clear(); }

void ourside_heartbeat(unsigned beat) {
	static double last_ms;
	const char *ev = getenv("ROSSINI_HEARTBEAT_S");
	double iv = ev && *ev ? atof(ev) * 1000.0 : 10000.0;
	if (iv < 500.0) iv = 500.0;
	double t = now_ms();
	if (last_ms > 0 && t - last_ms < iv) return;
	last_ms = t;
	char b[48];
	snprintf(b, sizeof(b), "%d %u\n", (int)getpid(), beat);
	write_file(heartbeat_path(), b);
}

/* ---- lifecycle: leave, enter, open Kindle on demand -------------------------------------------------------------- */
/* Closing on purpose: in Apps mode (Amazon's UI underneath), write KINDLE_SIDE so Amazon stays until Apps opens again.
 * In CyberSlate-only mode (lab126_gui stopped), only write KINDLE_SIDE when Settings › Kindle was explicitly chosen so
 * an unexpected exit is relaunched by the guard instead of stranding the screen blank. */
void ourside_leave(void) {
	if (ourside_stay && (!ourside_only_active() || kindle_opening))
		close(open(KINDLE_SIDE, O_WRONLY | O_CREAT, 0644));
}

void ourside_entered(void) {
	unlink(KINDLE_SIDE);
	if (ourside_only_on() && access(chosen_path(), F_OK) == 0) {
		unlink(chosen_path());
		char sh[600], cmd[700];
		ourside_script(sh, sizeof(sh));
		snprintf(cmd, sizeof(cmd), "sh '%s' reclaim", sh);
		logm("ourside: returned from Kindle in CyberSlate-only mode: stopping Amazon UI");
		run_bg(cmd);
	}
}

void ourside_open_kindle(void) {
	kindle_opening = 1;
	logm("apps: return to Kindle");
	if (ourside_only_active()) {
		char sh[600], cmd[700];
		ourside_script(sh, sizeof(sh));
		snprintf(cmd, sizeof(cmd), "sh '%s' kindle", sh);
		after_exit(cmd);
		return;
	}
	quit = 1;
}

static void save_mode(int mode) {
	static const char *const VALS[] = {"kindle", "apps", "only"};
	static const char *const NAMES[] = {"Kindle", "Apps", "CyberSlate only"};
	char p[600];
	snprintf(p, sizeof(p), "%s/config", kapps_home);
	mkdir(p, 0755);
	conf_path(p, sizeof(p));
	cfg_set(p, "start", VALS[mode]);
	ourside_stay = mode != SU_KINDLE;
	logm("ourside: start up %s", NAMES[mode]);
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
			if (powerd_active()) powerd_state(st, sizeof(st));
			else lipc_get_str("com.lab126.powerd", "state", st, sizeof(st));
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
	if (access(armed_path(), F_OK) == 0) {
		logm("ourside: CyberSlate-only boot already launching Apps");
		return;
	}
	char kf[600];
	snprintf(kf, sizeof(kf), "%s/KINDLE", env_or("KAPPS_DIR", "/mnt/us/rossini"));
	if (access("/tmp/rossini-boot-fallback", F_OK) == 0 || access(kf, F_OK) == 0) {
		logm("ourside: fallback/KINDLE escape active: staying on Amazon's side");
		return;
	}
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
/* the wake (sleepscreen.c, outOfScreenSaver): in Apps / CyberSlate-only mode, if our app is gone unexpectedly, open Apps */
void ourside_wake(void) {
	if (!ourside_on() || app_alive() || access(KINDLE_SIDE, F_OK) == 0 || access(chosen_path(), F_OK) == 0) return;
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
	{"Apps", "Turns on into Apps over Amazon's UI and wakes where you left off. Settings › Kindle opens Amazon's side."},
	{"CyberSlate only", "Boots straight into CyberSlate without Amazon's UI or Java. Hold power 40 s if stuck to recover stock Kindle."},
};
enum { HOT_MODE0 = 10 };
#define CARD_Y (HEADER_H + 64)
#define CARD_H 186.0
#define CARD_GAP 16.0

static int su_busy, su_pending;
static char su_err[140];

static void su_done(int status, const char *out, void *ctx) {
	(void)ctx;
	int want = su_pending;
	su_busy = 0;
	if (status == 0) {
		su_err[0] = 0;
		save_mode(want);
	} else {
		logm("ourside: boot hook change to mode %d failed (rc=%d): %s", want, status, out ? out : "");
		snprintf(su_err, sizeof(su_err), want == SU_ONLY ? "Couldn't enable CyberSlate-only boot (see logs/ourside.txt)."
								 : "Couldn't remove boot hook (see logs/ourside.txt).");
	}
	redraw(RD_FAST);
}

static void su_pick(int mode) {
	if (su_busy) return;
	int cur = startup_mode();
	su_err[0] = 0;
	/* Mac preview without ROSSINI_OURSIDE_SH: update config directly without running mntroot/initctl */
	const char *custom_sh = getenv("ROSSINI_OURSIDE_SH");
	if (!custom_sh && getenv("KAPPS_PREVIEW")) {
		save_mode(mode);
		redraw(RD_FAST);
		return;
	}
	char job[600], sh[600], cmd[700];
	upstart_job_path(job, sizeof(job));
	ourside_script(sh, sizeof(sh));
	int installed = access(job, F_OK) == 0;
	if (mode == SU_ONLY && !installed) {
		su_busy = 1, su_pending = mode;
		snprintf(cmd, sizeof(cmd), "sh '%s' on", sh);
		spawn(cmd, su_done, NULL);
		redraw(RD_FAST);
		return;
	}
	if (mode != SU_ONLY && (installed || cur == SU_ONLY)) {
		su_busy = 1, su_pending = mode;
		snprintf(cmd, sizeof(cmd), "sh '%s' off", sh);
		spawn(cmd, su_done, NULL);
		redraw(RD_FAST);
		return;
	}
	save_mode(mode);
	redraw(RD_FAST);
}

static void su_draw(void) {
	clear_screen(WHITE);
	header("Start up", NULL, 0);
	text_box(SANS, 10.5, MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 44, LEFT, DARK, "What the Kindle turns on into");
	int cur = su_busy ? su_pending : startup_mode();
	for (int i = 0; i < 3; i++) {
		double y = CARD_Y + i * (CARD_H + CARD_GAP), x = MARGIN, w = DW - 2 * MARGIN;
		int on = cur == i;
		round_frame(x, y, w, CARD_H, 20, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 46, y + 46, 16, 3, BLACK);
		if (on) disc(x + 46, y + 46, 9, BLACK);
		text_box(SEMI, 13, x + 84, y + 16, w - 110, 56, LEFT, BLACK, MODES[i].name);
		text_wrap(SANS, 9.5, x + 84, y + 70, w - 110, 4, 0, LEFT, DARK, MODES[i].what);
		hot(HOT_MODE0 + i, x, y, w, CARD_H, 20);
	}
	double ny = CARD_Y + 3 * (CARD_H + CARD_GAP) + 8;
	if (su_busy) {
		text_wrap(SEMI, 9.5, MARGIN, ny, DW - 2 * MARGIN, 2, 0, LEFT, DARK, "Updating boot configuration…");
	} else if (su_err[0]) {
		text_wrap(SEMI, 9.5, MARGIN, ny, DW - 2 * MARGIN, 3, 0, LEFT, BLACK, su_err);
	} else {
		text_wrap(SANS, 9.5, MARGIN, ny, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
			  lock_pin ? "What a wake asks for (none, a slide, a pattern or a PIN): Settings › Unlock."
				   : "What a wake asks for (none, a slide or a pattern): Settings › Unlock.");
	}
	text_wrap(SANS, 9.5, MARGIN, DH - 120, DW - 2 * MARGIN, 3, 0, CENTRE, GRAY,
		  "Takes effect at the next power-on. Open Amazon's UI anytime from Settings › Kindle.");
}
static void su_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot >= HOT_MODE0 && e->hot < HOT_MODE0 + 3) su_pick(e->hot - HOT_MODE0);
}
Screen startup_screen = {.name = "startup", .draw = su_draw, .event = su_event};
