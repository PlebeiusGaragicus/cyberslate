/*
 * shell.c — main process, X window over Amazon's UI, event loop, and sleep/wake lifecycle.
 *
 * Program-specific hooks (folder, subcommands, root screen, settings) come from shell.h's prog_*
 * (cyberslate.c for rossini, chit/src/bitchit_main.c for Bitchit).
 *
 * Helper children feeding the UI FIFO:
 *   input    — X button/motion events (`CS down|move|up ...`) and Expose (`CS wake`)
 *   power    — powerd goingToScreenSaver/outOfScreenSaver (`CS power 1|0`)
 *   powerkey — HAL powerButtonPressed while preventScreenSaver is held (`CS powerkey 1`)
 *   hwkbd    — Bluetooth keyboard / page-turn keys (`kbd`, `type`, `key`)
 *
 * Env: CYBERSLATE_DIR (default /mnt/us/cyberslate), CYBERSLATE_HOME, CYBERSLATE_LIBRARY, CYBERSLATE_DM.
 */
#include <errno.h>
#include <fcntl.h>
#ifdef __linux__
#include <linux/fs.h>
#endif
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include "cfg.h"
#include "plat.h"
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "abook.h"
#include "pod.h"
#include "qrcodegen.h"
#include "dict.h"
#include "player_ui.h"
#include "reader/reader.h"
#include "cyberslate.h"
#include "shell_int.h"
#include "editor.h"
#include "keyboard.h"
#include "x11.h"

/* Whether opening APP turns Wi-Fi on (from app_apps.c's table, rapp()). Offline apps (Calendar/Today, Reader,
 * Audiobooks, etc.) leave Wi-Fi off; Bitcoin turns it on only when refreshing stale data, and SSH manages its own. */
int needs_net(const char *app) {   /* (shell.h) */
	const RApp *a = rapp(app);
	return a && a->net;
}
/* a QR code of TEXT in a BOX square at (CX, Y) (Add audiobooks' address; as White Noise's My code) */
void qr_draw(const char *text, double cx, double y, double box) {   /* (cyberslate.h) */
	qr_draw_ex(text, cx, y, box, 1, 10, 0, 0);
}
static void on_wifi_changed(void) {
	rapps_online();
	ed_mic_show();
	/* While asleep, `rossini sleep-sync` turns Wi-Fi on and runs app syncs in sequence; skip duplicate online syncs here. */
	if (cyberslate_awake()) {
		pyapp_online();
	}
}
char self_exe[512];   /* (this program: its children run it again, `cyberslate book-tool` and the rest) */
int shell_from_library;   /* CYBERSLATE_LIBRARY: started from a Library item, before the Library is back in front */

/* Toolkit hooks */
/* Run CMD as we return to Amazon's UI (e.g. Books' Read in Kindle): Amazon's UI stays running underneath our window,
 * so launch CMD now and exit (the book opens in Amazon's reader as our window closes). */
void after_exit(const char *cmd) {
	logm("after exit: %s", cmd);
	run_bg(cmd);
	quit = 1;
}

Live *shell_live;
pid_t shell_main_pid;
char shell_fifo[300];

/* the app in front, for the battery's log (battlog.c reads /tmp/cyberslate/front): the one opened last, or Apps while
 * Apps (or its Settings/Experiments folder) is on top; an overlay (a card, a menu) doesn't change it */
static char front_app[32];
static void front_check(void) {
	static char shown[32];
	Screen *t = top();
	if (!t || t->overlay) return;
	const char *a = prog_is_apps(t) ? "apps" : front_app;
	if (strcmp(a, shown)) snprintf(shown, sizeof(shown), "%s", a), front_set(a);
	static Screen *named;   /* the top screen's name too, for a deploy to come back to it */
	if (t != named) named = t, write_file(run_path("screen"), t->name ? t->name : "");
}
void cyberslate_front(const char *app) { snprintf(front_app, sizeof(front_app), "%s", app); }
const char *cyberslate_front_now(void) {   /* (cyberslate.h) */
	Screen *t = top();
	return t && prog_is_apps(t) ? "apps" : front_app;
}

/* once a second: input gone (it can't come back: its X connection) = close; power watcher gone = restart;
 * at 1 s and 3 s, rename the window so winmgr drops the draw mode Amazon's keyboard left (xfbink.c) */
