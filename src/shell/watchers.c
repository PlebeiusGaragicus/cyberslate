/*
 * watchers.c — Direct in-process non-blocking event bus polled inside ui_loop() (zero forked watcher children,
 * zero shared input FIFO on Kobo).
 *
 * Watches:
 *   - cyberslate-powerd UNIX subscriber socket (standby, awake, sleep_prepare, sleep, wake, readyToSuspend, powerkey,
 *     powerhold, powerup, resumed, charger)
 *   - cyberslate-netd UNIX subscriber socket (radio, signal, state, auth_fail)
 *   - cyberslate-btd UNIX subscriber socket (state, slot, headset, sco, button, media AVRCP)
 *   - Direct evdev touchscreen (evdev_input.c)
 *   - Direct gpio-keys page buttons + KX122 tilt & Bluetooth keyboard (hwkbd.c)
 *
 * Every system event dispatches directly into on_power() / ui_inject_*() — bypassing tap_reset() touch filtering
 * completely and reconnecting automatically if a daemon restarts.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "btstate.h"
#include "nightshift.h"
#include "shell_int.h"

void (*prog_headphones)(int button);
void (*prog_told)(const char *what, int value);
void (*prog_sleeping)(void);
void (*prog_woke)(void);
void (*prog_resumed)(int secs);
int shell_wake_src = -1;

typedef struct {
	int fd;
	char buf[2048];
	size_t len;
} LineSock;

static LineSock g_pd = {.fd = -1}, g_nd = {.fd = -1}, g_bd = {.fd = -1};
static int g_live_hw, g_live_bus, g_touch_active;
static double g_hotplug_at;

/* ---- powerd event dispatch -------------------------------------------------------------------------------------- */
static void powerd_line(const char *l) {
	if (!strcmp(l, "event powerhold")) {
		if (ui_on_input) ui_on_input();
		power_held();
	} else if (!strcmp(l, "event powerup")) {
		power_released();
	} else if (!strcmp(l, "event powerkey")) {
		if (ui_on_input) ui_on_input();
		on_power("powerkey", 1);
	} else if (!strncmp(l, "event standby", 13) && (l[13] == 0 || l[13] == ' ')) {
		standby_began(l[13] ? l + 14 : "");
	} else if (!strncmp(l, "event awake", 11) && (l[11] == 0 || l[11] == ' ')) {
		standby_ended(l[11] ? l + 12 : "");
	} else if (!strncmp(l, "event resumed ", 14)) {
		on_power("resumed", atoi(l + 14));
	} else if (!strncmp(l, "event readyToSuspend", 20)) {
		on_power("power", 2);
	} else if (!strncmp(l, "event sleep_prepare", 19)) {
		on_power("sleep_prepare", 1);
	} else if (!strncmp(l, "event rtc_wake", 14)) {
		on_power("rtc_wake", 1);
	} else if (!strncmp(l, "event charger_wake", 18)) {
		on_power("charger_wake", 1);
	} else if (!strncmp(l, "event charger ", 14)) {
		awake_charger(atoi(l + 14) != 0);   /* (plugged in or pulled out: awake.c's hold, and Wi-Fi's join from it) */
	} else if (!strncmp(l, "event sleep", 11)) {
		on_power("power", 1);
	} else if (!strcmp(l, "event poweroff")) {
		power_going_show(1);
	} else if (!strcmp(l, "event reboot")) {
		power_going_show(0);
	} else if (!strncmp(l, "event wake", 10)) {
		int src = strstr(l, "cover") ? 6 : 1;
		on_power("wakesrc", src);
		on_power("power", 0);
		ui_inject_wake();
	}
}

/* ---- netd event dispatch ---------------------------------------------------------------------------------------- */
static int netd_event_code(const char *l) {
	if (!strncmp(l, "event radio ", 12)) return 100 + (atoi(l + 12) ? 1 : 0);
	if (!strncmp(l, "event signal ", 13)) return 200 + atoi(l + 13) % 100;
	if (!strncmp(l, "event state ", 12)) return 300 + wifi_cm_code(l + 12);
	return -1;
}

