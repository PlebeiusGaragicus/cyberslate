/*
 * sleepscreen.c — sleep screen daemon (sleepd_start, child of `rossini watch`) and custom_screensavers writer.
 *
 * Key powerd/firmware invariants:
 *   - goingToScreenSaver: wait for blanket's "screensaver:... was shown" syslog line (<= AMAZON_WAIT_MS) before
 *     drawing, or Amazon's cover overwrites our frame.
 *   - readyToSuspend: write rtcWakeup on EVERY countdown tick (powerd discards writes before the last ~5 s).
 *     During a wake sync, send abortSuspend so powerd emits notReadyToSuspend, which wakes wifid.
 *   - Rendered frames are hard-linked into /var/local/custom_screensavers/bg_ssNN.png (with .rossini marker) so
 *     Amazon shows our last frame immediately on sleep without flashing a book cover.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#ifdef __linux__
#include <linux/fb.h>
#endif
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include "apps.h"
#include "plat.h"
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* (not ui.h, as watch.c: <linux/input.h> there; only what's needed) */
void logm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *env_or(const char *name, const char *def);
extern const char *cs_home;   /* program home (/mnt/us/cyberslate or /mnt/us/chit), set by shell.c for `watch`
				  * even when CYBERSLATE_HOME is unset in the watcher's environment */
double now_ms(void);
int lipc_get_str(const char *svc, const char *prop, char *out, size_t n);
const char *screensaver_mode(void);
int screensaver_updates(void);
int lipc_get_int(const char *svc, const char *prop, int def);
int powerd_active(void);
int powerd_cmd(const char *cmd, char *reply, size_t n);
int powerd_state(char *out, size_t n);
int powerd_subscribe_fd(void);
int netd_active(void);
int netd_cmd(const char *cmd, char *reply, size_t n);
int netd_status(int *radio, char *state, size_t sn, int *sig, char *ssid, size_t ssidn, char *ip, size_t ipn);
void sleepd_start(const char *self);
void startup_wake(void);   /* (startup.c) */
int sleepscreen_save(const unsigned char *px, int w, int h, int stride);
void sleepscreen_unsave(void);
#define SLEEP_UNDER run_path("sleep-under")   /* (cyberslate.h) */
#define HIBERNATED run_path("hibernated")      /* (cyberslate.h) */
#define LOCK_SHOWN run_path("lock-shown")     /* (cyberslate.h) */
int sleep_grab(const char *path);
int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

#define AMAZON_WAIT_MS 7000   /* the most we wait for Amazon's sleep screen to land */
static const int SLOT_HOURS[] = {0, 6, 12, 18};   /* scheduled wake hours (Pacific): sync then redraw; "Midnight"
						   * mode uses only the first slot (screensaver_updates() == 1) */
/* (cyberslate.h) space-separated sleep screen modes refreshed by `sleep-sync` on scheduled wakes (CyberSlate: today;
 * Bitchit: Block Clock and Mempool) */
const char *sleep_wake_modes = "today";
/* (cyberslate.h) returns non-zero if MODE already has cached data (NULL: always). A mode with no data bootstraps by
 * running a sync before drawing on sleep regardless of the scheduled-updates setting. */
int (*sleep_has_data)(const char *mode);
int (*sleep_mode_syncs)(const char *mode);   /* (cyberslate.h; the CyberSlate's: a Python app's face with a sleep sync) */
int (*sleep_ssh_may_start)(void);   /* (cyberslate.h; the CyberSlate's: not while the user holds Wi-Fi off) */
int sleep_ssh_on_wake_file = 1;   /* (cyberslate.h) */
static int wakes(const char *mode) {   /* MODE wakes to be updated, as Screensaver says (Off: never) */
	size_t n = strlen(mode);
	if (wifi_mode_held()) return 0;   /* (Boondocking, No emissions: no wake to fetch; the schedule is kept for after) */
	for (const char *w = sleep_wake_modes; w && (w = strstr(w, mode)); w += n)
		if ((w == sleep_wake_modes || w[-1] == ' ') && (w[n] == ' ' || !w[n])) return screensaver_updates() > 0;
	if (sleep_mode_syncs && sleep_mode_syncs(mode)) return screensaver_updates() > 0;
	return 0;
}

#define SS_DIR "/var/local/custom_screensavers"
#define SS_STOCK "/usr/share/blanket/screensaver"

