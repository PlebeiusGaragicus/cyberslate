/*
 * host_stubs.c — stubs for the macOS host build (tools/build.sh --host) standing in for xfbink.c (direct /dev/fb0
 * FBInk backend) and hwkbd.c (Bluetooth keyboard / page-button reader), which require Linux's framebuffer and evdev.
 * src/toolkit/host_fbink.c provides the in-memory framebuffer for `cyberslate-host shot` and tap tests.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "cyberslate.h"

/* xfbink.c */
int rb_hold_refresh, rb_held;
double rb_last_refresh_at;
double cyberslate_t0;
static int host_dark_state = -1;
int rb_panel_inverted(void) {
	if (host_dark_state >= 0) return host_dark_state;
	return getenv("CYBERSLATE_FAKE_DARK") != NULL;
}
int rb_dark_get(void) { return rb_panel_inverted() ? 1 : 0; }
int rb_dark_set(int on) {
	host_dark_state = on ? 1 : 0;
	logm("fb: direct dark mode %s (host)", host_dark_state ? "on" : "off");
	redraw(RD_FULL);
	return 0;
}

/* hwkbd.c */
void uhid_allow(void) {}
int hwkbd_present(void) { return 0; }
int hwkbd_has_pagekeys(void) { const char *e = getenv("CYBERSLATE_PAGEKEYS"); return e && e[0] == '1'; }
void hwkbd_run(int fifo_fd) { (void)fifo_fd; }
int hwkbd_ctx_open(void) { return 0; }
int hwkbd_ctx_pk_fd(void) { return -1; }
int hwkbd_ctx_kbd_fd(void) { return -1; }
int hwkbd_ctx_poll_hotplug(void) { return -1; }
void hwkbd_ctx_step_pk(void) {}
int hwkbd_ctx_step_kbd(void) { return -1; }
void hwkbd_ctx_close(void) {}

/* Fixed or shifted clock (SHOT_NOW=EPOCH or EPOCH@WALL) for deterministic screenshot renders and replays. */
time_t time(time_t *t) {
	static long long fixed = -1, wall0 = 0;
	if (fixed < 0) {
		const char *e = getenv("SHOT_NOW");
		fixed = e && *e ? atoll(e) : 0;
		const char *at = e ? strchr(e, '@') : NULL;
		if (at) wall0 = atoll(at + 1);
	}
	time_t v = (time_t)fixed;
	if (!fixed || wall0) {
		struct timeval tv;
		gettimeofday(&tv, NULL);
		v = fixed ? (time_t)(fixed + tv.tv_sec - wall0) : tv.tv_sec;
	}
	if (t) *t = v;
	return v;
}
