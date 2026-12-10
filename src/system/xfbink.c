/*
 * xfbink.c — the few FBInk calls the kapps toolkit (ui.c) makes, on the Kindle Basic 2024, where
 * our app is an ordinary X window over Amazon's UI. tools/build-rossini.sh compiles ui.c with
 * -Dfbink_open=rb_fbink_open (and the rest), so ui.c's calls land here, in one of two ways
 * (ROSSINI_DRAW, read once at start):
 *
 * direct (the default): FBInk (master, which knows Rossini) on /dev/fb0 does the drawing surface
 *   and the refreshes, with the toolkit's own waveforms — DU for keys and typing, A2 for the
 *   swipe trail, GL16 to settle — as kapps does on the older Kindles. The X window only holds the
 *   place (stacking, the window manager's app state, touch input): background None and no
 *   backing store, so X never draws it and never reports damage in it, and Amazon's window
 *   manager never refreshes our pixels. When a window over ours goes away X sends Expose; the
 *   input process (main.c) turns it into a `wake` line and the app redraws.
 * x11: the "framebuffer" is memory and each refresh is a PutImage of that rect into a painted
 *   window (white, backing store Always); Amazon's window manager refreshes it with waveforms of
 *   its own choosing (GL16-like for everything: slower typing). A flashing refresh also asks it
 *   for a full flash (lab126_flash fidelity 7 = FULL). The first way we did it (2026-10-29).
 *
 * The window is named ROSSINI_WINDOW (`L:A_N:application_PC:N…` = an app, full screen, no status
 * bar). This connection selects no events once it is mapped: input comes from a second
 * connection (main.c's input process), because only one client may select button presses.
 * Direct way: the window is made at init but shown (x_show) only once the first screen has loaded
 * what it shows (the user, 2026-10-30: open faster), so the window manager's show-flash and our first
 * frame come together; the x11 way shows it at once. x_first_frame: the first refresh is logged with
 * the time since main() (rossini_t0).
 *
 * x_rename(): Amazon's winmgr bug workaround (x11 way). When the window that set the draw mode is
 * hidden (Amazon's keyboard, DM:KB, after `;n` was typed in the search bar), clientLayerChanged
 * (lab126LayerLogic.lua) makes the focused window the control client WITHOUT re-applying its
 * draw mode, and setControlClient() then returns early for it: the keyboard's fast mode stays
 * on over the bottom of the screen and winmgr's refreshes there don't show. A name change on the
 * control client re-applies its params (updateControlWindowName → setWindowSpecificParams),
 * so main.c renames the window (a variant, then the real name) once the keyboard has gone.
 *
 * ROSSINI_NOWINDOW (the sleep screen, `rossini sleepscreen`, 2026-11-07): the direct way with no window at all: it
 * draws over Amazon's sleep screen, which stays where it is.
 *
 * Dark mode (the user, 2026-10-29: dark when Amazon's UI is). Amazon's dark mode (winmgr's epdcMode
 * Y8INV) makes the e-ink driver invert everything it puts on the screen, and the framebuffer says so
 * (grayscale = 2, GRAYSCALE_8BIT_INVERTED; Amazon still writes plain greys). FBInk reports that as
 * inverted_grayscale, and the toolkit would write 255 − grey to undo it (meant for Kindles whose fb
 * stores inverted greys): our app stayed light. So rb_fbink_get_state hides the flag (direct way), and
 * the app is dark exactly when Amazon's UI is, switching with it (Amazon's switch runs `xrefresh
 * -root`: Expose → wake → a redraw). While the fb is inverted, refreshes use the waveforms made for
 * white on black, as Amazon's ligl does (get_nightmode_mapping_waveform in libIGLdisplay): GC16 →
 * GCK16; GL16, REAGL, AUTO → GLKW16; DU and A2 as they are.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/ioctl.h>

#include "fbink.h"
#include "ui.h"
#include "x11.h"

XConn xc = {.fd = -1};
uint32_t xwin;
int x_direct;   /* the direct way (see the top) */
static uint32_t xgc, flash_atom, wm_protocols, net_wm_ping;
static char wname[200];
static unsigned char *mem;
static int w, h;

