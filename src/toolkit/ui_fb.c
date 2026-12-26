/*
 * ui_fb.c — framebuffer geometry, orientation, FBInk refresh dispatch,
 * collision-free cell tracking, and tap-settle timing.
 */
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <linux/fb.h>
#include <sys/ioctl.h>
#endif
#include <unistd.h>

#include "fbink.h"
#include "ui_int.h"

double ui_dw = 1024.0, ui_dh = 758.0;
int screen_dpi = 212, fb_rotate = -1;
char ui_device_name[64];

static int fbfd = -1;
static FBInkConfig cfg;
static FBInkState st;

/* ---- framebuffer --------------------------------------------------------------- */
static int geometry(void) {
	fbink_get_state(&cfg, &st);
	size_t size;
	fb = fbink_get_fb_pointer(fbfd, &size);
	W = (int)st.screen_width, H = (int)st.screen_height, stride = (int)st.scanline_stride;
	inv_gray = st.inverted_grayscale;
	screen_dpi = st.screen_dpi ? st.screen_dpi : 212;
	fb_rotate = st.current_rota;
	fb_color = st.has_color_panel ? 1 : (getenv("CYBERSLATE_COLOR") && !strcmp(getenv("CYBERSLATE_COLOR"), "1") ? 1 : 0);
	snprintf(ui_device_name, sizeof(ui_device_name), "%s", st.device_name);
	if (!fb || st.bpp != 8 || (size_t)stride * H > size) {
		logm("unsupported framebuffer: %u bpp, %dx%d stride %d", st.bpp, W, H, stride);
		return -1;
	}
	ui_dw = W >= H ? 1024.0 : 758.0;
	ui_dh = W >= H ? 758.0 : 1024.0;
	U = fmin(W / DW, H / DH);
	OX = (W - DW * U) / 2, OY = (H - DH * U) / 2;
	clear_clip();
	return 0;
}

int ui_fb_open(void) {
	memset(&cfg, 0, sizeof(cfg));
	cfg.is_quiet = true;
	fbfd = fbink_open();
	if (fbfd < 0 || fbink_init(fbfd, &cfg) < 0) { logm("fbink init failed"); return -1; }
#ifdef __linux__
	if (!getenv("CYBERSLATE_KEEP_ROTATE")) {
		const char *want_r = getenv("CYBERSLATE_ROTATE");
		int target_rot = (want_r && *want_r) ? (atoi(want_r) & 3) : 0;   /* landscape, buttons on bottom */
		struct fb_var_screeninfo v;
		if (ioctl(fbfd, FBIOGET_VSCREENINFO, &v) == 0 && (int)(v.rotate & 3) != target_rot) {
			v.rotate = (uint32_t)target_rot;
			if (ioctl(fbfd, FBIOPUT_VSCREENINFO, &v) == 0 && fbink_reinit(fbfd, &cfg) < 0)
				logm("fbink_reinit failed after rotate=%d", target_rot);
		}
	}
#endif
	return geometry();
}

void ui_fb_close(void) {
	wait_ink();
	fbink_close(fbfd);
	fbfd = -1;
}

void ui_fb_info(const char **name, const char **codename) {
	if (name) *name = st.device_name;
	if (codename) *codename = st.device_codename;
}

#ifndef __linux__
int host_fbink_set_rotate(int rot);
#endif

int ui_set_rotate_quiet(int rot) {
#ifdef __linux__
	if (fbfd < 0 || rot < 0 || rot > 3) return -1;
	struct fb_var_screeninfo v;
	if (ioctl(fbfd, FBIOGET_VSCREENINFO, &v) != 0) return -1;
	if ((int)(v.rotate & 3) == rot) { fb_rotate = rot; return 0; }
	wait_ink();
	v.rotate = (uint32_t)rot;
	if (ioctl(fbfd, FBIOPUT_VSCREENINFO, &v) != 0) {
		logm("ui: rotate fb0 to %d failed: %s", rot, strerror(errno));
		return -1;
	}
	if (fbink_reinit(fbfd, &cfg) < 0 || geometry() < 0) return -1;
	fb_rotate = rot;
	logm("ui: rotated fb0 to %d (%dx%d, canvas %.0fx%.0f)", rot, W, H, DW, DH);
	return 0;
#else
	if (rot < 0 || rot > 3) return -1;
	if (host_fbink_set_rotate(rot) != 0 || geometry() < 0) return -1;
	fb_rotate = rot;
	logm("ui: rotated host fb to %d (%dx%d, canvas %.0fx%.0f)", rot, W, H, DW, DH);
	return 0;
#endif
}

