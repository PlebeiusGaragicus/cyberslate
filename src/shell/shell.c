/*
 * shell.c — main process, direct /dev/fb0 display, event loop, and subcommand dispatch.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "abook.h"
#include "cfg.h"
#include "dict.h"
#include "editor.h"
#include "keyboard.h"
#include "plat.h"
#include "player_ui.h"
#include "pod.h"
#include "qrcodegen.h"
#include "reader/reader.h"
#include "cyberslate.h"
#include "shell_int.h"

int needs_net(const char *app) {
	const RApp *a = rapp(app);
	return a && a->net;
}
void qr_draw(const char *text, double cx, double y, double box) {
	qr_draw_ex(text, cx, y, box, 1, 10, 0, 0);
}
static void on_wifi_changed(void) {
	rapps_online();
	ed_mic_show();
	if (cyberslate_awake()) pyapp_online();
}
char self_exe[512];

void after_exit(const char *cmd) {
	logm("after exit: %s", cmd);
	run_bg(cmd);
	quit = 1;
}

pid_t shell_main_pid;

static char front_app[32];
static void front_check(void) {
	static char shown[32];
	Screen *t = top();
	if (!t || t->overlay) return;
	const char *a = prog_is_apps(t) ? "apps" : front_app;
	if (strcmp(a, shown)) snprintf(shown, sizeof(shown), "%s", a), front_set(a);
	static Screen *named;
	if (t != named) named = t, write_file(run_path("screen"), t->name ? t->name : "");
}
void cyberslate_front(const char *app) { snprintf(front_app, sizeof(front_app), "%s", app); }
const char *cyberslate_front_now(void) {
	Screen *t = top();
	return t && prog_is_apps(t) ? "apps" : front_app;
}

void ui_tick_hook(void) {
	int up = cyberslate_awake();
	if (up) {
		static unsigned hb_seq;
		startup_heartbeat(++hb_seq);
		wifi_icon_tick();
	}
	power_state_tick();
	if (up) {
		status_tick();
		front_check();
	}
	prog_tick();
	rapps_tick();
	watchers_tick();
}

static double uptime_s(void) {
	char b[64] = "";
	return read_file("/proc/uptime", b, sizeof(b)) > 0 ? atof(b) : 0;
}

void defenv(const char *k, const char *v) {
	if (!getenv(k) || !*getenv(k)) setenv(k, v, 1);
}

int sleep_state_ok(void) {
	char s[64] = "";
	shell_power_state(s, sizeof(s));
	return !strncmp(s, "screenSaver", 11) || !strncmp(s, "readyToSuspend", 14) || !strncmp(s, "suspended", 9);
}

int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

/* In-shell single-owner sleep screen render: draws directly into the live framebuffer without disturbing the
 * active Screen stack, flushes a crisp GC16 frame to the panel, saves run_path("last-sleep.png") for the wake
 * lock blur, and restores the backing canvas so the active app underneath stays intact. */
