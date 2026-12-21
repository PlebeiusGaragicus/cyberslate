/*
 * evdev_input.c — Direct Linux evdev touchscreen reader for X11-free mode (CYBERSLATE_EVDEV=1).
 *
 * Reads Multi-Touch Protocol B events (ABS_MT_SLOT, ABS_MT_TRACKING_ID, ABS_MT_POSITION_X/Y) — with single-touch
 * (BTN_TOUCH, ABS_X/Y) fallback — directly from /dev/input/event* (auto-detected pt_mt / cyttsp / goodix, or
 * CYBERSLATE_TOUCH) and writes the toolkit's exact FIFO line protocol:
 *   CS down|move|up X Y RX RY EV_MS
 *
 * This replaces shell.c's X11 input_main when running directly on /dev/fb0 (CYBERSLATE_NOWINDOW=1) without Xorg,
 * awesome, or winmgr. Primary-finger tracking locks onto the first finger down and ignores secondary fingers until
 * all fingers lift, preventing mid-gesture coordinate jumps or phantom taps on multi-finger release.
 *
 * Env:
 *   CYBERSLATE_TOUCH          input device or test FIFO path (default: auto-detect pt_mt / cyttsp / goodix)
 *   CYBERSLATE_TOUCH_MAX      optional "MAX_X"x"MAX_Y" override when reading a synthetic FIFO without EVIOCGABS
 *   CYBERSLATE_TOUCH_ROT_BASE base fb0 rotation (auto-detected via accelerometer on devices that have one)
 *   CYBERSLATE_TOUCH_ROT      optional fixed relative rotation 0..3 (for testing)
 *   CYBERSLATE_EVDEV_GRAB     "1" to issue EVIOCGRAB (useful when testing alongside X; off by default when X is stopped)
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <unistd.h>

#include "plat.h"

#ifdef __linux__
#include <linux/input.h>
typedef struct input_event EvRaw;
#else
typedef struct {
	struct {
		uint32_t tv_sec;
		uint32_t tv_usec;
	} time;
	uint16_t type;
	uint16_t code;
	int32_t value;
} EvRaw;
#define EV_SYN             0x00
#define SYN_REPORT         0x00
#define EV_KEY             0x01
#define BTN_TOUCH          0x14a
#define EV_ABS             0x03
#define ABS_X              0x00
#define ABS_Y              0x01
#define ABS_MT_SLOT        0x2f
#define ABS_MT_POSITION_X  0x35
#define ABS_MT_POSITION_Y  0x36
#define ABS_MT_TRACKING_ID 0x39
#endif

/* Toolkit helpers (cannot include ui.h alongside linux/input.h's EV_KEY macro) */
void logm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *env_or(const char *name, const char *def);
const char *dev_input(const char *env, const char *words, const char *def);
long boot_cs(void);
void ui_inject_touch(const char *what, int devx, int devy, int rawx, int rawy);

int evdev_touch_open(int scr_w, int scr_h);
int evdev_touch_fd(void);
int evdev_touch_step(void);   /* 0 ok, -1 eof/closed (caller should close/reopen or quit) */
void evdev_touch_close(void);
int evdev_touch_is_eof_exit(void);
int evdev_touch_is_chr(void);

void evdev_input_run(int dev_fd, int out_fd, int scr_w, int scr_h, pid_t parent_pid);
void evdev_input_main(const char *fifo_path, int scr_w, int scr_h, pid_t parent_pid);

#define MAX_SLOTS 16

typedef struct {
	int xmin, xmax;
	int ymin, ymax;
	int scr_w, scr_h;
	int rot_base;
	int rot_ccw;
	int rel;
	int rot_fixed;
} TouchMap;

extern int W, H;

static void map_turn_now(TouchMap *m) {
	if (W > 0 && H > 0) m->scr_w = W, m->scr_h = H;
	if (m->rot_fixed >= 0) {
		m->rel = m->rot_fixed & 3;
		return;
	}
	m->rel = 0;
	if (m->rot_base < 0) return;
	char b[16] = "";
	int fb_rot = 0;
	FILE *f = fopen("/sys/class/graphics/fb0/rotate", "r");
	if (f) {
		if (fgets(b, sizeof(b), f) && b[0] >= '0' && b[0] <= '9') fb_rot = atoi(b);
		fclose(f);
	}
	int d = m->rot_ccw ? (m->rot_base - fb_rot) : (fb_rot - m->rot_base);
	m->rel = (d % 4 + 4) % 4;
}

