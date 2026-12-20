/*
 * sleepscreen.c — sleep frame capture/saving and sleep-wake Wi-Fi helpers (pure-Linux cyberslate-powerd/netd).
 * (Phase 3 will fold sleep-screen rendering directly into the Shell on powerd's sleep_prepare event.)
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
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "plat.h"

void logm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *env_or(const char *name, const char *def);
extern const char *cs_home;
double now_ms(void);
const char *screensaver_mode(void);
int screensaver_updates(void);
int powerd_active(void);
int powerd_cmd(const char *cmd, char *reply, size_t n);
int powerd_state(char *out, size_t n);
int netd_active(void);
int netd_cmd(const char *cmd, char *reply, size_t n);
int netd_status(int *radio, char *state, size_t sn, int *sig, char *ssid, size_t ssidn, char *ip, size_t ipn);
int sleepscreen_save(const unsigned char *px, int w, int h, int stride);
void sleepscreen_unsave(void);
int sleep_grab(const char *path);
int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

const char *sleep_wake_modes = "today";
int (*sleep_has_data)(const char *mode);
int (*sleep_mode_syncs)(const char *mode);
int (*sleep_ssh_may_start)(void);
int sleep_ssh_on_wake_file = 1;

/* Save the last rendered sleep frame to RAM (run_path("last-sleep.png")) for lockscreen.c blur. */
int sleepscreen_save(const unsigned char *px, int w, int h, int stride) {
	char tmp[320];
	const char *dst = run_path("last-sleep.png");
	snprintf(tmp, sizeof(tmp), "%s.%d", dst, (int)getpid());
	if (!stbi_write_png(tmp, w, h, 1, px, stride)) { unlink(tmp); logm("sleep: the frame wasn't saved"); return -1; }
	if (rename(tmp, dst) != 0) { unlink(tmp); return -1; }
	return 0;
}

void sleepscreen_unsave(void) {
	unlink(run_path("last-sleep.png"));
}

/* Snapshot /dev/fb0 (supports both 32-bpp RGBA on Kobo Kaleido 3 and 8-bpp greyscale) into "RSU1" grey file. */
int sleep_grab(const char *path) {
#ifndef __linux__
	(void)path;
	return -1;
#else
	int fd = open("/dev/fb0", O_RDONLY), r = -1;
	if (fd < 0) return -1;
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && ioctl(fd, FBIOGET_FSCREENINFO, &f) == 0 &&
	    (v.bits_per_pixel == 8 || v.bits_per_pixel == 32)) {
		size_t hsz = (size_t)f.line_length * v.yres;
		unsigned char *raw = malloc(hsz);
		if (raw && pread(fd, raw, hsz, (off_t)v.yoffset * f.line_length) == (ssize_t)hsz) {
			unsigned char *gray = raw;
			int32_t gstride = (int32_t)f.line_length;
			if (v.bits_per_pixel == 32) {
				gray = malloc((size_t)v.xres * v.yres);
				gstride = (int32_t)v.xres;
				if (gray) {
					unsigned ro = v.red.offset, go = v.green.offset, bo = v.blue.offset;
					for (unsigned y = 0; y < v.yres; y++) {
						const uint32_t *src = (const uint32_t *)(raw + (size_t)y * f.line_length);
						unsigned char *dst = gray + (size_t)y * v.xres;
						for (unsigned x = 0; x < v.xres; x++) {
							uint32_t p = src[x];
							unsigned rr = (p >> ro) & 0xFF, gg = (p >> go) & 0xFF, bb = (p >> bo) & 0xFF;
							dst[x] = (unsigned char)((rr * 77 + gg * 150 + bb * 29) >> 8);
						}
					}
				}
			}
			if (gray) {
				size_t gsz = (size_t)gstride * v.yres;
				char tmp[300];
				snprintf(tmp, sizeof(tmp), "%s.%d", path, (int)getpid());
				int o = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
				int32_t hd[5] = {0x31555352, (int32_t)v.xres, (int32_t)v.yres, gstride, (int32_t)v.rotate};
				if (o >= 0) {
					int ok = write(o, hd, sizeof(hd)) == (ssize_t)sizeof(hd) && write(o, gray, gsz) == (ssize_t)gsz;
					close(o);
					if (ok && rename(tmp, path) == 0) r = 0;
					else unlink(tmp);
				}
				if (gray != raw) free(gray);
			}
		}
		free(raw);
	}
	close(fd);
	return r;
#endif
}

#define WAKE_WIFI_S 45
int sleep_wifi_up(int *was, char *seen, size_t sn) {
	if (!netd_active()) return 0;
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

void sleep_wifi_done(int was) {
	if (was == 0 && netd_active()) netd_cmd("off", NULL, 0);
}
