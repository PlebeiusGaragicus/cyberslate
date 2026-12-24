/*
 * ui.c — refreshes, screens, widgets, input and the main loop.
 *
 * One loop: poll the input FIFO (kinput serve's lines), the pipes of
 * background jobs, and a 1 s tick. Input becomes taps / swipes / drags for the
 * screen on top of the stack. After each batch of input the screen is redrawn
 * if anything asked for it: draw everything into the framebuffer (a few ms in
 * C), then one refresh. A tapped button turns black at once (a fast DU
 * refresh of just its area) so the slate feels responsive even while the
 * slower full-screen refresh runs.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __linux__
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#endif
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "fbink.h"
#include "helper.h"
#include "icons.h"
#include "blur.h"
#include "ui.h"

double ui_dw = 1024.0, ui_dh = 758.0;
int screen_dpi = 212, fb_rotate = -1;
char ui_device_name[64];
int ui_mode_pause = 1;
int ui_power_exit;
int exit_code;
int quit;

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

#ifndef __linux__
int host_fbink_set_rotate(int rot);
#endif

static void track_again(void);
int ui_set_rotate(int rot) {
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
	track_again();
	fb_rotate = rot;
	logm("ui: rotated fb0 to %d (%dx%d, canvas %.0fx%.0f)", rot, W, H, DW, DH);
	redraw(RD_FULL);
	return 0;
#else
	if (rot < 0 || rot > 3) return -1;
	if (host_fbink_set_rotate(rot) != 0 || geometry() < 0) return -1;
	track_again();
	fb_rotate = rot;
	redraw(RD_FULL);
	return 0;
#endif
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
 * refresh waits for that lock, the main loop with it (measured: 250 ms after a grey one, 540 after a coloured one).
 * So nothing but the recorder asks, and it sleeps through most of the refresh first; what else has to know when a
 * refresh is over goes by how long the panel takes (ink_ms). */
#define INKQ 256
static struct { uint32_t marker; int wf; double t, takes; Rect r; } inkq[INKQ];
int ui_tap_settle, ui_flash_every;   /* (ui.h) */
static double settle_until;           /* a new screen is still being shown until then (ui_tap_settle) */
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
unsigned ui_ink_usable;   /* (ui.h) */
static void ink_track(uint32_t marker, int wf, double t, Rect r, int colour) {
	if (!ink_thread) {
		pthread_t th;
		if (pthread_create(&th, NULL, ink_waiter, NULL) != 0) return;
		pthread_detach(th);
		ink_thread = 1;
	}
	pthread_mutex_lock(&inkq_mu);
	int next = (inkq_head + 1) % INKQ;
	if (next != inkq_tail) {   /* (full: this one isn't timed) */
		inkq[inkq_head].marker = marker, inkq[inkq_head].wf = wf, inkq[inkq_head].t = t, inkq[inkq_head].r = r;
		inkq[inkq_head].takes = colour ? 620 : wf == WF_A2 ? 90 : wf == WF_DU ? 180 : 300;
		inkq_head = next;
		pthread_cond_signal(&inkq_cv);
	}
	pthread_mutex_unlock(&inkq_mu);
}

/* ---- collision-free refreshes (Kindle Basic 2024 HWTCON) -------------------------------------------------------
 * HWTCON stalls any update that overlaps one still inking (an A2 onto idle pixels takes ~119 ms, onto an inking A2
 * ~295 ms) and flashes keys along a swipe trail black; serialising one A2 at a time makes the trail choppy. With
 * ui_track_ink() enabled, the screen is tracked as a grid of CELL px cells storing each cell's estimated finish time
 * (conservative waveform durations: A2 ~120 ms, DU ~213, GL16 ~298, GC16 ~366; overlapping updates queue ~140 ms
 * past the prior end). update_free() sends free cells immediately and defers busy cells until their estimated end
 * (driven by the loop's poll timeout). Any subsequent update covering a deferred cell supersedes it (e.g. the
 * end-of-swipe GC16 drops remaining trail cells). Uses time estimates rather than markers because the driver's
 * marker store can overflow; the touch recorder's "ink" lines verify the margins. */
#define CELL 24
static double *cell_end;    /* when all that was sent there is drawn … */
static double *cell_pic;    /* … and the last picture there (grey, colour), not counting a press's or the pen's black and white */
static unsigned char *cell_want;   /* 0, or how it is to be sent (K_…; the most thorough asked for) */
enum { K_NONE, K_A2, K_DU, K_GL16, K_GC16, K_FLASH };
static int cw, chh, track_ink;
static double want_at;   /* the soonest a wanted cell is done (0: none wanted) */
/* How long the panel is over a refresh, from the call to its end, measured on the slate (the longest of a few, and a
 * little): a coloured part is twice a grey one. On the Mac nothing is waited for, unless a test stands a panel in
 * (host_fbink.c, which is slower). */
#define INK_SPARE 20
static double ink_ms(int wf, int flash, int colour) {
#ifndef __linux__
	static int panel = -1;
	if (panel < 0) panel = getenv("CYBERSLATE_HOST_PANEL") != NULL;
	if (!panel) return 0;
	if (wf == WF_GC16 || wf == WF_GL16) return (wf == WF_GC16 ? 366 : 298) + INK_SPARE;   /* (the stand-in's own) */
#endif
	if (wf == WF_A2) return 120;
	if (wf == WF_DU) return 225;
	if (colour) return 700 + INK_SPARE;
	return (flash ? 420 : 330) + INK_SPARE;
}
void ui_track_ink(void) {
	if (track_ink) return;
	cw = (W + CELL - 1) / CELL, chh = (H + CELL - 1) / CELL;
	cell_end = calloc((size_t)(cw * chh), sizeof(double)), cell_pic = calloc((size_t)(cw * chh), sizeof(double)), cell_want = calloc((size_t)(cw * chh), 1);
	if (!cell_end || !cell_pic || !cell_want) { free(cell_end), free(cell_pic), free(cell_want), cell_end = cell_pic = NULL, cell_want = NULL; return; }
	track_ink = 1;
}
static void track_again(void) {   /* the panel turned: the grid is made anew for its shape */
	if (!track_ink) return;
	free(cell_end), free(cell_pic), free(cell_want), cell_end = cell_pic = NULL, cell_want = NULL, track_ink = 0, want_at = 0;
	ui_track_ink();
}
static void cells_of(Rect r, int *x0, int *y0, int *x1, int *y1) {   /* (x1, y1 exclusive) */
	*x0 = r.x / CELL, *y0 = r.y / CELL, *x1 = (r.x + r.w + CELL - 1) / CELL, *y1 = (r.y + r.h + CELL - 1) / CELL;
	if (*x1 > cw) *x1 = cw;
	if (*y1 > chh) *y1 = chh;
}
static void cells_mark(Rect r, int wf, double now, double ms) {   /* an update went out over R: MS of ink */
	int x0, y0, x1, y1;
	cells_of(r, &x0, &y0, &x1, &y1);
	double start = now;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			if (cell_end[y * cw + x] > now && cell_end[y * cw + x] + 140 > start) start = cell_end[y * cw + x] + 140;   /* (held behind the one it lands on, and that much more) */
	double end = start + ms;
	if (end > now + 1500) end = now + 1500;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++) {
			if (cell_end[y * cw + x] < end) cell_end[y * cw + x] = end;
			if (wf != WF_A2 && wf != WF_DU && cell_pic[y * cw + x] < end) cell_pic[y * cw + x] = end;
		}
}

Rect ui_actual_rects[UI_PARTS];
unsigned char ui_actual_colour[UI_PARTS];
int ui_actual_nrects = -1;

static void send_now(Rect r, int wf, int flash) {
	if (track_ink) {   /* (whatever waited to go here goes with it) */
		int x0, y0, x1, y1;
		cells_of(r, &x0, &y0, &x1, &y1);
		for (int y = y0; y < y1; y++) memset(cell_want + y * cw + x0, 0, (size_t)(x1 - x0));
	}
	cfg.wfm_mode = wfm_of(wf);
	cfg.is_flashing = flash;
	double t0 = tlog_on || track_ink ? now_ms() : 0;
	ui_actual_nrects = -1;
	fbink_refresh(fbfd, (uint32_t)r.y, (uint32_t)r.x, (uint32_t)r.w, (uint32_t)r.h, &cfg);
	if (tlog_on && ui_actual_nrects != 0) {
		tlog("upd #%u %s%s %d,%d %dx%d %.1f ms", fbink_get_last_marker(), wf_name(wf), flash ? " flash" : "", r.x, r.y, r.w, r.h, now_ms() - t0);
		if (ui_ink_usable) tlog("upd … in parts: grey to #%u, then its colour", ui_ink_usable), ink_track(ui_ink_usable, wf, t0, r, 0);
		ink_track(fbink_get_last_marker(), wf, t0, r, ui_ink_usable != 0);
	}
	if (ink_wait_estimated && !track_ink) ui_track_ink();   /* (wait_ink's estimates: from the first update on) */
	if (track_ink) {
		double ts = t0 ? t0 : now_ms();
		if (ui_actual_nrects < 0) cells_mark(r, wf, ts, ink_ms(wf, flash, 0));
		else for (int i = 0; i < ui_actual_nrects; i++) cells_mark(ui_actual_rects[i], wf, ts, ink_ms(wf, flash, ui_actual_colour[i]));
	}
	cfg.is_flashing = false;
	if (ui_actual_nrects != 0) nupdates++;
}
static void send_wanted(void);
static int pic_busy(Rect r) {   /* a picture is still being drawn in some of R */
	int x0, y0, x1, y1;
	cells_of(r, &x0, &y0, &x1, &y1);
	double now = now_ms();
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			if (cell_pic[y * cw + x] > now) return 1;
	return 0;
}
static double free_at(int i) { return cell_want[i] > K_DU ? cell_pic[i] : cell_end[i]; }   /* (cell I: a picture waits for pictures alone) */
/* R is sent to the panel. Where a refresh is still being drawn the panel may leave the new one out, and the old
 * picture stays (seen: parts of a screen not refreshed as apps opened): so what of R is free goes now and the rest as
 * it comes free (the main loop: want_at), with whatever is drawn there by then. The black and white ones, a press and
 * the pen's ink, go at once and are waited for by none: a new screen comes whole, the control pressed for it included. */
void update(Rect r, int wf, int flash) {
	r = rect_clamp(r);
	if (rect_empty(r)) return;
	if (!track_ink || wf == WF_A2 || wf == WF_DU || !pic_busy(r)) { send_now(r, wf, flash); return; }
	int x0, y0, x1, y1, k = flash ? K_FLASH : wf == WF_GC16 || wf == WF_REAGL ? K_GC16 : K_GL16;
	cells_of(r, &x0, &y0, &x1, &y1);
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			if (cell_want[y * cw + x] < k) cell_want[y * cw + x] = (unsigned char)k;
	send_wanted();
}
void update_all(int wf, int flash) { update(full_screen(), wf, flash); }

/* the wanted cells that are done inking, as few rects as is easy: each row's runs of done cells (a done cell
 * between two wanted ones goes too: nothing changed there, and nothing inks), a run with the same ends as the
 * row above's joins it. The rest waits: want_at. */