/* the frame (8-bit grey, the panel's size) → SS_DIR, under each of Amazon's bg_ssNN.png names; 0 = saved */
int sleepscreen_save(const unsigned char *px, int w, int h, int stride) {
	char tmp[300], name[300], lk[320];
	double t = now_ms();
	mkdir(SS_DIR, 0755);
	int fd = open(SS_DIR "/.cyberslate", O_WRONLY | O_CREAT | O_TRUNC, 0644);   /* (ours: sleepscreen_unsave may clear it) */
	if (fd >= 0) close(fd);
	snprintf(tmp, sizeof(tmp), "%s/.frame.%d.png", SS_DIR, (int)getpid());
	if (!stbi_write_png(tmp, w, h, 1, px, stride)) { unlink(tmp); logm("sleep: the frame wasn't saved"); return -1; }
	DIR *d = opendir(SS_STOCK);
	int n = 0;
	struct dirent *e;
	while (d && (e = readdir(d))) {   /* bg_ss00.png … (not bg_kids_ss: Kindle Kids' own) */
		unsigned k;
		char end[8] = "";
		if (sscanf(e->d_name, "bg_ss%u%7s", &k, end) != 2 || strcmp(end, ".png")) continue;
		snprintf(name, sizeof(name), "%s/%s", SS_DIR, e->d_name);
		snprintf(lk, sizeof(lk), "%s.new", name);
		unlink(lk);
		if (link(tmp, lk) == 0 && rename(lk, name) == 0) n++;   /* (a whole file under each name at any moment) */
		else unlink(lk);
	}
	if (d) closedir(d);
	unlink(tmp);
	logm("sleep: Amazon's sleep screen is now this frame (%d names, %.1f s)", n, (now_ms() - t) / 1000);
	return n ? 0 : -1;
}
void sleepscreen_unsave(void) {   /* "Book cover": Amazon's own images again */
	struct stat st;
	if (stat(SS_DIR "/.cyberslate", &st) != 0 && stat(SS_DIR "/.rossini", &st) != 0) return;   /* (not ours, or gone already) */
	DIR *d = opendir(SS_DIR);
	struct dirent *e;
	char p[300];
	while (d && (e = readdir(d)))
		if (!strncmp(e->d_name, "bg_ss", 5) || !strncmp(e->d_name, ".frame.", 7))
			snprintf(p, sizeof(p), "%s/%s", SS_DIR, e->d_name), unlink(p);
	if (d) closedir(d);
	unlink(SS_DIR "/.cyberslate");
	unlink(SS_DIR "/.rossini");
	if (rmdir(SS_DIR) == 0) logm("sleep: Amazon's own sleep images again (%s removed)", SS_DIR);
}

static char self_path[600];
static pid_t job;   /* a draw under way (its own process group) */

static int asleep(void) {
	char s[64] = "";
	if (powerd_active()) powerd_state(s, sizeof(s));
	else lipc_get_str("com.lab126.powerd", "state", s, sizeof(s));
	return !strncmp(s, "screenSaver", 11) || !strncmp(s, "readyToSuspend", 14) || !strncmp(s, "suspended", 9);
}
/* a fingerprint of the screen's middle (every 4th row of 400): something else drew there */
static uint32_t fb_sig(void) {
#ifndef __linux__
	return 0;   /* (the Mac build: the daemon never runs there) */
#else
	int fd = open("/dev/fb0", O_RDONLY);
	if (fd < 0) return 0;
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	uint32_t h = 2166136261u;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && ioctl(fd, FBIOGET_FSCREENINFO, &f) == 0) {
		unsigned char row[4096];
		size_t n = f.line_length < sizeof(row) ? f.line_length : sizeof(row);
		for (unsigned y = v.yres / 3; y < v.yres / 3 + 400 && y < v.yres; y += 4)
			if (pread(fd, row, n, (off_t)(v.yoffset + y) * f.line_length) == (ssize_t)n)
				for (size_t i = 0; i < n; i += 3) h = (h ^ row[i]) * 16777619u;
	}
	close(fd);
	return h;
#endif
}
/* (cyberslate.h) Snapshot /dev/fb0 to PATH for "none" sleep mode: header ("RSU1", w, h, stride, rotate) followed by raw
 * rows. Written atomically via temp file and rename with mode 0600. */
