/*
 * startup.c — Startup modes, boot-once failsafe, runtime heartbeat, and e-ink boot console on Kobo.
 * Apps › Settings › Start up saves CYBERSLATE_HOME/config/startup.conf as "start=only|kobo" (default: only):
 *
 *   CyberSlate  Installs a reversible 2-line hook in /etc/init.d/rcS (`kobo-startup.sh on`) to boot straight into
 *               CyberSlate without Nickel or Kobo telemetry. Boot-once failsafe: `kobo-startup.sh boot` writes
 *               /opt/cyberslate/boot-arming (+ sync) before taking over; `cyberslate` deletes it only after drawing
 *               a live frame AND handling a real touch, key, or power-button press. A power-hold reboot before then
 *               recovers straight into untouched stock Kobo UI.
 *   Kobo        Removes the hook (`kobo-startup.sh off`) so the Kobo powers on into stock Nickel.
 *
 * Settings › Kobo starts stock Nickel on demand (`kobo-startup.sh kobo`).
 */
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "cyberslate.h"
#include "shell.h"

enum { SU_KOBO = 0, SU_ONLY = 1 };

int startup_stay = 1;   /* CyberSlate stays alive across sleep/wake */

static const char *arming_path(void) { return env_or("CYBERSLATE_BOOT_ARMING", "/opt/cyberslate/boot-arming"); }
static const char *chosen_path(void) { return env_or("CYBERSLATE_KOBO_CHOSEN", env_or("CYBERSLATE_KINDLE_CHOSEN", run_path("kindle-chosen"))); }
static const char *heartbeat_path(void) { return env_or("CYBERSLATE_HEARTBEAT", run_path("heartbeat")); }

static int kobo_hook_installed(void) {
	const char *rcs = env_or("CYBERSLATE_KOBO_RCS", "/etc/init.d/rcS");
	char buf[4096];
	FILE *f = fopen(rcs, "r");
	if (!f) return 0;
	int found = 0;
	while (fgets(buf, sizeof(buf), f))
		if (strstr(buf, "cyberslate-kobo-hook")) { found = 1; break; }
	fclose(f);
	return found;
}

static void startup_script(char *p, size_t n) {
	const char *ov = getenv("CYBERSLATE_STARTUP_SH");
	if (ov && *ov) snprintf(p, n, "%s", ov);
	else snprintf(p, n, "%s/kobo-startup.sh", env_or("CYBERSLATE_DIR", "/opt/cyberslate"));
}

static void conf_path(char *p, size_t n) { cfg_path(p, n, "startup.conf"); }
static int startup_mode(void) {
	char p[600], v[24];
	conf_path(p, sizeof(p));
	if (!cfg_get(p, "start", v, sizeof(v))) return SU_ONLY;
	if (!strcmp(v, "kobo") || !strcmp(v, "kindle")) return SU_KOBO;
	return SU_ONLY;
}

/* ---- boot-once failsafe & runtime heartbeat ---------------------------------------------------------------------- */
static int arm_drawn, arm_input, arm_cleared;
static void arm_maybe_clear(void) {
	if (arm_cleared || !arm_drawn || !arm_input) return;
	const char *p = arming_path();
	if (access(p, F_OK) == 0) {
		if (unlink(p) == 0) {
			/* sync parent directory so the unlink survives a hard power-button reset */
			char dir[512];
			snprintf(dir, sizeof(dir), "%s", p);
			char *sl = strrchr(dir, '/');
			if (sl && sl > dir) {
				*sl = 0;
				int dfd = open(dir, O_RDONLY);
				if (dfd >= 0) { fsync(dfd); close(dfd); }
			}
			logm("startup: boot confirmed (frame + user input): cleared %s", p);
		}
	}
	arm_cleared = 1;
}
void startup_note_frame(void) { if (!arm_drawn) arm_drawn = 1, arm_maybe_clear(); }
void startup_note_input(void) { if (!arm_input) arm_input = 1, arm_maybe_clear(); }

void startup_heartbeat(unsigned beat) {
	static double last_ms;
	const char *ev = getenv("CYBERSLATE_HEARTBEAT_S");
	double iv = ev && *ev ? atof(ev) * 1000.0 : 10000.0;
	if (iv < 500.0) iv = 500.0;
	double t = now_ms();
	if (last_ms > 0 && t - last_ms < iv) return;
	last_ms = t;
	char b[48];
	snprintf(b, sizeof(b), "%d %u\n", (int)getpid(), beat);
	write_file(heartbeat_path(), b);
}