static void send_wanted(void) {
	double now = now_ms();
	want_at = 0;
	Rect open[64], out[64];
	int no = 0, nout = 0, kind = K_NONE;   /* (all that is free goes in one way, the most thorough any of it asked for) */
	for (int i = 0; i < cw * chh; i++)
		if (cell_want[i] > kind && free_at(i) <= now) kind = cell_want[i];
	for (int y = 0; y < chh; y++) {
		Rect row[32];
		int nr = 0;
		for (int x = 0; x < cw; x++) {
			if (!cell_want[y * cw + x]) continue;
			if (free_at(y * cw + x) > now) {
				if (!want_at || free_at(y * cw + x) < want_at) want_at = free_at(y * cw + x);
				continue;
			}
			int e = x, last = x;   /* a run: done cells from x, to the last wanted one */
			while (e + 1 < cw && (kind > K_DU ? cell_pic : cell_end)[y * cw + e + 1] <= now) {
				e++;
				if (cell_want[y * cw + e]) last = e;
			}
			if (nr < 32) row[nr++] = (Rect){x * CELL, y * CELL, (last - x + 1) * CELL, CELL};
			x = last;
		}
		Rect still[64];
		int ns = 0;
		for (int i = 0; i < no; i++) {   /* the rects from the rows above: one under it with the same ends extends it */
			int j = 0;
			while (j < nr && !(row[j].x == open[i].x && row[j].w == open[i].w)) j++;
			if (j < nr) { open[i].h += CELL; row[j] = row[--nr]; still[ns++] = open[i]; }
			else if (nout < 64) out[nout++] = open[i];
		}
		for (int j = 0; j < nr && ns < 64; j++) still[ns++] = row[j];
		memcpy(open, still, sizeof(Rect) * (size_t)ns), no = ns;
	}
	for (int i = 0; i < no && nout < 64; i++) out[nout++] = open[i];
	static const int WF_OF[] = {WF_A2, WF_A2, WF_DU, WF_GL16, WF_GC16, WF_GC16};
	for (int i = 0; i < nout; i++) send_now(rect_clamp(out[i]), WF_OF[kind], kind == K_FLASH);   /* (which clears their want) */
	if (nout == 64) want_at = now;   /* (more than fit: the rest next time round) */
}
/* R changed: it goes now where nothing inks, the rest when it's done; 1 if some of it waits */
int update_free(Rect r, int wf) {
	r = rect_clamp(r);
	if (rect_empty(r)) return 0;
	if (!track_ink) { update(r, wf, 0); return 0; }
	int x0, y0, x1, y1;
	cells_of(r, &x0, &y0, &x1, &y1);
	int k = wf == WF_A2 ? K_A2 : wf == WF_DU ? K_DU : wf == WF_GC16 || wf == WF_REAGL ? K_GC16 : K_GL16;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			if (cell_want[y * cw + x] < k) cell_want[y * cw + x] = (unsigned char)k;
	send_wanted();
	return want_at > 0;
}
int ink_busy(Rect r) {   /* (ui.h) some of R is still inking, by the cells' estimates (0 where none are kept) */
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
/* When ink_wait_estimated is set (Kindle Basic 2024), wait_ink() sleeps until the cells' estimated finish times
 * (capped at 2 s) instead of waiting on driver markers. HWTCON's 512-entry completed-marker store overflows after
 * ~512 updates in a session (dmesg: "Marker Store overflow"), after which marker waits miss and stall for the
 * driver's 5 s timeout ("wait marker[N] update timeout"). */
int ink_wait_estimated;
static void wanted_out(void) {   /* what waits for the panel goes to it, each part as it comes free */
	for (int i = 0; track_ink && want_at > 0 && i < 20; i++) {
		double w = want_at - now_ms();
		if (w > 0) usleep((useconds_t)(w * 1000) + 500);
		send_wanted();
	}
}
void wait_ink_rect(Rect r) {
	wanted_out();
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
	wanted_out();
	if (ink_wait_estimated) {
		double end = 0, now = now_ms();
		for (int i = 0; track_ink && i < cw * chh; i++)
			if (cell_end[i] > end) end = cell_end[i];
		if (end > now) usleep((useconds_t)(fmin(end - now, 2000) * 1000));
		return;
	}
	if (fbink_get_last_marker() != LAST_MARKER) fbink_wait_for_complete(fbfd, LAST_MARKER);
}

/* Partial (non-flashing) full-screen refreshes leave faint ghosts behind;
 * every few screen changes one flashes to clean them (never on in-place
 * same-screen updates such as live transcription or streaming text). */
#define FLASH_EVERY 7
static int since_flash;
static Screen *last_presented;
void present(int how) {
	if (how == RD_NONE) return;
	Screen *t = top_base();
	int screen_changed = (t != last_presented);
	last_presented = t;
	int every = ui_flash_every > 0 ? ui_flash_every : fb_color ? 6 : FLASH_EVERY;
	if (how != RD_FLASH && screen_changed && ++since_flash >= every) how = RD_FLASH;
	if (how == RD_FLASH) since_flash = 0;
	update_all(how == RD_FAST ? WF_GL16 : WF_GC16, how == RD_FLASH);
	/* (from when it goes: now, or once the refresh before it is over) */
	if (ui_tap_settle && screen_changed) settle_until = fmax(now_ms(), want_at) + fmax(0, ink_ms(how == RD_FAST ? WF_GL16 : WF_GC16, how == RD_FLASH, 0) - INK_SPARE);
}
/* a finger that comes down while a new screen is still being shown: not taken (its move and its up go with it) */
static int settling(void) { return ui_tap_settle && now_ms() < settle_until; }

/* ---- hotspots ------------------------------------------------------------------------ */
typedef struct { int id; Rect r; double radius; int feedback; Screen *owner; Rect fx; } Hot;   /* (fx: what a press
										  * inverts, r unless hot_shape) */
#define MAXHOT 200
static Hot hots[MAXHOT];
static int nhot;
static Screen *drawing;   /* the screen whose draw() is running */

/* only while a screen's draw() runs: partial redraws keep the hotspots they have */
static double hot_band_y, hot_band_h;   /* (hots_band) */
void hots_band(double y, double h) { hot_band_y = y, hot_band_h = h; }
static void add_hot(int id, double x, double y, double w, double h, double radius, int fb_) {
	if (hot_band_h > 0) {   /* cut to the band; one with under 20 units left in it isn't there */
		double y0 = y < hot_band_y ? hot_band_y : y, y1 = y + h > hot_band_y + hot_band_h ? hot_band_y + hot_band_h : y + h;
		if (y1 - y0 < 20) return;
		y = y0, h = y1 - y0;
	}
	if (nhot >= MAXHOT && drawing) {   /* (said once a screen: its later buttons don't answer) */
		static Screen *said;
		if (said != drawing) said = drawing, logm("ui: %s draws more than %d hotspots: the rest are dropped", drawing->name, MAXHOT);
	}
	if (nhot >= MAXHOT || !drawing) return;
	hots[nhot] = (Hot){id, drect(x, y, w, h), radius, fb_, drawing, {0, 0, 0, 0}};
	hots[nhot].fx = hots[nhot].r, nhot++;
}
/* (ui.h) register a touch target X,Y,W,H whose press highlight inverts only the button's drawn shape SX,SY,SW,SH
 * (radius R; a circle when R is half its side) */
void hot_shape(int id, double x, double y, double w, double h, double sx, double sy, double sw, double sh, double r) {
	if (nhot >= MAXHOT || !drawing) return;
	add_hot(id, x, y, w, h, r, 1);
	hots[nhot - 1].fx = drect(sx, sy, sw, sh);
}
void hot(int id, double x, double y, double w, double h, double radius) { add_hot(id, x, y, w, h, radius, 1); }
void hot_plain(int id, double x, double y, double w, double h) { add_hot(id, x, y, w, h, 0, 0); }
static Hot *hot_find(double x, double y) {
	int dx = (int)lround(X(x)), dy = (int)lround(Y(y));
	for (int i = nhot - 1; i >= 0; i--) {
		Hot *h = &hots[i];
		if (h->owner != top()) continue;
		if (dx >= h->r.x && dx < h->r.x + h->r.w && dy >= h->r.y && dy < h->r.y + h->r.h) return h;
	}
	return NULL;
}
int hot_at(double x, double y) {
	Hot *h = hot_find(x, y);
	return h ? h->id : -1;
}

/* ---- screens -------------------------------------------------------------------------- */
static Screen *stack[16];
static int sp;
static int pending = RD_NONE;
static int overlay_fresh;   /* an overlay was just pushed: draw/refresh only it */
/* a tapped control's highlight restored in the framebuffer while a redraw is pending: the panel still shows it inverted
 * until this rect is refreshed, including when a fresh overlay only refreshes its own area */
static Rect press_dirty;

Screen *top(void) { return sp ? stack[sp - 1] : NULL; }
Screen *top_base(void) {
	int i = sp - 1;
	while (i > 0 && stack[i]->overlay) i--;
	return i >= 0 ? stack[i] : NULL;
}
int depth(void) { return sp; }
Screen *screen_under(const Screen *s) {   /* (ui.h) the screen just under S on the stack; NULL: S is the bottom, or not on it */
	for (int i = sp - 1; i > 0; i--)
		if (stack[i] == s) return stack[i - 1];
	return NULL;
}
int stack_has(const Screen *s) {   /* (ui.h) S's place on the stack, 1 the bottom; 0: not on it */
	for (int i = sp - 1; i >= 0; i--)
		if (stack[i] == s) return i + 1;
	return 0;
}
Screen *top_drawn(void) { return drawing ? drawing : top(); }
int depth_drawn(void) {
	for (int i = sp - 1; drawing && i >= 0; i--)
		if (stack[i] == drawing) return i + 1;
	return sp;
}
void redraw(int how) {
	if (how > pending) pending = how;
}
int ui_hold_draw;   /* (ui.h) 1 while covered by another X window (Amazon modal / sleep screen): skip drawing to fb */
int redraw_pending(void) { return pending != RD_NONE || ui_hold_draw; }
void redraw_overlay(void) {
	Screen *t = top();
	if (t && t->overlay && t->area && pending == RD_NONE) overlay_fresh = 1;
	redraw(RD_FAST);
}

/* Blurred popup backdrops: an overlay with .blur captures a blurred copy of the framebuffer below (blur.c) on its
 * first draw, restores it under the overlay on each draw, and frees it on pop. The first draw refreshes the whole
 * screen; subsequent redraw_overlay() calls refresh only the overlay's area. */
#define BLUR_WASH 70   /* (the control center's BLUR_FADE: the same wash toward white) */
static unsigned char *blur_bg[16];
static int blur_new;   /* a blur just made: the next refresh is the whole screen */
static void blur_under(int i) {   /* (stack[i] is about to draw) */
	if (!stack[i]->overlay || !stack[i]->blur) return;
	if (!blur_bg[i] && (blur_bg[i] = blur_backdrop(fb, (size_t)stride, inv_gray, BLUR_WASH))) blur_new = 1;
	if (blur_bg[i]) {
		for (int y = 0; y < H; y++) memcpy(fb + (size_t)y * stride, blur_bg[i] + (size_t)y * W, (size_t)W);
		draw_rgb_clear_rect(full_screen());
	}
}
static void blur_drop(int i) { free(blur_bg[i]), blur_bg[i] = NULL; }
/* (ui.h) the screen as the fb shows it now, blurred and washed as a popup's backdrop (W × H bytes, malloc'd; NULL: no
 * memory), and one put back as the whole screen: a sheet over what was in front (pyapp.c's backdrop) */
unsigned char *blur_take(void) { return blur_backdrop(fb, (size_t)stride, inv_gray, BLUR_WASH); }
void blur_put(const unsigned char *b) {
	if (!b) return;
	for (int y = 0; y < H; y++) memcpy(fb + (size_t)y * stride, b + (size_t)y * W, (size_t)W);
	draw_rgb_clear_rect(full_screen());
}
static Screen *hex_owner;
static double hex_x, hex_y, hex_w, hex_h;
static Screen *active_screen;
Screen *ui_active_screen(void) { return active_screen ? active_screen : top(); }
static void call_sc(Screen *s, void (*fn)(void)) {
	if (!s || !fn) return;
	Screen *prev = active_screen;
	active_screen = s;
	fn();
	active_screen = prev;
}
static void call_sc_ev(Screen *s, const Ev *e) {
	if (!s || !s->event) return;
	Screen *prev = active_screen;
	active_screen = s;
	s->event(e);
	active_screen = prev;
}

void (*ui_before_draw)(Screen *s);   /* (app) a screen is about to be drawn again: what it drew for the front buttons goes */
static void draw_stack(void) {
	int base = sp - 1;
	while (base > 0 && stack[base]->overlay) base--;
	nhot = 0;
	ui_kb_up = 0;   /* (kb_draw sets it again) */
	hex_owner = NULL, hex_w = 0;
	for (int i = base; i < sp; i++) {
		drawing = stack[i];
		clear_clip();
		draw_tint_reset();
		blur_under(i);
		if (ui_before_draw) ui_before_draw(stack[i]);
		call_sc(stack[i], stack[i]->draw);
		draw_tint_reset();
	}
	drawing = NULL;
	clear_clip();
}
void (*ui_after_draw)(void);   /* (app) drawn over every full redraw, after the screens: cyberslate's "Waking…" pill */
void (*ui_on_frame)(void);     /* (app) called after a frame is refreshed to the panel (boot-once failsafe) */
void (*ui_on_input)(void);     /* (app) called when a real user touch/key/button is handled (boot-once failsafe) */
void (*ui_on_pagebtn)(int btn, int down);
int (*ui_pagebtn_timeout)(void);
void (*ui_pagebtn_tick)(void);
static void do_redraw(void) {
	if (ui_hold_draw) return;
	int how = pending;
	pending = RD_NONE;
	if (!sp || how == RD_NONE) return;
	Screen *t = top();
	if (overlay_fresh && t->overlay && t->area) {
		overlay_fresh = 0;
		int k = 0;   /* (its hotspots from an earlier draw go: redraw_overlay draws it again) */
		for (int i = 0; i < nhot; i++) if (hots[i].owner != t) hots[k++] = hots[i];
		nhot = k;
		drawing = t;
		clear_clip();
		blur_under(sp - 1);
		if (ui_before_draw) ui_before_draw(t);
		call_sc(t, t->draw);
		drawing = NULL;
		clear_clip();
		update(blur_new ? (Rect){0, 0, W, H} : t->area(), how == RD_FLASH ? WF_GC16 : WF_GL16, how == RD_FLASH);   /* (a flash asked: status.c's blank) */
		blur_new = 0;
		if (press_dirty.w > 0) update(press_dirty, WF_GL16, 0), press_dirty.w = 0;
		if (ui_on_frame) ui_on_frame();
		return;
	}
	overlay_fresh = 0;
	double t0 = tlog_on ? now_ms() : 0;
	draw_stack();
	if (ui_after_draw) ui_after_draw();
	if (tlog_on) tlog("draw %s %.1f ms", t->name ? t->name : "?", now_ms() - t0);
	present(how);
	press_dirty.w = 0, blur_new = 0;
	if (ui_on_frame) ui_on_frame();
}
/* everything drawn again, but only R refreshed (GL16): a small thing over the screen taken away. A full redraw on its
 * way does it instead */
void redraw_area(Rect r) {
	if (!sp || redraw_pending()) return;
	draw_stack();
	if (ui_after_draw) ui_after_draw();
	update(r, WF_GL16, 0);
}
/* one timer: FN once, MS from now (another call replaces it; 0 FN cancels) */
static double after_at;
static void (*after_fn)(void);
void ui_after(double ms, void (*fn)(void)) { after_fn = fn, after_at = fn ? now_ms() + ms : 0; }
void redraw_now(int how) {
	redraw(how);
	do_redraw();
}

void push(Screen *s) {
	if (sp >= (int)(sizeof(stack) / sizeof(stack[0]))) { logm("ui: %d screens deep: %s not opened", sp, s->name); return; }
	int clean = pending == RD_NONE;
	stack[sp++] = s;
	if (s->secure) {
#ifdef __linux__
		prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
	}
	logm("open %s", s->name);
	set_moves(s->moves);
	set_fingers(s->fingers);
	call_sc(s, s->enter);
	if (top() != s) return;   /* enter() moved on already */
	if (s->overlay && clean) overlay_fresh = 1;
	redraw(!s->overlay && sp == 2 ? RD_FLASH : RD_FAST);   /* clean GC16 flash when opening an app from Apps */
}
/* a deep clean: the whole panel driven to black and back to white, each with a
 * flashing GC16, so no trace of a simulation's frames survives (the screen below
 * is then drawn with one more flash) */
static void deghost(void) {
	wait_ink();
	clear_screen(BLACK);
	update_all(WF_GC16, 1);
	wait_ink();
	clear_screen(WHITE);
	update_all(WF_GC16, 1);
	wait_ink();
}
int (*pop_root)(void);
void pop(void) {
	if (sp <= 1) {
		if (pop_root && pop_root()) return;   /* hook may swap in another root screen instead of quitting */
		quit = 1;
		return;
	}
	Screen *s = stack[--sp];
	blur_drop(sp);
	call_sc(s, s->leave);
	int k = 0;
	for (int i = 0; i < nhot; i++)
		if (hots[i].owner != s) hots[k++] = hots[i];
	nhot = k;
	set_moves(top()->moves);
	set_fingers(top()->fingers);
	overlay_fresh = 0;
	call_sc(top(), top()->resume);
	if (s->deghost || s->secure) deghost();
	tap_reset();   /* a tap meant for the closed screen (or during deghost) doesn't land here */
	redraw(s->deghost || s->secure || (!s->overlay && sp == 1) ? RD_FLASH : RD_FAST);   /* clean GC16 flash returning to Apps */
}
int stack_has_secure(void) {
	for (int i = 0; i < sp; i++)
		if (stack[i]->secure) return 1;
	return 0;
}
void ui_pop_secure(void) {
	while (sp > 1 && stack[sp - 1]->secure) pop();
}
void replace_top(Screen *s) {   /* the top screen goes (leave; the one below isn't resumed), S in its place */
	if (!sp) { push(s); return; }
	Screen *old = stack[--sp];
	blur_drop(sp);
	call_sc(old, old->leave);
	int k = 0;
	for (int i = 0; i < nhot; i++)
		if (hots[i].owner != old) hots[k++] = hots[i];
	nhot = k;
	overlay_fresh = 0;
	tap_reset();
	push(s);
}
void replace_root(Screen *s) {   /* the only screen left goes, S in its place */
	if (sp == 1) replace_top(s);
}

/* ---- widgets ------------------------------------------------------------------------------ */
double header_extra_w;
void (*header_extra_draw)(double x, double y, double w, double h);
void (*header_extra_tap)(void);
int (*ui_home)(void);   /* (ui.h) */
int ui_kb_up;
int (*header_extra_show)(void);
int (*header_is_close)(void);
int (*header_no_back)(void);
int (*header_genie_show)(void);
void (*header_genie_tap)(void);
void (*ui_dock_tap)(int which, int how);
double header_extra2_w;
void (*header_extra2_draw)(double x, double y, double w, double h);
void (*header_extra2_tap)(void);
int (*header_extra2_show)(void);
static double hx_x, hx_w, hxg_x, hxg_w, hx2_x, hx2_w, hr_x;   /* (design units) */
void header_extra_mark(double x, double y, double w, double h) {
	if (!drawing) return;
	hex_owner = drawing, hex_x = x, hex_y = y, hex_w = w, hex_h = h;
}
Rect header_extra_rect(void) { return hx_w > 0 ? drect(hx_x, 8, hx_w, HEADER_H - 16) : (Rect){0, 0, 0, 0}; }
Rect header_extra2_rect(void) { return hx2_w > 0 ? drect(hx2_x, 8, hx2_w, HEADER_H - 16) : (Rect){0, 0, 0, 0}; }
double header_right_x(void) { return hr_x; }
void header(const char *title, const char *right_label, int right_hot) {
	HeaderBtn b = {right_label, right_hot};
	header_n(title, &b, right_label ? 1 : 0);
}
#define HB_ICON_W 64.0
static double header_btn_w(const char *l) {
	return !strcmp(l, "+") || !strcmp(l, "\xe2\x80\xa6") || !strcmp(l, "trash") || !strcmp(l, "localsend") ? HB_ICON_W : text_w(SEMI, 10, l) + 44;
}
static void header_btn(const HeaderBtn *b, double x, double w) {
	double y = 16, h = HEADER_H - 32, cx = x + w / 2, cy = y + h / 2;
	int plus = !strcmp(b->label, "+"), dots = !strcmp(b->label, "\xe2\x80\xa6"), bin = !strcmp(b->label, "trash"), ls = !strcmp(b->label, "localsend");
	if (!plus && !dots && !bin && !ls) { small_button(b->hot, x, y, w, h, b->label, 0); return; }
	int g = b->hot ? BLACK : GRAY;   /* (hot 0: grey, not tappable) */
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 3, g);
	if (plus) line(cx - 13, cy, cx + 13, cy, 4.5, g), line(cx, cy - 13, cx, cy + 13, 4.5, g);
	else if (bin) icon_trash(cx, cy + 2, 36, g);
	else if (ls) icon_localsend(cx, cy + 1, 42, g);
	else for (int i = -1; i <= 1; i++) disc(cx + i * 13, cy, 4, g);
	if (b->hot) hot(b->hot, x, y, w, h, h / 2);
}
/* "‹ LABEL" in bold in an outlined pill, its left edge at X (ui.h); its touch is the pill's own shape, 10 round it */
double end_pill(int id, double x, double y, double h, const char *label) {
	double tw = text_w(BOLD, 11.5, label), w = 30 + 18 + 12 + tw + 26, cy = y + h / 2;
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 3.5, BLACK);
	line(x + 40, cy - 13, x + 28, cy, 5, BLACK);
	line(x + 28, cy, x + 40, cy + 13, 5, BLACK);
	text_box(BOLD, 11.5, x + 30 + 18 + 12, y, tw + 6, h, LEFT, BLACK, label);
	hot_shape(id, x - 10, y - 10, w + 20, h + 20, x, y, w, h, h / 2);
	return w;
}
static const char *end_label;   /* (header_end: the next header's ‹ is this pill) */
static char end_buf[64];         /* (its words, kept: a caller's buffer may be used again before the header) */
void header_end(const char *label) { snprintf(end_buf, sizeof(end_buf), "%s", label ? label : "End"), end_label = end_buf; }
void header_n(const char *title, const HeaderBtn *b, int n) {
	fill_rect(0, 0, DW, HEADER_H, WHITE);
	if (ui_input_off) {   /* (standby: nothing answers a finger, so nothing that looks as if it would is drawn) */
		end_label = NULL, hx_w = hxg_w = hx2_w = 0, hr_x = DW - MARGIN;
		if (title && title[0]) text_box(SEMI, 15, MARGIN, 0, DW - 2 * MARGIN, HEADER_H, LEFT, BLACK, title);
		hline(0, DW, HEADER_H - 2, 2, BLACK);
		return;
	}
	double tx = 76;   /* (the title's left edge: past ‹, or past the end pill) */
	/* ‹ (back) or ✕ (close: leaves the app), centred at (44, 44); only its circle highlights */
	if (end_label) {
		tx = 12 + end_pill(HOT_BACK, 12, 14, HEADER_H - 28 - 4, end_label) + 20;
		end_label = NULL;
	} else if (header_no_back && header_no_back()) {
	} else if ((hot(HOT_BACK, 12, 12, 64, HEADER_H - 24, 32), header_is_close && header_is_close())) {
		line(32, 32, 56, 56, 5, BLACK);
		line(56, 32, 32, 56, 5, BLACK);
	} else {
		line(52, 28, 34, 44, 5, BLACK);
		line(34, 44, 52, 60, 5, BLACK);
	}
	/* laid out from the right edge: the primary extra slot (status/control-center shortcut) rightmost, then the
	 * optional second slot, then header buttons b[0..n-1] */
	double rw = 0;
	double ew = header_extra_draw && (!header_extra_show || header_extra_show()) ? header_extra_w : 0;
	hx_w = ew;
	if (ew > 0) {
		hx_x = DW - MARGIN - ew;
		header_extra_draw(hx_x, 14, ew, HEADER_H - 28);
		double pw = ew + 16, ph = HEADER_H - 28;
		hot_shape(HOT_HEADER_EXTRA, hx_x - 6, 0, DW - hx_x + 6, HEADER_H - 2, hx_x, 14, pw, ph, ph / 2);
		rw += ew;
	}
	double gw = header_genie_tap && header_genie_show && header_genie_show() ? 58.0 : 0;
	hxg_w = gw;
	if (gw > 0) {
		hxg_x = DW - MARGIN - (rw > 0 ? rw + 12 : 0) - gw;
		double gy = 14, gh = HEADER_H - 28, gcx = hxg_x + gw / 2, gcy = gy + gh / 2;
		round_rect(hxg_x, gy, gw, gh, gh / 2, WHITE);
		round_frame(hxg_x, gy, gw, gh, gh / 2, 3, BLACK);
		double sp[] = {gcx - 2, gcy - 15, gcx + 2.5, gcy - 3.5, gcx + 14, gcy + 1, gcx + 2.5, gcy + 5.5,
			       gcx - 2, gcy + 17, gcx - 6.5, gcy + 5.5, gcx - 18, gcy + 1, gcx - 6.5, gcy - 3.5};
		double sm[] = {gcx + 12, gcy - 16, gcx + 13.8, gcy - 11.2, gcx + 18.5, gcy - 9.5, gcx + 13.8, gcy - 7.8,
			       gcx + 12, gcy - 3, gcx + 10.2, gcy - 7.8, gcx + 5.5, gcy - 9.5, gcx + 10.2, gcy - 11.2};
		polygon(sp, 8, BLACK);
		polygon(sm, 8, BLACK);
		hot_shape(HOT_HEADER_GENIE, hxg_x - 4, 4, gw + 8, HEADER_H - 8, hxg_x, gy, gw, gh, gh / 2);
		rw += (rw > 0 ? 12 : 0) + gw;
	}
	double ew2 = header_extra2_draw && (!header_extra2_show || header_extra2_show()) ? header_extra2_w : 0;
	hx2_w = ew2;
	if (ew2 > 0) {
		hx2_x = DW - MARGIN - (rw > 0 ? rw + 12 : 0) - ew2;
		header_extra2_draw(hx2_x, 8, ew2, HEADER_H - 16);
		hot(HOT_HEADER_EXTRA2, hx2_x, 8, ew2, HEADER_H - 16, 18);
		rw += (rw > 0 ? 12 : 0) + ew2;
	}
	for (int i = 0; i < n; i++) {
		if (!b[i].label) continue;
		double w = header_btn_w(b[i].label);
		if (rw > 0) rw += 12;
		rw += w;
		header_btn(&b[i], DW - MARGIN - rw, w);
	}
	hr_x = DW - MARGIN - rw;
	if (title && title[0]) text_box(SEMI, 15, tx, 0, DW - tx - MARGIN - rw - 16, HEADER_H, LEFT, BLACK, title);
	hline(0, DW, HEADER_H - 2, 2, BLACK);
}
/* header with a tappable title pill (outlined pill with a down chevron in place of the title); returns the pill's right edge */
double header_switch(const char *title, const char *right_label, int right_hot, int pill_hot) {
	header("", right_label, right_hot);
	double x = 84, y = 14, h = HEADER_H - 28, cw = 40;
	double tw = fmin(text_w(SEMI, 14, title), hr_x - 16 - x - 24 - cw);
	double w = 24 + tw + cw;
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 3, BLACK);
	text_box(SEMI, 14, x + 22, y, tw + 4, h, LEFT, BLACK, title);
	double cx = x + 24 + tw + cw / 2 - 4, cy = y + h / 2 + 1;   /* (the chevron) */
	line(cx - 9, cy - 5, cx, cy + 5, 4, BLACK), line(cx, cy + 5, cx + 9, cy - 5, 4, BLACK);
	hot(pill_hot, x, y, w, h, h / 2);
	return x + w;
}