int sleep_grab(const char *path) {
#ifndef __linux__
	(void)path;
	return -1;
#else
	int fd = open("/dev/fb0", O_RDONLY), r = -1;
	if (fd < 0) return -1;
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && ioctl(fd, FBIOGET_FSCREENINFO, &f) == 0 && v.bits_per_pixel == 8) {
		size_t sz = (size_t)f.line_length * v.yres;
		unsigned char *px = malloc(sz);
		if (px && pread(fd, px, sz, (off_t)v.yoffset * f.line_length) == (ssize_t)sz) {
			char tmp[300];
			snprintf(tmp, sizeof(tmp), "%s.%d", path, (int)getpid());
			int o = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
			int32_t hd[5] = {0x31555352, (int32_t)v.xres, (int32_t)v.yres, (int32_t)f.line_length, (int32_t)v.rotate};
			if (o >= 0) {
				int ok = write(o, hd, sizeof(hd)) == (ssize_t)sizeof(hd) && write(o, px, sz) == (ssize_t)sz;
				close(o);
				if (ok && rename(tmp, path) == 0) r = 0;
				else unlink(tmp);
			}
		}
		free(px);
	}
	close(fd);
	return r;
#endif
}
static void under_clear(void) { unlink(SLEEP_UNDER), unlink(run_path("sleep-under.app")), unlink(run_path("sleep-under.watch")), unlink(run_path("sleep-under.keep")); }
static int app_alive(void) {   /* (our app runs: at `power 1` it grabs the screen itself, sleep-under.app) */
	char b[32] = "";
	int fd = open(run_path("app.pid"), O_RDONLY);
	if (fd < 0) return 0;
	ssize_t k = read(fd, b, sizeof(b) - 1);
	close(fd);
	int pid = k > 0 ? atoi(b) : 0;
	return pid > 0 && kill(pid, 0) == 0;
}
static off_t log_size(void) {
	struct stat st;
	return stat("/var/log/messages", &st) == 0 ? st.st_size : 0;
}
/* Wait until Amazon's sleep screen is up by tailing /var/log/messages from FROM; returns 1 if seen, 0 on timeout, -1
 * if awake again. Book cover mode logs blanket's "screensaver:... shown", while image mode (including our files in
 * custom_screensavers) logs only winmgr's "creating new trigger ... SS_N:screenSaver" (~2.3–2.6 s) followed by its
 * "MDP wait ioctl" (~2.9–3.6 s), so we match the first MDP wait after that trigger. */