double rossini_t0;   /* main()'s now_ms() */
static int shown;
/* the window: made (PAINTED: the x11 way), shown later by x_show */
static int window_up(int painted) {
	if (x_open(&xc) < 0) { logm("x11: can't connect to X"); return -1; }
	w = xc.width, h = xc.height;
	flash_atom = x_intern(&xc, "lab126_flash");
	wm_protocols = x_intern(&xc, "WM_PROTOCOLS"), net_wm_ping = x_intern(&xc, "_NET_WM_PING");
	xwin = x_new_id(&xc), xgc = x_new_id(&xc);
	snprintf(wname, sizeof(wname), "%s", env_or("ROSSINI_WINDOW", "L:A_N:application_PC:N_ID:com.kindlehacking.app_O:U"));
	if (x_create_window(&xc, xwin, w, h, XM_STRUCTURE, painted) < 0 || x_set_name(&xc, xwin, wname) < 0 ||
	    x_create_gc(&xc, xgc, xwin) < 0) {
		logm("x11: can't create the window");
		return -1;
	}
	logm("x11: window 0x%x, %dx%d, %s, \"%s\"", xwin, w, h, painted ? "painted (x11 way)" : "unpainted (direct way)", wname);
	return 0;
}
/* map it and wait (up to 3 s) for the window manager to have it */
int x_show(void) {
	if (shown || xc.fd < 0) return 0;
	shown = 1;
	double t = now_ms();
	if (x_map(&xc, xwin) < 0) return -1;
	uint8_t ev[32];
	int mapped = 0;
	for (int i = 0; i < 30 && !mapped; i++) {
		int r = x_next_event(&xc, ev, 100);
		if (r < 0) return -1;
		if (r > 0 && (ev[0] & 0x7f) == XE_MAP) mapped = 1;
	}
	logm("x11: %s in %.0f ms (%.0f ms after start)", mapped ? "shown" : "NOT mapped yet", now_ms() - t, now_ms() - rossini_t0);
	x_select_input(&xc, xwin, 0);
	x_sync(&xc);
	return 0;
}

void x_rename(void) {   /* see the top: re-apply our draw mode */
	char v[220];
	snprintf(v, sizeof(v), "%s_R:1", wname);
	if (xc.fd < 0 || x_set_name(&xc, xwin, v) < 0 || x_set_name(&xc, xwin, wname) < 0) return;
	x_sync(&xc);
}

int rb_fbink_open(void) {
	x_direct = strcmp(env_or("ROSSINI_DRAW", "direct"), "x11") != 0;
	return x_direct ? fbink_open() : 0;
}
int rb_fbink_close(int fd) {
	int r = x_direct ? fbink_close(fd) : 0;
	x_close(&xc);   /* the window goes with the connection */
	return r;
}
int rb_fbink_init(int fd, const FBInkConfig *c) {
	if (xc.fd >= 0) return x_direct ? fbink_init(fd, c) : 0;
	if (x_direct) {
		if (fbink_init(fd, c) < 0) { logm("fbink: init failed"); return -1; }
		if (getenv("ROSSINI_NOWINDOW")) return 0;   /* (the sleep screen: no window, nothing of X's; sleepscreen.c) */
		return window_up(0);
	}
	if (window_up(1) < 0 || x_show() < 0) return -1;
	if (xc.depth != 8) { logm("x11: screen depth %d, not 8", xc.depth); return -1; }
	mem = malloc((size_t)w * h);
	if (!mem) return -1;
	memset(mem, 0xFF, (size_t)w * h);
	return 0;
}
int rb_fbink_reinit(int fd, const FBInkConfig *c) {
	if (!x_direct) return 0;
	int r = fbink_reinit(fd, c);
	return r < 0 ? r : 0;
}

void rb_fbink_get_state(const FBInkConfig *c, FBInkState *s) {
	if (x_direct) {
		fbink_get_state(c, s);
		s->inverted_grayscale = false;   /* (dark mode: see the top) */
		return;
	}
	memset(s, 0, sizeof(*s));
	s->screen_width = (uint32_t)w, s->screen_height = (uint32_t)h, s->scanline_stride = (uint32_t)w;
	s->bpp = 8, s->screen_dpi = 300;
	snprintf(s->device_name, sizeof(s->device_name), "Kindle KB24");
	snprintf(s->device_codename, sizeof(s->device_codename), "rossini (X11)");
}
unsigned char *rb_fbink_get_fb_pointer(int fd, size_t *size) {
	if (x_direct) return fbink_get_fb_pointer(fd, size);
	*size = (size_t)w * h;
	return mem;
}

/* Amazon's dark mode is on now: the driver inverts what it shows (asked each refresh: it can change any time) */
static int dark_switched;   /* it changed while we were up: winmgr is waiting for a repaint (below) */
static int fb_dark(int fd) {
	static int was = -1;
	struct fb_var_screeninfo v;
	int dark = ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && v.bits_per_pixel == 8 && v.grayscale == 2;
	if (dark != was) logm("fb: %s", dark ? "inverted (Amazon's dark mode): white-on-black waveforms" : "plain");
	if (was >= 0 && dark != was) dark_switched = 1;
	was = dark;
	return dark;
}
/* After a dark-mode switch winmgr pauses the screen ("liglFlash trigger for EPDC mode switch") and swallows every tap
 * (tapHandledByWinMgr reason=screenPaused) until the root repaints, or for 7 s (T0 expired): our window is never
 * painted through X (the direct way), so it always waited the 7 s (the user, 2026-11-07: "a few second pause after
 * toggling dark mode"). Paint it once: the frame as it is, through X, then the flash request a painted window sends */