static void button_(int id, double x, double y, double w, double h, const char *label, int primary, double pt) {
	double r = h < 70 ? h / 2 : 18;
	if (primary) round_rect(x, y, w, h, r, BLACK);
	else {
		round_rect(x, y, w, h, r, WHITE);
		round_frame(x, y, w, h, r, 3, BLACK);
	}
	text_box(SEMI, pt, x + 8, y, w - 16, h, CENTRE, primary ? WHITE : BLACK, label);
	if (id >= 0) hot(id, x, y, w, h, r);
}
void button(int id, double x, double y, double w, double h, const char *label, int primary) {
	button_(id, x, y, w, h, label, primary, 13);
}
void small_button(int id, double x, double y, double w, double h, const char *label, int primary) {
	button_(id, x, y, w, h, label, primary, 10);
}
void footer_note(const char *s) { text_wrap(SANS, 8, MARGIN, DH - 58, DW - 2 * MARGIN, 2, 0, CENTRE, DARK, s); }
void panel(double x, double y, double w, double h) { round_frame(x, y, w, h, 18, 2, BLACK); }
void kv_row(double x, double y, double w, const char *k, const char *v) {
	double kw = text_w(SANS, 10, k) + 24;
	text_box(SANS, 10, x, y, w, 44, LEFT, DARK, k);
	text_box(SEMI, 10, x + kw, y, w - kw, 44, RIGHT, BLACK, v);
}
void progress_bar(double x, double y, double w, double h, double frac) {
	if (frac < 0) frac = 0;
	if (frac > 1) frac = 1;
	round_frame(x, y, w, h, h / 2, 2.5, BLACK);
	double iw = (w - 10) * frac;
	if (iw > 0) round_rect(x + 5, y + 5, iw < h - 10 ? h - 10 : iw, h - 10, (h - 10) / 2, BLACK);
}
/* A screen's pages. At the screen's foot it is the front buttons' dock (‹ Page, Page ›, where it is of how many, and
 * the hold: the shell's marks, src/shell/standby.c), there with one page too, since the hold is always the button's.
 * The marks answer no finger, but one on either half of their strip is the pager's tap as ever. A player's screen
 * keeps the buttons for what plays, and a pager higher up is not at the buttons: page dots (or "2 / 15") between two
 * wide ‹ › buttons, none for one page. */