static int wait_amazon(off_t from) {
	double t = now_ms();
	char buf[8192];
	int ticks = 0, trig = 0;
	while (now_ms() - t < AMAZON_WAIT_MS) {
		usleep(100000);
		if (++ticks % 5 == 0 && !asleep()) return -1;
		int fd = open("/var/log/messages", O_RDONLY);
		if (fd < 0) continue;
		off_t end = lseek(fd, 0, SEEK_END);
		if (end < from) from = 0;   /* (rotated) */
		while (from < end) {
			ssize_t k = pread(fd, buf, sizeof(buf) - 1, from);
			if (k <= 0) break;
			buf[k] = 0;
			char *nl = strrchr(buf, '\n');   /* (whole lines only: the rest is read next time) */
			if (!nl) break;
			nl[1] = 0;
			from += nl + 1 - buf;
			for (char *l = buf; l && *l;) {
				char *e = strchr(l, '\n');
				if (e) *e = 0;
				if (strstr(l, "winmgr[") && strstr(l, "creating new trigger") && strstr(l, "SS_N:screenSaver")) trig = 1;
				if ((strstr(l, "blanket[") && strstr(l, "screensaver:") && strstr(l, "shown")) ||
				    (trig && strstr(l, "winmgr[") && strstr(l, "MDP wait ioctl"))) {
					close(fd);
					logm("sleep: Amazon's sleep screen is up (%.1f s)", (now_ms() - t) / 1000);
					usleep(150000);   /* (its refresh under way) */
					return 1;
				}
				l = e ? e + 1 : NULL;
			}
		}
		close(fd);
	}
	logm("sleep: no word from Amazon's sleep screen in %d s: drawing anyway", AMAZON_WAIT_MS / 1000);
	return 0;
}
static int render_with(const char *mode, const char *opt) {   /* `rossini sleepscreen MODE [OPT]`; its exit status */
	pid_t p = fork();
	if (p == 0) {
		execl(self_path, "cyberslate", "sleepscreen", mode, opt, (char *)NULL);
		_exit(127);
	}
	int st = 0;
	if (p < 0 || waitpid(p, &st, 0) < 0) return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static int render(const char *mode) { return render_with(mode, NULL); }
/* Pick the framebuffer grab for "none" sleep mode: our app's grab when it is running (taken before lock_screen paints,
 * waited up to 1 s), otherwise the watcher's grab from goingToScreenSaver. Immediately saves it via `--save` so blanket
 * shows it if it paints later. Returns 1 when nothing should be drawn and the previous sleep frame stays (when the lock
 * screen was still up from a wake, the fb holds the lock rather than the underlying screen). */
static int lock_shown(void) {   /* the app's lock shows (LOCK_SHOWN names the app running now) */
	char a[32] = "", b[32] = "";
	int fd = open(LOCK_SHOWN, O_RDONLY);
	if (fd < 0) return 0;
	ssize_t k = read(fd, b, sizeof(b) - 1);
	close(fd);
	fd = open(run_path("app.pid"), O_RDONLY);
	if (fd < 0) return 0;
	ssize_t j = read(fd, a, sizeof(a) - 1);
	close(fd);
	return k > 0 && j > 0 && atoi(a) > 0 && atoi(a) == atoi(b) && app_alive();
}
static int under_pick(void) {
	/* If the lock screen is still up from a wake, keep the previous sleep frame immediately rather than waiting for
	 * the app's .keep marker (which can arrive after the 1 s wait if the app is busy redrawing the lock). */
	if (lock_shown() && access(SS_DIR "/.cyberslate", F_OK) == 0) {
		unlink(run_path("sleep-under.keep")), unlink(run_path("sleep-under.app")), unlink(run_path("sleep-under.watch"));
		logm("sleep: none: the lock is showing: the last sleep's frame stays");
		return 1;
	}
	if (app_alive()) {
		double t = now_ms();
		while (access(run_path("sleep-under.app"), F_OK) != 0 && access(run_path("sleep-under.keep"), F_OK) != 0 && now_ms() - t < 1000) usleep(50000);
	}
	if (unlink(run_path("sleep-under.keep")) == 0 && access(SS_DIR "/.cyberslate", F_OK) == 0) {
		unlink(run_path("sleep-under.app")), unlink(run_path("sleep-under.watch"));
		logm("sleep: none: the lock was up: the last sleep's frame stays");
		return 1;
	}
	int app = rename(run_path("sleep-under.app"), SLEEP_UNDER) == 0;
	if (!app && rename(run_path("sleep-under.watch"), SLEEP_UNDER) != 0) { logm("sleep: none: no grab of the screen"); return 0; }
	unlink(run_path("sleep-under.watch"));
	logm("sleep: none: the screen as the %s saw it", app ? "app" : "watcher");
	render_with("none", "--save");
	return 0;
}
/* Resume SSH on wake if "Stay on" is enabled, SSH_ON_WAKE exists ("Back on after sleep"), or sshd.sh left SSH_RESUME
 * in RAM when stopping for sleep. Unless "Stay on" is set, sshd.sh runs with KSSH_IDLE=600 so an accidental wake
 * stops SSH after 10 minutes without a login. */
#define SSH_ON_WAKE "/mnt/us/sshd/on-wake"
#define SSH_RESUME "/var/run/kssh.resume"
#define SSHD "/mnt/us/sshd/sshd.sh"
static int sshd_running(void) {
	FILE *f = fopen("/var/run/kssh.pid", "r");
	int pid = 0;
	if (f) { if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f); }
	return pid > 0 && kill(pid, 0) == 0;
}
static void ssh_on_wake(void) {
	int resume = access(SSH_RESUME, F_OK) == 0;
	unlink(SSH_RESUME);
	int stay = ssh_stay_on();   /* (SSH's "Stay on": always back, and no idle stop) */
	const char *wf = ssh_wake_file ? ssh_wake_file : SSH_ON_WAKE;
	const char *sc = ssh_script ? ssh_script : SSHD;
	int on_wake = sleep_ssh_on_wake_file && access(wf, F_OK) == 0;
	if ((!resume && !stay && !on_wake) || sshd_running()) return;
	if (wifi_mode_held()) {   /* (Boondocking, No emissions: SSH needs Wi-Fi) */
		logm("sleep: awake: SSH not back (%s): %s holds Wi-Fi off", stay ? "Stay on" : resume ? "it was on at the sleep" : "sshd/on-wake", wifi_mode_held());
		return;
	}
	if (sleep_ssh_may_start && !sleep_ssh_may_start()) {   /* sshd.sh start turns Wi-Fi on, so respect Wi-Fi hold */
		logm("sleep: awake: SSH not back (%s): Wi-Fi is held off by the user", stay ? "Stay on" : resume ? "it was on at the sleep" : "sshd/on-wake");
		return;
	}
	logm("sleep: awake: SSH back on (%s; %s)", stay ? "Stay on" : resume ? "it was on at the sleep" : "sshd/on-wake",
	     stay ? "it stays" : "it stops after 10 min with no login");
	pid_t p = fork();
	if (p == 0) {   /* twice, so sshd.sh is nobody's child here (start waits up to 20 s for Wi-Fi) */
		if (fork() == 0) {
			setsid();
			int fd = open("/dev/null", O_RDWR);
			if (fd >= 0) dup2(fd, 0), dup2(fd, 1), dup2(fd, 2);
			if (!stay) setenv("KSSH_IDLE", "600", 1);
			execl("/bin/sh", "sh", sc, "start", (char *)NULL);
		}
		_exit(0);
	}
	if (p > 0) waitpid(p, NULL, 0);
}

