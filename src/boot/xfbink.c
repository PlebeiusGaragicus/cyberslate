/*
 * xfbink.c — the few FBInk calls the kapps toolkit (ui.c) makes, on the Kindle Basic 2024, where
 * our app is an ordinary X window over Amazon's UI. tools/build.sh compiles ui.c with
 * -Dfbink_open=rb_fbink_open (and the rest), so ui.c's calls land here, in one of two ways
 * (CYBERSLATE_DRAW, read once at start):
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
 *   for a full flash (lab126_flash fidelity 7 = FULL).
 *
 * The window is named CYBERSLATE_WINDOW (`L:A_N:application_PC:N…` = an app, full screen, no status
 * bar). This connection selects no events once it is mapped: input comes from a second
 * connection (main.c's input process), because only one client may select button presses.
 * Direct way: the window is made at init but shown (x_show) only once the first screen has loaded
 * its content, so the window manager's show-flash and our first frame arrive together for faster
 * startup; the x11 way shows it at once. x_first_frame: the first refresh is logged with
 * the time since main() (cyberslate_t0).
 *
 * x_rename(): Amazon's winmgr bug workaround (x11 way). When the window that set the draw mode is
 * hidden (Amazon's keyboard, DM:KB, after `;n` was typed in the search bar), clientLayerChanged
 * (lab126LayerLogic.lua) makes the focused window the control client WITHOUT re-applying its
 * draw mode, and setControlClient() then returns early for it: the keyboard's fast mode stays
 * on over the bottom of the screen and winmgr's refreshes there don't show. A name change on the
 * control client re-applies its params (updateControlWindowName → setWindowSpecificParams),
 * so main.c renames the window (a variant, then the real name) once the keyboard has gone.
 *
 * CYBERSLATE_NOWINDOW (the sleep screen, `rossini sleepscreen`): the direct way with no window at all: it
 * draws over Amazon's sleep screen, which stays where it is.
 *
 * Dark mode (follows Amazon's UI dark mode). Amazon's dark mode (winmgr's epdcMode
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
#include <unistd.h>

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
/* 32-bpp direct framebuffer (e.g. Kaleido 3 /dev/fb0): ui.c draws into 8-bit greyscale `mem`,
 * and rb_fbink_refresh() blits each dirty rect into mmap'd 32-bpp `hw_fb` before refreshing. */
static int fb32, hw_stride, soft_dark;
static unsigned char *hw_fb;
static unsigned r_off = 0, g_off = 8, b_off = 16, a_off = 24;

static int fb32_setup(int fd, const FBInkConfig *c) {
	FBInkState st;
	fbink_get_state(c, &st);
	if (st.bpp != 32) {
		fb32 = 0;
		hw_fb = NULL;
		return 0;
	}
	size_t hsz = 0;
	hw_fb = fbink_get_fb_pointer(fd, &hsz);
	w = (int)st.screen_width, h = (int)st.screen_height, hw_stride = (int)st.scanline_stride;
	if (!hw_fb || w <= 0 || h <= 0 || (size_t)hw_stride * (size_t)h > hsz) {
		logm("fb32: bad hardware framebuffer (%dx%d stride %d size %zu)", w, h, hw_stride, hsz);
		return -1;
	}
	struct fb_var_screeninfo v;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && v.bits_per_pixel == 32) {
		r_off = v.red.offset, g_off = v.green.offset, b_off = v.blue.offset;
		a_off = v.transp.length ? v.transp.offset : 24;
	}
	free(mem);
	mem = malloc((size_t)w * (size_t)h);
	if (!mem) return -1;
	memset(mem, 0xFF, (size_t)w * (size_t)h);
	free(fb_rgb), free(fb_rgb_tag), free(fb_rgb_luma);
	fb_rgb = fb_rgb_tag = fb_rgb_luma = NULL;
	fb_rgb_on = 0;
	if (st.has_color_panel) {
		size_t npix = (size_t)w * (size_t)h;
		fb_rgb = malloc(npix * 3u);
		fb_rgb_tag = calloc(npix, 1);
		fb_rgb_luma = malloc(npix);
		if (!fb_rgb || !fb_rgb_tag || !fb_rgb_luma) {
			free(fb_rgb), free(fb_rgb_tag), free(fb_rgb_luma);
			fb_rgb = fb_rgb_tag = fb_rgb_luma = NULL;
		}
	}
	fb32 = 1;
	logm("fb32: %dx%d 32bpp shadow (stride %d, RGBA=%u/%u/%u/%u, color=%d)",
	     w, h, hw_stride, r_off, g_off, b_off, a_off, fb_rgb != NULL);
	return 0;
}