int (*ui_dock_pages)(int page, int pages);
void pager(double y, int page, int npages) {
	Screen *t = top();
	if (y >= DH - 90 && ui_dock_pages && !(t && t->player)) {
		int back = ui_dock_pages(page, npages < 1 ? 1 : npages);   /* (1: the left one turns back) */
		if (npages > 1) {
			hot(back ? HOT_PREV : HOT_NEXT, 0, DH - 44, DW / 2, 44, 0);
			hot(back ? HOT_NEXT : HOT_PREV, DW / 2, DH - 44, DW / 2, 44, 0);
		}
		return;
	}
	if (npages < 2) return;
	double cy = y + 32, bw = 150, bh = 52;
	for (int side = 0; side < 2; side++) {
		int on = side ? page < npages - 1 : page > 0;
		double x = side ? DW - MARGIN - bw : MARGIN, cx = x + bw / 2, d = side ? 1 : -1;
		round_frame(x, cy - bh / 2, bw, bh, bh / 2, 2.5, on ? BLACK : LIGHT);
		line(cx - 6 * d, cy - 12, cx + 6 * d, cy, 4.5, on ? BLACK : LIGHT);
		line(cx + 6 * d, cy, cx - 6 * d, cy + 12, 4.5, on ? BLACK : LIGHT);
	}
	if (npages <= 12) {
		double gap = 22, x0 = DW / 2 - gap * (npages - 1) / 2;
		for (int i = 0; i < npages; i++)
			if (i == page) disc(x0 + i * gap, cy, 6, BLACK);
			else ring(x0 + i * gap, cy, 5, 1.8, GRAY);
	} else {
		char s[32];
		snprintf(s, sizeof(s), "%d / %d", page + 1, npages);
		text_box(SANS, 8.5, MARGIN + bw, y, DW - 2 * MARGIN - 2 * bw, 64, CENTRE, GRAY, s);
	}
	hot(HOT_PREV, 0, y, DW / 2, 64, 0);   /* (taps either side of the cue still turn) */
	hot(HOT_NEXT, DW / 2, y, DW / 2, 64, 0);
}
int pager_event(const Ev *e, int *page, int npages, int flags) {
	int d;
	if (npages < 1) npages = 1;
	if (e->type == EV_TAP && (e->hot == HOT_PREV || e->hot == HOT_NEXT)) d = e->hot == HOT_NEXT ? 1 : -1;
	else if (flags & PG_TAPS) return 0;
	else if (e->type == EV_SWIPE) {
		/* PG_POP / PG_POP1 consume a right swipe on the first (or only) page without turning or popping */
		if ((flags & (PG_POP | PG_POP1)) && e->dir == 'r' && (((flags & PG_POP) && *page == 0) || npages < 2)) return 1;
		d = e->dir == 'l' || e->dir == 'u' ? 1 : -1;
	} else if (e->type == EV_KEY) d = !strcmp(e->key, "pageup") ? -1 : 1;
	else return 0;
	int p = *page + d;
	if (flags & PG_WRAP) p = (p + npages) % npages;
	else p = p < 0 ? 0 : p >= npages ? npages - 1 : p;
	if (p != *page) *page = p, redraw(flags & PG_FULL ? RD_FULL : RD_FAST);
	return 1;
}
#define SCROLL_POP_MS 250
void scroller_tick(Scroller *s) {
	if (!s->scrolling || fabs(s->want - *s->off) < 0.5 || now_ms() - s->pop < SCROLL_POP_MS) return;
	*s->off = s->want, s->pop = now_ms();
	s->draw(0);
	update(drect(0, s->y, DW, s->h), WF_GL16, 0);
}
int scroller_event(Scroller *s, const Ev *e, int on) {
	switch (e->type) {
	case EV_DOWN:
		s->scrolled = 0;   /* (a new gesture) */
		if (e->y >= s->y && on) s->scrolling = 1, s->off0 = s->want = *s->off, s->pop = 0, s->screen->tick_ms = 100;
		return 1;
	case EV_MOVE: {
		if (!s->scrolling) return 1;
		double dy = e->y - e->y0;
		if (!s->scrolled && fabs(dy) < 16) return 1;
		s->scrolled = 1;
		s->want = s->stop(s->off0 - dy, 0);
		return 1;
	}
	case EV_UP:
		if (!s->scrolling) return 1;
		s->scrolling = 0, s->screen->tick_ms = 0;
		if (s->scrolled) *s->off = s->want, redraw(RD_FAST);   /* (the last step, and the hotspots where the rows are now) */
		return 1;
	case EV_HOLD:
	case EV_SWIPE:   /* (no swiping: a drag scrolls) */
		return 1;
	case EV_KEY:   /* a screen on: the row cut at the bottom comes to the top (or back) */
		*s->off = !strcmp(e->key, "pageup") ? s->stop(*s->off - s->h + 1, 1) : s->stop(*s->off + s->h - 1, -1);
		redraw(RD_FAST);
		return 1;
	case EV_TAP: return s->scrolled;
	default: return 0;
	}
}
void scroller_bar(const Scroller *s, double content_h, double max_off) {
	if (content_h <= s->h) return;
	double t = s->y + 8, th = s->h - 16, h = th * s->h / content_h, w = 6;
	if (h < 44) h = 44;
	round_rect(DW - w - 6, t + (th - h) * *s->off / max_off, w, h, w / 2, DARK);
}
void card_frame(double x, double y, double w, double h) {
	round_rect(x + 4, y + 6, w, h, 22, 0x44);   /* (a shadow: it's over a screen) */
	round_rect(x, y, w, h, 22, WHITE);
	round_frame(x, y, w, h, 22, 3, BLACK);
}
/* Transient notification cards (tapping closes early):
 * - toast(msg): centred card with a ✓ and 1–2 lines of MSG for TOAST_MS.
 * - toast_note(msg, sub): centred multiline card without ✓ — bold MSG above up to 3 italic lines of SUB for TOAST_NOTE_MS. */