void ui_tick_hook(void) {
	static int ticks;
	if (shell_live) shell_live->beat++;   /* (hang_watch: the loop turns) */
	int up = cyberslate_awake();   /* (asleep under the sleep screen: nothing of the header's is read or probed) */
	if (up) {
		static unsigned hb_seq;
		startup_heartbeat(shell_live ? shell_live->beat : ++hb_seq);
	}
	if (up) wifi_icon_tick();
	power_state_tick();
	rb_x_events();       /* (winmgr's ping answered: xfbink.c) */
	if (up) status_tick();
	if (up) front_check();
	prog_tick();         /* (the program's: the CyberSlate's Calendar sync arrows, Night Shift, its sync) */
	rapps_tick();        /* (the app table's ticks: Podcasts' downloads once it's closed, …) */
	if (!x_direct && (++ticks == 1 || ticks == 3)) {   /* (only winmgr's refreshes have the draw mode) */
		x_rename();
		redraw(RD_FULL);   /* and repaint what the stale mode may have dropped */
	}
	watchers_tick();
}

/* from a Library item: the jailbreak's launcher is in front while we load; show the window once appmgrd has the
 * Library (KPPMainApp) in front again (≤ 4 s) + CYBERSLATE_SETTLE_MS, or the Library's raise lands over us */
static void wait_for_library(void) {
	double t = now_ms();
	char app[128] = "";
	while (now_ms() - t < 4000) {
		lipc_get_str("com.lab126.appmgrd", "activeApp", app, sizeof(app));
		if (!strncmp(app, "com.lab126.KPPMainApp", 21)) break;
		usleep(80000);
	}
	int settle = atoi(env_or("CYBERSLATE_SETTLE_MS", "0"));   /* (0: the Library is raised before activeApp reports it) */
	logm("library: %s after %.0f ms, then %d ms", strncmp(app, "com.lab126.KPPMainApp", 21) ? "not in front" : "in front",
	     now_ms() - t, settle);
	if (settle > 0) usleep((useconds_t)settle * 1000);
}
static double uptime_s(void) {   /* (to line the log up with launch.txt) */
	char b[64] = "";
	return read_file("/proc/uptime", b, sizeof(b)) > 0 ? atof(b) : 0;
}

/* `rossini pin|unpin FILE…`: the ext4 immutable flag on our Library items (their real files, /mnt/base-us/…; the
 * /mnt/us FUSE layer ignores permissions). The jailbreak's launcher utimes() a scriptlet each time it runs it, and
 * Amazon's scanner then deletes the item and adds it again under a new id; the Library keeps tapping the old one
 * ("Opening" forever) until it catches up. Pinned, the touch fails and nothing changes. */
static int pin_main(int argc, char **argv, int on) {
#ifndef __linux__
	(void)argc, (void)argv, (void)on;
	return 1;
#else
	int bad = 0;
	for (int i = 2; i < argc; i++) {
		int fd = open(argv[i], O_RDONLY | O_NONBLOCK), fl = 0;
		if (fd < 0 || ioctl(fd, FS_IOC_GETFLAGS, &fl) < 0) { perror(argv[i]); bad = 1; if (fd >= 0) close(fd); continue; }
		fl = on ? fl | FS_IMMUTABLE_FL : fl & ~FS_IMMUTABLE_FL;
		if (ioctl(fd, FS_IOC_SETFLAGS, &fl) < 0) perror(argv[i]), bad = 1;
		else printf("%s %s\n", on ? "pinned" : "unpinned", argv[i]);
		close(fd);
	}
	return bad;
#endif
}

void defenv(const char *k, const char *v) {   /* (shell.h) */
	if (!getenv(k) || !*getenv(k)) setenv(k, v, 1);
}

/* `rossini sleepscreen [MODE] [--force]`: the sleep screen drawn once on the panel, with one flashing GC16, no window
 * and no input (CYBERSLATE_NOWINDOW, CYBERSLATE_NO_INPUT): MODE today, blockclock or photo (default: Screensaver's choice; book
 * draws nothing). --png FILE: drawn into the fb only, saved there, the fb put back, nothing refreshed (any state). Only while powerd says the Kindle is asleep (checked again just before the refresh: a wake meanwhile
 * leaves Amazon's UI alone), unless --force (tests). Exit 0 drawn, 1 failed, 3 awake, 4 nothing to draw. */