/* (cyberslate.h) Bring up Wi-Fi during a sleep wake for `sleep-sync`: enables wireless if it was off (*WAS = 0), sends
 * ensureConnection, and waits up to WAKE_WIFI_S for wifid to reach CONNECTED. Because wifid suspends on readyToSuspend
 * and only wakes on resuming or notReadyToSuspend (neither of which an RTC wake emits), the wait spans powerd's
 * suspend countdown until sleepd_loop sends abortSuspend, triggering notReadyToSuspend (~3 s to connect). Returns 1 if
 * connected; SEEN logs wifid state transitions. (CyberSlate's sleep-sync uses its own copy in cyberslate.c.) */
#define WAKE_WIFI_S 100
int sleep_wifi_up(int *was, char *seen, size_t sn) {
	if (netd_active()) {
		*was = -1;
		netd_status(was, NULL, 0, NULL, NULL, 0, NULL, 0);
		if (*was == 0 && wifi_mode_held()) { logm("sleep: no Wi-Fi for the sync: %s holds it off", wifi_mode_held()); return 0; }
		if (*was == 0) netd_cmd("on", NULL, 0);
		char cm[32] = "";
		if (sn) seen[0] = 0;
		for (int i = 0; i < WAKE_WIFI_S * 2; i++) {
			char was_cm[32];
			snprintf(was_cm, sizeof(was_cm), "%s", cm);
			netd_status(NULL, cm, sizeof(cm), NULL, NULL, 0, NULL, 0);
			if (strcmp(cm, was_cm) && strlen(seen) + strlen(cm) + 12 < sn)
				snprintf(seen + strlen(seen), sn - strlen(seen), "%s%s@%d", *seen ? " " : "", cm, i / 2);
			if (!strcmp(cm, "CONNECTED")) return 1;
			if (i == 0 || i == 20) netd_cmd("ensure", NULL, 0);
			usleep(500000);
		}
		return 0;
	}
	*was = lipc_get_int("com.lab126.cmd", "wirelessEnable", -1);
	if (*was == 0 && wifi_mode_held()) { logm("sleep: no Wi-Fi for the sync: %s holds it off", wifi_mode_held()); return 0; }
	if (*was == 0 && system("lipc-set-prop -i com.lab126.cmd wirelessEnable 1 2>/dev/null") != 0) {}
	char cm[32] = "";
	if (sn) seen[0] = 0;
	for (int i = 0; i < WAKE_WIFI_S * 2; i++) {
		char was_cm[32];
		snprintf(was_cm, sizeof(was_cm), "%s", cm);
		lipc_get_str("com.lab126.wifid", "cmState", cm, sizeof(cm));
		if (strcmp(cm, was_cm) && strlen(seen) + strlen(cm) + 12 < sn)
			snprintf(seen + strlen(seen), sn - strlen(seen), "%s%s@%d", *seen ? " " : "", cm, i / 2);
		if (!strcmp(cm, "CONNECTED")) return 1;
		if ((i == 0 || i == 100) && system("lipc-set-prop -s com.lab126.cmd ensureConnection wifi 2>/dev/null") != 0) {}
		usleep(500000);
	}
	return 0;
}
void sleep_wifi_done(int was) {   /* Wi-Fi off again, only if the sync turned it on */
	if (was != 0) return;
	if (netd_active()) { netd_cmd("off", NULL, 0); return; }
	if (system("lipc-set-prop -i com.lab126.cmd wirelessEnable 0 2>/dev/null") != 0) {}
}

