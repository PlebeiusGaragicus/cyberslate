/*
 * watch.c — `rossini watch [--dry]`: the gesture that opens our apps (the user, 2026-10-30), without Amazon's
 * Library (whose launches go through the jailbreak's launcher and lock the Library for ~11 s each time).
 *
 * A swipe up from the bottom edge (one finger, starting within BOTTOM_ZONE of the panel's bottom, SWIPE_PX up and
 * more up than sideways) opens Apps (`launch.sh apps checked`, app_apps.c; the Today page until 2026-11-07), but only where the swipe
 * means nothing to Amazon: on Home or the Library, and on a book's swipe-up screen (its toolbars). On a book's page
 * the same swipe is Amazon's way to that screen, so where it is gets asked (`launch.sh where`, in the background)
 * the moment the finger lands at the edge, before Amazon reacts: the first swipe on a page brings Amazon's screen,
 * a second one there opens ours. Over our own apps it does nothing (no clash with the keyboard or scrolling): there
 * the app's own loop takes the same swipe to Apps (ui.c's ui_home, 2026-12-04). Since 2026-11-07 its process also starts the sleep screen's daemon
 * (sleepscreen.c, a child: main.c), so both run from boot.
 * How it got here (2026-10-30): a two-finger swipe down (read by Amazon as a pinch), then two fingers held still 1 s
 * (close together), then the user asked for it only on the swipe-up screen and Home/Library — and on the swipe-up
 * screen a hold lands on the page and goes back to reading — so this swipe, which Amazon ignores in those places.
 * The touchscreen (found by name: the Basic's pt_mt, the Oasis 3's cyttsp5_mt; ROSSINI_TOUCH = another) is read beside X,
 * never grabbed: Amazon keeps every touch. The Oasis 3 (2026-11-14) turns its screen with the accelerometer (fb0's rotate:
 * 0 or 2 upright, 1 or 3 on its side) while its raw touch stays the panel's (as the screen is at rotate 0: the tag
 * before-one-hardware's kapps/devices/stinger.conf), so there the bottom edge is worked out from the rotation as each
 * finger lands; the Basic has no accelerometer and its raw touch is the screen's. Asleep in poll() between touches. --dry only logs. Started at boot (autostart.sh) or by launch.sh
 * (pid /tmp/rossini-watch.pid). Log: logs/watch.txt (start, and each swipe up from the edge).
 * Start up › Apps (2026-11-11, ourside.c): at its first start since a boot it opens Apps once Amazon's Home is up
 * (ourside_boot).
 * The headphones' Play while no app of ours is up (2026-11-13, the user: "a tap of our headphones to play should always
 * resume and open back up the app from wherever we are"; the CyberSlate's only: prog_exe rossini): a shell loop of
 * receive-broadcast (com.lab126.btfd.media:BTavrcpCommand), and at a Play (0), awake, with ours not up (launch.sh
 * where): `launch.sh resume` (the last played again: cyberslate.c). With ours up, the app hears it itself (shell.c).
 * That loop is cyberslate.c's (watch_started), not this file's: Bitchit's watcher has none (2026-11-13).
 */
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* (not ui.h: <linux/input.h>'s EV_* names collide with the toolkit's events) */
void logm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *env_or(const char *name, const char *def);
const char *dev_input(const char *env, const char *words, const char *def);
double now_ms(void);
int watch_main(int argc, char **argv);
void ourside_boot(void);   /* (ourside.c: Start up › Apps) */

#define MAXS 32
#define BOTTOM_ZONE 110   /* device px from the panel's bottom where the swipe must start (~9 mm) */
#define SWIPE_PX 250      /* how far up (~21 mm) */

/* the raw touch turned to the screen as it is now: x, y and the bottom's y, in the panel's units */
static struct input_absinfo ax, ay;
static int rot_base = -1;   /* the rotation at which raw touch is the screen's; -1: always (no accelerometer) */
static int rel;             /* the screen's turn from there, in quarters, read as a finger lands */
static void turn_now(void) {
	rel = 0;
	if (rot_base < 0) return;
	char b[16] = "";
	FILE *f = fopen("/sys/class/graphics/fb0/rotate", "r");
	if (f) { if (!fgets(b, sizeof(b), f)) b[0] = 0; fclose(f); }
	rel = ((atoi(b) - rot_base) % 4 + 4) % 4;
}
static void turned(int rx, int ry, int *sx, int *sy) {
	switch (rel) {
	case 2: *sx = ax.maximum - rx, *sy = ay.maximum - ry; break;
	case 1: *sx = ay.maximum - ry, *sy = rx; break;   /* (on its side: kinput's swap + flip, untried) */
	case 3: *sx = ry, *sy = ax.maximum - rx; break;
	default: *sx = rx, *sy = ry;
	}
}
static int bottom_now(void) { return rel & 1 ? ax.maximum : ay.maximum; }

static int dry;
static char launch[600];
static double fired = -1e9;
void (*watch_started)(const char *launch);   /* (rossini.h) the program's, once the watcher runs (the CyberSlate's:
					      * the headphones' Play, cyberslate.c; Bitchit: none) */
static void open_apps(const char *how) {
	if (now_ms() - fired < 1500) return;
	fired = now_ms();
	logm("watch: %s: %s", how, dry ? "would open Apps (dry run)" : "Apps");
	if (dry) return;
	if (fork() == 0) {
		setsid();
		unsetenv("KAPPS_LOG");   /* (the app logs to its own file, not ours) */
		execl("/bin/sh", "sh", launch, "apps", "checked", (char *)NULL);
		_exit(127);
	}
}