/* ---- lifecycle: enter, open stock Kobo UI on demand, poweroff/reboot --------------------------------------------- */
void startup_leave(void) {}
void startup_entered(void) { unlink(chosen_path()); }

void startup_open_kobo(void) {
	logm("apps: return to Kobo");
	char sh[600], cmd[700];
	startup_script(sh, sizeof(sh));
	snprintf(cmd, sizeof(cmd), "sh '%s' kobo", sh);
	after_exit(cmd);
}

/* Turn off, Restart, by the shell itself: the script, which stops the shell and the daemons and powers off or
 * restarts, and the shell ends */
void startup_power_self(int off) {
	char sh[600], cmd[700];
	startup_script(sh, sizeof(sh));
	if (access(sh, R_OK) == 0) snprintf(cmd, sizeof(cmd), "sh '%s' %s", sh, off ? "poweroff" : "reboot");
	else snprintf(cmd, sizeof(cmd), "sync; %s", off ? "poweroff" : "reboot");
	after_exit(cmd);
}

/* Turn off, Restart. The power daemon's to do while it answers (`poweroff`, `reboot`: it tells who listens, fades
 * the light out, syncs and runs that script): 1, and the shell goes on, showing what it shows, until the script
 * stops it. With no daemon, or one that does not answer, the shell does it itself: 0. Turning the slate off never
 * waits on a daemon. */
int startup_power(int off) {
	if (powerd_active() && powerd_cmd(off ? "poweroff" : "reboot", NULL, 0) == 0) {
		logm("power: asked of the power daemon (%s)", off ? "poweroff" : "reboot");
		return 1;
	}
	logm("power: no power daemon answers: the shell does it");
	startup_power_self(off);
	return 0;
}

static void save_mode(int mode) {
	char p[600];
	snprintf(p, sizeof(p), "%s/config", cs_home);
	mkdir(p, 0755);
	conf_path(p, sizeof(p));
	cfg_set(p, "start", mode == SU_ONLY ? "only" : "kobo");
	logm("startup: start up %s", mode == SU_ONLY ? "CyberSlate" : "Kobo");
}

/* ---- Full-screen e-ink boot console (`cyberslate splash`) -------------------------------------------------------- */
#define SP_MAX_LINES 27
#define SP_LINE_LEN  128
#define SP_HEADER_Y  (DH < 900 ? 54.0 : 96.0)
#define SP_LOG_TOP   (DH < 900 ? 188.0 : 256.0)
#define SP_ROW_H     25.5
#define SP_FONT_PT   6.9
static int sp_vis_lines(void) {
	int n = (int)((DH - SP_LOG_TOP - 16.0) / SP_ROW_H);
	return n > SP_MAX_LINES ? SP_MAX_LINES : n < 8 ? 8 : n;
}

typedef struct {
	double sec;
	char tag[8];
	char msg[SP_LINE_LEN];
} SplashLine;

typedef struct {
	SplashLine lines[SP_MAX_LINES];
	int count;
	double t0;
} SplashLog;

int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

static void sp_header_draw(const char *subtitle) {
	static const char *NAME = "CYBERSLATE";
	const char *sub = subtitle && *subtitle ? subtitle : "Startup\xe2\x80\xa6";
	clear_screen(WHITE);
	apps_wordmark_load();
	double w0 = text_w(CYBER, 20, NAME), c0 = cap_h(CYBER, 20);
	double pt = 20 * (DW - 2 * MARGIN - 96.0) / (w0 > 1 ? w0 : 1);
	if (c0 > 0.5 && 20 * 46.0 / c0 < pt) pt = 20 * 46.0 / c0;
	double cap = cap_h(CYBER, pt), asc = ascent(CYBER, pt);
	text(CYBER, pt, (DW - text_w(CYBER, pt, NAME)) / 2, SP_HEADER_Y - (asc - cap), BLACK, NAME);
	hline(MARGIN, DW - MARGIN, SP_HEADER_Y + cap + 22.0, 2.0, LIGHT);
	text_box(SANS, 11.5, MARGIN, SP_HEADER_Y + cap + 36.0, DW - 2 * MARGIN, 42.0, CENTRE, DARK, sub);
	hline(MARGIN, DW - MARGIN, SP_LOG_TOP - 14.0, 1.5, PALE);
}