#define SYNCING run_path("sleep-syncing")   /* a wake's sync under way (sleepd_loop defers the suspend) */
static void wake_sync(void) {   /* `rossini sleep-sync` (main.c), waited for */
	int pd = powerd_active();
	if (pd) powerd_cmd("hold sleep-sync", NULL, 0);
	close(open(SYNCING, O_WRONLY | O_CREAT, 0644));
	pid_t p = fork();
	if (p == 0) {
		int fd = open("/dev/null", O_WRONLY);
		if (fd >= 0) dup2(fd, 1), dup2(fd, 2);
		execl(self_path, "cyberslate", "sleep-sync", (char *)NULL);
		_exit(127);
	}
	if (p > 0) waitpid(p, NULL, 0);
	unlink(SYNCING);
	if (pd) powerd_cmd("unhold sleep-sync", NULL, 0);
}
static void draw_job(const char *mode, off_t log_from, int wait, int sync) {   /* in the job's process */
	double t = now_ms();
	int pd = powerd_active();
	if (!strcmp(mode, "none") && wait && under_pick()) _exit(0);
	if (wait && !pd && wait_amazon(log_from) < 0) { logm("sleep: awake again before drawing"); _exit(0); }
	if (sync) {
		wake_sync();
		if (!asleep()) { logm("sleep: awake again after the sync: not drawn"); _exit(0); }
	}
	int r = render(mode);
	logm("sleep: %s drawn (%d) %.1f s after the event", mode, r, (now_ms() - t) / 1000);
	if (r != 0 || pd) _exit(0);   /* (under cyberslate-powerd no blanket/winmgr can overwrite /dev/fb0) */
	uint32_t sig = fb_sig();   /* keep it on top: drawn over in the next ~10 s while asleep → again (once) */
	static const int waits[] = {2, 3, 5};
	for (int i = 0; i < 3; i++) {
		sleep((unsigned)waits[i]);
		if (fb_sig() == sig) continue;
		if (!asleep()) _exit(0);
		logm("sleep: drawn over: drawing %s again", mode);
		render(mode);
		break;
	}
	_exit(0);
}
static void job_stop(void) {
	if (job > 0) kill(-job, SIGTERM), waitpid(job, NULL, 0);
	job = 0;
	unlink(SYNCING);
	if (powerd_active()) powerd_cmd("unhold sleep-sync", NULL, 0);
}
static void job_start(const char *mode, int wait, int sync) {
	job_stop();
	off_t from = log_size();
	pid_t p = fork();
	if (p == 0) {
		setpgid(0, 0);
		signal(SIGTERM, SIG_DFL);
		draw_job(mode, from, wait, sync);
	}
	if (p > 0) setpgid(p, p), job = p;
}
/* Charger plugged in while asleep: run sleep-sync (e.g. to process pending voice memos) without redrawing the sleep screen. */
static void charger_job(void) {
	job_stop();
	pid_t p = fork();
	if (p == 0) {
		setpgid(0, 0);
		signal(SIGTERM, SIG_DFL);
		wake_sync();
		_exit(0);
	}
	if (p > 0) setpgid(p, p), job = p;
}
static int plug_was = -1;   /* on the charger at the last sleep or wake (-1: not looked yet) */
static time_t alarm_at;   /* the slot asked for (0: none) */
static int secs_to_slot(void) {   /* to 5 s past the next slot (an RTC a second early must not draw the day before),
				   * at least a minute away; config/sleep-test-wake overrides (tests) */
	char p[600], b[32] = "";
	snprintf(p, sizeof(p), "%s/config/sleep-test-wake", cs_home);
	int fd = open(p, O_RDONLY);
	if (fd >= 0) {
		ssize_t k = read(fd, b, sizeof(b) - 1);
		close(fd);
		int t = k > 0 ? atoi(b) : 0;
		if (t >= 60) return t;
	}
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);   /* (the watcher set TZ: Pacific) */
	size_t nslots = screensaver_updates() == 1 ? 1 : sizeof(SLOT_HOURS) / sizeof(*SLOT_HOURS);
	for (int day = 0; day < 2; day++)
		for (size_t i = 0; i < nslots; i++) {
			struct tm t = tm;
			t.tm_mday += day, t.tm_hour = SLOT_HOURS[i], t.tm_min = 0, t.tm_sec = 5, t.tm_isdst = -1;
			time_t at = mktime(&t);
			if (at - now >= 60) return (int)(at - now);
		}
	return 6 * 3600;   /* (not reached) */
}
static void arm(int tick) {
	char cmd[128];
	int s = secs_to_slot();
	alarm_at = time(NULL) + s;
	if (powerd_active()) {
		snprintf(cmd, sizeof(cmd), "rtc +%d", s);
		if (powerd_cmd(cmd, NULL, 0) != 0) logm("sleep: rtc +%d refused (cyberslate-powerd)", s);
		else if (tick <= 1) logm("sleep: wake in %d s (cyberslate-powerd rtc)", s);
		return;
	}
	snprintf(cmd, sizeof(cmd), "lipc-set-prop -i com.lab126.powerd rtcWakeup %d 2>/dev/null", s);
	if (system(cmd) != 0) logm("sleep: rtcWakeup %d refused", s);
	if (tick <= 1) logm("sleep: wake in %d s (rtcWakeup, tick %d)", s, tick);
}

