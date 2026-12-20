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

Live *shell_live;
pid_t shell_main_pid;
char shell_fifo[300];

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
	if (shell_live) shell_live->beat++;
	int up = cyberslate_awake();
	if (up) {
		static unsigned hb_seq;
		startup_heartbeat(shell_live ? shell_live->beat : ++hb_seq);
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
	shell_live = mmap(NULL, sizeof(*shell_live), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (shell_live == MAP_FAILED) shell_live = NULL;
	defenv("CYBERSLATE_DIR", prog_dir);
	defenv("CYBERSLATE_HOME", "/mnt/onboard/cyberslate");
	char p[600];
	snprintf(p, sizeof(p), "%s/logs", getenv("CYBERSLATE_HOME"));
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/logs/%s.txt", getenv("CYBERSLATE_HOME"), app);
	defenv("CYBERSLATE_LOG", p);
	defenv("CYBERSLATE_UI_MODE", "pause");
#ifdef __linux__
	int children = 1;
	int evdev_child = 1;
#else
	int children = 0;
	int evdev_child = !strcmp(env_or("CYBERSLATE_EVDEV", "0"), "1") && !getenv("CYBERSLATE_INPUT");
	if (!getenv("CYBERSLATE_INPUT") && !evdev_child) setenv("CYBERSLATE_NO_INPUT", "1", 1);
#endif
	if (children || evdev_child) {
		snprintf(shell_fifo, sizeof(shell_fifo), "%s/input.%d", cs_run_dir(), (int)shell_main_pid);
		unlink(shell_fifo);
		if (mkfifo(shell_fifo, 0600) != 0) { perror("mkfifo"); return 1; }
		setenv("CYBERSLATE_INPUT", shell_fifo, 1);
	}

	snprintf(front_app, sizeof(front_app), "%s", app);
	if (ui_init() < 0) { if (shell_fifo[0]) unlink(shell_fifo); return 1; }
	startup_stay = 1;
	logm("%s start (pid %d, uptime %.2f s; ui in %.0f ms)", app, (int)shell_main_pid, uptime_s(), now_ms() - cyberslate_t0);
	startup_entered();
	secrets_move_all();
	watchers_start_all(children, evdev_child);
	setup_hooks(&st, 0);
	ui_on_frame = startup_note_frame;
	ui_on_input = startup_note_input;
	prog_start_push(&st);
	if (getenv("CYBERSLATE_LOCK")) {
		unsetenv("CYBERSLATE_LOCK");
		if (lock_wanted()) push(&lock_screen), lock_woke(), logm("lock: started locked (a wake)");
	}
	logm("loaded %.0f ms after start", now_ms() - cyberslate_t0);
	watchers_start_input(evdev_child);
	ui_loop();
	if (shell_live && shell_live->hung) logm("closed by the hang watch");
	else startup_leave();

	prog_closing();
	while (depth() > 1) pop();
	Screen *t = top();
	if (t && t->leave) t->leave();
	logm("%s exit %d", app, exit_code);
	prog_closed();
	light_closing();
	wifi_off_later();
	powerkey_take(0);
	watchers_kill_all();
	ui_close();
	if (shell_fifo[0]) unlink(shell_fifo);
	return exit_code;
}
