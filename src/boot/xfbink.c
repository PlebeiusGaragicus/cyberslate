/*
 * xfbink.c — Direct /dev/fb0 FBInk display backend for CyberSlate on Kobo Libra Colour (32-bpp Kaleido 3 color)
 * and 8-bpp panels. tools/build.sh compiles ui.c with -Dfbink_*=rb_fbink_* so all toolkit display calls route here.
 *
 * On 32-bpp color panels (Kaleido 3 hwtcon): ui.c draws into an 8-bit greyscale shadow buffer `mem` alongside an
 * optional RGB sidecar (`fb_rgb` / `fb_rgb_tag` / `fb_rgb_luma` for color images/icons). rb_fbink_refresh() blits
 * each dirty rect into mmap'd 32-bpp `hw_fb` (applying software dark-mode inversion to monochrome pixels when
 * `soft_dark` is active while preserving color photos) before issuing fbink_refresh().
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "fbink.h"
#include "ui.h"

double cyberslate_t0;
int rb_hold_refresh, rb_held;
double rb_last_refresh_at;

static unsigned char *mem;
static int w, h;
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

int rb_fbink_open(void) { return fbink_open(); }
int rb_fbink_close(int fd) { return fbink_close(fd); }

int rb_fbink_init(int fd, const FBInkConfig *c) {
	if (fbink_init(fd, c) < 0) { logm("fbink: init failed"); return -1; }
	if (fb32_setup(fd, c) < 0) return -1;
	return 0;
}

int rb_fbink_reinit(int fd, const FBInkConfig *c) {
	int r = fbink_reinit(fd, c);
	if (r < 0) return r;
	if (fb32_setup(fd, c) < 0) return -1;
	return 0;
}

void rb_fbink_get_state(const FBInkConfig *c, FBInkState *s) {
	fbink_get_state(c, s);
	if (fb32) {
		s->bpp = 8;
		s->scanline_stride = s->screen_width;
	}
	s->inverted_grayscale = false;
}

unsigned char *rb_fbink_get_fb_pointer(int fd, size_t *size) {
	if (!fb32) return fbink_get_fb_pointer(fd, size);
	*size = (size_t)w * (size_t)h;
	return mem;
}

static int fb_dark(int fd) {
	struct fb_var_screeninfo v;
	return ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && v.bits_per_pixel == 8 && v.grayscale == 2;
}

int rb_panel_inverted(void) {
	if (fb32) return soft_dark;
	static int fd = -2;
	if (fd == -2) fd = open("/dev/fb0", O_RDONLY);
	return fd >= 0 && fb_dark(fd);
}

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

int rb_fbink_refresh(int fd, uint32_t top, uint32_t left, uint32_t ww, uint32_t hh, const FBInkConfig *c) {
	static int first = 1;
	if (rb_hold_refresh) {
		if (!rb_held++) logm("asleep: a refresh held back (%u,%u %ux%u), and any more till the wake", left, top, ww, hh);
		return 0;
	}
	if (first) first = 0, logm("first frame %.0f ms after start", now_ms() - cyberslate_t0);
	if (fb32) fb32_blit(top, left, ww, hh);
	int dk = fb32 ? (soft_dark && !fb_rgb_on) : fb_dark(fd);
	int r;
	if (!dk) r = fbink_refresh(fd, top, left, ww, hh, c);
	else {
		FBInkConfig d = *c;
		if (c->wfm_mode == WFM_GC16) d.wfm_mode = WFM_GCK16;
		else if (c->wfm_mode == WFM_GL16 || c->wfm_mode == WFM_REAGL || c->wfm_mode == WFM_AUTO) d.wfm_mode = WFM_GLKW16;
		r = fbink_refresh(fd, top, left, ww, hh, &d);
	}
	rb_last_refresh_at = now_ms();
	return r;
}

int rb_fbink_wait_for_complete(int fd, uint32_t m) { return fbink_wait_for_complete(fd, m); }
uint32_t rb_fbink_get_last_marker(void) { return fbink_get_last_marker(); }