#define TOAST_MS 1600.0
#define TOAST_NOTE_MS 2600.0
#define TN_PT 14.0
#define TN_SUB_PT 11.0
#define TN_SUB_LH 36.0
static char toast_msg[120], toast_sub[160];
static double toast_at;
extern Screen toast_screen;
static void toast_box(double *x, double *y, double *w, double *h) {
	if (toast_sub[0]) {
		*x = MARGIN + 40, *w = DW - 2 * MARGIN - 80;
		int n = text_lines(SANS_I, TN_SUB_PT, *w - 60, toast_sub);
		*h = 30 + 50 + 6 + (n > 3 ? 3 : n) * TN_SUB_LH + 26;
	} else {
		*x = MARGIN + 70, *w = DW - 2 * MARGIN - 140;
		*h = text_w(SEMI, 12, toast_msg) > *w - 130 ? 150 : 112;
	}
	*y = DH / 2 - 4 - *h / 2;
}
static Rect toast_area(void) {
	double x, y, w, h;
	toast_box(&x, &y, &w, &h);
	return drect(x - 10, y - 10, w + 24, h + 26);
}
static void toast_draw(void) {
	double x, y, w, h;
	toast_box(&x, &y, &w, &h);
	card_frame(x, y, w, h);
	if (toast_sub[0]) {
		text_box(BOLD, TN_PT, x + 30, y + 30, w - 60, 50, CENTRE, BLACK, toast_msg);
		text_wrap(SANS_I, TN_SUB_PT, x + 30, y + 30 + 50 + 6, w - 60, 3, TN_SUB_LH, CENTRE, DARK, toast_sub);
	} else {
		disc(x + 62, y + h / 2, 30, BLACK);
		line(x + 48, y + h / 2, x + 58, y + h / 2 + 10, 6, WHITE), line(x + 58, y + h / 2 + 10, x + 77, y + h / 2 - 11, 6, WHITE);
		const char *m = toast_msg[0] ? toast_msg : "Saved";
		if (h > 112) text_wrap(SEMI, 12, x + 110, y + h / 2 - 41, w - 130, 2, 42, LEFT, BLACK, m);
		else text_box(SEMI, 12, x + 110, y, w - 130, h, LEFT, BLACK, m);
	}
	hot(1, x, y, w, h, 18);
}
static void deliver(Ev *e);
static void toast_event(const Ev *e) {
	if (e->type == EV_KEY) { Ev k = *e; pop(); deliver(&k); return; }
	if (e->type == EV_TAP || e->type == EV_SWIPE) pop();
}
static void toast_tick(void) {
	if (now_ms() - toast_at >= (toast_sub[0] ? TOAST_NOTE_MS : TOAST_MS) && top() == &toast_screen) pop();
}
Screen toast_screen = {.name = "toast", .draw = toast_draw, .event = toast_event, .tick = toast_tick, .overlay = 1,
		       .area = toast_area, .tick_ms = 250};
void toast_note(const char *msg, const char *sub) {
	snprintf(toast_msg, sizeof(toast_msg), "%s", msg);
	snprintf(toast_sub, sizeof(toast_sub), "%s", sub ? sub : "");
	toast_at = now_ms();
	if (top() != &toast_screen) push(&toast_screen);
	overlay_fresh = 0, redraw(RD_FAST);   /* (all of it, not its area alone: the screen under it has just changed, an
						 * editor closed) */
}
void toast(const char *msg) { toast_note(msg, NULL); }

/* ---- confirm popup (opposite vertical half from trigger tap) -------------------------------- */
#define CONFIRM_W 600.0
#define CONFIRM_H (DH < 900 ? 290.0 : 330.0)
enum { HOT_CONFIRM_NO = 9301, HOT_CONFIRM_YES = 9300 };
static struct {
	double y;
	char title[120], note[220], yes[48];
	void (*on_yes)(void *);
	void *ctx;
} cf;
static Rect confirm_area(void) {
	double x = (DW - CONFIRM_W) / 2;
	return drect(x - 10, cf.y - 10, CONFIRM_W + 24, CONFIRM_H + 26);
}
static void confirm_draw(void) {
	double x = (DW - CONFIRM_W) / 2, h = CONFIRM_H, y = cf.y > 0 ? cf.y : (DH < 900 ? 84.0 : 250.0), w = CONFIRM_W;
	if (y + h > DH - 20) y = DH - h - 20;
	const char *title = cf.title[0] ? cf.title : "Delete this bookmark?";
	const char *note = cf.title[0] ? cf.note : "Its note is removed with it.";
	const char *yes = cf.yes[0] ? cf.yes : "Delete";
	round_rect(x, y, w, h, 34, WHITE);
	round_frame(x, y, w, h, 34, 3, BLACK);
	text_box(BOLD, 14, x + 30, y + 22, w - 60, 56, CENTRE, BLACK, title);
	if (note[0]) text_wrap(SANS, 10, x + 40, y + 84, w - 80, 2, 0, CENTRE, DARK, note);
	double bw = (w - 60 - 20) / 2, bh = DH < 900 ? 78 : 88;
	button(HOT_CONFIRM_NO, x + 30, y + h - 28 - bh, bw, bh, "Cancel", 0);
	int danger = !strncasecmp(yes, "Delete", 6) || !strncasecmp(yes, "Remove", 6) || !strncasecmp(yes, "Wipe", 4) ||
		     !strncasecmp(yes, "Reset", 5) || !strncasecmp(yes, "Forget", 6) || !strncasecmp(yes, "Discard", 7) ||
		     !strncasecmp(yes, "Unsubscribe", 11);
	if (danger) draw_tint_begin(DANGER_R, DANGER_G, DANGER_B);
	button(HOT_CONFIRM_YES, x + 30 + bw + 20, y + h - 28 - bh, bw, bh, yes, 1);
	if (danger) draw_tint_end();
}
static void confirm_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	double x = (DW - CONFIRM_W) / 2;
	if (e->hot != HOT_CONFIRM_YES && e->hot != HOT_CONFIRM_NO &&
	    e->x >= x && e->x <= x + CONFIRM_W && e->y >= cf.y && e->y <= cf.y + CONFIRM_H) return;
	void (*fn)(void *) = e->hot == HOT_CONFIRM_YES ? cf.on_yes : NULL;
	void *ctx = cf.ctx;
	pop();
	if (fn) fn(ctx);
}
Screen confirm_screen = {.name = "confirm", .draw = confirm_draw, .event = confirm_event,
			 .overlay = 1, .blur = 1, .area = confirm_area};
void ui_confirm(double at_y, const char *title, const char *note, const char *yes_label,
		void (*on_yes)(void *), void *ctx) {
	cf.y = at_y >= DH / 2 ? (DH < 900 ? 84.0 : 250.0) : (DH - CONFIRM_H - (DH < 900 ? 36.0 : 134.0));
	snprintf(cf.title, sizeof(cf.title), "%s", title ? title : "Delete?");
	snprintf(cf.note, sizeof(cf.note), "%s", note ? note : "");
	snprintf(cf.yes, sizeof(cf.yes), "%s", (yes_label && *yes_label) ? yes_label : "Delete");
	cf.on_yes = on_yes;
	cf.ctx = ctx;
	if (top() != &confirm_screen) push(&confirm_screen);
	else redraw_overlay();
}
void switch_pill(double x, double y, int on, int g) {
	double w = SWITCH_W, h = SWITCH_H, r = h / 2;
	if (on) round_rect(x, y, w, h, r, g);
	else round_frame(x, y, w, h, r, 3, g);
	disc(on ? x + w - r : x + r, y + r, r - 9, on ? WHITE : g);
}
double text_tabs(int hot0, const char *const *labels, int n, int sel) {
	double tx = MARGIN;
	for (int k = 0; k < n; k++) {
		double w = text_w(SEMI, 11, labels[k]);
		text_box(k == sel ? SEMI : SANS, 11, tx, HEADER_H + 6, w + 4, 44, LEFT, k == sel ? BLACK : GRAY, labels[k]);
		if (k == sel) fill_rect(tx, HEADER_H + 48, w, 4, BLACK);
		hot_plain(hot0 + k, tx - 10, HEADER_H, w + 26, 56);
		tx += w + 34;
	}
	return tx;
}
void segmented_pill(int hot0, double x, double y, double w, double h, const char **labels, const int *fonts, int n, int sel) {
	round_frame(x, y, w, h, h / 2, 2.5, BLACK);
	double sw = w / n;
	for (int i = 0; i < n; i++) {
		double sx = x + i * sw;
		if (i == sel) round_rect(sx + 4, y + 4, sw - 8, h - 8, (h - 8) / 2, BLACK);
		text_box(fonts ? fonts[i] : SANS, 10, sx, y, sw, h, CENTRE, i == sel ? WHITE : BLACK, labels[i]);
		hot_shape(hot0 + i, sx, y, sw, h, sx + 4, y + 4, sw - 8, h - 8, (h - 8) / 2);   /* (the segment's own pill: the rule) */
	}
}