extern unsigned char *fb;
extern int W, H, stride;
static void dark_repaint(void) {
	dark_switched = 0;
	if (xc.fd < 0 || !fb || !shown) return;
	double t = now_ms();
	x_put_image(&xc, xwin, xgc, fb, stride, 0, 0, W, H, W, H);
	if (flash_atom) {
		uint8_t d[20] = {0};
		d[4] = W & 255, d[5] = W >> 8 & 255, d[6] = H & 255, d[7] = H >> 8 & 255;
		d[8] = 7;   /* FULL */
		x_wm_message(&xc, xwin, flash_atom, d);
	}
	x_sync(&xc);
	logm("fb: dark mode switched: the frame painted through X for winmgr (%.0f ms)", now_ms() - t);
}
/* After a wake (the direct way): the sleep screen's window hiding leaves winmgr two flash triggers, the whole root to
 * be damaged and our window's next draw, waiting SCREENSAVER_DAMAGE_TIMEOUT (5 s) for X damage we never make, then a
 * SLOW_WHITE full flash (/etc/xdg/awesome/lab126_ligl.lua: "flashTimeoutExpired"; the user, 2026-11-11: the flash
 * ~5 s after every wake). Our window copied onto itself by the server: nothing changes, all of it is damaged, the
 * triggers are met and winmgr's flash comes now, over the frame just drawn, as on Amazon's side */
void rb_x_damage_all(void) {
	if (!x_direct || xc.fd < 0 || !shown) return;
	x_copy_area(&xc, xwin, xwin, xgc, 0, 0, 0, 0, w, h);
	x_sync(&xc);
}
/* The wake watch (the user, 2026-11-11: after a 43-minute sleep, a real suspend, Apps came back half drawn until a tap
 * redrew it; the syslog of that wake had rotated away). From the wake's repaint on, a copy of the frame as we last
 * refreshed it; main.c compares the fb with it a few times in the next seconds: anything else writing our window's
 * pixels (Amazon's restore of the frame from before the sleep, X) shows as a difference. Direct way only. */
static unsigned char *wk_snap;
static int wk_on;
void rb_watch(int on) {
	if (on && !wk_snap && fb) wk_snap = malloc((size_t)stride * H);
	wk_on = on && wk_snap && x_direct;
	if (wk_on) memcpy(wk_snap, fb, (size_t)stride * H);
}
/* pixels that differ from what we last refreshed, and their box (device px); 0: the frame held */
long rb_watch_check(int *x0, int *y0, int *x1, int *y1) {
	if (!wk_on) return 0;
	long n = 0;
	*x0 = W, *y0 = H, *x1 = *y1 = -1;
	for (int y = 0; y < H; y++) {
		const unsigned char *a = fb + (size_t)y * stride, *b = wk_snap + (size_t)y * stride;
		if (!memcmp(a, b, (size_t)W)) continue;
		for (int x = 0; x < W; x++)
			if (a[x] != b[x]) {
				n++;
				if (x < *x0) *x0 = x;
				if (x > *x1) *x1 = x;
				if (y < *y0) *y0 = y;
				*y1 = y;
			}
	}
	return n;
}
/* both frames to files (raw 8-bit greys, stride x H), for a look on the Mac */
void rb_watch_dump(const char *seen, const char *ours) {
	if (!wk_on) return;
	FILE *f;
	if ((f = fopen(seen, "wb"))) fwrite(fb, 1, (size_t)stride * H, f), fclose(f);
	if ((f = fopen(ours, "wb"))) fwrite(wk_snap, 1, (size_t)stride * H, f), fclose(f);
}

/* What X sends this connection (main.c's tick, once a second; the x11 way after each refresh too). After a show, a
 * sleep or a wake winmgr may wait for damage from our window; when none comes ("Damage not satisfied … sending ping")
 * it pings the window (_NET_WM_PING: a ClientMessage to the window's creator, us) and, unanswered, logs "Request with
 * timestamp timed out … client_pid = 0" and runs /usr/bin/handle_freeze, which fills the syslog with xwininfo, top and
 * vmstat (2026-11-11: after nearly every sleep; the syslog rotated in minutes and lost a wake we wanted to read). The
 * answer, as EWMH says: the same message back to the root with the root as its window. Anything else is dropped. */
