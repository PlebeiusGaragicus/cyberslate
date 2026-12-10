/*
 * host_stubs.c — the Mac build only (tools/build-rossini.sh --host, 2026-11-12): what xfbink.c (the X window and
 * FBInk's front), watch.c (the gesture watcher) and hwkbd.c (the Bluetooth keyboard's reader) give the rest. Those three
 * need Linux's framebuffer and input devices and are left out there; rossini/src/toolkit/host_fbink.c is the framebuffer
 * (memory). Nothing here does anything: `rossini-host shot` draws a screen and saves it, with no window and no input.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "rossini.h"

/* xfbink.c */
uint32_t xwin;
int x_direct = 1, rb_hold_refresh, rb_held, rb_cover_hold, rb_cover_held;
double rb_last_refresh_at;
double rossini_t0;
void x_rename(void) {}
int x_show(void) { return 0; }
void rb_x_damage_all(void) {}
void rb_x_events(void) {}
int rb_panel_inverted(void) { return getenv("KAPPS_FAKE_DARK") != NULL; }   /* (the Mac: a picture as the Basic in dark mode draws it, before the panel inverts it) */
void rb_watch(int on) { (void)on; }
long rb_watch_check(int *x0, int *y0, int *x1, int *y1) { return *x0 = *y0 = *x1 = *y1 = 0; }
void rb_watch_dump(const char *seen, const char *ours) { (void)seen, (void)ours; }

/* watch.c */
void (*watch_started)(const char *launch);
int watch_main(int argc, char **argv) {
	(void)argc, (void)argv;
	fprintf(stderr, "rossini-host: no gesture watcher on the Mac\n");
	return 2;
}

/* hwkbd.c */
void uhid_allow(void) {}
int hwkbd_present(void) { return 0; }
void hwkbd_run(int fifo_fd) { (void)fifo_fd; }

/* A fixed clock (tools/shots-rossini.sh sets SHOT_NOW, an epoch): this program's own calls to time() get it, so the
 * same code draws the same pixels on any day (the dates, Today, the Calendar). Not set: the real time.
 * "EPOCH@WALL": a clock that runs, reading EPOCH at the real time WALL (tools/vibe-replay.py: a build played again on
 * the day it was made, its seconds counted; slate.py's Python clock the same). */
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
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