/* ---- input --------------------------------------------------------------------------------- */
static int in_fd = -1;
static char moves_flag[320], own_fifo[256];
static pid_t serve_pid;
static char inbuf[16384];
static int inlen;
static long accept_cs;      /* input stamped before this is ignored */
static double last_input_ms;

void tap_reset(void) { accept_cs = boot_cs(); }
void set_moves(int on) {
	if (!moves_flag[0]) return;
	if (on) close(open(moves_flag, O_WRONLY | O_CREAT, 0644));
	else unlink(moves_flag);
}

/* ---- per-finger multi-touch -----------------------------------------------------------------------------------
 * X reports only one pointer, so screens with .fingers set read raw evdev events directly from the touch panel
 * (without grabbing it, so X still gets all touches). Decodes MT protocol B (ABS_MT_SLOT, ABS_MT_TRACKING_ID,
 * ABS_MT_POSITION_X/Y) and emits EV_FDOWN / EV_FMOVE / EV_FUP per slot on SYN_REPORT. The Kindle Basic 2024's
 * pt_mt controller tracks at most two fingers; its raw coordinates match screen pixels without rotation. Opened
 * only while a .fingers screen is on top. On Mac builds, CYBERSLATE_INPUT accepts "CS finger down|move|up N X Y". */
#define FG_MAX 10
static int fg_fd = -1, fg_cur;
static struct { int id, x, y, was, sx, sy; } fg[FG_MAX];
typedef struct { unsigned long sec, usec; unsigned short type, code; int value; } RawEv;   /* (linux/input.h's: its
	names clash with ours) */
void set_fingers(int on) {
	if (on && fg_fd < 0) {
		const char *dev = dev_input("CYBERSLATE_TOUCH", "pt_mt cyttsp goodix", NULL);
		fg_fd = dev ? open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
		for (int i = 0; i < FG_MAX; i++) fg[i].id = -1, fg[i].was = 0;
		fg_cur = 0;
		if (fg_fd >= 0) logm("fingers: reading %s", dev);
	} else if (!on && fg_fd >= 0) close(fg_fd), fg_fd = -1;
}
static void deliver(Ev *e);
static void finger_ev(int type, int finger, int devx, int devy, long cs) {
	Screen *t = top();
	if (!t || !t->fingers || cs < accept_cs) return;
	Ev e = {.type = type, .cs = cs, .hot = -1, .finger = finger, .devx = devx, .devy = devy, .rawx = devx, .rawy = devy};
	e.x = e.x0 = ux(devx), e.y = e.y0 = uy(devy);
	last_input_ms = now_ms();
	deliver(&e);
}
static void fingers_read(void) {
	RawEv ev[64];
	ssize_t n;
	while ((n = read(fg_fd, ev, sizeof(ev))) > 0) {
		for (int k = 0; k < (int)(n / (ssize_t)sizeof(ev[0])); k++) {
			const RawEv *e = &ev[k];
			if (e->type == 3) {   /* EV_ABS */
				if (e->code == 0x2f) fg_cur = e->value >= 0 && e->value < FG_MAX ? e->value : 0;   /* ABS_MT_SLOT */
				else if (e->code == 0x39) fg[fg_cur].id = e->value;      /* ABS_MT_TRACKING_ID */
				else if (e->code == 0x35) fg[fg_cur].x = e->value;       /* ABS_MT_POSITION_X */
				else if (e->code == 0x36) fg[fg_cur].y = e->value;       /* ABS_MT_POSITION_Y */
				continue;
			}
			if (e->type != 0 || e->code != 0) continue;   /* (EV_SYN SYN_REPORT: the frame is whole) */
			long cs = boot_cs();
			for (int i = 0; i < FG_MAX; i++) {
				if (fg[i].id >= 0 && !fg[i].was) {
					fg[i].was = 1, fg[i].sx = fg[i].x, fg[i].sy = fg[i].y;
					finger_ev(EV_FDOWN, i, fg[i].x, fg[i].y, cs);
				} else if (fg[i].id >= 0 && (fg[i].x != fg[i].sx || fg[i].y != fg[i].sy)) {
					fg[i].sx = fg[i].x, fg[i].sy = fg[i].y;
					finger_ev(EV_FMOVE, i, fg[i].x, fg[i].y, cs);
				} else if (fg[i].id < 0 && fg[i].was) {
					fg[i].was = 0;
					finger_ev(EV_FUP, i, fg[i].sx, fg[i].sy, cs);
				}
				if (fg_fd < 0) return;   /* (the event closed the screen) */
			}
		}
	}
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		logm("fingers: the panel went away");
		close(fg_fd), fg_fd = -1;
	}
}

static int open_input(void) {
	if (getenv("CYBERSLATE_NO_INPUT")) return -1;
	const char *fifo = getenv("CYBERSLATE_INPUT");
	if (!fifo || !*fifo) {
		/* not under the launcher: run our own input server */
		snprintf(own_fifo, sizeof(own_fifo), "%s/input.%d", cs_run_dir(), getpid());
		if (mkfifo(own_fifo, 0600) != 0) { own_fifo[0] = 0; return -1; }
		fifo = own_fifo;
		char kinput[512];
		snprintf(kinput, sizeof(kinput), "%s/bin/kinput", cs_dir);
		serve_pid = fork();
		if (serve_pid == 0) { execl(kinput, "kinput", "serve", fifo, (char *)NULL); _exit(127); }
	}
	snprintf(moves_flag, sizeof(moves_flag), "%s.moves", fifo);
	unlink(moves_flag);
	return open(fifo, O_RDWR | O_NONBLOCK);   /* RDWR: never blocks, never EOF */
}

/* press feedback */
static struct { int active, id; Saved saved; Rect r; } press;
int press_feedback = 1;
static void press_start(double x, double y) {
	if (!press_feedback) return;
	Hot *h = hot_find(x, y);
	if (!h || !h->feedback) return;
	press.saved = save_rect(h->fx);
	invert_round(h->fx, h->radius);
	update(h->fx, WF_DU, 0);
	press.active = 1, press.id = h->id, press.r = h->fx;
}
static void press_end(int keep) {   /* keep: the tap fires; else just undo */
	if (!press.active) return;
	press.active = 0;
	restore_rect(&press.saved);
	if (!keep) update(press.r, WF_GL16, 0);
	else press_dirty = press.r;   /* (refreshed after the tap: below, or by the redraw it causes) */
}

static void deliver(Ev *e) {
	Screen *t = top();
	call_sc_ev(t, e);
}

int hw_keyboard;
Screen *type_screen;
void (*hw_keyboard_changed)(void);
static void typed(long cs, const char *k) {
	Screen *t = top();
	Ev e = {.type = EV_TYPE, .cs = cs, .hot = -1};
	if (t && t == type_screen) {
		snprintf(e.key, sizeof(e.key), "%s", k);
		deliver(&e);
		return;
	}
	const char *pg = !strcmp(k, "left") || !strcmp(k, "up") ? "pageup"
		       : !strcmp(k, "right") || !strcmp(k, "down") || !strcmp(k, " ") ? "pagedown" : NULL;
	if (!pg) return;
	e.type = EV_KEY;
	snprintf(e.key, sizeof(e.key), "%s", pg);
	deliver(&e);
}

static int touching;
static double tx0, ty0;
/* long press: armed on a down, disarmed by moving away; fires from the loop */
static int hold_armed, hold_fired;
static double hold_at;
static Ev hold_ev;
static void wake_global(void);

static void do_redraw(void);
static void dispatch_touch(long cs, const char *what, int devx, int devy, int rawx, int rawy) {
	Ev e = {.cs = cs, .devx = devx, .devy = devy, .rawx = rawx, .rawy = rawy, .hot = -1};
	e.x = ux(devx), e.y = uy(devy);
	Screen *t = top();
	if (!strcmp(what, "down")) {
		if (settling()) { if (tlog_on) tlog("down dropped: the screen is still being shown"); return; }
		touching = 1;
		tx0 = e.x, ty0 = e.y;
		e.type = EV_DOWN, e.x0 = e.x, e.y0 = e.y;
		e.hot = hot_at(e.x, e.y);
		hold_fired = 0;
		hold_armed = t && t->moves;
		hold_at = now_ms() + HOLD_MS, hold_ev = e;
		if (t && t->moves) deliver(&e);
		press_start(e.x, e.y);
		return;
	}
	if (!touching) return;
	e.x0 = tx0, e.y0 = ty0;
	if (!strcmp(what, "move")) {
		e.type = EV_MOVE;
		if (hold_armed && fabs(e.x - tx0) + fabs(e.y - ty0) > 30) hold_armed = 0;
		if (t && t->moves) deliver(&e);
		return;
	}
	if (strcmp(what, "up") != 0) return;
	touching = 0;
	hold_armed = 0;
	if (ui_on_input) ui_on_input();
	if (t && t->moves) {
		e.type = EV_UP;
		deliver(&e);
	}
	if (hold_fired) { hold_fired = 0; return; }   /* the hold was the gesture */
	double ddx = e.x - tx0, ddy = e.y - ty0, ax = fabs(ddx), ay = fabs(ddy);
	if (ax + ay <= 40) {
		e.type = EV_TAP;
		e.x = tx0, e.y = ty0;
		e.hot = hot_at(tx0, ty0);
		int was = press.active && press.id == e.hot;
		press_end(was);
		if (top() != t) return;   /* (screen changed under us) */
		if (e.hot == HOT_HEADER_EXTRA && header_extra_tap) { header_extra_tap(); return; }
		if (e.hot == HOT_HEADER_GENIE && header_genie_tap) { header_genie_tap(); return; }
		if (e.hot >= HOT_DOCK0 && e.hot < HOT_DOCK0 + 6 && ui_dock_tap) { ui_dock_tap((e.hot - HOT_DOCK0) / 3, (e.hot - HOT_DOCK0) % 3); return; }
		if (e.hot == HOT_HEADER_EXTRA2 && header_extra2_tap) { header_extra2_tap(); return; }
		deliver(&e);
		if (was && pending == RD_NONE && press_dirty.w > 0) update(press_dirty, WF_GL16, 0), press_dirty.w = 0;
		return;
	}
	press_end(0);
	if (ui_input_off) return;   /* (standby, the pen on a drawing surface's controls: it picks one, and swipes nothing) */
	if (ay >= 120 && ay > 2 * ax) e.type = EV_SWIPE, e.dir = ddy < 0 ? 'u' : 'd';
	else if (ax >= 120 && ax > 2 * ay) e.type = EV_SWIPE, e.dir = ddx < 0 ? 'l' : 'r';
	else return;
	if (top() != t) return;   /* EV_UP already closed the screen this gesture belonged to */
	/* a swipe down starting directly inside the header's control-center shortcut activates it (only on screens that
	 * show the slot — not overlays, lock, or fullscreen book pages) */
	int in_cc = hot_at(tx0, ty0) == HOT_HEADER_EXTRA ||
		    (hex_owner == t && hex_w > 0 && tx0 >= hex_x && tx0 <= hex_x + hex_w && ty0 >= hex_y && ty0 <= hex_y + hex_h);
	if (e.dir == 'd' && header_extra_tap && in_cc) {
		header_extra_tap();
		return;
	}
	/* down from the top edge (outside the control-center slot): Home (ui.h's ui_home) */
	if (e.dir == 'd' && ty0 < HOME_EDGE_H && ddy >= HOME_SWIPE_H && ui_home && !t->overlay && !t->no_home && !ui_kb_up && ui_home()) return;
	deliver(&e);
}