int ui_set_rotate(int rot) {
	int prev = fb_rotate;
	if (ui_set_rotate_quiet(rot) != 0) return -1;
	if (prev != fb_rotate) redraw(RD_FULL);
	return 0;
}

/* ---- refresh -------------------------------------------------------------------- */
static int nupdates;
static uint8_t wfm_of(int wf) {
	switch (wf) {
	case WF_DU: return WFM_DU;
	case WF_GC16: return WFM_GC16;
	case WF_GL16: return WFM_GL16;
	case WF_A2: return WFM_A2;
	case WF_REAGL: return WFM_REAGL;
	case WF_DU4: return WFM_DU4;
	default: return WFM_AUTO;
	}
}
const char *wf_name(int wf) {
	static const char *n[] = {"AUTO", "DU", "GC16", "GL16", "A2", "REAGL", "DU4"};
	return wf >= 0 && wf <= WF_DU4 ? n[wf] : "?";
}

/* When the touch recorder is enabled, a background thread waits on each update's marker and logs its completion time
 * ("ink" lines). Asking the kernel for a refresh's end holds the framebuffer's lock until it comes, and the next
 * refresh waits for that lock, the main loop with it. So nothing but the recorder asks, and it sleeps through most
 * of the refresh first; tap settling goes by the clock. */
#define INKQ 256
static struct { uint32_t marker; int wf; double t, takes; Rect r; } inkq[INKQ];
int ui_tap_settle, ui_flash_every;   /* (ui.h) */
static double settle_until;           /* a screen refresh is still appearing until then (ui_tap_settle) */
#define SETTLE_MS 330.0
#define SETTLE_FLASH_MS 420.0
static int inkq_head, inkq_tail, ink_thread;
static pthread_mutex_t inkq_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t inkq_cv = PTHREAD_COND_INITIALIZER;

static void *ink_waiter(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&inkq_mu);
		while (inkq_head == inkq_tail) pthread_cond_wait(&inkq_cv, &inkq_mu);
		int i = inkq_tail;
		pthread_mutex_unlock(&inkq_mu);
		double rest = inkq[i].t + inkq[i].takes - now_ms();
		if (rest > 0) usleep((useconds_t)(rest * 1000));
		fbink_wait_for_complete(fbfd, inkq[i].marker);
		double done = now_ms();
		if (tlog_on)
			tlog("ink #%u %s %d,%d %dx%d done %.0f ms after it was sent", inkq[i].marker, wf_name(inkq[i].wf), inkq[i].r.x,
			     inkq[i].r.y, inkq[i].r.w, inkq[i].r.h, done - inkq[i].t);
		pthread_mutex_lock(&inkq_mu);
		inkq_tail = (inkq_tail + 1) % INKQ;
		pthread_mutex_unlock(&inkq_mu);
	}
	return NULL;
}

static void ink_track(int wf, double t, Rect r) {
	if (!ink_thread) {
		pthread_t th;
		if (pthread_create(&th, NULL, ink_waiter, NULL) != 0) return;
		pthread_detach(th);
		ink_thread = 1;
	}
	pthread_mutex_lock(&inkq_mu);
	int next = (inkq_head + 1) % INKQ;
	if (next != inkq_tail) {
		inkq[inkq_head].marker = fbink_get_last_marker(), inkq[inkq_head].wf = wf, inkq[inkq_head].t = t, inkq[inkq_head].r = r;
		inkq[inkq_head].takes = wf == WF_A2 ? 90 : wf == WF_DU ? 180 : 300;
		inkq_head = next;
		pthread_cond_signal(&inkq_cv);
	}
	pthread_mutex_unlock(&inkq_mu);
}

