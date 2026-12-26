/*
 * xfbink.c — Direct /dev/fb0 FBInk display backend for CyberSlate on Kobo Libra Colour (32-bpp Kaleido 3 color)
 * and 8-bpp panels. tools/build.sh compiles ui.c with -Dfbink_*=cs_fbink_* so all toolkit display calls route here.
 *
 * On 32-bpp color panels (Kaleido 3 hwtcon): ui.c draws into an 8-bit greyscale shadow buffer `mem` alongside an
 * optional RGB sidecar (`fb_rgb` / `fb_rgb_tag` / `fb_rgb_luma` for color images/icons). cs_fbink_refresh() blits
 * each dirty rect into mmap'd 32-bpp `hw_fb` (applying software dark-mode inversion to monochrome pixels when
 * `soft_dark` is active while preserving color photos) before issuing fbink_refresh().
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "fbink.h"
#include "ui.h"

#ifdef __linux__
/* MediaTek HWTCON direct ioctl interface on Kobo Libra Colour (`monza`, 32-bpp Kaleido 3).
 * Calling HWTCON_SEND_UPDATE directly lets us pass HWTCON_FLAG_CFA_SKIP on monochrome rects (skipping the 2-thread
 * software cfa_color_mapping pass and avoiding 529 ms GCC16 collision upgrades), enable hardware Y8->Y1 dithering on
 * A2 (94 ms) and DU (165 ms) updates, and use non-flashing GLR16 (REAGL) / GLRC16 (Color Regal) where appropriate. */
#define KOBO_HWTCON_FLAG_USE_DITHERING  0x00000001u
#define KOBO_HWTCON_FLAG_FORCE_A2_OUTPUT 0x00000010u
#define KOBO_HWTCON_FLAG_CFA_SKIP       0x00008000u
#define KOBO_DITHER_Y8_Y4_S             0x00000102
#define KOBO_DITHER_Y8_Y1_S             0x00000302
#define KOBO_UPD_PARTIAL                0u
#define KOBO_UPD_FULL                   1u
enum {
	KOBO_WFM_INIT   = 0,
	KOBO_WFM_DU     = 1,
	KOBO_WFM_GC16   = 2,
	KOBO_WFM_GL16   = 3,
	KOBO_WFM_GLR16  = 4,
	KOBO_WFM_A2     = 6,
	KOBO_WFM_GCK16  = 8,
	KOBO_WFM_GLKW16 = 9,
	KOBO_WFM_GCC16  = 10,
	KOBO_WFM_GLRC16 = 11,
	KOBO_WFM_AUTO   = 257,
};
struct kobo_hwtcon_rect {
	uint32_t top, left, width, height;
};
struct kobo_hwtcon_marker_data {
	uint32_t update_marker;
	uint32_t collision_test;
};
struct kobo_hwtcon_update_data {
	struct kobo_hwtcon_rect update_region;
	uint32_t waveform_mode;
	uint32_t update_mode;
	uint32_t update_marker;
	unsigned int flags;
	int dither_mode;
};
#define KOBO_HWTCON_SEND_UPDATE              _IOW('F', 0x2E, struct kobo_hwtcon_update_data)
#define KOBO_HWTCON_WAIT_FOR_UPDATE_COMPLETE _IOWR('F', 0x2F, struct kobo_hwtcon_marker_data)
#endif

double cyberslate_t0;
int rb_hold_refresh, rb_held;
double rb_last_refresh_at;

static unsigned char *mem;
static int w, h;
static int fb32, hw_stride, soft_dark, kobo_mtk, hw_synced, last_cfa_skip;
static uint32_t hwtcon_marker;
static unsigned char *hw_fb;
static unsigned r_off = 0, g_off = 8, b_off = 16, a_off = 24;