void ui_inject_wake(void) {
	touching = 0;
	if (press.active) { press.active = 0; free_saved(&press.saved); }
	wake_global();
	Ev e = {.type = EV_WAKE, .cs = boot_cs(), .hot = -1};
	deliver(&e);
}

int ui_input_off;   /* (ui.h) */
int ui_pen_standby;   /* (ui.h) */
void (*ui_closed_touch)(void);   /* (ui.h) */
void (*ui_often)(void);          /* (ui.h) */
int ui_often_ms;
void ui_input_set_off(int off) {
	off = off != 0;
	if (off == ui_input_off) return;
	ui_input_off = off;
	touching = 0;   /* (a finger down across the change: its up is not waited for) */
	if (press.active) { press.active = 0; free_saved(&press.saved); }
	if (!off) last_input_ms = now_ms();
}

void ui_inject_kbd(int present) {
	int on = present > 0 ? 1 : 0;
	if (hw_keyboard == on) return;
	hw_keyboard = on;
	logm("keyboard %s", hw_keyboard ? "connected" : "gone");
	if (hw_keyboard_changed) hw_keyboard_changed();
}

void ui_inject_pagebtn(int which, int down) {
	long cs = boot_cs();
	if (tlog_on) tlog("in %ld pagebtn %s %d", cs, which == 0 ? "top" : "bot", down ? 1 : 0);
	if (down && !ui_input_off) {
		last_input_ms = now_ms();
		if (ui_on_input) ui_on_input();
	}
	if (ui_on_pagebtn) ui_on_pagebtn(which ? 1 : 0, down ? 1 : 0);
}

void ui_inject_type(const char *key) {
	long cs = boot_cs();
	if (cs < accept_cs || ui_input_off) return;
	last_input_ms = now_ms();
	if (ui_on_input) ui_on_input();
	typed(cs, !strcmp(key, "space") ? " " : key);
}

void ui_inject_key(const char *key) {
	long cs = boot_cs();
	if (cs < accept_cs || ui_input_off) return;
	last_input_ms = now_ms();
	Ev e = {.type = EV_KEY, .cs = cs, .hot = -1};
	snprintf(e.key, sizeof(e.key), "%s", key);
	if (ui_on_input) ui_on_input();
	deliver(&e);
}

void ui_inject_touch(const char *what, int devx, int devy, int rawx, int rawy) {
	long cs = boot_cs();
	if (tlog_on) tlog("in %ld %s %d %d %d %d", cs, what, devx, devy, rawx, rawy);
	if (ui_input_off && ui_closed_touch && !strcmp(what, "down")) ui_closed_touch();
	if (cs < accept_cs || ui_input_off) return;
	last_input_ms = now_ms();
	dispatch_touch(cs, what, devx, devy, rawx, rawy);
}

static int pen_as_ui;

void ui_inject_pen(const char *what, int devx, int devy, int pressure, int btns, int tilt_x, int tilt_y) {
	long cs = boot_cs();
	if (tlog_on) tlog("in %ld pen_%s %d %d p=%d b=%d", cs, what, devx, devy, pressure, btns);
	if (ui_input_off && ui_closed_touch && !strcmp(what, "down")) ui_closed_touch();   /* (answered or not: the slate is handled) */
	if (cs < accept_cs || (ui_input_off && !ui_pen_standby)) return;
	last_input_ms = now_ms();
	int ty = !strcmp(what, "down") ? EV_PEN_DOWN : !strcmp(what, "move") ? EV_PEN_MOVE : !strcmp(what, "up") ? EV_PEN_UP : 0;
	if (!ty) return;
	if (ty == EV_PEN_DOWN || ty == EV_PEN_UP) {
		if (ui_on_input) ui_on_input();
	}
	Screen *t = top();
	if (!t) { pen_as_ui = 0; return; }
	double dx = ux(devx), dy = uy(devy);
	if (ty == EV_PEN_DOWN) {
		int on_paper = t->stylus && (!t->stylus_on_paper || t->stylus_on_paper(dx, dy));
		if (on_paper) {
			pen_as_ui = 0;
		} else if (t->stylus_ui) {
			pen_as_ui = 1;
			dispatch_touch(cs, "down", devx, devy, devx, devy);
			return;
		} else {
			pen_as_ui = 0;
			return;   /* Stylus never drives non-paper UI screens outside opt-in apps. */
		}
	} else if (pen_as_ui) {
		if (ty == EV_PEN_UP) pen_as_ui = 0;
		dispatch_touch(cs, what, devx, devy, devx, devy);
		return;
	}
	if (!t->stylus) return;
	Ev e = {
		.type = ty,
		.x = dx, .y = dy,
		.devx = devx, .devy = devy,
		.cs = cs, .hot = -1,
		.pressure = pressure <= 0 ? 0.0 : pressure >= 4095 ? 1.0 : pressure / 4095.0,
		.pen_btns = btns,
		.tilt_x = tilt_x, .tilt_y = tilt_y,
	};
	deliver(&e);
}

/* ---- what is on the screen, for a test (tests/drive.py: Slate.seen, press, back) ---------------------------------------
 * `CS seen PATH` draws the screens once more, refreshing nothing, and writes what that drew to PATH: a line for the
 * screen on top, one a control (its id, its place, its screen), one a text (its place, its words), tab-separated,
 * places in design units. So a test presses "Reset" or ‹ and not a place, and a change of layout breaks no test. */
static FILE *seen_f;
static double seen_ox, seen_oy;   /* the screen's own origin: a scrolled list moves OY while it draws its rows */
static void seen_text(double x, double y, double w, double h, const char *s) {
	Rect c = current_clip(), r = drect(x, y, w, h);
	if (r.x + r.w <= c.x || r.x >= c.x + c.w || r.y + r.h <= c.y || r.y >= c.y + c.h) return;   /* (clipped away: not seen) */
	fprintf(seen_f, "text\t%.1f\t%.1f\t%.1f\t%.1f\t", (r.x - seen_ox) / U, (r.y - seen_oy) / U, w, h);   /* (where it is on the screen) */
	for (; *s && *s != '\n'; s++) fputc(*s == '\t' ? ' ' : *s, seen_f);
	fputc('\n', seen_f);
}
static void seen_write(const char *path) {
	char tmp[600];
	snprintf(tmp, sizeof(tmp), "%s.part", path);
	if (!sp || !(seen_f = fopen(tmp, "w"))) return;
	fprintf(seen_f, "screen\t%s\n", top()->name ? top()->name : "");
	text_seen = seen_text, seen_ox = OX, seen_oy = OY;
	draw_stack();
	if (ui_after_draw) ui_after_draw();
	text_seen = NULL;
	for (int i = 0; i < nhot; i++)
		fprintf(seen_f, "hot\t%d\t%.1f\t%.1f\t%.1f\t%.1f\t%s\n", hots[i].id, (hots[i].r.x - OX) / U, (hots[i].r.y - OY) / U,
			hots[i].r.w / U, hots[i].r.h / U, hots[i].owner && hots[i].owner->name ? hots[i].owner->name : "");
	fclose(seen_f), seen_f = NULL;
	rename(tmp, path);
}

static void handle_line(char *line) {
	/* `CS shot PATH` (when CYBERSLATE_SHOT_LINES is set, used by tools/drive.py): flush any pending redraw and save the
	 * framebuffer as a PNG. `CS seen PATH`: what is on the screen, as words (above). */
	if (getenv("CYBERSLATE_SHOT_LINES")) {
		char *sp = strstr(line, " shot ");
		if (sp && sp - line < 24) {
			do_redraw();
			int ok = draw_write_png(sp + 6);
			logm("shot: %s%s", sp + 6, ok ? "" : " (not written)");
			return;
		}
		sp = strstr(line, " seen ");
		if (sp && sp - line < 24) {
			do_redraw();
			seen_write(sp + 6);
			return;
		}
	}
	if (tlog_on) tlog("in %s", line);
	long cs;
	char what[16] = "", a[24] = "";
	int b = 0, c = 0, d = 0;
	int k = sscanf(line, "%ld %15s %23s %d %d %d", &cs, what, a, &b, &c, &d);
	if (k < 2) return;
	if (!strcmp(what, "wake")) { ui_inject_wake(); return; }
	if (!strcmp(what, "kbd")) { ui_inject_kbd(atoi(a)); return; }
	if (!strcmp(what, "radio") || !strcmp(what, "hpbutton") || !strcmp(what, "vis") || !strcmp(what, "wakesrc") ||
	    !strcmp(what, "resumed") || !strcmp(what, "headset") || !strcmp(what, "rot")) {
		on_power(what, atoi(a));
		return;
	}
	/* System power/cover/powerkey events NEVER drop across tap_reset()! */
	if (!strcmp(what, "power") || !strcmp(what, "cover") || !strcmp(what, "powerkey")) {
		if (!strcmp(what, "powerkey") && atoi(a) == 1) {
			last_input_ms = now_ms();
			if (ui_on_input) ui_on_input();
		} else if (!strcmp(what, "power") && atoi(a) == 0) {
			last_input_ms = now_ms();
		}
		on_power(what, atoi(a));
		return;
	}
	if (ui_input_off && ui_closed_touch &&
	    (!strcmp(what, "down") || (!strcmp(what, "finger") && !strcmp(a, "down")) || (!strcmp(what, "pen") && !strcmp(a, "down") && !ui_pen_standby)))
		ui_closed_touch();   /* (the pen where it is answered: ui_inject_pen says it) */
	if (ui_input_off && strcmp(what, "pagebtn") && !(ui_pen_standby && !strcmp(what, "pen"))) return;
	if (!strcmp(what, "pagebtn")) {
		if (b && !ui_input_off) {
			last_input_ms = now_ms();
			if (ui_on_input) ui_on_input();
		}
		if (ui_on_pagebtn) ui_on_pagebtn((!strcmp(a, "top") || !strcmp(a, "left") || !strcmp(a, "0")) ? 0 : 1, b);
		return;
	}
	if (cs < accept_cs) return;
	last_input_ms = now_ms();
	if (!strcmp(what, "type")) {
		if (ui_on_input) ui_on_input();
		typed(cs, !strcmp(a, "space") ? " " : a);
		return;
	}
	if (!strcmp(what, "key")) {
		Ev e = {.type = EV_KEY, .cs = cs, .hot = -1};
		snprintf(e.key, sizeof(e.key), "%s", a);
		if (ui_on_input) ui_on_input();
		deliver(&e);
		return;
	}
	if (!strcmp(what, "finger") && k == 6) {   /* (the Mac's: "finger down|move|up N X Y") */
		int ty = !strcmp(a, "down") ? EV_FDOWN : !strcmp(a, "move") ? EV_FMOVE : !strcmp(a, "up") ? EV_FUP : 0;
		if (ty == EV_FUP && ui_on_input) ui_on_input();
		if (ty) finger_ev(ty, b, c, d, cs);
		return;
	}
	if (!strcmp(what, "pen")) {   /* synthetic host test line: "CS pen down|move|up DEVX DEVY [P [BTNS]]" */
		int px_ = 0, py_ = 0, pp_ = 2048, pb_ = 0;
		if (sscanf(line, "%*ld %*15s %23s %d %d %d %d", a, &px_, &py_, &pp_, &pb_) >= 3)
			ui_inject_pen(a, px_, py_, pp_, pb_, 0, 0);
		return;
	}
	if (k < 4) return;
	dispatch_touch(cs, what, atoi(a), b, c, d);
}