int shell_render_sleepscreen(const char *why) {
	if (!fb || W < 1 || H < 1) return -1;
	double t0 = now_ms();
	const char *mode = screensaver_mode();
	if (!strcmp(mode, "none")) {
		if (lock_showing() && exists(run_path("last-sleep.png"))) {
			logm("sleepscreen: none: lock showing (%s): keeping last sleep frame", why ? why : "sleep");
			return 0;
		}
		if (sleep_grab_fb(SLEEP_UNDER, fb, W, H, stride, fb_rotate) != 0)
			logm("sleepscreen: none: fb grab failed (%s)", why ? why : "sleep");
	}
	Screen *s = prog_sleep_screen(&mode);
	if (!s) return -1;

	size_t fsz = (size_t)stride * (size_t)H;
	size_t npix = (size_t)W * (size_t)H;
	unsigned char *was_fb = malloc(fsz);
	if (was_fb) memcpy(was_fb, fb, fsz);
	int was_rgb_on = fb_rgb_on;
	unsigned char *was_rgb = NULL, *was_tag = NULL, *was_luma = NULL;
	if (was_rgb_on && fb_rgb && fb_rgb_tag && fb_rgb_luma) {
		was_rgb = malloc(npix * 3u);
		was_tag = malloc(npix);
		was_luma = malloc(npix);
		if (was_rgb && was_tag && was_luma) {
			memcpy(was_rgb, fb_rgb, npix * 3u);
			memcpy(was_tag, fb_rgb_tag, npix);
			memcpy(was_luma, fb_rgb_luma, npix);
		} else {
			free(was_rgb), free(was_tag), free(was_luma);
			was_rgb = was_tag = was_luma = NULL;
		}
	}

	int was_hold = rb_hold_refresh;
	rb_hold_refresh = 0;
	sleep_form = 1;
	if (s->enter) s->enter();
	if (s->draw) s->draw();
	update_all(WF_GC16, 1);
	sleepscreen_save(fb, W, H, stride);
	if (s->leave) s->leave();
	sleep_form = 0;
	rb_hold_refresh = was_hold;

	if (was_fb) { memcpy(fb, was_fb, fsz); free(was_fb); }
	if (was_rgb && was_tag && was_luma && fb_rgb && fb_rgb_tag && fb_rgb_luma) {
		memcpy(fb_rgb, was_rgb, npix * 3u);
		memcpy(fb_rgb_tag, was_tag, npix);
		memcpy(fb_rgb_luma, was_luma, npix);
		fb_rgb_on = was_rgb_on;
	} else if (fb_rgb_tag) {
		memset(fb_rgb_tag, 0, npix);
		fb_rgb_on = 0;
	}
	free(was_rgb), free(was_tag), free(was_luma);
	logm("sleepscreen: %s drawn (%s, %.0f ms)", mode, why ? why : "sleep", now_ms() - t0);
	return 0;
}

static int sleepscreen_render(int argc, char **argv) {
	int force = 0;
	const char *mode = NULL, *png = NULL;
	for (int i = 2; i < argc; i++)
		if (!strcmp(argv[i], "--force")) force = 1;
		else if (!strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i], force = 1;
		else mode = argv[i];
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", env_or("CYBERSLATE_HOME", "/mnt/onboard/cyberslate"));
	char p[600];
	snprintf(p, sizeof(p), "%s/logs/sleep.txt", getenv("CYBERSLATE_HOME"));
	defenv("CYBERSLATE_LOG", p);
	setenv("CYBERSLATE_NO_INPUT", "1", 1);
	cs_home = getenv("CYBERSLATE_HOME");
	if (!force && !sleep_state_ok()) { logm("sleepscreen: awake: not drawn"); return 3; }
	ink_wait_estimated = 1;
	if (ui_init() < 0) return 1;
	Screen *s = prog_sleep_screen(&mode);
	if (!s) { ui_close(); return 4; }
	sleep_form = 1;
	push(s);
	size_t sz = (size_t)stride * H;
	unsigned char *was = malloc(sz);
	if (was) memcpy(was, fb, sz);
	ui_draw_now();
	if (png) {
		int ok = draw_write_png(png);
		if (was) memcpy(fb, was, sz);
		free(was), ui_close();
		logm("sleepscreen: %s captured to %s (%s)", mode, png, ok ? "saved" : "failed");
		return ok ? 0 : 1;
	}
	if ((!force && !sleep_state_ok()) || quit) {
		logm("sleepscreen: awake while drawing: not shown");
		if (was) memcpy(fb, was, sz);
		free(was), ui_close();
		return 3;
	}
	update_all(WF_GC16, 1);
	logm("sleepscreen: %s drawn", mode);
	free(was);
	unsigned char *frame = malloc(sz);
	if (frame) memcpy(frame, fb, sz);
	int w = W, h = H, st = stride;
	ui_close();
	if (frame && !force) sleepscreen_save(frame, w, h, st);
	free(frame);
	return 0;
}