static void netd_line(const char *l) {
	if (!strncmp(l, "event gaveup", 12)) { wifi_gave_up(); return; }
	if (!strncmp(l, "event auth_fail", 15)) {
		const char *why = l[15] == ' ' ? l + 16 : "";
		wifi_auth_failed(why);
		return;
	}
	int k = netd_event_code(l);
	if (k >= 0) on_power("radio", k);
}

/* ---- btd event dispatch ----------------------------------------------------------------------------------------- */
static void btd_line(const char *l) {
	if (!strncmp(l, "event state ", 12)) {
		const char *s = l + 12;
		int code = !strncmp(s, "CONNECTED", 9) ? 402 : !strncmp(s, "ON", 2) ? 401 : !strncmp(s, "OFF", 3) ? 400 : -1;
		if (code >= 0) on_power("radio", code);
	}
	if (!strncmp(l, "event slot ", 11) || !strncmp(l, "event headset ", 14) ||
	    !strncmp(l, "event state ", 12) || !strncmp(l, "event sco ", 10))
		on_power("headset", 1);
	else if (!strncmp(l, "event button ", 13) && strstr(l, " voice"))
		on_power("headset", 2);
	if (prog_headphones) {
		int sid = 0;
		char op[24] = "";
		if (sscanf(l, "event media %d %23s", &sid, op) == 2) {
			int code = !strcmp(op, "play") ? 0 : !strcmp(op, "pause") ? 1
				 : !strcmp(op, "stop") ? 2 : !strcmp(op, "next") ? 3
				 : !strcmp(op, "prev") ? 4 : -1;
			if (code >= 0) on_power("hpbutton", code);
		}
	}
}

/* ---- Non-blocking line socket pump ------------------------------------------------------------------------------ */
static void sock_close(LineSock *ls) {
	if (ls->fd < 0) return;
	ui_poll_unwatch(ls->fd);
	close(ls->fd);
	ls->fd = -1;
	ls->len = 0;
	if (ls == &g_pd) awake_charger(-1);   /* (the power daemon gone: its word on the charger with it) */
}

static void sock_read(LineSock *ls, void (*handle)(const char *)) {
	for (;;) {
		if (ls->fd < 0) return;
		ssize_t n = read(ls->fd, ls->buf + ls->len, sizeof(ls->buf) - 1 - ls->len);
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN) return;
			sock_close(ls);
			return;
		}
		if (n == 0) {
			sock_close(ls);
			return;
		}
		ls->len += (size_t)n;
		ls->buf[ls->len] = 0;
		char *start = ls->buf, *nl;
		while ((nl = strchr(start, '\n')) != NULL) {
			*nl = 0;
			if (nl > start && nl[-1] == '\r') nl[-1] = 0;
			if (*start) handle(start);
			start = nl + 1;
			if (quit) return;
		}
		size_t rem = strlen(start);
		if (rem >= sizeof(ls->buf) - 1) rem = 0;
		if (rem > 0) memmove(ls->buf, start, rem);
		ls->len = rem;
	}
}

static void on_powerd_fd(int fd, void *ud) { (void)fd; (void)ud; sock_read(&g_pd, powerd_line); }
static void on_netd_fd(int fd, void *ud) { (void)fd; (void)ud; sock_read(&g_nd, netd_line); }
static void on_btd_fd(int fd, void *ud) { (void)fd; (void)ud; sock_read(&g_bd, btd_line); }