static void map_point(const TouchMap *m, int rx, int ry, int *sx, int *sy) {
	int dx = m->xmax - m->xmin;
	int dy = m->ymax - m->ymin;
	if (dx <= 0) dx = m->scr_w > 1 ? m->scr_w - 1 : 1;
	if (dy <= 0) dy = m->scr_h > 1 ? m->scr_h - 1 : 1;

	int tx, ty, pw, ph;
	switch (m->rel & 3) {
	case 2:
		tx = m->xmax - rx;
		ty = m->ymax - ry;
		pw = dx;
		ph = dy;
		break;
	case 1:
		tx = m->ymax - ry;
		ty = rx - m->xmin;
		pw = dy;
		ph = dx;
		break;
	case 3:
		tx = ry - m->ymin;
		ty = m->xmax - rx;
		pw = dy;
		ph = dx;
		break;
	default:
		tx = rx - m->xmin;
		ty = ry - m->ymin;
		pw = dx;
		ph = dy;
		break;
	}
	if (tx < 0) tx = 0;
	if (tx > pw) tx = pw;
	if (ty < 0) ty = 0;
	if (ty > ph) ty = ph;

	int sw = m->scr_w > 1 ? m->scr_w - 1 : 1;
	int sh = m->scr_h > 1 ? m->scr_h - 1 : 1;
	*sx = (pw == sw) ? tx : (int)(((long long)tx * sw + pw / 2) / pw);
	*sy = (ph == sh) ? ty : (int)(((long long)ty * sh + ph / 2) / ph);
}

static int emit_line(int out_fd, const char *what, int sx, int sy, int rx, int ry, uint32_t ev_ms) {
	char s[96];
	int n = snprintf(s, sizeof(s), "%ld %s %d %d %d %d %u\n", boot_cs(), what, sx, sy, rx, ry, ev_ms);
	if (n <= 0) return 0;
	ssize_t w = write(out_fd, s, (size_t)n);
	return w == n ? 0 : -1;
}