static void sp_row_draw(const SplashLog *sl, int row) {
	if (row < 0 || row >= sl->count) return;
	const SplashLine *ln = &sl->lines[row];
	double ry = SP_LOG_TOP + row * SP_ROW_H;
	fill_rect(MARGIN, ry, DW - 2 * MARGIN, SP_ROW_H, WHITE);
	Rect was = current_clip();
	set_clip(drect(MARGIN, ry, DW - 2 * MARGIN, SP_ROW_H));
	double ty = ry + (SP_ROW_H - line_h(MONO, SP_FONT_PT)) / 2.0;
	char ts[24];
	snprintf(ts, sizeof(ts), "[%5.2f] ", ln->sec);
	double x = text(MONO, SP_FONT_PT, MARGIN, ty, GRAY, ts);
	int msg_col = DARK;
	if (ln->tag[0]) {
		x = text(MONO, SP_FONT_PT, x, ty, DARK, "[");
		if (!strcmp(ln->tag, "OK")) {
			x = text(MONO_BOLD, SP_FONT_PT, x, ty, BLACK, " OK ");
			msg_col = BLACK;
		} else if (!strcmp(ln->tag, "..")) {
			x = text(MONO, SP_FONT_PT, x, ty, GRAY, "....");
			msg_col = DARK;
		} else if (!strcmp(ln->tag, "WARN")) {
			x = text(MONO_BOLD, SP_FONT_PT, x, ty, DARK, "WARN");
			msg_col = DARK;
		} else if (!strcmp(ln->tag, "FAIL")) {
			x = text(MONO_BOLD, SP_FONT_PT, x, ty, BLACK, "FAIL");
			msg_col = BLACK;
		} else {
			x = text(MONO_BOLD, SP_FONT_PT, x, ty, DARK, ln->tag);
		}
		x = text(MONO, SP_FONT_PT, x, ty, DARK, "] ");
	}
	text(MONO, SP_FONT_PT, x, ty, msg_col, ln->msg);
	set_clip(was);
}

static int sp_append(SplashLog *sl, double sec, const char *raw) {
	if (!raw) return 0;
	while (*raw == '\r' || *raw == '\n') raw++;
	if (!*raw) return 0;
	int scrolled = 0, mx = sp_vis_lines();
	if (sl->count >= mx) {
		memmove(&sl->lines[0], &sl->lines[1], sizeof(sl->lines[0]) * (size_t)(mx - 1));
		sl->count = mx - 1;
		scrolled = 1;
	}
	SplashLine *ln = &sl->lines[sl->count++];
	ln->sec = sec < 0 ? 0.0 : sec;
	ln->tag[0] = 0;
	const char *msg = raw;
	if (!strncmp(raw, "OK ", 3)) snprintf(ln->tag, sizeof(ln->tag), "OK"), msg = raw + 3;
	else if (!strncmp(raw, ".. ", 3)) snprintf(ln->tag, sizeof(ln->tag), ".."), msg = raw + 3;
	else if (!strncmp(raw, "WARN ", 5)) snprintf(ln->tag, sizeof(ln->tag), "WARN"), msg = raw + 5;
	else if (!strncmp(raw, "FAIL ", 5)) snprintf(ln->tag, sizeof(ln->tag), "FAIL"), msg = raw + 5;
	else if (!strncmp(raw, "INFO ", 5)) msg = raw + 5;
	snprintf(ln->msg, sizeof(ln->msg), "%s", msg);
	size_t n = strlen(ln->msg);
	while (n > 0 && (ln->msg[n - 1] == '\r' || ln->msg[n - 1] == '\n')) ln->msg[--n] = 0;
	return scrolled ? -1 : sl->count - 1;
}

static void sp_seed_hw(SplashLog *sl) {
	char buf[SP_LINE_LEN];
	struct utsname u;
	if (uname(&u) == 0) {
		snprintf(buf, sizeof(buf), "%s %s %s", u.sysname, u.release, u.machine);
		sp_append(sl, 0.0, buf);
	}
	snprintf(buf, sizeof(buf), "fb0: %dx%d @ %d dpi (direct)", W, H, screen_dpi);
	sp_append(sl, 0.0, buf);
	FILE *f = fopen("/proc/meminfo", "r");
	if (f) {
		long tot = 0, avail = 0;
		char line[128];
		while (fgets(line, sizeof(line), f)) {
			if (!strncmp(line, "MemTotal:", 9)) tot = atol(line + 9);
			else if (!strncmp(line, "MemAvailable:", 13)) avail = atol(line + 13);
		}
		fclose(f);
		if (tot > 0) {
			snprintf(buf, sizeof(buf), "mem: %ld MiB free / %ld MiB total", avail / 1024, tot / 1024);
			sp_append(sl, 0.0, buf);
		}
	}
}