int sleep_state_ok(void) {   /* (shell.h) */
	char s[64] = "";
	shell_power_state(s, sizeof(s));
	return !strncmp(s, "screenSaver", 11) || !strncmp(s, "readyToSuspend", 14) || !strncmp(s, "suspended", 9);
}
int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);
static int sleepscreen_render(int argc, char **argv) {
	int force = 0, save = 0;   /* (--save: the frame for Amazon only, nothing inked: sleepscreen.c's under_pick) */
	const char *mode = NULL, *png = NULL;
	for (int i = 2; i < argc; i++)
		if (!strcmp(argv[i], "--force")) force = 1;
		else if (!strcmp(argv[i], "--save")) save = 1;
		else if (!strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i], force = 1;
		else mode = argv[i];
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600];
	snprintf(p, sizeof(p), "%s/logs/sleep.txt", getenv("CYBERSLATE_HOME"));
	defenv("CYBERSLATE_LOG", p);
	setenv("CYBERSLATE_NO_INPUT", "1", 1), setenv("CYBERSLATE_NOWINDOW", "1", 1);
	cs_home = getenv("CYBERSLATE_HOME");
	if (!force && !sleep_state_ok()) { logm("sleepscreen: awake: not drawn"); return 3; }
	ink_wait_estimated = 1;   /* (as the apps: a marker wait on HWTCON stalls 5 s) */
	if (ui_init() < 0) return 1;   /* (first: a Python app's face measures its text with the toolkit's fonts) */
	Screen *s = prog_sleep_screen(&mode);   /* (the program's: its default and its screens; NULL: none to draw) */
	if (!s) { ui_close(); return 4; }
	sleep_form = 1;
	push(s);
	size_t sz = (size_t)stride * H;
	unsigned char *was = malloc(sz);   /* what's on the panel: Amazon's sleep screen (our last frame), or ours */
	if (was) memcpy(was, fb, sz);
	ui_draw_now();
	if (save) {   /* (drawn into the fb, kept as Amazon's sleep image, the fb put back, nothing refreshed) */
		unsigned char *frame = malloc(sz);
		if (frame) memcpy(frame, fb, sz);
		if (was) memcpy(fb, was, sz);
		int w = W, h = H, st = stride;
		free(was), ui_close();
		int r = frame ? sleepscreen_save(frame, w, h, st) : -1;
		free(frame);
		return r ? 1 : 0;
	}
	if (png) {   /* (a capture: drawn into the fb, saved, the fb put back, nothing refreshed: Screensaver's cards) */
		int ok = stbi_write_png(png, W, H, 1, fb, stride);
		if (was) memcpy(fb, was, sz);
		free(was), ui_close();
		logm("sleepscreen: %s captured to %s (%s)", mode, png, ok ? "saved" : "failed");
		return ok ? 0 : 1;
	}
	if ((!force && !sleep_state_ok()) || quit) {   /* (Amazon's UI is back, or the daemon stopped us: its pixels back, unrefreshed) */
		logm("sleepscreen: awake while drawing: not shown");
		if (was) memcpy(fb, was, sz);
		free(was), ui_close();
		return 3;
	}
	/* only what changed: Amazon showed our last frame (sleepscreen.c), so usually just the clock and the now line,
	 * inked without a flash. A flash when most of it changed (Amazon's cover or wallpaper under it) and at the hour's
	 * first frame (the ghosts of a night's quarter hours) */
	long diff = 0;
	for (size_t i = 0; was && i < sz; i++) diff += abs((int)fb[i] - (int)was[i]) > 24;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	int flash = !was || diff * 4 > (long)W * H || tm.tm_min < 15;
	if (diff || !was) update_all(WF_GC16, flash);
	logm("sleepscreen: %ld pixels changed: %s", diff, !diff && was ? "nothing to ink" : flash ? "flashed" : "inked in place");
	free(was);
	unsigned char *frame = malloc(sz);   /* (kept for Amazon: sleepscreen_save, after the ink) */
	if (frame) memcpy(frame, fb, sz);
	int w = W, h = H, st = stride;
	ui_close();   /* (waits for the ink) */
	if (frame && !force && (diff || !was)) sleepscreen_save(frame, w, h, st);   /* (nothing changed: Amazon showed this
										     * frame, so it's saved already) */
	free(frame);
	return 0;
}