static void sleepd_handle(const char *ev, int arg, const char *raw_line) {
	if (job > 0 && waitpid(job, NULL, WNOHANG) == job) job = 0;
	const char *mode = screensaver_mode();
	int ours = strcmp(mode, "book") != 0;
	if (!strcmp(ev, "goingToScreenSaver")) {
		close(open(run_path("asleep"), O_WRONLY | O_CREAT, 0644));   /* (battlog.c: these minutes are "Asleep") */
		unlink(HIBERNATED);
		logm("sleep: going to sleep: %s", ours ? mode : "Amazon's book cover (nothing of ours)");
		if (!strcmp(mode, "none") && sleep_grab(run_path("sleep-under.watch")) != 0) logm("sleep: none: the screen wasn't grabbed");
		plug_was = batt_charging();
		int boot = ours && sleep_has_data && !sleep_has_data(mode);
		if (boot) logm("sleep: %s has no numbers yet: fetching them first", mode);
		if (ours) job_start(mode, 1, boot);
		else sleepscreen_unsave();
	} else if (!strcmp(ev, "outOfScreenSaver")) {
		unlink(run_path("asleep"));
		alarm_at = 0;
		if (job > 0) logm("sleep: awake: the draw stopped");
		job_stop();
		under_clear();   /* (what was on the screen: not kept past the sleep) */
		ssh_on_wake();
		startup_wake();   /* (Start up › Apps: Apps again if ours died) */
	} else if (!strcmp(ev, "readyToSuspend")) {
		if (wakes(mode)) arm(arg);
		if (job > 0 && access(SYNCING, F_OK) == 0 && !powerd_active()) {   /* (stock powerd: wake sync holds via abortSuspend; cyberslate-powerd uses hold sleep-sync) */
			int r = system("lipc-set-prop -i com.lab126.powerd abortSuspend 1 2>/dev/null");
			logm("sleep: the sync is still running: abortSuspend (tick %d%s)", arg, r ? ", refused" : "");
		}
	} else if (!strcmp(ev, "notReadyToSuspend") || !strcmp(ev, "resuming")) {
		if (access(SYNCING, F_OK) == 0) logm("sleep: powerd: %s (wifid wakes on it)", ev);
	} else if (!strcmp(ev, "suspending")) {   /* (powerd's "mem" or "disk": the battery report's RAM / hibernation) */
		char how[16] = "";
		if (sscanf(raw_line, "%*s \"%15[^\"]\"", how) != 1) sscanf(raw_line, "%*s %15s", how);
		logm("sleep: suspending: %s", !strcmp(how, "disk") ? "disk (hibernation)" : !strcmp(how, "mem") ? "mem (RAM)" : how);
		if (!strcmp(how, "disk")) close(open(HIBERNATED, O_WRONLY | O_CREAT, 0644));   /* (cover.c: this sleep went to disk) */
	} else if (!strcmp(ev, "wakeupFromSuspend")) {
		int pl = batt_charging(), plug_came = pl && plug_was == 0;
		plug_was = pl;
		if (plug_came && !wifi_mode_held() && (!alarm_at || time(NULL) < alarm_at - 30)) {
			usleep(300000);
			if (asleep()) { logm("sleep: woke on the charger after %d s, still asleep: a sync", arg); charger_job(); }
			return;
		}
		if (!wakes(mode)) return;
		/* (every wake says so, the power button's too: only our alarm draws, the button's is Amazon's) */
		if (!alarm_at || time(NULL) < alarm_at - 30) { logm("sleep: woke after %d s, not our alarm", arg); return; }
		alarm_at = 0;
		usleep(300000);
		if (asleep()) logm("sleep: woke after %d s, still asleep: a sync, then %s again", arg, mode), job_start(mode, 0, 1);
	}
}