static void fb32_blit(uint32_t top, uint32_t left, uint32_t ww, uint32_t hh) {
	if (!fb32 || !hw_fb || !mem) return;
	if (ww == 0) ww = (uint32_t)w;
	if (hh == 0) hh = (uint32_t)h;
	uint32_t x0 = left < (uint32_t)w ? left : (uint32_t)w;
	uint32_t y0 = top < (uint32_t)h ? top : (uint32_t)h;
	uint32_t x1 = left + ww < (uint32_t)w ? left + ww : (uint32_t)w;
	uint32_t y1 = top + hh < (uint32_t)h ? top + hh : (uint32_t)h;
	uint32_t amask = 0xFFu << a_off;
	int has_rgb = fb_rgb_on && fb_rgb && fb_rgb_tag && fb_rgb_luma;
	for (uint32_t y = y0; y < y1; y++) {
		size_t row_off = (size_t)y * (size_t)w + x0;
		const unsigned char *src = mem + row_off;
		uint32_t *dst = (uint32_t *)(hw_fb + (size_t)y * (size_t)hw_stride) + x0;
		if (!has_rgb) {
			for (uint32_t x = 0, n = x1 - x0; x < n; x++) {
				uint32_t g = soft_dark ? (uint32_t)(255u - src[x]) : (uint32_t)src[x];
				dst[x] = amask | (g << r_off) | (g << g_off) | (g << b_off);
			}
		} else {
			const unsigned char *tag = fb_rgb_tag + row_off;
			const unsigned char *lum = fb_rgb_luma + row_off;
			const unsigned char *rgb = fb_rgb + row_off * 3u;
			for (uint32_t x = 0, n = x1 - x0; x < n; x++) {
				if (tag[x] && src[x] == lum[x]) {
					const unsigned char *c = rgb + (size_t)x * 3u;
					dst[x] = amask | ((uint32_t)c[0] << r_off) | ((uint32_t)c[1] << g_off) | ((uint32_t)c[2] << b_off);
				} else {
					uint32_t g = soft_dark ? (uint32_t)(255u - src[x]) : (uint32_t)src[x];
					dst[x] = amask | (g << r_off) | (g << g_off) | (g << b_off);
				}
			}
		}
	}
}

double cyberslate_t0;   /* main()'s now_ms() */
static int shown;
/* the window: made (PAINTED: the x11 way), shown later by x_show */
static int window_up(int painted) {
	if (x_open(&xc) < 0) { logm("x11: can't connect to X"); return -1; }
	w = xc.width, h = xc.height;
	flash_atom = x_intern(&xc, "lab126_flash");
	wm_protocols = x_intern(&xc, "WM_PROTOCOLS"), net_wm_ping = x_intern(&xc, "_NET_WM_PING");
	xwin = x_new_id(&xc), xgc = x_new_id(&xc);
	snprintf(wname, sizeof(wname), "%s", env_or("CYBERSLATE_WINDOW", "L:A_N:application_PC:N_ID:com.kindlehacking.app_O:U"));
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
	logm("x11: %s in %.0f ms (%.0f ms after start)", mapped ? "shown" : "NOT mapped yet", now_ms() - t, now_ms() - cyberslate_t0);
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
	x_direct = strcmp(env_or("CYBERSLATE_DRAW", "direct"), "x11") != 0;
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
		if (fb32_setup(fd, c) < 0) return -1;
		if (getenv("CYBERSLATE_NOWINDOW")) return 0;   /* (the sleep screen: no window, nothing of X's; sleepscreen.c) */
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
	if (r < 0) return r;
	if (fb32_setup(fd, c) < 0) return -1;
	return 0;
}