static int fb32_setup(int fd, const FBInkConfig *c) {
	FBInkState st;
	fbink_get_state(c, &st);
	kobo_mtk = st.is_mtk ? 1 : 0;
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
	hw_synced = 0;
	last_cfa_skip = 1;   /* force clean HWTCON sync before first color CFA pass after init/rotate */
	logm("fb32: %dx%d 32bpp shadow (stride %d, RGBA=%u/%u/%u/%u, color=%d, mtk=%d)",
	     w, h, hw_stride, r_off, g_off, b_off, a_off, fb_rgb != NULL, kobo_mtk);
	return 0;
}

#define MAX_DIRTY_BANDS 4
#define DIRTY_BAND_GAP  32u

typedef struct {
	uint32_t top, left, width, height;
	int color;         /* 1 if any changed pixel (new or old) in this band was chromatic */
} DirtyBand;

typedef struct {
	int any_color;     /* 1 if any pixel in (left,top,ww,hh) carries chromatic RGB */
	int nbands;        /* 0..MAX_DIRTY_BANDS pixel-dirty horizontal bands vs hw_fb */
	DirtyBand bands[MAX_DIRTY_BANDS];
} BlitInfo;

/* Blit dirty rect into 32-bpp hardware framebuffer and compute up to 4 disjoint pixel-dirty bands against hw_fb. */
static BlitInfo fb32_blit(uint32_t top, uint32_t left, uint32_t ww, uint32_t hh) {
	BlitInfo bi;
	memset(&bi, 0, sizeof(bi));
	if (!fb32 || !hw_fb || !mem) return bi;
	if (ww == 0) ww = (uint32_t)w;
	if (hh == 0) hh = (uint32_t)h;
	uint32_t x0 = left < (uint32_t)w ? left : (uint32_t)w;
	uint32_t y0 = top < (uint32_t)h ? top : (uint32_t)h;
	uint32_t x1 = left + ww < (uint32_t)w ? left + ww : (uint32_t)w;
	uint32_t y1 = top + hh < (uint32_t)h ? top + hh : (uint32_t)h;
	if (x0 >= x1 || y0 >= y1) return bi;
	uint32_t bx0[MAX_DIRTY_BANDS], bx1[MAX_DIRTY_BANDS], by0[MAX_DIRTY_BANDS], by1[MAX_DIRTY_BANDS];
	int bcol[MAX_DIRTY_BANDS];
	int nb = 0;
	uint32_t amask = 0xFFu << a_off;
	int rgb_on = fb_rgb_on && fb_rgb && fb_rgb_tag && fb_rgb_luma;
	static uint32_t *line;   /* a row as the panel will have it, made in ordinary memory: only what differs is written */
	static int line_w;
	if (line_w < w) {
		free(line), line = malloc((size_t)w * 4u), line_w = line ? w : 0;
		if (!line) return bi;
	}
	uint32_t n = x1 - x0, dk = soft_dark ? 0xFFu : 0u, grey = (1u << r_off) | (1u << g_off) | (1u << b_off);
	for (uint32_t y = y0; y < y1; y++) {
		size_t row_off = (size_t)y * (size_t)w + x0;
		const unsigned char *src = mem + row_off;
		uint32_t *dst = (uint32_t *)(hw_fb + (size_t)y * (size_t)hw_stride) + x0;
		uint32_t rx0 = x1, rx1 = 0;
		int rdirty = 0, rcolor = 0;
#pragma clang loop vectorize(enable) interleave(enable)
		for (uint32_t x = 0; x < n; x++) line[x] = amask | (((uint32_t)src[x] ^ dk) * grey);
		if (rgb_on && memchr(fb_rgb_tag + row_off, 1, n)) {   /* (most rows have no colour) */
			const unsigned char *tag = fb_rgb_tag + row_off;
			const unsigned char *lum = fb_rgb_luma + row_off;
			const unsigned char *rgb = fb_rgb + row_off * 3u;
			for (uint32_t x = 0; x < n; x++) {
				if (!tag[x] || src[x] != lum[x]) continue;
				const unsigned char *c = rgb + (size_t)x * 3u;
				line[x] = amask | ((uint32_t)c[0] << r_off) | ((uint32_t)c[1] << g_off) | ((uint32_t)c[2] << b_off);
				if (c[0] != c[1] || c[1] != c[2]) bi.any_color = 1;
			}
		}
		uint32_t differs = 0;   /* (not memcmp: musl's goes a byte at a time) */
#pragma clang loop vectorize(enable) interleave(enable)
		for (uint32_t x = 0; x < n; x++) differs |= line[x] ^ dst[x];
		if (differs) {
			uint32_t a = 0, b = n - 1;
			while (line[a] == dst[a]) a++;
			while (line[b] == dst[b]) b--;
			for (uint32_t x = a; x <= b && !rcolor; x++) {   /* a pixel that had colour, or gets it */
				uint32_t old = dst[x], pix = line[x];
				if (old == pix) continue;
#define CHROMA(p) ((((p) >> r_off) ^ ((p) >> g_off)) & 0xFFu || (((p) >> g_off) ^ ((p) >> b_off)) & 0xFFu)
				if (CHROMA(old) || CHROMA(pix)) rcolor = 1;
#undef CHROMA
			}
			memcpy(dst + a, line + a, (size_t)(b - a + 1) * 4u);
			rx0 = x0 + a, rx1 = x0 + b, rdirty = 1;
		}
		if (rdirty) {
			if (nb == 0 || (nb < MAX_DIRTY_BANDS && y > by1[nb - 1] + DIRTY_BAND_GAP)) {
				bx0[nb] = rx0, bx1[nb] = rx1, by0[nb] = y, by1[nb] = y, bcol[nb] = rcolor;
				nb++;
			} else {
				int k = nb - 1;
				if (rx0 < bx0[k]) bx0[k] = rx0;
				if (rx1 > bx1[k]) bx1[k] = rx1;
				by1[k] = y;
				bcol[k] |= rcolor;
			}
		}
	}
	/* Much of what was asked for changed (a page turned in a list): one refresh for all of it. The panel takes bands
	 * one after another, and a list's rows, each a band with its picture, came up in turn: a wave down the screen. */
	if (nb > 1) {
		uint32_t rows = 0;
		for (int i = 0; i < nb; i++) rows += by1[i] - by0[i] + 1;
		if (rows * 3 >= y1 - y0) {
			for (int i = 1; i < nb; i++) {
				if (bx0[i] < bx0[0]) bx0[0] = bx0[i];
				if (bx1[i] > bx1[0]) bx1[0] = bx1[i];
				by1[0] = by1[i];
				bcol[0] |= bcol[i];
			}
			nb = 1;
		}
	}
	bi.nbands = nb;
	for (int i = 0; i < nb; i++) {
		uint32_t px0 = bx0[i] > x0 + 2 ? bx0[i] - 2 : x0;
		uint32_t py0 = by0[i] > y0 + 2 ? by0[i] - 2 : y0;
		uint32_t px1 = bx1[i] + 3 < x1 ? bx1[i] + 3 : x1;
		uint32_t py1 = by1[i] + 3 < y1 ? by1[i] + 3 : y1;
		bi.bands[i].left = px0;
		bi.bands[i].top = py0;
		bi.bands[i].width = px1 - px0;
		bi.bands[i].height = py1 - py0;
		bi.bands[i].color = bcol[i];
	}
	return bi;
}