static void map_init(TouchMap *m, int dev_fd, int scr_w, int scr_h) {
	memset(m, 0, sizeof(*m));
	m->scr_w = scr_w > 0 ? scr_w : 1072;
	m->scr_h = scr_h > 0 ? scr_h : 1448;
	m->xmax = m->scr_w - 1;
	m->ymax = m->scr_h - 1;
	m->rot_base = -1;
	m->rot_fixed = -1;

#ifdef __linux__
	struct input_absinfo ax, ay;
	memset(&ax, 0, sizeof(ax));
	memset(&ay, 0, sizeof(ay));
	int got_x = ioctl(dev_fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 && ax.maximum > ax.minimum;
	int got_y = ioctl(dev_fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0 && ay.maximum > ay.minimum;
	if (!got_x) got_x = ioctl(dev_fd, EVIOCGABS(ABS_X), &ax) == 0 && ax.maximum > ax.minimum;
	if (!got_y) got_y = ioctl(dev_fd, EVIOCGABS(ABS_Y), &ay) == 0 && ay.maximum > ay.minimum;
	if (got_x) m->xmin = ax.minimum, m->xmax = ax.maximum;
	if (got_y) m->ymin = ay.minimum, m->ymax = ay.maximum;
#else
	(void)dev_fd;
#endif

	const char *ov = getenv("CYBERSLATE_TOUCH_MAX");
	if (ov && *ov) {
		int mx = 0, my = 0;
		if (sscanf(ov, "%dx%d", &mx, &my) == 2 && mx > 0 && my > 0) {
			m->xmin = 0;
			m->ymin = 0;
			m->xmax = mx;
			m->ymax = my;
		}
	}

	const char *rf = getenv("CYBERSLATE_TOUCH_ROT");
	if (rf && *rf) {
		m->rot_fixed = ((atoi(rf) % 4) + 4) % 4;
	} else {
		const char *rb = getenv("CYBERSLATE_TOUCH_ROT_BASE");
		if (rb && *rb) {
			m->rot_base = atoi(rb);
		} else if ((m->xmax - m->xmin) > (m->ymax - m->ymin) &&
			   (m->scr_w < m->scr_h || access("/sys/class/graphics/fb0/rotate", R_OK) == 0)) {
			/* Landscape raw touch panel on rotatable Kobo Monza (Elan 1680x1264, fb0/rotate is CCW):
			 * rot_base=0, rot_ccw=1 maps rotate=0 -> rel=0 (1:1 landscape, buttons on bottom),
			 * rotate=1 -> rel=3 (RH portrait), rotate=2 -> rel=2 (buttons on top), rotate=3 -> rel=1 (LH portrait). */
			m->rot_base = 0;
			m->rot_ccw = 1;
		} else {
			m->rot_base = dev_input("", "bma2x2", NULL) ? 0 : -1;
		}
	}
	map_turn_now(m);
}

void evdev_input_run(int dev_fd, int out_fd, int scr_w, int scr_h, pid_t parent_pid) {
	TouchMap tm;
	map_init(&tm, dev_fd, scr_w, scr_h);

	int cur = 0;
	int id[MAX_SLOTS], rx[MAX_SLOTS], ry[MAX_SLOTS];
	for (int i = 0; i < MAX_SLOTS; i++) id[i] = -1, rx[i] = ry[i] = 0;

	/* Single-touch fallback state */
	int saw_mt = 0;
	int st_down = 0, st_x = 0, st_y = 0;

	int active = -1;       /* active primary slot (-1: none) */
	int wait_clear = 0;    /* primary lifted while other fingers remained: ignore until 0 down */
	int last_sx = -1, last_sy = -1;
	int last_rx = 0, last_ry = 0;

	unsigned char buf[sizeof(EvRaw) * 64];
	size_t carry = 0;

	for (;;) {
		if (parent_pid > 0 && getppid() != parent_pid) return;
		fd_set rfds;
		FD_ZERO(&rfds);
		FD_SET(dev_fd, &rfds);
		struct timeval tv = {0, 500000};
		int sr = select(dev_fd + 1, &rfds, NULL, NULL, &tv);
		if (sr < 0) {
			if (errno == EINTR) continue;
			return;
		}
		if (sr == 0) continue;

		ssize_t n = read(dev_fd, buf + carry, sizeof(buf) - carry);
		if (n <= 0) {
			if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
			return;
		}
		size_t total = carry + (size_t)n;
		size_t count = total / sizeof(EvRaw);
		size_t rem = total % sizeof(EvRaw);

		for (size_t k = 0; k < count; k++) {
			EvRaw ev;
			memcpy(&ev, buf + k * sizeof(EvRaw), sizeof(EvRaw));

			if (ev.type == EV_ABS) {
				if (ev.code == ABS_MT_SLOT) {
					saw_mt = 1;
					cur = (ev.value >= 0 && ev.value < MAX_SLOTS) ? ev.value : 0;
				} else if (ev.code == ABS_MT_TRACKING_ID) {
					saw_mt = 1;
					id[cur] = ev.value;
				} else if (ev.code == ABS_MT_POSITION_X) {
					saw_mt = 1;
					rx[cur] = ev.value;
				} else if (ev.code == ABS_MT_POSITION_Y) {
					saw_mt = 1;
					ry[cur] = ev.value;
				} else if (!saw_mt && ev.code == ABS_X) {
					st_x = ev.value;
				} else if (!saw_mt && ev.code == ABS_Y) {
					st_y = ev.value;
				}
				continue;
			}
			if (ev.type == EV_KEY && ev.code == BTN_TOUCH && !saw_mt) {
				st_down = ev.value ? 1 : 0;
				continue;
			}
			if (ev.type != EV_SYN || ev.code != SYN_REPORT) continue;

#ifdef input_event_sec
			uint32_t ev_ms = (uint32_t)((uint64_t)ev.input_event_sec * 1000u + (uint64_t)ev.input_event_usec / 1000u);
#else
			uint32_t ev_ms = (uint32_t)((uint64_t)ev.time.tv_sec * 1000u + (uint64_t)ev.time.tv_usec / 1000u);
#endif

			if (!saw_mt) {
				id[0] = st_down ? 1 : -1;
				rx[0] = st_x;
				ry[0] = st_y;
			}

			int down = 0, first = -1;
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (id[i] >= 0) {
					if (first < 0) first = i;
					down++;
				}
			}

			if (down == 0) {
				if (active >= 0) {
					if (emit_line(out_fd, "up", last_sx, last_sy, last_rx, last_ry, ev_ms) < 0) return;
					active = -1;
				}
				wait_clear = 0;
				continue;
			}

			if (active >= 0 && id[active] < 0) {
				/* Primary finger lifted while secondary finger(s) remain: emit up and wait for clean release */
				if (emit_line(out_fd, "up", last_sx, last_sy, last_rx, last_ry, ev_ms) < 0) return;
				active = -1;
				wait_clear = 1;
				continue;
			}

			if (wait_clear) continue;

			if (active < 0) {
				active = first;
				map_turn_now(&tm);
				int sx, sy;
				map_point(&tm, rx[active], ry[active], &sx, &sy);
				last_sx = sx, last_sy = sy;
				last_rx = rx[active], last_ry = ry[active];
				if (emit_line(out_fd, "down", sx, sy, last_rx, last_ry, ev_ms) < 0) return;
			} else {
				int sx, sy;
				map_point(&tm, rx[active], ry[active], &sx, &sy);
				if (sx != last_sx || sy != last_sy) {
					last_sx = sx, last_sy = sy;
					last_rx = rx[active], last_ry = ry[active];
					if (emit_line(out_fd, "move", sx, sy, last_rx, last_ry, ev_ms) < 0) return;
				}
			}
		}

		if (rem > 0) memmove(buf, buf + count * sizeof(EvRaw), rem);
		carry = rem;
	}
}

/* ---- Direct non-blocking in-process touch reader (polled inside ui_loop()) -------------------------------------- */
static struct {
	int fd, is_chr, want_grab, eof_exit;
	TouchMap tm;
	int cur, saw_mt, st_down, st_x, st_y;
	int id[MAX_SLOTS], rx[MAX_SLOTS], ry[MAX_SLOTS];
	int active, wait_clear;
	int last_sx, last_sy, last_rx, last_ry;
	unsigned char buf[sizeof(EvRaw) * 64];
	size_t carry;
} g_touch = {.fd = -1, .active = -1};

int evdev_touch_fd(void) { return g_touch.fd; }
int evdev_touch_is_eof_exit(void) { return g_touch.eof_exit; }
int evdev_touch_is_chr(void) { return g_touch.is_chr; }

void evdev_touch_close(void) {
	if (g_touch.fd < 0) return;
#ifdef __linux__
	if (g_touch.want_grab && g_touch.is_chr) ioctl(g_touch.fd, EVIOCGRAB, (void *)0);
#endif
	close(g_touch.fd);
	g_touch.fd = -1;
}

int evdev_touch_open(int scr_w, int scr_h) {
	evdev_touch_close();
	const char *dev = dev_input("CYBERSLATE_TOUCH", "pt_mt cyttsp goodix elan", "/dev/input/event1");
	g_touch.want_grab = !strcmp(env_or("CYBERSLATE_EVDEV_GRAB", "0"), "1");
	g_touch.eof_exit = !strcmp(env_or("CYBERSLATE_EVDEV_EOF_EXIT", "0"), "1");

	struct stat st;
	int is_fifo = (stat(dev, &st) == 0 && S_ISFIFO(st.st_mode));
	/* For test FIFOs, open blocking first so writer connects before O_NONBLOCK (avoids immediate POLLHUP). */
	int fd = open(dev, is_fifo ? (O_RDONLY | O_CLOEXEC) : (O_RDONLY | O_NONBLOCK | O_CLOEXEC));
	if (fd < 0) {
		logm("evdev: can't open %s: %s", dev, strerror(errno));
		return -1;
	}
	if (is_fifo) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	g_touch.fd = fd;
	g_touch.is_chr = (fstat(fd, &st) == 0 && S_ISCHR(st.st_mode));
#ifdef __linux__
	if (g_touch.want_grab && g_touch.is_chr) {
		if (ioctl(fd, EVIOCGRAB, (void *)1) != 0)
			logm("evdev: EVIOCGRAB on %s failed: %s", dev, strerror(errno));
	}
#endif
	map_init(&g_touch.tm, fd, scr_w, scr_h);
	g_touch.cur = g_touch.saw_mt = g_touch.st_down = g_touch.st_x = g_touch.st_y = 0;
	for (int i = 0; i < MAX_SLOTS; i++) g_touch.id[i] = -1, g_touch.rx[i] = g_touch.ry[i] = 0;
	g_touch.active = -1;
	g_touch.wait_clear = 0;
	g_touch.last_sx = g_touch.last_sy = -1;
	g_touch.last_rx = g_touch.last_ry = 0;
	g_touch.carry = 0;
	logm("evdev: reading %s (%dx%d%s)", dev, scr_w, scr_h, g_touch.want_grab && g_touch.is_chr ? ", grabbed" : "");
	return fd;
}

int evdev_touch_step(void) {
	if (g_touch.fd < 0) return -1;
	int pend_move = 0, pm_sx = 0, pm_sy = 0, pm_rx = 0, pm_ry = 0;
	for (;;) {
		ssize_t n = read(g_touch.fd, g_touch.buf + g_touch.carry, sizeof(g_touch.buf) - g_touch.carry);
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN) {
				if (pend_move) ui_inject_touch("move", pm_sx, pm_sy, pm_rx, pm_ry);
				return 0;
			}
			if (pend_move) ui_inject_touch("move", pm_sx, pm_sy, pm_rx, pm_ry);
			return -1;
		}
		if (n == 0) {
			if (pend_move) ui_inject_touch("move", pm_sx, pm_sy, pm_rx, pm_ry);
			return -1;
		}
		size_t total = g_touch.carry + (size_t)n;
		size_t count = total / sizeof(EvRaw);
		size_t rem = total % sizeof(EvRaw);
		for (size_t k = 0; k < count; k++) {
			EvRaw ev;
			memcpy(&ev, g_touch.buf + k * sizeof(EvRaw), sizeof(EvRaw));
			if (ev.type == EV_ABS) {
				if (ev.code == ABS_MT_SLOT) {
					g_touch.saw_mt = 1;
					g_touch.cur = (ev.value >= 0 && ev.value < MAX_SLOTS) ? ev.value : 0;
				} else if (ev.code == ABS_MT_TRACKING_ID) {
					g_touch.saw_mt = 1;
					g_touch.id[g_touch.cur] = ev.value;
				} else if (ev.code == ABS_MT_POSITION_X) {
					g_touch.saw_mt = 1;
					g_touch.rx[g_touch.cur] = ev.value;
				} else if (ev.code == ABS_MT_POSITION_Y) {
					g_touch.saw_mt = 1;
					g_touch.ry[g_touch.cur] = ev.value;
				} else if (!g_touch.saw_mt && ev.code == ABS_X) {
					g_touch.st_x = ev.value;
				} else if (!g_touch.saw_mt && ev.code == ABS_Y) {
					g_touch.st_y = ev.value;
				}
				continue;
			}
			if (ev.type == EV_KEY && ev.code == BTN_TOUCH && !g_touch.saw_mt) {
				g_touch.st_down = ev.value ? 1 : 0;
				continue;
			}
			if (ev.type != EV_SYN || ev.code != SYN_REPORT) continue;

			if (!g_touch.saw_mt) {
				g_touch.id[0] = g_touch.st_down ? 1 : -1;
				g_touch.rx[0] = g_touch.st_x;
				g_touch.ry[0] = g_touch.st_y;
			}
			int down = 0, first = -1;
			for (int i = 0; i < MAX_SLOTS; i++) {
				if (g_touch.id[i] >= 0) {
					if (first < 0) first = i;
					down++;
				}
			}
			if (down == 0) {
				if (g_touch.active >= 0) {
					if (pend_move) { ui_inject_touch("move", pm_sx, pm_sy, pm_rx, pm_ry); pend_move = 0; }
					ui_inject_touch("up", g_touch.last_sx, g_touch.last_sy, g_touch.last_rx, g_touch.last_ry);
					g_touch.active = -1;
				}
				g_touch.wait_clear = 0;
				continue;
			}
			if (g_touch.active >= 0 && g_touch.id[g_touch.active] < 0) {
				if (pend_move) { ui_inject_touch("move", pm_sx, pm_sy, pm_rx, pm_ry); pend_move = 0; }
				ui_inject_touch("up", g_touch.last_sx, g_touch.last_sy, g_touch.last_rx, g_touch.last_ry);
				g_touch.active = -1;
				g_touch.wait_clear = 1;
				continue;
			}
			if (g_touch.wait_clear) continue;
			if (g_touch.active < 0) {
				if (pend_move) { ui_inject_touch("move", pm_sx, pm_sy, pm_rx, pm_ry); pend_move = 0; }
				g_touch.active = first;
				map_turn_now(&g_touch.tm);
				int sx, sy;
				map_point(&g_touch.tm, g_touch.rx[g_touch.active], g_touch.ry[g_touch.active], &sx, &sy);
				g_touch.last_sx = sx, g_touch.last_sy = sy;
				g_touch.last_rx = g_touch.rx[g_touch.active], g_touch.last_ry = g_touch.ry[g_touch.active];
				ui_inject_touch("down", sx, sy, g_touch.last_rx, g_touch.last_ry);
			} else {
				int sx, sy;
				map_point(&g_touch.tm, g_touch.rx[g_touch.active], g_touch.ry[g_touch.active], &sx, &sy);
				if (sx != g_touch.last_sx || sy != g_touch.last_sy) {
					g_touch.last_sx = sx, g_touch.last_sy = sy;
					g_touch.last_rx = g_touch.rx[g_touch.active], g_touch.last_ry = g_touch.ry[g_touch.active];
					pend_move = 1, pm_sx = sx, pm_sy = sy, pm_rx = g_touch.last_rx, pm_ry = g_touch.last_ry;
				}
			}
		}
		if (rem > 0) memmove(g_touch.buf, g_touch.buf + count * sizeof(EvRaw), rem);
		g_touch.carry = rem;
	}
}

