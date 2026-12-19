/*
 * startup.c — Startup modes and boot-once failsafe on the Kindle Basic 2024.
 * Apps › Settings › Start up saves CYBERSLATE_HOME/config/startup.conf as "start=kindle|apps|only" (default: kindle):
 *
 *   Kindle           The Kindle powers on into Amazon's UI; a swipe up opens Apps, and our app closes on sleep
 *                    (shell.c power_main), waking back to Amazon's side.
 *   Apps             - Power on opens Apps over Amazon's UI via the watcher's boot hook (`rossini watch`, startup_boot).
 *                    - Sleep keeps our app alive; on wake, X puts our window back on top and Expose redraws it.
 *                    - Wi-Fi and Bluetooth turn off once sleep commits (~100 s or readyToSuspend) and return on wake.
 *                    - Closing our app on purpose (Settings › Kindle, etc.) leaves KINDLE_SIDE in RAM so Amazon's side
 *                      stays up until Apps is opened again.
 *   CyberSlate only  - Installs /etc/upstart/cyberslate-startup.conf (`startup.sh on`) to hold back lab126_gui and
 *                      framework at boot, launching cyberslate-kaf + watcher + Apps + heartbeat guard directly.
 *                    - Boot-once failsafe: `startup.sh boot` writes /var/local/cyberslate/boot-arming (+ sync) before
 *                      holding back Amazon; `rossini` unlinks it only after presenting a live frame AND handling the
 *                      first real user touch, key, or power-button press. A 40 s power-hold reboot before then
 *                      recovers straight into untouched stock Kindle UI.
 *                    - Settings › Kindle starts Amazon's UI on demand; returning to CyberSlate stops lab126_gui and
 *                      framework cleanly again (`startup.sh reclaim`) to reclaim RAM immediately.
 */
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "cyberslate.h"
#include "shell.h"

/* (RAM) runtime markers, run_dir()/… */
#define KINDLE_SIDE env_or("CYBERSLATE_KINDLE_SIDE", run_path("kindle-side"))
#define BOOTED run_path("booted")                               /* the watcher has run since this boot */
#define APP_PID env_or("CYBERSLATE_APP_PID", run_path("app.pid"))
#define BOOT_WAIT run_path("boot-wait")                         /* startup_boot still waiting for Home */

enum { SU_KINDLE = 0, SU_APPS = 1, SU_ONLY = 2 };

int startup_stay;   /* this app process: Apps or CyberSlate-only mode (read at start, and when Start up changes it) */
static int kindle_opening;   /* Settings › Kindle was tapped: intentional handoff to Amazon's UI */

static const char *arming_path(void) { return env_or("CYBERSLATE_BOOT_ARMING", "/var/local/cyberslate/boot-arming"); }
static const char *armed_path(void) { return env_or("CYBERSLATE_STARTUP_ARMED", run_path("startup-armed")); }
static const char *chosen_path(void) { return env_or("CYBERSLATE_KINDLE_CHOSEN", run_path("kindle-chosen")); }
static const char *heartbeat_path(void) { return env_or("CYBERSLATE_HEARTBEAT", run_path("heartbeat")); }
static void upstart_job_path(char *p, size_t n) {
	snprintf(p, n, "%s/cyberslate-startup.conf", env_or("CYBERSLATE_UPSTART_DIR", "/etc/upstart"));
}
int startup_is_kobo(void) {
	static int k = -1;
	if (k < 0) {
		const char *ov = getenv("CYBERSLATE_STOCK_UI");
		if (ov && *ov) k = !strcmp(ov, "kobo");
		else k = access("/usr/local/Kobo/nickel", X_OK) == 0;
	}
	return k;
}
static int kobo_hook_installed(void) {
	char buf[4096];
	FILE *f = fopen("/etc/init.d/rcS", "r");
	if (!f) return 0;
	int found = 0;
	while (fgets(buf, sizeof(buf), f))
		if (strstr(buf, "cyberslate-kobo-hook")) { found = 1; break; }
	fclose(f);
	return found;
}
static void startup_script(char *p, size_t n) {
	const char *ov = getenv("CYBERSLATE_STARTUP_SH");
	if (ov && *ov) snprintf(p, n, "%s", ov);
	else if (startup_is_kobo()) snprintf(p, n, "%s/kobo-startup.sh", env_or("CYBERSLATE_DIR", "/opt/cyberslate"));
	else snprintf(p, n, "%s/startup.sh", env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate"));
}

static void conf_path(char *p, size_t n) { snprintf(p, n, "%s/config/startup.conf", cs_home); }
static int startup_mode(void) {
	char p[600], v[24];
	conf_path(p, sizeof(p));
	if (!cfg_get(p, "start", v, sizeof(v))) return SU_KINDLE;
	if (!strcmp(v, "only")) return SU_ONLY;
	if (!strcmp(v, "apps")) return SU_APPS;
	return SU_KINDLE;
}
int startup_on(void) { return startup_mode() != SU_KINDLE; }
int startup_only_on(void) { return startup_mode() == SU_ONLY; }
int startup_only_active(void) {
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
			logm("startup: boot confirmed (frame + user input): cleared %s", p);
		}
	}
	arm_cleared = 1;
}
void startup_note_frame(void) { if (!arm_drawn) arm_drawn = 1, arm_maybe_clear(); }
void startup_note_input(void) { if (!arm_input) arm_input = 1, arm_maybe_clear(); }