/* Configure shared screens (src/: Agent, Reader, Audiobooks, Podcasts, Bitchat, SSH, keyboard) and header slots after
 * ui_init and before pushing the first screen. When SHOT is set (`rossini shot`), Wi-Fi is left untouched. */
static void setup_hooks(const Start *st, int shot) {
	prog_setup(st, shot);   /* (the program's own: the CyberSlate's Agent, players …; its Apps' place) */
	kb_jump_steps = 3;   /* (a jump that keeps moving for 3 reports is a quick swipe here, not a second finger) */
	ink_wait_estimated = 1;   /* (HWTCON's marker store overflows; waiting on markers stalls the loop for 5 s) */
	kb_trail_pace = 1;   /* (keep the swipe trail off updates still inking, or keys along a swipe flash black) */
	kb_swipe_dist = 45;   /* (0.6 key from where it landed, over another letter: detects swipes at any speed) */
	if (startup_is_kobo()) {
		ssh_script = "/opt/cyberslate/kobo-ssh.sh";
		ssh_keys_file = "/.ssh/authorized_keys";
		ssh_dropbear = NULL;
		static char kwake[600];
		snprintf(kwake, sizeof(kwake), "%s/config/ssh-on-wake", cs_home ? cs_home : "/mnt/onboard/cyberslate");
		ssh_wake_file = kwake;
	} else {
		ssh_script = "/mnt/us/sshd/sshd.sh";
		ssh_keys_file = "/mnt/us/sshd/authorized_keys";
		ssh_dropbear = "/mnt/us/sshd/dropbearmulti";
		ssh_wake_file = "/mnt/us/sshd/on-wake";   /* (sleepscreen.c starts SSH at a wake while it exists) */
	}
	{   /* the mDNS/display hostname for SSH: custom name file, else /etc/hostname (Kobo) or cyberslate-<usid4> (Kindle) */
		static char nm[48];
		char raw[64] = "", nf[600];
		int k = 0;
		if (startup_is_kobo()) snprintf(nf, sizeof(nf), "%s/config/ssh-name", cs_home ? cs_home : "/mnt/onboard/cyberslate");
		else snprintf(nf, sizeof(nf), "/mnt/us/sshd/name");
		FILE *f = fopen(nf, "r");
		if (!f && startup_is_kobo()) f = fopen("/etc/hostname", "r");
		if (f) { if (!fgets(raw, 41, f)) raw[0] = 0; fclose(f); }
		for (char *p = raw; *p; p++)
			if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-') nm[k++] = *p;
		if (!k && !startup_is_kobo() && (f = fopen("/proc/usid", "r"))) {
			char id[64] = "", clean[64];
			int n = 0;
			if (fgets(id, sizeof(id), f)) {
				for (char *p = id; *p && n < 63; p++) {
					if (*p >= 'A' && *p <= 'Z') clean[n++] = (char)(*p + ('a' - 'A'));
					else if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) clean[n++] = *p;
				}
			}
			fclose(f);
			if (n >= 4) {
				clean[n] = 0;
				k = snprintf(nm, sizeof(nm) - 7, "cyberslate-%s", clean + n - 4);
			}
		}
		snprintf(nm + k, sizeof(nm) - (size_t)k, "%s.local", k ? "" : (startup_is_kobo() ? "kobo" : "cyberslate"));
		ssh_name = nm;
	}
	wifi_icon_setup();
	status_setup();   /* (the slot: the Wi-Fi arcs above the battery, every header, and its panel; after wifi_icon_setup) */
	prog_setup_late();   /* (the program's header rules (✕ or ‹), its root's Back, and what hangs off the slot) */
	panel_inverted = rb_panel_inverted;   /* (book covers and photos stay as they are in dark mode) */
	if (!shot && needs_net(st->app)) wifi_auto_on();   /* (the session's: on until we close, wifi.c; not for Apps: its sync turns it
						 on when due, or tapped) */
	wifi_changed = on_wifi_changed;
}
/* `rossini shot APP OUT.png [WAIT_MS]`: APP's first screen (start_parse: any app or deep link) drawn once
 * into the framebuffer and saved, with no window, no input and no refresh; the fb is put back, so on the Kindle the
 * panel never shows it. On the Mac (tools/build.sh --host, tools/shots.sh) this is how every screen is
 * looked at and compared before and after a change. WAIT_MS (3000): how long its background jobs get to finish. */
