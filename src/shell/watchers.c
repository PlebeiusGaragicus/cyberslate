/*
 * watchers.c — pure-Linux daemon & input helper children feeding the UI FIFO (evdev touch/buttons,
 * cyberslate-powerd, cyberslate-netd, cyberslate-btd, Bluetooth keyboard).
 * (Phase 2 will fold these directly into ui_loop()'s non-blocking poll set.)
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "plat.h"
#include "shell_int.h"

static pid_t input_pid, power_pid, kbd_pid, radio_pid;
void (*prog_headphones)(int button);
void (*prog_told)(const char *what, int value);
void (*prog_sleeping)(void);
void (*prog_woke)(void);
void (*prog_resumed)(int secs);
int shell_wake_src = -1;

#define HANG_MS 5000
static void hang_watch(void) {
	unsigned b0 = shell_live->beat;
	for (int i = 0; i < HANG_MS / 250; i++) {
		usleep(250000);
		if (shell_live->beat != b0 || kill(shell_main_pid, 0) != 0) _exit(0);
	}
	logm("power 1: the app's loop hasn't turned for %d ms: stuck. Closing it", HANG_MS);
	shell_live->hung = 1;
	kill(shell_main_pid, SIGTERM);
	sleep(2);
	if (kill(shell_main_pid, 0) == 0) {
		logm("power 1: still there 2 s after SIGTERM: SIGKILL");
		kill(shell_main_pid, SIGKILL);
	}
	_exit(0);
}

static void child_setup(void) {
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != shell_main_pid) _exit(0);
	signal(SIGTERM, SIG_DFL), signal(SIGINT, SIG_DFL), signal(SIGHUP, SIG_DFL);
}

static void fifo_tell(const char *fmt, ...) {
	int out = open(shell_fifo, O_WRONLY | O_NONBLOCK);
	if (out < 0) return;
	char s[96];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	if (n > 0 && write(out, s, (size_t)n) < 0) {}
	close(out);
}

static void power_main(void) {
	child_setup();
	signal(SIGCHLD, SIG_IGN);
	for (;;) {
		if (getppid() != shell_main_pid) _exit(0);
		int sfd = powerd_active() ? powerd_subscribe_fd() : -1;
		if (sfd < 0) { sleep(1); continue; }
		char buf[1024];
		size_t len = 0;
		for (;;) {
			if (getppid() != shell_main_pid) { close(sfd); _exit(0); }
			fd_set rfds;
			FD_ZERO(&rfds);
			FD_SET(sfd, &rfds);
			struct timeval tv = {0, 500000};
			int sr = select(sfd + 1, &rfds, NULL, NULL, &tv);
			if (sr < 0) { if (errno == EINTR) continue; break; }
			if (sr == 0) continue;
			ssize_t n = read(sfd, buf + len, sizeof(buf) - 1 - len);
			if (n <= 0) break;
			len += (size_t)n;
			buf[len] = 0;
			char *start = buf, *nl;
			while ((nl = strchr(start, '\n')) != NULL) {
				*nl = 0;
				if (nl > start && nl[-1] == '\r') nl[-1] = 0;
				if (!strcmp(start, "event powerkey")) {
					fifo_tell("%ld powerkey 1 0 0 0\n", boot_cs());
				} else if (!strncmp(start, "event resumed ", 14)) {
					if (prog_resumed) fifo_tell("%ld resumed %d 0 0 0\n", boot_cs(), atoi(start + 14));
				} else if (!strncmp(start, "event readyToSuspend", 20)) {
					fifo_tell("%ld power 2 0 0 0\n", boot_cs());
				} else if (!strncmp(start, "event sleep", 11)) {
					fifo_tell("%ld power 1 0 0 0\n", boot_cs());
					if (shell_live && fork() == 0) hang_watch();
				} else if (!strncmp(start, "event wake", 10)) {
					int src = strstr(start, "cover") ? 6 : 1;
					if (prog_resumed) fifo_tell("%ld wakesrc %d 0 0 0\n", boot_cs(), src);
					fifo_tell("%ld power 0 0 0 0\n", boot_cs());
					fifo_tell("%ld wake\n", boot_cs());
				}
				start = nl + 1;
			}
			size_t rem = strlen(start);
			if (rem >= sizeof(buf) - 1) rem = 0;
			if (rem > 0) memmove(buf, start, rem);
			len = rem;
		}
		close(sfd);
		sleep(1);
	}
}

static int netd_event_code(const char *l) {
	if (!strncmp(l, "event radio ", 12)) return 100 + (atoi(l + 12) ? 1 : 0);
	if (!strncmp(l, "event signal ", 13)) return 200 + atoi(l + 13) % 100;
	if (!strncmp(l, "event state ", 12)) return 300 + wifi_cm_code(l + 12);
	return -1;
}
static int btd_event_code(const char *l) {
	if (!strncmp(l, "event state ", 12)) {
		const char *s = l + 12;
		if (!strncmp(s, "CONNECTED", 9)) return 402;
		if (!strncmp(s, "ON", 2)) return 401;
		if (!strncmp(s, "OFF", 3)) return 400;
	}
	return -1;
}
static void radio_tell(int k) {
	if (k < 0) return;
	fifo_tell("%ld radio %d 0 0 0\n", boot_cs(), k);
}
static void btd_dispatch_line(const char *l) {
	radio_tell(btd_event_code(l));
	if (!strncmp(l, "event slot ", 11) || !strncmp(l, "event headset ", 14) ||
	    !strncmp(l, "event state ", 12) || !strncmp(l, "event sco ", 10))
		fifo_tell("%ld headset 1 0 0 0\n", boot_cs());
	else if (!strncmp(l, "event button ", 13) && strstr(l, " voice"))
		fifo_tell("%ld headset 2 0 0 0\n", boot_cs());
	if (prog_headphones) {
		int sid = 0;
		char op[24] = "";
		if (sscanf(l, "event media %d %23s", &sid, op) == 2) {
			int code = !strcmp(op, "play") ? 0 : !strcmp(op, "pause") ? 1
				 : !strcmp(op, "stop") ? 2 : !strcmp(op, "next") ? 3
				 : !strcmp(op, "prev") ? 4 : -1;
			if (code >= 0) fifo_tell("%ld hpbutton %d 0 0 0\n", boot_cs(), code);
		}
	}
}
static void radio_main(void) {
	child_setup();
	int nfd = -1, bfd = -1;
	char nbuf[1024], bdbuf[1024];
	size_t nlen = 0, bdlen = 0;
	for (;;) {
		if (getppid() != shell_main_pid) break;
		if (nfd < 0 && netd_active()) nfd = netd_subscribe_fd();
		if (bfd < 0 && btd_active()) bfd = btd_subscribe_fd();
		if (nfd < 0 && bfd < 0) { sleep(1); continue; }
		fd_set rfds;
		FD_ZERO(&rfds);
		int maxfd = -1;
		if (nfd >= 0) { FD_SET(nfd, &rfds); if (nfd > maxfd) maxfd = nfd; }
		if (bfd >= 0) { FD_SET(bfd, &rfds); if (bfd > maxfd) maxfd = bfd; }
		struct timeval tv = {0, 500000};
		int sr = select(maxfd + 1, &rfds, NULL, NULL, &tv);
		if (sr < 0) { if (errno == EINTR) continue; break; }
		if (sr == 0) continue;
		if (nfd >= 0 && FD_ISSET(nfd, &rfds)) {
			ssize_t n = read(nfd, nbuf + nlen, sizeof(nbuf) - 1 - nlen);
			if (n <= 0) { close(nfd); nfd = -1; nlen = 0; }
			else {
				nlen += (size_t)n;
				nbuf[nlen] = 0;
				char *s = nbuf, *nl;
				while ((nl = strchr(s, '\n')) != NULL) {
					*nl = 0;
					if (nl > s && nl[-1] == '\r') nl[-1] = 0;
					radio_tell(netd_event_code(s));
					s = nl + 1;
				}
				size_t rem = strlen(s);
				if (rem >= sizeof(nbuf) - 1) rem = 0;
				if (rem > 0) memmove(nbuf, s, rem);
				nlen = rem;
			}
		}
		if (bfd >= 0 && FD_ISSET(bfd, &rfds)) {
			ssize_t n = read(bfd, bdbuf + bdlen, sizeof(bdbuf) - 1 - bdlen);
			if (n <= 0) { close(bfd); bfd = -1; bdlen = 0; }
			else {
				bdlen += (size_t)n;
				bdbuf[bdlen] = 0;
				char *s = bdbuf, *nl;
				while ((nl = strchr(s, '\n')) != NULL) {
					*nl = 0;
					if (nl > s && nl[-1] == '\r') nl[-1] = 0;
					btd_dispatch_line(s);
					s = nl + 1;
				}
				size_t rem = strlen(s);
				if (rem >= sizeof(bdbuf) - 1) rem = 0;
				if (rem > 0) memmove(bdbuf, s, rem);
				bdlen = rem;
			}
		}
	}
	if (nfd >= 0) close(nfd);
	if (bfd >= 0) close(bfd);
	_exit(0);
}

static int pk_held;
void powerkey_take(int on) {
	if (on == pk_held) return;
	pk_held = on;
	if (powerd_active()) {
		powerd_cmd(on ? "hold powerkey" : "unhold powerkey", NULL, 0);
		logm("power button: %s (cyberslate-powerd)", on ? "ours (prog_powerkey has its taps)" : "powerd's again");
	}
}
void powerkey_rehold(void) {
	if (pk_held && powerd_active()) powerd_cmd("hold powerkey", NULL, 0);
}

static void kbd_main(void) {
	child_setup();
	int out = open(shell_fifo, O_WRONLY);
	if (out < 0) _exit(1);
	hwkbd_run(out);
	_exit(0);
}
static void evdev_child_main(void) { evdev_input_main(shell_fifo, W, H, shell_main_pid); }

static pid_t start(void (*fn)(void)) {
	pid_t p = fork();
	if (p == 0) fn();
	return p;
}

void watchers_start_all(int children, int evdev_child) {
	if (children || (evdev_child && powerd_active())) power_pid = start(power_main);
	if (children || (evdev_child && (netd_active() || btd_active())))
		radio_pid = start(radio_main), wifi_events = 1, bt_events = 1;
	uhid_allow();
	hw_keyboard = hwkbd_present();
	if (children) kbd_pid = start(kbd_main);
}

void watchers_start_input(int evdev_child) {
	if (evdev_child) input_pid = start(evdev_child_main);
}

void watchers_tick(void) {
	if (input_pid > 0 && (waitpid(input_pid, NULL, WNOHANG) == input_pid || kill(input_pid, 0) != 0)) {
		logm("input process gone: closing");
		input_pid = 0;
		quit = 1;
	}
	if (power_pid > 0 && (waitpid(power_pid, NULL, WNOHANG) == power_pid || kill(power_pid, 0) != 0)) {
		logm("power watcher gone: restarting it");
		power_pid = start(power_main);
		powerkey_rehold();
	}
	if (radio_pid > 0 && kill(radio_pid, 0) != 0) {
		logm("radio watcher gone: restarting it");
		radio_pid = start(radio_main);
		wifi_ask_now(), bt_changed(-1);
	}
	if (kbd_pid > 0 && kill(kbd_pid, 0) != 0) {
		logm("keyboard reader gone: restarting it");
		kbd_pid = start(kbd_main);
	}
}

void watchers_kill_all(void) {
	if (input_pid > 0) kill(input_pid, SIGTERM);
	if (power_pid > 0) kill(power_pid, SIGTERM);
	if (kbd_pid > 0) kill(kbd_pid, SIGTERM);
	if (radio_pid > 0) kill(radio_pid, SIGTERM);
}