int cs_fbink_open(void) { return fbink_open(); }
int cs_fbink_close(int fd) { return fbink_close(fd); }

int cs_fbink_init(int fd, const FBInkConfig *c) {
	if (fbink_init(fd, c) < 0) { logm("fbink: init failed"); return -1; }
	if (fb32_setup(fd, c) < 0) return -1;
	return 0;
}

int cs_fbink_reinit(int fd, const FBInkConfig *c) {
	int r = fbink_reinit(fd, c);
	if (r < 0) return r;
	if (fb32_setup(fd, c) < 0) return -1;
	return 0;
}

void cs_fbink_get_state(const FBInkConfig *c, FBInkState *s) {
	fbink_get_state(c, s);
	if (fb32) {
		s->bpp = 8;
		s->scanline_stride = s->screen_width;
	}
	s->inverted_grayscale = false;
}

unsigned char *cs_fbink_get_fb_pointer(int fd, size_t *size) {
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
		hw_synced = 0;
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

#ifdef __linux__
/* Mirror KoboScreenMTK::fbIsGray(QRect): returns 1 if ANY pixel inside (left,top,ww,hh) carries chromatic RGB
 * (including untouched colored scribbles or highlights sitting inside a wet stroke's bounding box). */
static int fb32_rect_has_color(uint32_t top, uint32_t left, uint32_t ww, uint32_t hh) {
	if (!fb_rgb_on || !fb_rgb || !fb_rgb_tag || !fb_rgb_luma || !mem) return 0;
	uint32_t x0 = left < (uint32_t)w ? left : (uint32_t)w;
	uint32_t y0 = top < (uint32_t)h ? top : (uint32_t)h;
	uint32_t x1 = left + ww < (uint32_t)w ? left + ww : (uint32_t)w;
	uint32_t y1 = top + hh < (uint32_t)h ? top + hh : (uint32_t)h;
	if (x0 >= x1 || y0 >= y1) return 0;
	uint32_t n = x1 - x0;
	for (uint32_t y = y0; y < y1; y++) {
		size_t row_off = (size_t)y * (size_t)w + x0;
		const unsigned char *tag = fb_rgb_tag + row_off;
		if (!memchr(tag, 1, n)) continue;
		const unsigned char *src = mem + row_off;
		const unsigned char *lum = fb_rgb_luma + row_off;
		const unsigned char *rgb = fb_rgb + row_off * 3u;
		for (uint32_t x = 0; x < n; x++) {
			if (!tag[x] || src[x] != lum[x]) continue;
			const unsigned char *c = rgb + (size_t)x * 3u;
			if (c[0] != c[1] || c[1] != c[2]) return 1;
		}
	}
	return 0;
}

static int kobo_hwtcon_refresh(int fd, uint32_t top, uint32_t left, uint32_t ww, uint32_t hh,
			       const FBInkConfig *c, int has_color) {
	if (ww == 0) ww = (uint32_t)w;
	if (hh == 0) hh = (uint32_t)h;
	if ((int)left >= w || (int)top >= h) return 0;
	if ((int)(left + ww) > w) ww = (uint32_t)(w - (int)left);
	if ((int)(top + hh) > h) hh = (uint32_t)(h - (int)top);
	/* HWTCON drops <= 1 px regions; pad 1 px edges inside panel bounds. */
	if (ww == 1 && w > 1) { if ((int)left + 1 < w) ww = 2; else if (left > 0) { left--; ww = 2; } }
	if (hh == 1 && h > 1) { if ((int)top + 1 < h) hh = 2; else if (top > 0) { top--; hh = 2; } }
	if (ww <= 1 || hh <= 1) return 0;

	/* Full-rect color check (matching KoboScreenMTK::fbIsGray): never crush untouched nearby colors to 1-bit B&W! */
	if (!has_color && fb_rgb_on) has_color = fb32_rect_has_color(top, left, ww, hh);

	/* Kaleido 3 HWTCON race guard: when transitioning from a CFA_SKIP monochrome update (or fb0 rotation)
	 * to a chromatic CFA update, let the previous monochrome pipeline finish first so cfa_color_mapping
	 * never collides with an in-flight CFA_SKIP update and silently drops color to greyscale. */
	if (has_color && last_cfa_skip && hwtcon_marker) {
		struct kobo_hwtcon_marker_data md = { hwtcon_marker, 0 };
		ioctl(fd, KOBO_HWTCON_WAIT_FOR_UPDATE_COMPLETE, &md);
	}

	hwtcon_marker = hwtcon_marker >= 0x7ffffffeu ? 1u : hwtcon_marker + 1u;
	struct kobo_hwtcon_update_data upd;
	memset(&upd, 0, sizeof(upd));
	upd.update_region.top = top;
	upd.update_region.left = left;
	upd.update_region.width = ww;
	upd.update_region.height = hh;
	upd.update_marker = hwtcon_marker;

	int flash = c->is_flashing ? 1 : 0;
	/* Match KoboScreenMTK::updateModeFromQt (0.85 full-panel threshold). */
	int large = ((uint64_t)ww * (uint64_t)hh * 100ULL >= (uint64_t)w * (uint64_t)h * 85ULL);
	WFM_MODE_INDEX_T req = c->wfm_mode;
	if (req == WFM_A2 || req == WFM_DU) {
		/* Match Kobo IInkNotePadWidget + KoboScreenMTK:
		 * - Never pass HWTCON_FLAG_FORCE_A2_OUTPUT (hwtcon_a2_modify_wb() nukes neighboring strokes in wb_buffer).
		 * - If ANY chromatic pixel exists inside this rect, preserve Kaleido 3 color via DU without CFA_SKIP
		 *   and without 1-bit Y8_Y1_S bleaching (prevents yellow/color scribbles nearby from vanishing!).
		 * - On pure monochrome rects: A2 uses Y8_Y1_S (94 ms crisp black pen); DU uses Y8_Y4_S (4-bit greyscale). */
		upd.update_mode = KOBO_UPD_PARTIAL;
		if (has_color) {
			upd.waveform_mode = KOBO_WFM_DU;
			upd.flags = 0;
			upd.dither_mode = 0;
		} else if (req == WFM_A2) {
			upd.waveform_mode = KOBO_WFM_A2;
			upd.flags = KOBO_HWTCON_FLAG_CFA_SKIP | KOBO_HWTCON_FLAG_USE_DITHERING;
			upd.dither_mode = KOBO_DITHER_Y8_Y1_S;
		} else {
			upd.waveform_mode = KOBO_WFM_DU;
			upd.flags = KOBO_HWTCON_FLAG_CFA_SKIP | KOBO_HWTCON_FLAG_USE_DITHERING;
			upd.dither_mode = KOBO_DITHER_Y8_Y4_S;
		}
	} else if (has_color) {
		/* Rect contains chromatic RGB pixels: run Kaleido 3 CFA color waveforms.
		 * Crucial (hwtcon_core.c:1267): partial GLRC16 MUST use UPDATE_MODE_PARTIAL so collisions stay
		 * non-flashing GLRC16 instead of auto-upgrading to flashing GCC16! */
		upd.waveform_mode = flash ? KOBO_WFM_GCC16 : KOBO_WFM_GLRC16;
		upd.update_mode = (flash || large) ? KOBO_UPD_FULL : KOBO_UPD_PARTIAL;
		upd.flags = 0;
	} else if (soft_dark) {
		/* Software dark-mode monochrome rect: Eclipse dark waveforms without CFA overhead. */
		upd.waveform_mode = flash ? KOBO_WFM_GCK16 : KOBO_WFM_GLKW16;
		upd.update_mode = (flash || large) ? KOBO_UPD_FULL : KOBO_UPD_PARTIAL;
		upd.flags = KOBO_HWTCON_FLAG_CFA_SKIP;
	} else {
		/* Pure monochrome rect: skip Kaleido CFA pass (eliminates cfa_color_mapping CPU pass). */
		upd.flags = KOBO_HWTCON_FLAG_CFA_SKIP;
		if (flash) {
			upd.waveform_mode = KOBO_WFM_GC16;
			upd.update_mode = KOBO_UPD_FULL;
		} else if (req == WFM_GC16 || req == WFM_REAGL) {
			upd.waveform_mode = KOBO_WFM_GLR16;
			upd.update_mode = large ? KOBO_UPD_FULL : KOBO_UPD_PARTIAL;
		} else {
			upd.waveform_mode = KOBO_WFM_GL16;
			upd.update_mode = KOBO_UPD_PARTIAL;
		}
	}

	if (ioctl(fd, KOBO_HWTCON_SEND_UPDATE, &upd) < 0) {
		logm("hwtcon: send_update(%u,%u %ux%u wfm=%u mode=%u flags=0x%x) failed: %s",
		     left, top, ww, hh, upd.waveform_mode, upd.update_mode, upd.flags, strerror(errno));
		return -1;
	}
	last_cfa_skip = (upd.flags & KOBO_HWTCON_FLAG_CFA_SKIP) ? 1 : 0;
	return 0;
}
#endif

int cs_fbink_refresh(int fd, uint32_t top, uint32_t left, uint32_t ww, uint32_t hh, const FBInkConfig *c) {
	static int first = 1;
	if (rb_hold_refresh) {
		hw_synced = 0;
		ui_actual_nrects = 0;
		if (!rb_held++) logm("asleep: a refresh held back (%u,%u %ux%u), and any more till the wake", left, top, ww, hh);
		return 0;
	}
	if (first) first = 0, logm("first frame %.0f ms after start", now_ms() - cyberslate_t0);
	BlitInfo bi = fb32 ? fb32_blit(top, left, ww, hh) : (BlitInfo){0};
#ifdef __linux__
	if (fb32 && kobo_mtk) {
		int full_clean = !hw_synced || c->is_flashing || c->wfm_mode == WFM_GC16 ||
				 c->wfm_mode == WFM_REAGL || c->wfm_mode == WFM_INIT;
		if (full_clean) {
			if (top == 0 && left == 0 && (ww == 0 || (int)ww >= w) && (hh == 0 || (int)hh >= h)) {
				hw_synced = 1;
				/* (said at each change: when colour is missing from the panel, the log tells whether the shell drew
				 * none or the panel showed none of what was drawn) */
				static int in_color = -1;
				if (bi.any_color != in_color)
					in_color = bi.any_color, logm("panel: the whole screen refreshed in %s", in_color ? "colour" : "grey (nothing on it is drawn in colour)");
			}
			ui_actual_nrects = -1;
			int r = kobo_hwtcon_refresh(fd, top, left, ww, hh, c, bi.any_color);
			rb_last_refresh_at = now_ms();
			return r;
		}
		ui_actual_nrects = bi.nbands;
		if (bi.nbands == 0) return 0;
		int r = 0;
		/* Never mix CFA_SKIP and color CFA bands back-to-back in the same refresh batch. */
		int batch_color = bi.any_color;
		for (int i = 0; i < bi.nbands && !batch_color; i++)
			if (bi.bands[i].color) batch_color = 1;
		for (int i = 0; i < bi.nbands; i++) {
			const DirtyBand *b = &bi.bands[i];
			ui_actual_rects[i] = (Rect){(int)b->left, (int)b->top, (int)b->width, (int)b->height};
			if (kobo_hwtcon_refresh(fd, b->top, b->left, b->width, b->height, c, batch_color ? 1 : b->color) < 0)
				r = -1;
		}
		rb_last_refresh_at = now_ms();
		return r;
	}
#else
	(void)bi;
#endif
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

int cs_fbink_wait_for_complete(int fd, uint32_t m) {
#ifdef __linux__
	if (fb32 && kobo_mtk) {
		uint32_t target = (m == LAST_MARKER) ? hwtcon_marker : m;
		if (!target) return 0;
		struct kobo_hwtcon_marker_data md = { target, 0 };
		return ioctl(fd, KOBO_HWTCON_WAIT_FOR_UPDATE_COMPLETE, &md) < 0 ? -1 : 0;
	}
#endif
	return fbink_wait_for_complete(fd, m);
}

uint32_t cs_fbink_get_last_marker(void) {
#ifdef __linux__
	if (fb32 && kobo_mtk) return hwtcon_marker;
#endif
	return fbink_get_last_marker();
}