static void setup_hooks(const Start *st, int shot) {
	prog_setup(st, shot);
	kb_jump_steps = 3;
	ink_wait_estimated = 1;
	kb_trail_pace = 1;
	kb_swipe_dist = 45;
	ssh_script = "/opt/cyberslate/kobo-ssh.sh";
	ssh_keys_file = "/.ssh/authorized_keys";
	static char kwake[600];
	snprintf(kwake, sizeof(kwake), "%s/config/ssh-on-wake", cs_home ? cs_home : "/mnt/onboard/cyberslate");
	ssh_wake_file = kwake;
	{
		static char nm[48];
		char raw[64] = "", nf[600];
		int k = 0;
		snprintf(nf, sizeof(nf), "%s/config/ssh-name", cs_home ? cs_home : "/mnt/onboard/cyberslate");
		FILE *f = fopen(nf, "r");
		if (!f) f = fopen("/etc/hostname", "r");
		if (f) { if (!fgets(raw, 41, f)) raw[0] = 0; fclose(f); }
		for (char *p = raw; *p; p++)
			if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-') nm[k++] = *p;
		snprintf(nm + k, sizeof(nm) - (size_t)k, "%s.local", k ? "" : "kobo");
		ssh_name = nm;
	}
	wifi_icon_setup();
	status_setup();
	prog_setup_late();
	panel_inverted = rb_panel_inverted;
	ui_dark_direct_get = rb_dark_get;
	ui_dark_direct_set = rb_dark_set;
	if (!shot && needs_net(st->app)) wifi_auto_on();
	wifi_changed = on_wifi_changed;
}

int (*prog_goto)(const char *name);
static int shot_main(int argc, char **argv) {
	Start st;
	char names[256];
	snprintf(names, sizeof(names), "%s", argc > 2 ? argv[2] : "");
	char *more = strchr(names, '+');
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
	setenv("CYBERSLATE_NO_INPUT", "1", 1);
	setenv("CYBERSLATE_SHOT", "1", 1);
	snprintf(front_app, sizeof(front_app), "%s", st.app);
	ink_wait_estimated = 1;
	if (ui_init() < 0) return 1;
	setup_hooks(&st, 1);
	size_t sz = (size_t)stride * H;
	unsigned char *was = malloc(sz);
	if (was) memcpy(was, fb, sz);
	double wait = argc > 4 ? atof(argv[4]) : 3000;
	prog_start_push(&st);
	ui_run_jobs(wait);
	char *save = NULL;
	for (char *n = more ? strtok_r(more, "+", &save) : NULL; n; n = strtok_r(NULL, "+", &save)) {
		Screen *in = prog_inner_screen(n);
		if (!in && prog_goto && prog_goto(n)) { ui_run_jobs(wait); continue; }
		if (!in) { fprintf(stderr, "cyberslate shot: no screen '%s'\n", n); ui_close(); return 2; }
		push(in);
		ui_run_jobs(wait);
	}
	ui_draw_now();
	if (st.light) status_open(), ui_draw_now();
	int ok = draw_write_png(argv[3]);
	if (was) memcpy(fb, was, sz);
	free(was);
	quit = 1;
	while (depth() > 1) pop();
	ui_close();
	return ok ? 0 : 1;
}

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
	setenv("CYBERSLATE_NO_INPUT", "1", 1);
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
	prog_init();
	const char *app = argc > 1 ? argv[1] : "";
	defenv("CYBERSLATE_DIR", prog_dir);
	if (!strchr(argv[0], '/') || !realpath(argv[0], self_exe))
		snprintf(self_exe, sizeof(self_exe), "%s/bin/%s", getenv("CYBERSLATE_DIR"), prog_exe);
	if (!strcmp(app, "shot")) return shot_main(argc, argv);
	if (!strcmp(app, "has")) {
		Start st;
		return argc > 2 && prog_start_parse(argv[2], &st) ? 0 : 1;
	}
	if (!strcmp(app, "dict-bench")) return dict_bench_main(argc, argv);
	if (!strcmp(app, "dict-eval")) return dict_eval_main(argc, argv);
	if (!strcmp(app, "sleepscreen")) return sleepscreen_render(argc, argv);
	if (!strcmp(app, "splash")) return splash_main(argc, argv);
	{
		int rc;
		if (prog_command(app, argc, argv, &rc)) return rc;
	}
	Start st;
	if (!prog_start_parse(app, &st)) {
		char ids[700];
		rapp_list(ids, sizeof(ids));
		fprintf(stderr, "usage: %s %s\n  | has APP | sleepscreen [MODE] [--force | --png FILE] | splash [TEXT] [--png FILE]"
				" | shot APP[+SCREEN…] OUT.png [WAIT_MS]%s\n", prog_exe, ids, prog_usage);
		return 2;
	}
	app = st.app;
	shell_main_pid = getpid();
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", "/mnt/onboard/cyberslate");
	char p[600];
	snprintf(p, sizeof(p), "%s/logs", getenv("CYBERSLATE_HOME"));
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/logs/%s.txt", getenv("CYBERSLATE_HOME"), app);
	defenv("CYBERSLATE_LOG", p);
	defenv("CYBERSLATE_UI_MODE", "pause");