/* ---- collision-free refreshes (HWTCON cell tracker) ------------------------------------------------------------ */
#define CELL 24
static double *cell_end;
static unsigned char *cell_want;
static int cw, chh, track_ink, want_wf = WF_A2;
static double want_at;   /* the soonest a wanted cell is done (0: none wanted) */

static double ink_ms(int wf) {
	return wf == WF_A2 ? 95 : wf == WF_DU ? 165 : (wf == WF_GL16 || wf == WF_REAGL) ? 275 : wf == WF_GC16 ? 345 : 380;
}

void ui_track_ink(void) {
	if (track_ink) return;
	cw = (W + CELL - 1) / CELL, chh = (H + CELL - 1) / CELL;
	cell_end = calloc((size_t)(cw * chh), sizeof(double)), cell_want = calloc((size_t)(cw * chh), 1);
	if (!cell_end || !cell_want) { free(cell_end), free(cell_want), cell_end = NULL, cell_want = NULL; return; }
	track_ink = 1;
}

static void cells_of(Rect r, int *x0, int *y0, int *x1, int *y1) {
	*x0 = r.x / CELL, *y0 = r.y / CELL, *x1 = (r.x + r.w + CELL - 1) / CELL, *y1 = (r.y + r.h + CELL - 1) / CELL;
	if (*x1 > cw) *x1 = cw;
	if (*y1 > chh) *y1 = chh;
}

static void cells_mark(Rect r, int wf, double now) {
	int x0, y0, x1, y1;
	cells_of(r, &x0, &y0, &x1, &y1);
	double start = now;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			if (cell_end[y * cw + x] > now && cell_end[y * cw + x] + 20 > start) start = cell_end[y * cw + x] + 20;
	double end = start + ink_ms(wf);
	if (end > now + 1200) end = now + 1200;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++) {
			if (cell_end[y * cw + x] < end) cell_end[y * cw + x] = end;
			cell_want[y * cw + x] = 0;
		}
}

Rect ui_actual_rects[4];
int ui_actual_nrects = -1;

void update(Rect r, int wf, int flash) {
	r = rect_clamp(r);
	if (rect_empty(r)) return;
	cfg.wfm_mode = wfm_of(wf);
	cfg.is_flashing = flash;
	double t0 = tlog_on || track_ink ? now_ms() : 0;
	ui_actual_nrects = -1;
	fbink_refresh(fbfd, (uint32_t)r.y, (uint32_t)r.x, (uint32_t)r.w, (uint32_t)r.h, &cfg);
	if (tlog_on && ui_actual_nrects != 0) {
		tlog("upd #%u %s%s %d,%d %dx%d %.1f ms", fbink_get_last_marker(), wf_name(wf), flash ? " flash" : "", r.x, r.y, r.w, r.h, now_ms() - t0);
		ink_track(wf, t0, r);
	}
	if (ink_wait_estimated && !track_ink) ui_track_ink();
	if (track_ink) {
		double ts = t0 ? t0 : now_ms();
		if (ui_actual_nrects < 0) cells_mark(r, wf, ts);
		else for (int i = 0; i < ui_actual_nrects; i++) cells_mark(ui_actual_rects[i], wf, ts);
	}
	cfg.is_flashing = false;
	if (ui_actual_nrects != 0) nupdates++;
}

void update_all(int wf, int flash) { update(full_screen(), wf, flash); }