static void connect_daemons(int reconnect) {
	if (g_pd.fd < 0 && powerd_active()) {
		int fd = powerd_subscribe_shell_fd();
		if (fd >= 0) {
			fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
			fcntl(fd, F_SETFD, FD_CLOEXEC);
			g_pd.fd = fd;
			g_pd.len = 0;
			ui_poll_watch(fd, on_powerd_fd, NULL);
			awake_charger(powerd_charger());   /* (asked once its events are coming: a change after this is one of them) */
			if (reconnect) {   /* (it started again and knows nothing it was told: said anew; its state is taken) */
				logm("power daemon: back: told again what the shell says to it");
				light_said_again(), nightshift_tick_now(), power_daemon_back();
			}
		}
	}
	if (g_nd.fd < 0 && netd_active()) {
		int fd = netd_subscribe_fd();
		if (fd >= 0) {
			fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
			fcntl(fd, F_SETFD, FD_CLOEXEC);
			g_nd.fd = fd;
			g_nd.len = 0;
			wifi_events = 1;
			ui_poll_watch(fd, on_netd_fd, NULL);
			if (reconnect) wifi_ask_now();
		}
	}
	if (g_bd.fd < 0 && btd_active()) {
		int fd = btd_subscribe_fd();
		if (fd >= 0) {
			fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
			fcntl(fd, F_SETFD, FD_CLOEXEC);
			g_bd.fd = fd;
			g_bd.len = 0;
			bt_events = 1;
			ui_poll_watch(fd, on_btd_fd, NULL);
			if (reconnect) bt_changed(-1);
		}
	}
}

/* ---- Direct evdev touch & hwkbd callbacks ----------------------------------------------------------------------- */
static void on_touch_fd(int fd, void *ud) {
	(void)fd;
	(void)ud;
	if (evdev_touch_step() < 0) {
		int was_chr = evdev_touch_is_chr();
		int eof_exit = evdev_touch_is_eof_exit();
		ui_poll_unwatch(evdev_touch_fd());
		evdev_touch_close();
		if (eof_exit || !was_chr) {
			logm("evdev: input ended: closing");
			quit = 1;
		}
	}
}

static void on_pk_fd(int fd, void *ud) {
	(void)fd;
	(void)ud;
	hwkbd_ctx_step_pk();
}

static void on_kbd_fd(int fd, void *ud) {
	(void)ud;
	if (hwkbd_ctx_step_kbd() < 0) ui_poll_unwatch(fd);
}

/* ---- Lifecycle -------------------------------------------------------------------------------------------------- */
void watchers_start_all(int live_hw, int live_bus) {
	g_live_hw = live_hw;
	g_live_bus = live_bus;
	if (g_live_bus) connect_daemons(0);
	uhid_allow();
	hw_keyboard = hwkbd_present();
	if (g_live_hw) {
		hwkbd_ctx_open();
		if (hwkbd_ctx_pk_fd() >= 0) ui_poll_watch(hwkbd_ctx_pk_fd(), on_pk_fd, NULL);
		if (hwkbd_ctx_kbd_fd() >= 0) ui_poll_watch(hwkbd_ctx_kbd_fd(), on_kbd_fd, NULL);
		g_hotplug_at = now_ms();
	}
}

void watchers_start_input(int live_bus) {
	if (!live_bus) return;
	g_touch_active = 1;
	int fd = evdev_touch_open(W, H);
	if (fd >= 0) ui_poll_watch(fd, on_touch_fd, NULL);
}

void watchers_tick(void) {
	if (g_live_bus) connect_daemons(1);
	if (g_touch_active && evdev_touch_fd() >= 0 && !evdev_touch_is_chr()) on_touch_fd(evdev_touch_fd(), NULL);
	if (g_touch_active && evdev_touch_fd() < 0 && !quit) {
		int fd = evdev_touch_open(W, H);
		if (fd >= 0) ui_poll_watch(fd, on_touch_fd, NULL);
	}
	if (g_live_hw && hwkbd_ctx_kbd_fd() < 0 && now_ms() - g_hotplug_at >= 2000.0) {
		g_hotplug_at = now_ms();
		int fd = hwkbd_ctx_poll_hotplug();
		if (fd >= 0) ui_poll_watch(fd, on_kbd_fd, NULL);
	}
}

void watchers_kill_all(void) {
	sock_close(&g_pd);
	sock_close(&g_nd);
	sock_close(&g_bd);
	if (evdev_touch_fd() >= 0) ui_poll_unwatch(evdev_touch_fd());
	evdev_touch_close();
	if (hwkbd_ctx_pk_fd() >= 0) ui_poll_unwatch(hwkbd_ctx_pk_fd());
	if (hwkbd_ctx_kbd_fd() >= 0) ui_poll_unwatch(hwkbd_ctx_kbd_fd());
	hwkbd_ctx_close();
}