static void sp_redraw_all_lines(const SplashLog *sl) {
	fill_rect(MARGIN, SP_LOG_TOP, DW - 2 * MARGIN, sp_vis_lines() * SP_ROW_H, WHITE);
	for (int i = 0; i < sl->count; i++) sp_row_draw(sl, i);
}

int startup_splash_run(const char *subtitle, const char *fifo_path, int timeout_s,
		       const char *const *lines, int nlines, const char *png_path) {
	size_t sz = (size_t)stride * H;
	unsigned char *was = png_path ? malloc(sz) : NULL;
	if (was) memcpy(was, fb, sz);

	SplashLog sl;
	memset(&sl, 0, sizeof(sl));
	sl.t0 = now_ms();
	sp_header_draw(subtitle);
	sp_seed_hw(&sl);
	for (int i = 0; i < nlines; i++)
		sp_append(&sl, png_path ? 0.15 * (i + 1) : (now_ms() - sl.t0) / 1000.0, lines[i]);
	sp_redraw_all_lines(&sl);

	if (png_path) {
		int ok = stbi_write_png(png_path, W, H, 1, fb, stride);
		if (was) memcpy(fb, was, sz);
		free(was);
		return ok ? 0 : 1;
	}

	update_all(WF_GC16, 1);
	if (!fifo_path || !*fifo_path) return 0;

	wait_ink();

	char tmp[640];
	snprintf(tmp, sizeof(tmp), "%s.%d", fifo_path, (int)getpid());
	unlink(tmp);
	unlink(fifo_path);
	int fd = -1;
	if (mkfifo(tmp, 0600) == 0) {
		fd = open(tmp, O_RDWR | O_NONBLOCK);
		if (fd < 0 || rename(tmp, fifo_path) != 0) {
			if (fd >= 0) close(fd), fd = -1;
			unlink(tmp);
		}
	}
	if (fd < 0) return 0;

	double deadline = now_ms() + (timeout_s > 0 ? timeout_s : 45) * 1000.0;
	char buf[2048];
	size_t blen = 0;
	int done = 0;
	while (!quit && !done) {
		double rem = deadline - now_ms();
		if (rem <= 0) break;
		int ms = rem > 250.0 ? 250 : (int)rem;
		struct pollfd pfd = {fd, POLLIN, 0};
		int r = poll(&pfd, 1, ms);
		int changed = 0, full_redraw = 0;
		if (r > 0 && (pfd.revents & POLLIN)) {
			if (blen >= sizeof(buf) - 1) blen = 0;
			ssize_t n = read(fd, buf + blen, sizeof(buf) - 1 - blen);
			if (n > 0) {
				blen += (size_t)n;
				buf[blen] = 0;
				char *p = buf, *nl;
				while ((nl = strchr(p, '\n')) != NULL) {
					*nl = 0;
					size_t ll = strlen(p);
					while (ll > 0 && p[ll - 1] == '\r') p[--ll] = 0;
					if (!strcmp(p, "QUIT")) {
						done = 1;
						break;
					} else if (!strcmp(p, "REDRAW")) {
						full_redraw = 1;
					} else if (*p) {
						double sec = (now_ms() - sl.t0) / 1000.0;
						sp_append(&sl, sec, p);
						changed = 1;
					}
					p = nl + 1;
				}
				if (p > buf) {
					blen = strlen(p);
					memmove(buf, p, blen + 1);
				}
			}
		}
		if (full_redraw || changed) {
			sp_header_draw(subtitle);
			sp_redraw_all_lines(&sl);
			update_all(WF_GL16, 0);
		}
		if (done) break;
	}
	close(fd);
	unlink(fifo_path);
	return 0;
}

/* ---- Apps › Settings › Start up ---------------------------------------------------------------------------------- */
void icon_startup(double cx, double cy, double s, int g) {
	arc(cx, cy + s * 0.04, s * 0.27, s * 0.075, -60, 240, g);
	line(cx, cy - s * 0.34, cx, cy + s * 0.02, s * 0.075, g);
}
static const struct { const char *name, *what; } MODES[2] = {
	{"Kobo", "Turns on into Kobo's stock UI. Launch CyberSlate from NickelMenu whenever you like."},
	{"CyberSlate", "Boots straight into CyberSlate without Kobo's UI or telemetry. Hold power if stuck to recover stock Kobo."},
};
enum { HOT_MODE0 = 10 };
#define CARD_Y (HEADER_H + 64)
#define CARD_H 206.0
#define CARD_GAP 20.0