void rb_fbink_get_state(const FBInkConfig *c, FBInkState *s) {
	if (x_direct) {
		fbink_get_state(c, s);
		if (fb32) {
			s->bpp = 8;
			s->scanline_stride = s->screen_width;
		}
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
	if (x_direct && !fb32) return fbink_get_fb_pointer(fd, size);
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
/* After a dark-mode switch winmgr pauses the screen ("liglFlash trigger for EPDC mode switch") and swallows taps
 * (tapHandledByWinMgr reason=screenPaused) until the root repaints or a 7 s timeout (T0) expires. In direct mode
 * our window is never painted through X, so without this every toggle pauses input for 7 s. Paint the current frame
 * once through X and send a FULL flash request to satisfy winmgr immediately. */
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
/* After a wake (direct mode): hiding the sleep screen arms two winmgr flash triggers waiting up to
 * SCREENSAVER_DAMAGE_TIMEOUT (5 s) for X damage before firing a late SLOW_WHITE full flash
 * (/etc/xdg/awesome/lab126_ligl.lua: "flashTimeoutExpired"). Copying our window onto itself via X reports full
 * damage without changing pixels, satisfying the triggers immediately over the newly drawn frame. */
void rb_x_damage_all(void) {
	if (!x_direct || xc.fd < 0 || !shown) return;
	x_copy_area(&xc, xwin, xwin, xgc, 0, 0, 0, 0, w, h);
	x_sync(&xc);
}
/* Wake framebuffer watch (direct mode): snapshots the framebuffer after each wake repaint so main.c can compare it
 * over the next few seconds and detect if anything outside our app (e.g. Amazon restoring a pre-sleep frame via X)
 * overwrites our pixels. */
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

/* Drain X events on this connection (main.c's 1 s tick, and after each x11-mode refresh) and answer _NET_WM_PING.
 * When winmgr waits for damage that never comes ("Damage not satisfied … sending ping"), an unanswered ping causes it
 * to run /usr/bin/handle_freeze, flooding and rotating the syslog with xwininfo, top, and vmstat dumps. Per EWMH,
 * reply by sending the ClientMessage back to root with window=root. All other events are discarded. */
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
	if (fb32) return soft_dark;
	static int fd = -2;
	if (fd == -2) fd = open("/dev/fb0", O_RDONLY);
	return fd >= 0 && fb_dark(fd);
}
/* Direct /dev/fb0 dark mode (X11-free mode: CYBERSLATE_NOWINDOW=1): toggles GRAYSCALE_8BIT_INVERTED (2) vs
 * GRAYSCALE_8BIT (1) via FBIOPUT_VSCREENINFO without winmgr epdcMode, then requests a full redraw with the
 * corresponding GCK16/GLKW16 or GC16/GL16 waveforms. On 32-bpp panels (no HW invert), inverts during blit. */
int rb_dark_get(void) {
	if (fb32) return soft_dark;
	int fd = open("/dev/fb0", O_RDONLY);
	if (fd < 0) return -1;
	struct fb_var_screeninfo v;
	int r = -1;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && v.bits_per_pixel == 8)
		r = v.grayscale == 2 ? 1 : v.grayscale == 1 ? 0 : -1;
	close(fd);
	return r;
}
int rb_dark_set(int on) {
	if (fb32) {
		soft_dark = on ? 1 : 0;
		logm("fb32: software dark mode %s", soft_dark ? "on" : "off");
		redraw(RD_FULL);
		return 0;
	}
	int fd = open("/dev/fb0", O_RDWR);
	if (fd < 0) return -1;
	struct fb_var_screeninfo v;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &v) != 0 || v.bits_per_pixel != 8) {
		close(fd);
		return -1;
	}
	v.grayscale = on ? 2 : 1;
	int r = ioctl(fd, FBIOPUT_VSCREENINFO, &v);
	close(fd);
	if (r != 0) {
		logm("fb: direct dark mode %s failed", on ? "on" : "off");
		return -1;
	}
	logm("fb: direct dark mode %s (grayscale=%u)", on ? "on" : "off", v.grayscale);
	redraw(RD_FULL);
	return 0;
}
/* Suppress panel refreshes while asleep (set by main.c on `power 1`, cleared on `power 0`/wake) so background
 * status-slot updates (Wi-Fi turning off or battery ticks) cannot paint over the sleep screen. Pixels still write to
 * the framebuffer and the wake redraw refreshes the screen cleanly. */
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
	if (first) first = 0, logm("first frame %.0f ms after start", now_ms() - cyberslate_t0);
	if (x_direct) {
		if (fb32) fb32_blit(top, left, ww, hh);
		int dk = fb32 ? (soft_dark && !fb_rgb_on) : fb_dark(fd), r;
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