void ui_fb_send_wanted(void) {
	double now = now_ms();
	want_at = 0;
	Rect open[64], out[64];
	int no = 0, nout = 0;
	for (int y = 0; y < chh; y++) {
		Rect row[32];
		int nr = 0;
		for (int x = 0; x < cw; x++) {
			if (!cell_want[y * cw + x]) continue;
			if (cell_end[y * cw + x] > now) {
				if (!want_at || cell_end[y * cw + x] < want_at) want_at = cell_end[y * cw + x];
				continue;
			}
			int e = x, last = x;
			while (e + 1 < cw && cell_end[y * cw + e + 1] <= now) {
				e++;
				if (cell_want[y * cw + e]) last = e;
			}
			if (nr < 32) row[nr++] = (Rect){x * CELL, y * CELL, (last - x + 1) * CELL, CELL};
			x = last;
		}
		Rect still[64];
		int ns = 0;
		for (int i = 0; i < no; i++) {
			int j = 0;
			while (j < nr && !(row[j].x == open[i].x && row[j].w == open[i].w)) j++;
			if (j < nr) { open[i].h += CELL; row[j] = row[--nr]; still[ns++] = open[i]; }
			else if (nout < 64) out[nout++] = open[i];
		}
		for (int j = 0; j < nr && ns < 64; j++) still[ns++] = row[j];
		memcpy(open, still, sizeof(Rect) * (size_t)ns), no = ns;
	}
	for (int i = 0; i < no && nout < 64; i++) out[nout++] = open[i];
	for (int i = 0; i < nout; i++) update(out[i], want_wf, 0);
	if (nout == 64) want_at = now;
}

double ui_fb_want_at(void) { return want_at; }

int update_free(Rect r, int wf) {
	r = rect_clamp(r);
	if (rect_empty(r)) return 0;
	if (!track_ink) { update(r, wf, 0); return 0; }
	int x0, y0, x1, y1;
	cells_of(r, &x0, &y0, &x1, &y1);
	for (int y = y0; y < y1; y++) memset(cell_want + y * cw + x0, 1, (size_t)(x1 - x0));
	want_wf = wf;
	ui_fb_send_wanted();
	return want_at > 0;
}

int ink_busy(Rect r) {
	r = rect_clamp(r);
	if (!track_ink || rect_empty(r)) return 0;
	int x0, y0, x1, y1;
	cells_of(r, &x0, &y0, &x1, &y1);
	double now = now_ms();
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			if (cell_end[y * cw + x] > now) return 1;
	return 0;
}

int ink_wait_estimated;

void wait_ink_rect(Rect r) {
	if (ink_wait_estimated) {
		r = rect_clamp(r);
		if (!track_ink || rect_empty(r)) return;
		int x0, y0, x1, y1;
		cells_of(r, &x0, &y0, &x1, &y1);
		double end = 0, now = now_ms();
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++)
				if (cell_end[y * cw + x] > end) end = cell_end[y * cw + x];
		if (end > now) usleep((useconds_t)(fmin(end - now, 1200) * 1000));
		return;
	}
	if (fbink_get_last_marker() != LAST_MARKER) fbink_wait_for_complete(fbfd, LAST_MARKER);
}

void wait_ink(void) {
	if (ink_wait_estimated) {
		double end = 0, now = now_ms();
		for (int i = 0; track_ink && i < cw * chh; i++)
			if (cell_end[i] > end) end = cell_end[i];
		if (end > now) usleep((useconds_t)(fmin(end - now, 2000) * 1000));
		return;
	}
	if (fbink_get_last_marker() != LAST_MARKER) fbink_wait_for_complete(fbfd, LAST_MARKER);
}

#define FLASH_EVERY 7
static int since_flash;
static Screen *last_presented;

void ui_fb_arm_settle(int flash) {
#ifndef __linux__
	if (!getenv("CYBERSLATE_HOST_PANEL")) return;
#endif
	if (ui_tap_settle) settle_until = now_ms() + (flash ? SETTLE_FLASH_MS : SETTLE_MS);
}

void present(int how) {
	if (how == RD_NONE) return;
	Screen *t = top_base();
	int screen_changed = (t != last_presented);
	last_presented = t;
	int every = ui_flash_every > 0 ? ui_flash_every : fb_color ? 6 : FLASH_EVERY;
	if (how != RD_FLASH && screen_changed && ++since_flash >= every) how = RD_FLASH;
	if (how == RD_FLASH) since_flash = 0;
	update_all(how == RD_FAST ? WF_GL16 : WF_GC16, how == RD_FLASH);
	if (screen_changed || (now_ms() - ui_last_input_ms < 250.0)) ui_fb_arm_settle(how == RD_FLASH);
}

int ui_fb_settling(void) { return ui_tap_settle && now_ms() < settle_until; }
