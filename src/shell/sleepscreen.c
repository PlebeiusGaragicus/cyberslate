/*
 * sleepscreen.c — sleep frame capture/saving, scheduled RTC wake calculation, SSH wake resume,
 * and sleep-wake Wi-Fi helpers (pure-Linux cyberslate-powerd/netd).
 *
 * Sleep-screen rendering runs directly inside the Shell process on powerd's `sleep_prepare` handshake
 * (shell.c: shell_render_sleepscreen) and after scheduled `rtc_wake` syncs (power_state.c).
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "plat.h"
#include "screensaver.h"
#include "ssh.h"

void logm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *env_or(const char *name, const char *def);
extern const char *cs_home;
extern int inv_gray;
double now_ms(void);
int powerd_active(void);
int powerd_cmd(const char *cmd, char *reply, size_t n);
int powerd_state(char *out, size_t n);
int netd_active(void);
int netd_cmd(const char *cmd, char *reply, size_t n);
int netd_status(int *radio, char *state, size_t sn, int *sig, char *ssid, size_t ssidn, char *ip, size_t ipn);
int sleepscreen_save(const unsigned char *px, int w, int h, int stride);
void sleepscreen_unsave(void);
int sleep_grab_fb(const char *path, const unsigned char *px, int w, int h, int stride, int rot);
int sleep_mode_wakes(const char *mode);
int sleep_next_wake_s(void);
void sleep_ssh_resume_on_wake(void);
int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

static const int SLOT_HOURS[] = {0, 6, 12, 18};   /* scheduled wake hours (local time); Midnight uses only 00:00 */
const char *sleep_wake_modes = "today";
int (*sleep_has_data)(const char *mode);
int (*sleep_mode_syncs)(const char *mode);
int (*sleep_ssh_may_start)(void);
int sleep_ssh_on_wake_file = 1;

/* Save the last rendered sleep frame (255=white greyscale) to RAM (run_path("last-sleep.png")) for lockscreen.c blur. */
int sleepscreen_save(const unsigned char *px, int w, int h, int stride) {
	if (!px || w < 1 || h < 1 || stride < w) return -1;
	char tmp[320];
	const char *dst = run_path("last-sleep.png");
	snprintf(tmp, sizeof(tmp), "%s.%d", dst, (int)getpid());
	const unsigned char *src = px;
	int sstride = stride;
	unsigned char *inv = NULL;
	if (inv_gray) {
		inv = malloc((size_t)w * (size_t)h);
		if (inv) {
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
					inv[(size_t)y * (size_t)w + (size_t)x] = (unsigned char)(255 - px[(size_t)y * (size_t)stride + (size_t)x]);
			src = inv;
			sstride = w;
		}
	}
	int ok = stbi_write_png(tmp, w, h, 1, src, sstride);
	free(inv);
	if (!ok) { unlink(tmp); logm("sleep: the frame wasn't saved"); return -1; }
	if (rename(tmp, dst) != 0) { unlink(tmp); return -1; }
	return 0;
}

void sleepscreen_unsave(void) {
	unlink(run_path("last-sleep.png"));
}

/* Snapshot the Shell's live 8-bit greyscale framebuffer directly into "RSU1" (works identically on Kobo and host). */
int sleep_grab_fb(const char *path, const unsigned char *px, int w, int h, int stride, int rot) {
	if (!path || !px || w < 1 || h < 1 || stride < w) return -1;
	char tmp[320];
	snprintf(tmp, sizeof(tmp), "%s.%d", path, (int)getpid());
	int o = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (o < 0) return -1;
	int32_t hd[5] = {0x31555352, (int32_t)w, (int32_t)h, (int32_t)stride, (int32_t)rot};
	size_t sz = (size_t)stride * (size_t)h;
	int ok = write(o, hd, sizeof(hd)) == (ssize_t)sizeof(hd) && write(o, px, sz) == (ssize_t)sz;
	close(o);
	if (ok && rename(tmp, path) == 0) return 0;
	unlink(tmp);
	return -1;
}

int sleep_mode_wakes(const char *mode) {
	if (!mode || !*mode || wifi_mode_held()) return 0;
	if (screensaver_updates() <= 0) return 0;
	size_t n = strlen(mode);
	for (const char *w = sleep_wake_modes; w && (w = strstr(w, mode)); w += n)
		if ((w == sleep_wake_modes || w[-1] == ' ') && (w[n] == ' ' || !w[n])) return 1;
	if (sleep_mode_syncs && sleep_mode_syncs(mode)) return 1;
	return 0;
}

/* Seconds until 5 s past the next scheduled update slot (0 when scheduled updates are off or held off). */
int sleep_next_wake_s(void) {
	const char *mode = screensaver_mode();
	if (!sleep_mode_wakes(mode)) return 0;
	const char *ev = getenv("CYBERSLATE_SLEEP_TEST_WAKE");
	if (ev && atoi(ev) > 0) return atoi(ev);
	if (cs_home) {
		char p[600], b[32] = "";
		snprintf(p, sizeof(p), "%s/config/sleep-test-wake", cs_home);
		int fd = open(p, O_RDONLY);
		if (fd >= 0) {
			ssize_t k = read(fd, b, sizeof(b) - 1);
			close(fd);
			int t = k > 0 ? atoi(b) : 0;
			if (t >= 60) return t;
		}
	}
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	size_t nslots = screensaver_updates() == 1 ? 1 : sizeof(SLOT_HOURS) / sizeof(*SLOT_HOURS);
	for (int day = 0; day < 2; day++) {
		for (size_t i = 0; i < nslots; i++) {
			struct tm t = tm;
			t.tm_mday += day, t.tm_hour = SLOT_HOURS[i], t.tm_min = 0, t.tm_sec = 5, t.tm_isdst = -1;
			time_t at = mktime(&t);
			if (at - now >= 60) return (int)(at - now);
		}
	}
	return 6 * 3600;
}

#define SSH_RESUME "/var/run/kssh.resume"
void sleep_ssh_resume_on_wake(void) {
	int resume = access(SSH_RESUME, F_OK) == 0;
	if (resume) unlink(SSH_RESUME);
	int stay = ssh_stay_on();
	const char *wf = ssh_wake_file;
	const char *sc = ssh_ctl_script();
	int on_wake = sleep_ssh_on_wake_file && wf && access(wf, F_OK) == 0;
	if ((!resume && !stay && !on_wake) || ssh_is_running()) return;
	if (wifi_mode_held()) {
		logm("sleep: awake: SSH not back (%s): %s holds Wi-Fi off",
		     stay ? "Stay on" : resume ? "it was on at the sleep" : "ssh-on-wake", wifi_mode_held());
		return;
	}
	if (sleep_ssh_may_start && !sleep_ssh_may_start()) {
		logm("sleep: awake: SSH not back (%s): Wi-Fi is held off by the user",
		     stay ? "Stay on" : resume ? "it was on at the sleep" : "ssh-on-wake");
		return;
	}
	if (!sc || access(sc, F_OK) != 0) return;
	logm("sleep: awake: SSH back on (%s; %s)",
	     stay ? "Stay on" : resume ? "it was on at the sleep" : "ssh-on-wake",
	     stay ? "it stays" : "it stops after 10 min with no login");
	pid_t p = fork();
	if (p == 0) {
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