void startup_heartbeat(unsigned beat) {
	static double last_ms;
	const char *ev = getenv("CYBERSLATE_HEARTBEAT_S");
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
void startup_leave(void) {
	if (startup_stay && (!startup_only_active() || kindle_opening))
		close(open(KINDLE_SIDE, O_WRONLY | O_CREAT, 0644));
}

void startup_entered(void) {
	unlink(KINDLE_SIDE);
	if (startup_only_on() && access(chosen_path(), F_OK) == 0) {
		unlink(chosen_path());
		char sh[600], cmd[700];
		startup_script(sh, sizeof(sh));
		snprintf(cmd, sizeof(cmd), "sh '%s' reclaim", sh);
		logm("startup: returned from Kindle in CyberSlate-only mode: stopping Amazon UI");
		run_bg(cmd);
	}
}

void startup_open_kindle(void) {
	int kobo = startup_is_kobo();
	kindle_opening = 1;
	logm("apps: return to %s", kobo ? "Kobo" : "Kindle");
	if (startup_only_active() || kobo) {
		char sh[600], cmd[700];
		startup_script(sh, sizeof(sh));
		snprintf(cmd, sizeof(cmd), "sh '%s' %s", sh, kobo ? "kobo" : "kindle");
		after_exit(cmd);
		return;
	}
	quit = 1;
}

void startup_power(int off) {
	char sh[600], cmd[700];
	startup_script(sh, sizeof(sh));
	if (access(sh, R_OK) == 0) snprintf(cmd, sizeof(cmd), "sh '%s' %s", sh, off ? "poweroff" : "reboot");
	else snprintf(cmd, sizeof(cmd), "sync; %s", off ? "poweroff" : "reboot");
	after_exit(cmd);
}

static void save_mode(int mode) {
	static const char *const VALS[] = {"kindle", "apps", "only"};
	static const char *const NAMES[] = {"Kindle", "Apps", "CyberSlate only"};
	char p[600];
	snprintf(p, sizeof(p), "%s/config", cs_home);
	mkdir(p, 0755);
	conf_path(p, sizeof(p));
	cfg_set(p, "start", VALS[mode]);
	startup_stay = mode != SU_KINDLE;
	logm("startup: start up %s", NAMES[mode]);
}

/* ---- the watcher's side (`rossini watch`: watch.c, sleepscreen.c) ------------------------------------------------ */
/* Launch Apps after DELAY_S if still awake, none of ours is running, and KINDLE_SIDE is absent (opening immediately on
 * wake lets Amazon's repaint land over our window and trigger the cover rule 5 s later). */
static void launch_apps(const char *why, int delay_s, int locked) {   /* LOCKED: it starts on the lock screen */
	logm("startup: %s: opening Apps%s%s", why, delay_s ? " in a moment" : "", locked ? ", locked" : "");
	if (fork() == 0) {
		setsid();
		if (locked) setenv("CYBERSLATE_LOCK", "1", 1);
		if (delay_s) {
			sleep((unsigned)delay_s);
			char st[32] = "";
			if (powerd_active()) powerd_state(st, sizeof(st));
			else lipc_get_str("com.lab126.powerd", "state", st, sizeof(st));
			if (strcmp(st, "active") || app_alive() || access(KINDLE_SIDE, F_OK) == 0) _exit(0);
		}
		unsetenv("CYBERSLATE_LOG");
		char l[600];
		snprintf(l, sizeof(l), "%s/launch.sh", env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate"));
		execl("/bin/sh", "sh", l, "apps", "checked", (char *)NULL);
		_exit(127);
	}
}
/* the watcher starts: the first time since this boot (BOOTED, RAM) and in Apps mode, Apps once Amazon's Home is up
 * (appmgrd's activeApp is KPPMainApp; ≤ 180 s), in a child so the watcher goes on */
void startup_boot(void) {
	if (access(BOOTED, F_OK) == 0) return;   /* (a respawned watcher: not a boot) */
	close(open(BOOTED, O_WRONLY | O_CREAT, 0644));
	if (access(armed_path(), F_OK) == 0) {
		logm("startup: CyberSlate-only boot already launching Apps");
		return;
	}
	char kf[600];
	snprintf(kf, sizeof(kf), "%s/KINDLE", env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate"));
	const char *rkf = env_or("CYBERSLATE_ROOT_KINDLE_FILE", "/mnt/us/KINDLE");
	if (access(run_path("boot-fallback"), F_OK) == 0 || access(kf, F_OK) == 0 || access(rkf, F_OK) == 0) {
		logm("startup: fallback/KINDLE escape active: staying on Amazon's side");
		return;
	}
	if (!startup_on()) return;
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
void startup_wake(void) {
	if (!startup_on() || app_alive() || access(KINDLE_SIDE, F_OK) == 0 || access(chosen_path(), F_OK) == 0) return;
	struct stat st;   /* While startup_boot is still waiting for Amazon's Home after boot, don't launch on wake: opening
		Apps before Home is up leaves X failing to raise our window so touches never reach the lock screen. */
	if (stat(BOOT_WAIT, &st) == 0 && time(NULL) - st.st_mtime < 200) { logm("wake: Home not up since the power-on yet: Apps opens with it"); return; }
	launch_apps("wake, no app of ours up", 3, lock_wanted());
}

/* ---- Full-screen e-ink boot console (`rossini splash`) -----------------------------------------------------------
 * Draws the CYBERSLATE wordmark + calm subtitle above a Linux-style scrolling monospace log area directly on
 * /dev/fb0 (no X11 window). In --fifo mode, creates the FIFO atomically (mkfifo tmp -> O_RDWR|O_NONBLOCK -> rename)
 * so shell writers never block, streams incoming lines with non-flashing partial GL16 updates, and exits cleanly
 * on QUIT, SIGTERM, or timeout. */
#define SP_MAX_LINES 27
#define SP_LINE_LEN  128
#define SP_HEADER_Y  96.0
#define SP_LOG_TOP   256.0
#define SP_ROW_H     25.5
#define SP_FONT_PT   6.9

typedef struct {
	double sec;
	char tag[8];
	char msg[SP_LINE_LEN];
} SplashLine;

typedef struct {
	SplashLine lines[SP_MAX_LINES];
	int count;
	double t0;
} SplashLog;

int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

static void sp_header_draw(const char *subtitle) {
	static const char *NAME = "CYBERSLATE";
	const char *sub = subtitle && *subtitle ? subtitle : "Startup\xe2\x80\xa6";
	clear_screen(WHITE);
	apps_wordmark_load();
	double w0 = text_w(CYBER, 20, NAME), c0 = cap_h(CYBER, 20);
	double pt = 20 * (DW - 2 * MARGIN - 96.0) / (w0 > 1 ? w0 : 1);
	if (c0 > 0.5 && 20 * 46.0 / c0 < pt) pt = 20 * 46.0 / c0;
	double cap = cap_h(CYBER, pt), asc = ascent(CYBER, pt);
	text(CYBER, pt, (DW - text_w(CYBER, pt, NAME)) / 2, SP_HEADER_Y - (asc - cap), BLACK, NAME);
	hline(MARGIN, DW - MARGIN, SP_HEADER_Y + cap + 22.0, 2.0, LIGHT);
	text_box(SANS, 11.5, MARGIN, SP_HEADER_Y + cap + 36.0, DW - 2 * MARGIN, 42.0, CENTRE, DARK, sub);
	hline(MARGIN, DW - MARGIN, SP_LOG_TOP - 14.0, 1.5, PALE);
}

static void sp_row_draw(const SplashLog *sl, int row) {
	if (row < 0 || row >= sl->count) return;
	const SplashLine *ln = &sl->lines[row];
	double ry = SP_LOG_TOP + row * SP_ROW_H;
	fill_rect(MARGIN, ry, DW - 2 * MARGIN, SP_ROW_H, WHITE);
	Rect was = current_clip();
	set_clip(drect(MARGIN, ry, DW - 2 * MARGIN, SP_ROW_H));
	double ty = ry + (SP_ROW_H - line_h(MONO, SP_FONT_PT)) / 2.0;
	char ts[24];
	snprintf(ts, sizeof(ts), "[%5.2f] ", ln->sec);
	double x = text(MONO, SP_FONT_PT, MARGIN, ty, GRAY, ts);
	int msg_col = DARK;
	if (ln->tag[0]) {
		x = text(MONO, SP_FONT_PT, x, ty, DARK, "[");
		if (!strcmp(ln->tag, "OK")) {
			x = text(MONO_BOLD, SP_FONT_PT, x, ty, BLACK, " OK ");
			msg_col = BLACK;
		} else if (!strcmp(ln->tag, "..")) {
			x = text(MONO, SP_FONT_PT, x, ty, GRAY, "....");
			msg_col = DARK;
		} else if (!strcmp(ln->tag, "WARN")) {
			x = text(MONO_BOLD, SP_FONT_PT, x, ty, DARK, "WARN");
			msg_col = DARK;
		} else if (!strcmp(ln->tag, "FAIL")) {
			x = text(MONO_BOLD, SP_FONT_PT, x, ty, BLACK, "FAIL");
			msg_col = BLACK;
		} else {
			x = text(MONO_BOLD, SP_FONT_PT, x, ty, DARK, ln->tag);
		}
		x = text(MONO, SP_FONT_PT, x, ty, DARK, "] ");
	}
	text(MONO, SP_FONT_PT, x, ty, msg_col, ln->msg);
	set_clip(was);
}

static int sp_append(SplashLog *sl, double sec, const char *raw) {
	if (!raw) return 0;
	while (*raw == '\r' || *raw == '\n') raw++;
	if (!*raw) return 0;
	int scrolled = 0;
	if (sl->count >= SP_MAX_LINES) {
		memmove(&sl->lines[0], &sl->lines[1], sizeof(sl->lines[0]) * (SP_MAX_LINES - 1));
		sl->count = SP_MAX_LINES - 1;
		scrolled = 1;
	}
	SplashLine *ln = &sl->lines[sl->count++];
	ln->sec = sec < 0 ? 0.0 : sec;
	ln->tag[0] = 0;
	const char *msg = raw;
	if (!strncmp(raw, "OK ", 3)) snprintf(ln->tag, sizeof(ln->tag), "OK"), msg = raw + 3;
	else if (!strncmp(raw, ".. ", 3)) snprintf(ln->tag, sizeof(ln->tag), ".."), msg = raw + 3;
	else if (!strncmp(raw, "WARN ", 5)) snprintf(ln->tag, sizeof(ln->tag), "WARN"), msg = raw + 5;
	else if (!strncmp(raw, "FAIL ", 5)) snprintf(ln->tag, sizeof(ln->tag), "FAIL"), msg = raw + 5;
	else if (!strncmp(raw, "INFO ", 5)) msg = raw + 5;
	snprintf(ln->msg, sizeof(ln->msg), "%s", msg);
	size_t n = strlen(ln->msg);
	while (n > 0 && (ln->msg[n - 1] == '\r' || ln->msg[n - 1] == '\n')) ln->msg[--n] = 0;
	return scrolled ? -1 : sl->count - 1;
}

static void sp_seed_hw(SplashLog *sl) {
	char buf[SP_LINE_LEN];
	struct utsname u;
	if (uname(&u) == 0) {
		snprintf(buf, sizeof(buf), "%s %s %s", u.sysname, u.release, u.machine);
		sp_append(sl, 0.0, buf);
	}
	snprintf(buf, sizeof(buf), "fb0: %dx%d 8bpp @ %d dpi (direct)", W, H, screen_dpi);
	sp_append(sl, 0.0, buf);
	FILE *f = fopen("/proc/meminfo", "r");
	if (f) {
		long tot = 0, avail = 0;
		char line[128];
		while (fgets(line, sizeof(line), f)) {
			if (!strncmp(line, "MemTotal:", 9)) tot = atol(line + 9);
			else if (!strncmp(line, "MemAvailable:", 13)) avail = atol(line + 13);
		}
		fclose(f);
		if (tot > 0) {
			snprintf(buf, sizeof(buf), "mem: %ld MiB free / %ld MiB total", avail / 1024, tot / 1024);
			sp_append(sl, 0.0, buf);
		}
	}
}

static void sp_redraw_all_lines(const SplashLog *sl) {
	fill_rect(MARGIN, SP_LOG_TOP, DW - 2 * MARGIN, SP_MAX_LINES * SP_ROW_H, WHITE);
	for (int i = 0; i < sl->count; i++) sp_row_draw(sl, i);
}

static uint32_t sp_fb_sig(void) {   /* detect Xorg/pillow overwriting /dev/fb0 mid-teardown */
	uint32_t h = 2166136261u;
	if (!fb || W <= 0 || H <= 0 || stride <= 0) return 0;
	for (int y = 0; y < H; y += 8) {
		const unsigned char *row = fb + (size_t)y * stride;
		for (int x = 0; x < W; x += 16) h = (h ^ row[x]) * 16777619u;
	}
	return h;
}

int startup_splash_run(const char *subtitle, const char *fifo_path, int timeout_s,
		       const char *const *lines, int nlines, const char *png_path) {
	size_t sz = (size_t)stride * H;
	unsigned char *was = png_path ? malloc(sz) : NULL;
	if (was) memcpy(was, fb, sz);

	SplashLog sl;
	memset(&sl, 0, sizeof(sl));
	sl.t0 = now_ms();
	sp_header_draw(subtitle);
	sp_seed_hw(&sl);
	for (int i = 0; i < nlines; i++)
		sp_append(&sl, png_path ? 0.15 * (i + 1) : (now_ms() - sl.t0) / 1000.0, lines[i]);
	sp_redraw_all_lines(&sl);

	if (png_path) {
		int ok = stbi_write_png(png_path, W, H, 1, fb, stride);
		if (was) memcpy(fb, was, sz);
		free(was);
		return ok ? 0 : 1;
	}

	update_all(WF_GC16, 1);
	if (!fifo_path || !*fifo_path) return 0;

	/* Let the initial full-screen GC16 finish cleanly before non-flashing GL16 updates start */
	wait_ink();
	uint32_t last_sig = sp_fb_sig();

	char tmp[640];
	snprintf(tmp, sizeof(tmp), "%s.%d", fifo_path, (int)getpid());
	unlink(tmp);
	unlink(fifo_path);
	int fd = -1;
	if (mkfifo(tmp, 0600) == 0) {
		fd = open(tmp, O_RDWR | O_NONBLOCK);
		if (fd < 0 || rename(tmp, fifo_path) != 0) {
			if (fd >= 0) close(fd), fd = -1;
			unlink(tmp);
		}
	}
	if (fd < 0) return 0;

	double deadline = now_ms() + (timeout_s > 0 ? timeout_s : 45) * 1000.0;
	char buf[2048];
	size_t blen = 0;
	int done = 0;
	while (!quit && !done) {
		double rem = deadline - now_ms();
		if (rem <= 0) break;
		int ms = rem > 250.0 ? 250 : (int)rem;
		struct pollfd pfd = {fd, POLLIN, 0};
		int r = poll(&pfd, 1, ms);
		int changed = 0, full_redraw = 0;
		if (r > 0 && (pfd.revents & POLLIN)) {
			if (blen >= sizeof(buf) - 1) blen = 0;
			ssize_t n = read(fd, buf + blen, sizeof(buf) - 1 - blen);
			if (n > 0) {
				blen += (size_t)n;
				buf[blen] = 0;
				char *p = buf, *nl;
				while ((nl = strchr(p, '\n')) != NULL) {
					*nl = 0;
					size_t ll = strlen(p);
					while (ll > 0 && p[ll - 1] == '\r') p[--ll] = 0;
					if (!strcmp(p, "QUIT")) {
						done = 1;
						break;
					} else if (!strcmp(p, "REDRAW")) {
						full_redraw = 1;
					} else if (*p) {
						double sec = (now_ms() - sl.t0) / 1000.0;
						sp_append(&sl, sec, p);
						changed = 1;
					}
					p = nl + 1;
				}
				if (p > buf) {
					blen = strlen(p);
					memmove(buf, p, blen + 1);
				}
			}
		}
		int dirty = !done && (sp_fb_sig() != last_sig);
		if (full_redraw || changed || dirty) {
			/* Always repaint header + every log line into /dev/fb0 and push a full non-flashing GL16
			 * update so Xorg/pillow teardown cannot leave the title or earlier lines wiped. */
			sp_header_draw(subtitle);
			sp_redraw_all_lines(&sl);
			update_all(WF_GL16, 0);
			last_sig = sp_fb_sig();
		}
		if (done) break;
	}
	close(fd);
	unlink(fifo_path);
	return 0;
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
static const struct { const char *name, *what; } KOBO_MODES[] = {
	{"Kobo", "Turns on into Kobo's stock UI. Launch CyberSlate from NickelMenu whenever you like."},
	{"Apps", "Same as Kobo on this device (no windowed overlay over Nickel). Use CyberSlate only to boot directly."},
	{"CyberSlate only", "Boots straight into CyberSlate without Kobo's UI. Hold power 40 s if stuck to recover stock Kobo."},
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
		logm("startup: boot hook change to mode %d failed (rc=%d): %s", want, status, out ? out : "");
		snprintf(su_err, sizeof(su_err), want == SU_ONLY ? "Couldn't enable CyberSlate-only boot (see logs/startup.txt)."
								 : "Couldn't remove boot hook (see logs/startup.txt).");
	}
	redraw(RD_FAST);
}

static void su_pick(int mode) {
	if (su_busy) return;
	int cur = startup_mode();
	su_err[0] = 0;
	/* Mac preview without CYBERSLATE_STARTUP_SH: update config directly without running mntroot/initctl */
	const char *custom_sh = getenv("CYBERSLATE_STARTUP_SH");
	if (!custom_sh && getenv("CYBERSLATE_PREVIEW")) {
		save_mode(mode);
		redraw(RD_FAST);
		return;
	}
	char job[600], sh[600], cmd[700];
	upstart_job_path(job, sizeof(job));
	startup_script(sh, sizeof(sh));
	int installed = startup_is_kobo() ? kobo_hook_installed() : access(job, F_OK) == 0;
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
	int kobo = startup_is_kobo();
	clear_screen(WHITE);
	header("Start up", NULL, 0);
	text_box(SANS, 10.5, MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 44, LEFT, DARK,
		 kobo ? "What the Kobo turns on into" : "What the Kindle turns on into");
	int cur = su_busy ? su_pending : startup_mode();
	for (int i = 0; i < 3; i++) {
		double y = CARD_Y + i * (CARD_H + CARD_GAP), x = MARGIN, w = DW - 2 * MARGIN;
		int on = cur == i;
		round_frame(x, y, w, CARD_H, 20, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 46, y + 46, 16, 3, BLACK);
		if (on) disc(x + 46, y + 46, 9, BLACK);
		text_box(SEMI, 13, x + 84, y + 16, w - 110, 56, LEFT, BLACK, kobo ? KOBO_MODES[i].name : MODES[i].name);
		text_wrap(SANS, 9.5, x + 84, y + 70, w - 110, 4, 0, LEFT, DARK, kobo ? KOBO_MODES[i].what : MODES[i].what);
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
		  kobo ? "Takes effect at the next power-on. Open Kobo's UI anytime from Settings › Kobo."
		       : "Takes effect at the next power-on. Open Amazon's UI anytime from Settings › Kindle.");
}
static void su_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot >= HOT_MODE0 && e->hot < HOT_MODE0 + 3) su_pick(e->hot - HOT_MODE0);
}
Screen startup_screen = {.name = "startup", .draw = su_draw, .event = su_event};