void rb_x_events(void) {
	static int answered;
	uint8_t ev[32];
	if (xc.fd < 0) return;
	while (x_next_event(&xc, ev, 0) > 0) {
		if ((ev[0] & 0x7f) != 33 || !net_wm_ping || x_g32(ev + 8) != wm_protocols || x_g32(ev + 12) != net_wm_ping) continue;
		ev[0] = 33;
		ev[4] = xc.root & 255, ev[5] = xc.root >> 8 & 255, ev[6] = xc.root >> 16 & 255, ev[7] = xc.root >> 24 & 255;
		x_send_event(&xc, xc.root, 0x100000 | 0x80000, ev);   /* (SubstructureRedirect|Notify) */
		if (++answered <= 3 || answered % 50 == 0) logm("x11: answered winmgr's ping (%d so far)", answered);
	}
}

/* for draw.c's panel_inverted: the same question, on a descriptor of its own (the X way has no fb one) */
int rb_panel_inverted(void) {
	static int fd = -2;
	if (fd == -2) fd = open("/dev/fb0", O_RDONLY);
	return fd >= 0 && fb_dark(fd);
}
/* asleep (Start up › Apps: we stay through the sleep; main.c sets it at `power 1`, clears it at `power 0` and the wake
 * line): no refresh reaches the panel, so nothing of ours shows over the sleep screen (2026-11-11, the user: "when it's
 * on the sleep screen the wifi and battery icon show up on the top right": the header's slot repainted itself as Wi-Fi
 * went off 100 s in, or the battery moved). The pixels still land in the fb; the wake's redraw paints them all again */
int rb_hold_refresh, rb_held;
int rb_cover_hold, rb_cover_held;   /* (shell.c: another X window covers us partly/fully: never paint over it) */
double rb_last_refresh_at;          /* now_ms() of the last direct fbink_refresh sent to the panel */
int rb_fbink_refresh(int fd, uint32_t top, uint32_t left, uint32_t ww, uint32_t hh, const FBInkConfig *c) {
	static int first = 1;
	if (rb_hold_refresh) {
		if (!rb_held++) logm("asleep: a refresh held back (%u,%u %ux%u), and any more till the wake", left, top, ww, hh);
		return 0;
	}
	if (rb_cover_hold) {
		if (!rb_cover_held++) logm("x11: a refresh held back while covered (%u,%u %ux%u), and any more till seen", left, top, ww, hh);
		return 0;
	}
	if (first) first = 0, logm("first frame %.0f ms after start", now_ms() - rossini_t0);
	if (x_direct) {
		int dk = fb_dark(fd), r;
		if (!dk) r = fbink_refresh(fd, top, left, ww, hh, c);
		else {
			FBInkConfig d = *c;
			if (c->wfm_mode == WFM_GC16) d.wfm_mode = WFM_GCK16;
			else if (c->wfm_mode == WFM_GL16 || c->wfm_mode == WFM_REAGL || c->wfm_mode == WFM_AUTO) d.wfm_mode = WFM_GLKW16;
			r = fbink_refresh(fd, top, left, ww, hh, &d);
		}
		if (dark_switched) dark_repaint();
		rb_last_refresh_at = now_ms();
		if (r < 0 && wk_on) logm("fb: a refresh failed (%d) while the wake is watched", r);
		if (wk_on) memcpy(wk_snap, fb, (size_t)stride * H);   /* (what the panel was asked to show) */
		return r;
	}
	if (xc.fd < 0) return -1;
	x_put_image(&xc, xwin, xgc, mem, w, (int)left, (int)top, (int)ww, (int)hh, w, h);
	if (c->is_flashing && flash_atom) {
		uint8_t d[20] = {0};
		d[0] = left & 255, d[1] = left >> 8 & 255, d[2] = top & 255, d[3] = top >> 8 & 255;
		d[4] = ww & 255, d[5] = ww >> 8 & 255, d[6] = hh & 255, d[7] = hh >> 8 & 255;
		d[8] = 7;   /* FULL */
		x_wm_message(&xc, xwin, flash_atom, d);
	}
	rb_x_events();   /* (we select nothing: errors, or winmgr's ping) */
	if (xc.fd < 0) {
		logm("x11: lost the connection");
		quit = 1;
		return -1;
	}
	return 0;
}
/* the toolkit waits before deep cleans and on exit */
int rb_fbink_wait_for_complete(int fd, uint32_t m) { return x_direct ? fbink_wait_for_complete(fd, m) : x_sync(&xc); }
uint32_t rb_fbink_get_last_marker(void) { return x_direct ? fbink_get_last_marker() : 1; }