void evdev_input_main(const char *fifo_path, int scr_w, int scr_h, pid_t parent_pid) {
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (parent_pid > 0 && getppid() != parent_pid) _exit(0);
	signal(SIGTERM, SIG_DFL), signal(SIGINT, SIG_DFL), signal(SIGHUP, SIG_DFL), signal(SIGPIPE, SIG_IGN);

	int out_fd = open(fifo_path, O_WRONLY);
	if (out_fd < 0) {
		logm("evdev: can't open fifo %s: %s", fifo_path, strerror(errno));
		_exit(1);
	}

	const char *dev = dev_input("CYBERSLATE_TOUCH", "pt_mt cyttsp goodix elan", "/dev/input/event1");
	int want_grab = !strcmp(env_or("CYBERSLATE_EVDEV_GRAB", "0"), "1");
	int eof_exit = !strcmp(env_or("CYBERSLATE_EVDEV_EOF_EXIT", "0"), "1");

	for (;;) {
		if (parent_pid > 0 && getppid() != parent_pid) break;
		int fd = open(dev, O_RDONLY);
		if (fd < 0) {
			logm("evdev: can't open %s: %s", dev, strerror(errno));
			if (eof_exit) break;
			usleep(250000);
			continue;
		}
		struct stat st;
		int is_chr = (fstat(fd, &st) == 0 && S_ISCHR(st.st_mode));
#ifdef __linux__
		if (want_grab && is_chr) {
			if (ioctl(fd, EVIOCGRAB, (void *)1) != 0)
				logm("evdev: EVIOCGRAB on %s failed: %s", dev, strerror(errno));
		}
#else
		(void)want_grab;
#endif
		logm("evdev: reading %s (%dx%d%s)", dev, scr_w, scr_h, want_grab && is_chr ? ", grabbed" : "");
		evdev_input_run(fd, out_fd, scr_w, scr_h, parent_pid);
#ifdef __linux__
		if (want_grab && is_chr) ioctl(fd, EVIOCGRAB, (void *)0);
#endif
		close(fd);
		if (eof_exit || !is_chr) break;
		if (parent_pid > 0 && getppid() != parent_pid) break;
		logm("evdev: %s closed, reopening", dev);
		usleep(100000);
	}
	close(out_fd);
	_exit(0);
}