static void sleepd_loop(void) {
	for (;;) {
		if (powerd_active()) {
			int sfd = powerd_subscribe_fd();
			if (sfd >= 0) {
				logm("sleep: subscribed to cyberslate-powerd");
				FILE *in = fdopen(sfd, "r");
				char line[256];
				while (in && fgets(line, sizeof(line), in)) {
					line[strcspn(line, "\r\n")] = 0;
					if (!strncmp(line, "event sleep", 11)) sleepd_handle("goingToScreenSaver", 0, line);
					else if (!strncmp(line, "event wake", 10)) sleepd_handle("outOfScreenSaver", 0, line);
					else if (!strncmp(line, "event readyToSuspend", 20)) sleepd_handle("readyToSuspend", 0, line);
					else if (!strncmp(line, "event suspending ", 17)) {
						char sline[64];
						snprintf(sline, sizeof(sline), "suspending %s", line + 17);
						sleepd_handle("suspending", 0, sline);
					} else if (!strncmp(line, "event resumed ", 14)) {
						sleepd_handle("wakeupFromSuspend", atoi(line + 14), line);
					}
				}
				if (in) fclose(in);
				else close(sfd);
				logm("sleep: cyberslate-powerd connection ended: rechecking in 2 s");
				sleep(2);
				continue;
			}
			sleep(2);
			continue;
		}
		int p[2];
		if (pipe(p) < 0) { sleep(5); continue; }
		pid_t w = fork();
		if (w == 0) {
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			dup2(p[1], 1);
			close(p[0]), close(p[1]);
			execlp("lipc-wait-event", "lipc-wait-event", "-m", "com.lab126.powerd",
			       "goingToScreenSaver,outOfScreenSaver,wakeupFromSuspend,readyToSuspend,notReadyToSuspend,resuming,suspending",
			       (char *)NULL);
			_exit(127);
		}
		close(p[1]);
		FILE *in = fdopen(p[0], "r");
		char line[256];
		while (in && fgets(line, sizeof(line), in)) {
			char ev[64] = "";
			int arg = 0;
			if (sscanf(line, "%63s %d", ev, &arg) < 1) continue;
			sleepd_handle(ev, arg, line);
		}
		if (in) fclose(in);
		kill(w, SIGTERM), waitpid(w, NULL, 0);
		logm("sleep: lipc-wait-event ended: again in 5 s");
		sleep(5);
	}
}
void sleepd_start(const char *self) {
	snprintf(self_path, sizeof(self_path), "%s", self);
	pid_t parent = getpid();
	if (fork() != 0) return;
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != parent) _exit(0);
	signal(SIGCHLD, SIG_DFL);
	char lp[600];
	snprintf(lp, sizeof(lp), "%s/logs/sleep.txt", cs_home);
	setenv("CYBERSLATE_LOG", lp, 1);
	logm("sleep: watching powerd; the sleep screen is %s", screensaver_mode());
	under_clear();
	if (ssh_stay_on() && !asleep()) ssh_on_wake();   /* (Stay on: SSH back as the watcher starts, a restart of the Kindle too) */
	sleepd_loop();
	_exit(0);
}