int (*prog_goto)(const char *name);
static int shot_main(int argc, char **argv) {
	Start st;
	char names[256];
	snprintf(names, sizeof(names), "%s", argc > 2 ? argv[2] : "");
	char *more = strchr(names, '+');   /* APP+NAME+NAME: prog_inner_screen's, pushed in turn (with the CYBERSLATE_…
		settings of tools/shots.sh's header: a book open in the Reader, a player's cards, …) */
	if (more) *more++ = 0;
	if (argc < 4 || !prog_start_parse(names, &st)) {
		fprintf(stderr, "usage: %s shot APP[+SCREEN…] OUT.png [WAIT_MS]   (APP: as `%s APP`, or a deep link)\n", prog_exe, prog_exe);
		return 2;
	}
	shell_main_pid = getpid();
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600];
	snprintf(p, sizeof(p), "%s/logs/shot.txt", getenv("CYBERSLATE_HOME"));
	defenv("CYBERSLATE_LOG", p);
	defenv("CYBERSLATE_UI_MODE", "pause");
	setenv("CYBERSLATE_NO_INPUT", "1", 1), setenv("CYBERSLATE_NOWINDOW", "1", 1);
	setenv("CYBERSLATE_SHOT", "1", 1);   /* (the chit's Pay, Load and Receive show previews then: a shot moves no money) */
	snprintf(front_app, sizeof(front_app), "%s", st.app);
	ink_wait_estimated = 1;
	if (ui_init() < 0) return 1;
	setup_hooks(&st, 1);
	size_t sz = (size_t)stride * H;
	unsigned char *was = malloc(sz);   /* (what the panel shows: put back after) */
	if (was) memcpy(was, fb, sz);
	double wait = argc > 4 ? atof(argv[4]) : 3000;
	prog_start_push(&st);
	ui_run_jobs(wait);
	char *save = NULL;   /* (strtok_r: a screen's enter may use strtok itself, as the Agent's does) */
	for (char *n = more ? strtok_r(more, "+", &save) : NULL; n; n = strtok_r(NULL, "+", &save)) {
		Screen *in = prog_inner_screen(n);
		if (!in && prog_goto && prog_goto(n)) { ui_run_jobs(wait); continue; }
		if (!in) { fprintf(stderr, "cyberslate shot: no screen '%s'\n", n); ui_close(); return 2; }
		push(in);
		ui_run_jobs(wait);
	}
	ui_draw_now();
	if (st.light) status_open(), ui_draw_now();   /* (apps:status: the panel hangs from the slot the first draw placed) */
	int ok = draw_write_png(argv[3]);
	if (was) memcpy(fb, was, sz);
	free(was);
	quit = 1;
	while (depth() > 1) pop();
	ui_close();
	return ok ? 0 : 1;
}

/* `rossini splash [SUBTITLE] [--fifo PATH] [--timeout S] [--line TEXT]... [--png FILE]`: full-screen e-ink boot
 * console drawn directly on /dev/fb0 with no X11 window (boot, stock reader switch, and swipe-up reclaim). */
static int splash_main(int argc, char **argv) {
	const char *sub = NULL, *png = NULL, *fifo_path = NULL;
	const char *lines[32];
	int nlines = 0, timeout_s = 45;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i];
		else if (!strcmp(argv[i], "--fifo") && i + 1 < argc) fifo_path = argv[++i];
		else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) timeout_s = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--line") && i + 1 < argc) {
			if (nlines < 32) lines[nlines++] = argv[++i];
		} else if (!sub) sub = argv[i];
	}
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600];
	snprintf(p, sizeof(p), "%s/logs/splash.txt", getenv("CYBERSLATE_HOME"));
	defenv("CYBERSLATE_LOG", p);
	setenv("CYBERSLATE_NO_INPUT", "1", 1), setenv("CYBERSLATE_NOWINDOW", "1", 1);
	cs_home = getenv("CYBERSLATE_HOME");
	ink_wait_estimated = 1;
	if (ui_init() < 0) return 1;
	int rc = startup_splash_run(sub, fifo_path, timeout_s, lines, nlines, png);
	ui_close();
	return rc;
}