#ifdef __linux__
	int live_hw = !getenv("CYBERSLATE_INPUT");
	int live_bus = !getenv("CYBERSLATE_INPUT");
#else
	int live_hw = 0;
	/* (the Mac: the touchscreen's own events and the daemons' own when a test asks for them, beside the input lines it
	 * may send too: a shot, what is on the screen, a front button) */
	int live_bus = !strcmp(env_or("CYBERSLATE_EVDEV", "0"), "1");
#endif
	if (!getenv("CYBERSLATE_INPUT")) setenv("CYBERSLATE_NO_INPUT", "1", 1);

	snprintf(front_app, sizeof(front_app), "%s", app);
	if (ui_init() < 0) return 1;
	startup_stay = 1;
	logm("%s start (pid %d, uptime %.2f s; ui in %.0f ms)", app, (int)shell_main_pid, uptime_s(), now_ms() - cyberslate_t0);
	startup_entered();
	secrets_move_all();
	watchers_start_all(live_hw, live_bus);
	setup_hooks(&st, 0);
	ui_on_frame = startup_note_frame;
	ui_on_input = startup_note_input;
	prog_start_push(&st);
	/* The lock is asked at the wake from a sleep, and a shell started since (after a crash, by a deploy) asks it still:
	 * the slate sleeps now (the daemon's word: asleep to this shell too, the lock armed for the wake), or the shell
	 * before this one went under its lock (run/lock-shown) or while the slate slept (run/asleep, which a wake takes
	 * away), or it is started locked by a wake (CYBERSLATE_LOCK). */
	int by_wake = getenv("CYBERSLATE_LOCK") != NULL, left_locked = lock_left_shown(), left_asleep = exists(run_path("asleep"));
	unsetenv("CYBERSLATE_LOCK");
	if (sleep_state_ok()) {
		logm("power: the slate sleeps as the shell starts");
		on_power("power", 1);
	} else if (by_wake || left_locked || left_asleep) {
		unlink(run_path("asleep"));
		if (lock_wanted())
			push(&lock_screen), lock_woke(),
				logm("lock: started locked (%s)", by_wake ? "a wake" : left_locked ? "the shell before went under its lock" : "the shell before went while the slate slept");
	}
	logm("loaded %.0f ms after start", now_ms() - cyberslate_t0);
	standby_init();
	display_conf_apply();
	watchers_start_input(live_bus);
	ui_loop();
	startup_leave();

	prog_closing();
	while (depth() > 1) pop();
	Screen *t = top();
	if (t && t->leave) t->leave();
	logm("%s exit %d", app, exit_code);
	prog_closed();
	wifi_off_later();
	watchers_kill_all();
	ui_close();
	return exit_code;
}