static void read_input(void) {
	for (;;) {
		ssize_t n = read(in_fd, inbuf + inlen, sizeof(inbuf) - 1 - inlen);
		if (n <= 0) break;
		inlen += (int)n;
		inbuf[inlen] = 0;
		char *line = inbuf, *nl;
		while ((nl = strchr(line, '\n'))) {
			*nl = 0;
			handle_line(line);
			line = nl + 1;
			if (quit) return;
		}
		inlen = (int)strlen(line);
		memmove(inbuf, line, inlen + 1);
		if (inlen >= (int)sizeof(inbuf) - 1) inlen = 0;   /* garbage: drop */
	}
}

void ui_send_key(const char *k) {
	Ev e = {.type = EV_KEY, .cs = boot_cs(), .hot = -1};
	snprintf(e.key, sizeof(e.key), "%s", k);
	deliver(&e);
}

static void check_hold(void) {
	if (!hold_armed || !touching || now_ms() < hold_at) return;
	hold_armed = 0, hold_fired = 1;
	press_end(0);
	Screen *t = top();
	hold_ev.type = EV_HOLD;
	if (t && t->moves) deliver(&hold_ev);
}

/* ---- global housekeeping ----------------------------------------------------------------------- */
static void wake_global(void) {
	tap_reset();
	last_input_ms = now_ms();
	ui_wake_hook();
}
double ui_last_input(void) { return last_input_ms; }


static void cleanup(void) {
	if (moves_flag[0]) unlink(moves_flag);
	if (serve_pid > 0) kill(serve_pid, SIGTERM);
	if (own_fifo[0]) unlink(own_fifo);
}
static volatile sig_atomic_t got_signal;
static void on_signal(int sig) { got_signal = sig; quit = 1; }

int ui_init(void) {
	cs_dir = env_or("CYBERSLATE_DIR", "/opt/cyberslate");
	cs_home = env_or("CYBERSLATE_HOME", "/mnt/onboard/cyberslate");
	cs_tz_set();
	tzset();
	tlog_check();
	ui_mode_pause = strcmp(env_or("CYBERSLATE_UI_MODE", "pause"), "stop") != 0;
	ui_power_exit = ui_mode_pause && !strcmp(env_or("POWER_EXIT", "0"), "1");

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
	if (geometry() < 0) return -1;
	if (fonts_load() < 0) return -1;

	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	atexit(cleanup);

	in_fd = open_input();
	tap_reset();
	last_input_ms = now_ms();
	logm("ui: %s %s %dx%d stride %d @ %d dpi, rotate %d, scale %.3f, %s mode", st.device_name,
	     st.device_codename, W, H, stride, screen_dpi, fb_rotate, U, ui_mode_pause ? "pause" : "stop");
	return 0;
}

void ui_close(void) {
	wait_ink();
	fbink_close(fbfd);
	cleanup();
}

void ui_draw_now(void) {
	pending = pending == RD_NONE ? RD_FAST : pending;
	draw_stack();
	pending = RD_NONE;
}

void ui_run_jobs(double ms) { ui_run_since(0, ms); }
/* (ui.h) wait (without reading input) only for jobs started after MARK, so unrelated background downloads or syncs
 * do not stall a screen's initial draw for the full MS timeout */
void ui_run_since(unsigned mark, double ms) {
	double end = now_ms() + ms;
	while (jobs_running_since(mark) && now_ms() < end) {
		struct pollfd p[JOBS_MAX];
		int fds[JOBS_MAX], n = jobs_fds(fds, JOBS_MAX);
		for (int i = 0; i < n; i++) p[i] = (struct pollfd){fds[i], POLLIN, 0};
		if (poll(p, n, 100) > 0)
			for (int i = 0; i < n; i++)
				if (p[i].revents) jobs_read(p[i].fd);
		jobs_reap();
		jobs_flush_failed();
	}
}

#define UI_WATCH_MAX 16
typedef struct { int fd; void (*fn)(int fd, void *ud); void *ud; } UiWatch;
static UiWatch ui_watches[UI_WATCH_MAX];

int ui_poll_watch(int fd, void (*fn)(int fd, void *ud), void *ud) {
	if (fd < 0 || !fn) return -1;
	for (int i = 0; i < UI_WATCH_MAX; i++) {
		if (ui_watches[i].fd == fd) { ui_watches[i].fn = fn; ui_watches[i].ud = ud; return 0; }
	}
	for (int i = 0; i < UI_WATCH_MAX; i++) {
		if (ui_watches[i].fn == NULL) {
			ui_watches[i].fd = fd;
			ui_watches[i].fn = fn;
			ui_watches[i].ud = ud;
			return 0;
		}
	}
	return -1;
}

void ui_poll_unwatch(int fd) {
	for (int i = 0; i < UI_WATCH_MAX; i++)
		if (ui_watches[i].fn && ui_watches[i].fd == fd)
			ui_watches[i].fd = -1, ui_watches[i].fn = NULL, ui_watches[i].ud = NULL;
}

static int ui_watch_dispatch(int fd) {
	for (int i = 0; i < UI_WATCH_MAX; i++) {
		if (ui_watches[i].fn && ui_watches[i].fd == fd) {
			void (*fn)(int, void *) = ui_watches[i].fn;
			void *ud = ui_watches[i].ud;
			fn(fd, ud);
			return 1;
		}
	}
	return 0;
}

void ui_loop(void) {
	double next_tick = now_ms() + 1000, next_fast = next_tick;   /* fast: a screen's own tick_ms */
	double next_often = 0;   /* (ui_often) */
	while (!quit) {
		/* a hung loop (busy) is killed after 30 s of CPU; the launcher restarts us */
		struct itimerval it = {{0, 0}, {30, 0}};
		setitimer(ITIMER_VIRTUAL, &it, NULL);

		jobs_flush_failed();   /* (before the poll: a job that couldn't start is answered at once) */
		if (pending != RD_NONE) do_redraw();
		struct pollfd p[2 + UI_WATCH_MAX + JOBS_MAX + HELPERS_WATCHED];
		int n = 0;
		if (in_fd >= 0) p[n++] = (struct pollfd){in_fd, POLLIN, 0};
		int fgi = fg_fd >= 0 ? n : -1;   /* (each finger: set_fingers) */
		if (fg_fd >= 0) p[n++] = (struct pollfd){fg_fd, POLLIN, 0};
		int w0 = n;
		for (int i = 0; i < UI_WATCH_MAX; i++)
			if (ui_watches[i].fn && ui_watches[i].fd >= 0)
				p[n++] = (struct pollfd){ui_watches[i].fd, POLLIN, 0};
		int w1 = n;
		int fds[JOBS_MAX + HELPERS_WATCHED];
		int nj = jobs_fds(fds, JOBS_MAX);
		nj += helpers_fds(fds + nj, HELPERS_WATCHED);   /* (the voice's, the player's, …: helper_watch) */
		for (int i = 0; i < nj; i++) p[n++] = (struct pollfd){fds[i], POLLIN, 0};
		Screen *ts = top();
		double due = ts && ts->tick_ms > 0 && next_fast < next_tick ? next_fast : next_tick;
		int timeout = (int)(due - now_ms());
		if (hold_armed && hold_at - now_ms() < timeout) timeout = (int)(hold_at - now_ms()) + 1;
		if (ui_pagebtn_timeout) {
			int pt = ui_pagebtn_timeout();
			if (pt >= 0 && pt < timeout) timeout = pt;
		}
		if (ui_often && ui_often_ms > 0 && next_often - now_ms() < timeout) timeout = (int)(next_often - now_ms()) + 1;
		if (want_at > 0 && want_at - now_ms() < timeout) timeout = (int)(want_at - now_ms()) + 1;   /* (update_free's rest) */
		if (after_fn && after_at - now_ms() < timeout) timeout = (int)(after_at - now_ms()) + 1;   /* (ui_after) */
		if (timeout < 0) timeout = 0;
		if (timeout > 1000) timeout = 1000;
		int r = poll(p, n, timeout);
		if (r < 0 && errno != EINTR) break;
		jobs_reap();
		check_hold();
		if (ui_pagebtn_tick) ui_pagebtn_tick();
		if (ui_often && ui_often_ms > 0 && now_ms() >= next_often) next_often = now_ms() + ui_often_ms, ui_often();
		if (want_at > 0 && now_ms() >= want_at) send_wanted();
		if (after_fn && now_ms() >= after_at) {
			void (*f)(void) = after_fn;
			after_fn = NULL, after_at = 0;
			f();
		}
		if (r > 0) {
			for (int i = 0; i < n && !quit; i++) {
				if (!(p[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
				if (in_fd >= 0 && p[i].fd == in_fd) {
					read_input();
					Screen *t = top();
					if (t) call_sc(t, t->flush);
				} else if (i == fgi) {
					if (fg_fd >= 0 && p[i].fd == fg_fd) fingers_read();
				} else if (i >= w0 && i < w1) {
					if (ui_watch_dispatch(p[i].fd)) {
						Screen *t = top();
						if (t) call_sc(t, t->flush);
					}
				} else if (!helpers_ready(p[i].fd)) {
					jobs_read(p[i].fd);
				}
			}
		}
		if (now_ms() >= next_tick) {
			next_tick = now_ms() + 1000;
			tlog_check();
			ui_tick_hook();
			Screen *t = top();
			if (t && !t->tick_ms) call_sc(t, t->tick);
		}
		Screen *t = top();
		if (t && t->tick && t->tick_ms > 0 && now_ms() >= next_fast) {
			next_fast = now_ms() + t->tick_ms;
			call_sc(t, t->tick);
		}
	}
	if (got_signal) logm("signal %d: exiting", (int)got_signal);
	struct itimerval off = {{0, 0}, {0, 0}};
	setitimer(ITIMER_VIRTUAL, &off, NULL);
}