static int su_busy, su_pending;
static char su_err[140];

static void su_done(int status, const char *out, void *ctx) {
	(void)ctx;
	int want = su_pending;
	su_busy = 0;
	if (status == 0) {
		su_err[0] = 0;
		save_mode(want);
	} else {
		logm("startup: boot hook change to mode %d failed (rc=%d): %s", want, status, out ? out : "");
		snprintf(su_err, sizeof(su_err), want == SU_ONLY ? "Couldn't enable CyberSlate boot (see logs/startup.txt)."
								 : "Couldn't remove boot hook (see logs/startup.txt).");
	}
	redraw(RD_FAST);
}

static void su_pick(int mode) {
	if (su_busy) return;
	int cur = startup_mode();
	su_err[0] = 0;
	const char *custom_sh = getenv("CYBERSLATE_STARTUP_SH");
	if (!custom_sh && getenv("CYBERSLATE_PREVIEW")) {
		save_mode(mode);
		redraw(RD_FAST);
		return;
	}
	char sh[600], cmd[700];
	startup_script(sh, sizeof(sh));
	int installed = kobo_hook_installed();
	if (mode == SU_ONLY && !installed) {
		su_busy = 1, su_pending = mode;
		snprintf(cmd, sizeof(cmd), "sh '%s' on", sh);
		spawn(cmd, su_done, NULL);
		redraw(RD_FAST);
		return;
	}
	if (mode == SU_KOBO && (installed || cur == SU_ONLY)) {
		su_busy = 1, su_pending = mode;
		snprintf(cmd, sizeof(cmd), "sh '%s' off", sh);
		spawn(cmd, su_done, NULL);
		redraw(RD_FAST);
		return;
	}
	save_mode(mode);
	redraw(RD_FAST);
}

static void su_draw(void) {
	clear_screen(WHITE);
	header("Start up", NULL, 0);
	text_box(SANS, 10.5, MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 44, LEFT, DARK, "What the Kobo turns on into");
	int cur = su_busy ? su_pending : startup_mode(), two = DW > 900;
	double cw = two ? (DW - 2 * MARGIN - CARD_GAP) / 2.0 : (DW - 2 * MARGIN), ch = two ? 248.0 : CARD_H;
	for (int i = 0; i < 2; i++) {
		double x = MARGIN + (two ? i * (cw + CARD_GAP) : 0);
		double y = CARD_Y + (two ? 0 : i * (ch + CARD_GAP));
		int on = cur == i;
		round_frame(x, y, cw, ch, 20, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 42, y + 44, 16, 3, BLACK);
		if (on) disc(x + 42, y + 44, 9, BLACK);
		text_box(SEMI, 13, x + 78, y + 14, cw - 102, 56, LEFT, BLACK, MODES[i].name);
		text_wrap(SANS, 9.5, x + 36, y + 84, cw - 68, 5, 0, LEFT, DARK, MODES[i].what);
		hot(HOT_MODE0 + i, x, y, cw, ch, 20);
	}
	double ny = CARD_Y + (two ? ch + 28 : 2 * (ch + CARD_GAP) + 14);
	if (su_busy) {
		text_wrap(SEMI, 9.5, MARGIN, ny, DW - 2 * MARGIN, 2, 0, LEFT, DARK, "Updating boot configuration\xe2\x80\xa6");
	} else if (su_err[0]) {
		text_wrap(SEMI, 9.5, MARGIN, ny, DW - 2 * MARGIN, 3, 0, LEFT, BLACK, su_err);
	} else {
		text_wrap(SANS, 9.5, MARGIN, ny, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
			  "What a wake asks for (none, a slide, a pattern or a PIN): Settings \xe2\x80\xba Unlock.");
	}
	text_wrap(SANS, 9.5, MARGIN, DH - (DH < 900 ? 84 : 120), DW - 2 * MARGIN, 2, 0, CENTRE, GRAY,
		  "Takes effect at the next power-on. Open Kobo's UI anytime from Settings \xe2\x80\xba Kobo.");
}
static void su_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot >= HOT_MODE0 && e->hot < HOT_MODE0 + 2) su_pick(e->hot - HOT_MODE0);
}
Screen startup_screen = {.name = "startup", .draw = su_draw, .event = su_event};