int main(int argc, char **argv) {
	cyberslate_t0 = now_ms();
	ensure_runtime_dirs();
	prog_init();   /* (the program's settings of the shared files: every process, the watcher's too) */
	const char *app = argc > 1 ? argv[1] : "";
	defenv("CYBERSLATE_DIR", prog_dir);   /* (the program's folder, /mnt/us/cyberslate or /mnt/us/chit: every default below follows it) */
	if (!strchr(argv[0], '/') || !realpath(argv[0], self_exe))
		snprintf(self_exe, sizeof(self_exe), "%s/bin/%s", getenv("CYBERSLATE_DIR"), prog_exe);
	if (!strcmp(app, "pin") || !strcmp(app, "unpin")) return pin_main(argc, argv, !strcmp(app, "pin"));
	if (!strcmp(app, "watch")) {   /* (no window: the gesture watcher, watch.c, and the sleep screen's, sleepscreen.c) */
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		char lp[600];
		snprintf(lp, sizeof(lp), "%s/logs", cs_home);
		mkdir(lp, 0755);
		setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
		tzset();
		if (!(argc > 2 && !strcmp(argv[2], "--dry"))) sleepd_start(self_exe);
		snprintf(lp, sizeof(lp), "%s/logs/watch.txt", cs_home);
		defenv("CYBERSLATE_LOG", lp);
		uhid_allow();   /* (at boot: the Bluetooth keyboard's input device) */
		if (!(argc > 2 && !strcmp(argv[2], "--dry"))) battlog_start();   /* (the battery's log: a child, logs/battery.tsv) */
		return watch_main(argc, argv);
	}
	if (!strcmp(app, "shot")) return shot_main(argc, argv);
	if (!strcmp(app, "has")) {   /* `rossini has APP`: 0 if APP opens (launch.sh asks before it closes what's running) */
		Start st;
		return argc > 2 && prog_start_parse(argv[2], &st) ? 0 : 1;
	}
	/* offline tools and tests (keyboard word decoder benchmarks, tools/futo-swipes.py) */
	if (!strcmp(app, "dict-bench")) return dict_bench_main(argc, argv);
	if (!strcmp(app, "dict-eval")) return dict_eval_main(argc, argv);
	if (!strcmp(app, "sleepscreen")) return sleepscreen_render(argc, argv);
	if (!strcmp(app, "splash")) return splash_main(argc, argv);
	{   /* the program's own commands: children with no window (the CyberSlate's chat turns, syncs …; Bitchit's pages) */
		int rc;
		if (prog_command(app, argc, argv, &rc)) return rc;
	}
	Start st;
	if (!prog_start_parse(app, &st)) {
		char ids[700];
		rapp_list(ids, sizeof(ids));
		fprintf(stderr, "usage: %s %s\n  | has APP | watch [--dry] | sleepscreen [MODE] [--force | --png FILE] | splash [TEXT] [--png FILE] | pin|unpin FILE…"
				" | shot APP[+SCREEN…] OUT.png [WAIT_MS]%s\n", prog_exe, ids, prog_usage);
		return 2;
	}
	app = st.app;
	shell_main_pid = getpid();
	shell_live = mmap(NULL, sizeof(*shell_live), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (shell_live == MAP_FAILED) shell_live = NULL;
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600], name[200];
	snprintf(p, sizeof(p), "%s/logs", getenv("CYBERSLATE_HOME"));
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/logs/%s.txt", getenv("CYBERSLATE_HOME"), app);
	defenv("CYBERSLATE_LOG", p);
	defenv("CYBERSLATE_UI_MODE", "pause");   /* (the toolkit's sleep holds stay off: powerd decides) */
	const char *dm = getenv("CYBERSLATE_DM");
	snprintf(name, sizeof(name), "L:A_N:application_PC:N_ID:com.kindlehacking.%s_O:U%s%s", app, dm && *dm ? "_DM:" : "",
		 dm && *dm ? dm : "");
	setenv("CYBERSLATE_WINDOW", name, 1);
	int use_evdev = !strcmp(env_or("CYBERSLATE_EVDEV", "0"), "1");
	if (use_evdev) setenv("CYBERSLATE_NOWINDOW", "1", 1);
#ifdef __linux__
	int children = 1;
	int evdev_child = use_evdev;
#else   /* the Mac (cyberslate-host APP): no window and none of the children below unless CYBERSLATE_EVDEV=1
	   drives the evdev reader from CYBERSLATE_TOUCH; otherwise touches come from CYBERSLATE_INPUT if set */
	int children = 0;
	int evdev_child = use_evdev && !getenv("CYBERSLATE_INPUT");
	setenv("CYBERSLATE_NOWINDOW", "1", 1);
	if (!getenv("CYBERSLATE_INPUT") && !evdev_child) setenv("CYBERSLATE_NO_INPUT", "1", 1);
#endif
	if (children || evdev_child) {
		snprintf(shell_fifo, sizeof(shell_fifo), "%s/input.%d", cs_run_dir(), (int)shell_main_pid);
		unlink(shell_fifo);
		if (mkfifo(shell_fifo, 0600) != 0) { perror("mkfifo"); return 1; }
		setenv("CYBERSLATE_INPUT", shell_fifo, 1);
	}

	shell_from_library = !strcmp(env_or("CYBERSLATE_LIBRARY", "0"), "1");
	snprintf(front_app, sizeof(front_app), "%s", app);
	if (ui_init() < 0) { if (shell_fifo[0]) unlink(shell_fifo); return 1; }
	startup_stay = startup_on();   /* (Start up: Apps stays through sleep; must run after ui_init sets cs_home,
					* otherwise startup.conf isn't found and Apps closes at sleep) */
	logm("%s start (pid %d, uptime %.2f s; ui in %.0f ms)%s", app, (int)shell_main_pid, uptime_s(), now_ms() - cyberslate_t0,
	     shell_from_library ? ", from the Library" : "");
	startup_entered();   /* (one of ours is up: our side, until it closes on purpose) */
	secrets_move_all();  /* (cfg.h: keys off the USB storage, /var/local/cyberslate) */
	watchers_start_all(children, evdev_child, btd_active());
	setup_hooks(&st, 0);
	if (use_evdev) {
		ui_dark_direct_get = rb_dark_get;
		ui_dark_direct_set = rb_dark_set;
	}
	ui_on_frame = startup_note_frame;
	ui_on_input = startup_note_input;
	prog_start_push(&st);
	if (getenv("CYBERSLATE_LOCK")) {   /* (startup.c: a wake found our app gone; not passed on to our children) */
		unsetenv("CYBERSLATE_LOCK");
		if (lock_wanted()) push(&lock_screen), lock_woke(), logm("lock: started locked (a wake)");
	}
	logm("loaded %.0f ms after start", now_ms() - cyberslate_t0);
	if (shell_from_library) wait_for_library();
	if (!use_evdev) x_show();   /* (then the input process: X's Expose for the showing isn't a `wake`) */
	watchers_start_input(children, evdev_child);
	ui_loop();
	if (shell_live && shell_live->hung) logm("closed by the hang watch: not on purpose (Apps again at the wake)");
	else startup_leave();   /* (in Apps mode, Amazon's side until Apps opens again) */

	/* save: leave every screen, top first (the editor saves the note in its leave) */
	prog_closing();   /* (the CyberSlate: if Chat has an answer coming, Wi-Fi goes, its message back in the draft) */
	while (depth() > 1) pop();
	Screen *t = top();
	if (t && t->leave) t->leave();
	logm("%s exit %d", app, exit_code);
	prog_closed();    /* (the CyberSlate: a background download stopped, its .part kept: it goes on at the next open) */
	light_closing();  /* (light.c: a fade under way doesn't go on after us) */
	wifi_off_later();   /* (only if one of ours turned it on: wifi.c) */
	powerkey_take(0);   /* (the player gave it back as it closed; this is for any way out) */
	watchers_kill_all();
	ui_close();   /* the window goes with the X connection */
	if (shell_fifo[0]) unlink(shell_fifo);
	return exit_code;
}