/* `launch.sh where` (home, toolbar, ours, page), started as a finger lands at the edge; its answer read when it comes */
static int wfd = -1, wlen;
static char wres[32];
static void where_start(void) {
	int p[2];
	if (wfd >= 0) close(wfd), wfd = -1;
	wlen = 0, wres[0] = 0;
	if (pipe(p) != 0) return;
	if (fork() == 0) {
		dup2(p[1], 1);
		close(p[0]), close(p[1]);
		execl("/bin/sh", "sh", launch, "where", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	wfd = p[0];
}
static void where_read(void) {   /* (the answer is complete at EOF) */
	ssize_t n = read(wfd, wres + wlen, sizeof(wres) - 1 - wlen);
	if (n > 0) { wlen += (int)n; wres[wlen] = 0; return; }
	close(wfd), wfd = -1;
	wres[strcspn(wres, "\n")] = 0;
	if (!wres[0]) snprintf(wres, sizeof(wres), "page");
}

int watch_main(int argc, char **argv) {
	dry = argc > 2 && !strcmp(argv[2], "--dry");
	const char *dev = dev_input("ROSSINI_TOUCH", "pt_mt cyttsp goodix", "/dev/input/event1");
	snprintf(launch, sizeof(launch), "%s/launch.sh", env_or("KAPPS_DIR", "/mnt/us/rossini"));
	int fd = open(dev, O_RDONLY);
	if (fd < 0) { logm("watch: can't read %s", dev); return 1; }
	ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax);
	ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
	if (ay.maximum <= 0) ay.maximum = 1447;
	if (ax.maximum <= 0) ax.maximum = 1071;
	const char *rb = getenv("ROSSINI_TOUCH_ROT_BASE");   /* (else 0 where an accelerometer turns the screen: the Oasis 3) */
	rot_base = rb && *rb ? atoi(rb) : dev_input("", "bma2x2 accel", NULL) ? 0 : -1;
	signal(SIGCHLD, SIG_IGN);   /* (launch.sh: nothing to wait for) */
	logm("watch: %s (%dx%d%s), a swipe up from the bottom edge opens Apps (Home, the Library, a book's swipe-up "
	     "screen)%s", dev, ax.maximum + 1, ay.maximum + 1, rot_base >= 0 ? ", turned with the screen" : "",
	     dry ? " (dry run: only logged)" : "");
	if (!dry) ourside_boot();   /* (Start up › Apps: Apps at power-on, once per boot) */
	if (!dry && watch_started) watch_started(launch);

	int cur = 0, id[MAXS], x[MAXS], y[MAXS];
	for (int i = 0; i < MAXS; i++) id[i] = -1, x[i] = y[i] = 0;
	enum { IDLE, EDGE, DONE } phase = IDLE;
	int f = -1, sx = 0, sy = 0, swiped = 0;   /* swiped: far enough; opened when the answer says where */
	struct input_event ev[64];
	for (;;) {
		struct pollfd p[2] = {{fd, POLLIN, 0}, {wfd, POLLIN, 0}};
		if (poll(p, wfd >= 0 ? 2 : 1, -1) < 0) continue;
		if (wfd >= 0 && p[1].revents) {
			where_read();
			if (wfd < 0 && swiped) {
				swiped = 0;
				char how[64];
				snprintf(how, sizeof(how), "swipe up on %s", wres);
				if (!strcmp(wres, "home") || !strcmp(wres, "toolbar")) open_apps(how);
				else logm("watch: %s: nothing", how);
			}
		}
		if (!p[0].revents) continue;
		ssize_t n = read(fd, ev, sizeof(ev));
		if (n <= 0) { logm("watch: %s went away", dev); return 1; }
		for (int k = 0; k < (int)(n / (ssize_t)sizeof(ev[0])); k++) {
			const struct input_event *e = &ev[k];
			if (e->type == EV_ABS) {
				if (e->code == ABS_MT_SLOT) cur = e->value >= 0 && e->value < MAXS ? e->value : 0;
				else if (e->code == ABS_MT_TRACKING_ID) id[cur] = e->value;
				else if (e->code == ABS_MT_POSITION_X) x[cur] = e->value;
				else if (e->code == ABS_MT_POSITION_Y) y[cur] = e->value;
				continue;
			}
			if (e->type != EV_SYN || e->code != SYN_REPORT) continue;
			int down = 0, s = -1;
			for (int i = 0; i < MAXS; i++)
				if (id[i] >= 0) s = i, down++;
			if (!down) { phase = IDLE; continue; }   /* (a swipe still waiting for its answer keeps waiting) */
			int tx, ty;
			if (phase == IDLE) {   /* a finger lands: at the bottom edge, ask where we are now */
				phase = DONE;
				turn_now();
				turned(x[s], y[s], &tx, &ty);
				if (down == 1 && ty >= bottom_now() - BOTTOM_ZONE) phase = EDGE, f = s, sx = tx, sy = ty, swiped = 0, where_start();
			}
			if (phase != EDGE) continue;
			if (down != 1 || id[f] < 0) { phase = DONE, swiped = 0; continue; }   /* (a second finger: not this) */
			turned(x[f], y[f], &tx, &ty);
			int dy = sy - ty, dx = abs(tx - sx);
			if (dy < SWIPE_PX || dx * 2 > dy) continue;
			phase = DONE;
			if (wfd >= 0) { swiped = 1; continue; }   /* (the answer isn't back yet: decided when it is) */
			char how[64];
			snprintf(how, sizeof(how), "swipe up on %s", wres);
			if (!strcmp(wres, "home") || !strcmp(wres, "toolbar")) open_apps(how);
			else logm("watch: %s: nothing", how);
		}
	}
}
