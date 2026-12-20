/*
 * watchers.c — helper child processes feeding the UI FIFO (X11/evdev input, powerd,
 * radio/netd/btd, AVRCP headphone buttons, power-button capture, Bluetooth keyboard).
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
#include "x11.h"
#include "shell_int.h"
#ifdef __linux__
#include <linux/input.h>   /* (after ui.h: its EV_KEY macro would break ui.h's enum) */
#endif

static pid_t input_pid, power_pid, kbd_pid, radio_pid, hp_pid, extra_pid;
static double hp_t0;   /* when the headphones' button watcher last started */
void (*prog_headphones)(int button);   /* (shell.h) */
void (*prog_watch_main)(void (*tell)(const char *what, int value));   /* (shell.h) */
void (*prog_told)(const char *what, int value);
void (*prog_sleeping)(void);           /* (shell.h) */
void (*prog_woke)(void);               /* (shell.h) */
void (*prog_resumed)(int secs);        /* (shell.h) */
int shell_wake_src = -1;               /* (shell.h) */
#define COVERED_MS 2000   /* our window covered entirely this long by another: we close (input_main) */
#define COVERED_WAKE_MS 5000   /* ... and after a wake (Apps mode), still covered this long once powerd is active: we close */

/* Recovery from a stuck app in Apps mode: because Apps mode keeps the process alive through sleep and the gesture
 * watcher ignores swipes over our window, a blocked event loop (which ui.c's 30 s CPU timer does not catch) would
 * otherwise hold the screen. The loop increments shell_live->beat in shared memory every tick; on goingToScreenSaver,
 * hang_watch checks whether it advances within HANG_MS and terminates the process (SIGTERM, then SIGKILL after 2 s)
 * if not. Setting shell_live->hung skips startup_leave so the next wake reopens Apps (power button twice recovers a freeze). */
#define HANG_MS 5000
static void hang_watch(void) {   /* (a child of the power watcher, one per goingToScreenSaver) */
	unsigned b0 = shell_live->beat;
	for (int i = 0; i < HANG_MS / 250; i++) {
		usleep(250000);
		if (shell_live->beat != b0 || kill(shell_main_pid, 0) != 0) _exit(0);
	}
	logm("power 1: the app's loop hasn't turned for %d ms: stuck. Closing it (the wake opens Apps again)", HANG_MS);
	shell_live->hung = 1;
	kill(shell_main_pid, SIGTERM);
	sleep(2);
	if (kill(shell_main_pid, 0) == 0) {
		logm("power 1: still there 2 s after SIGTERM: SIGKILL");
		kill(shell_main_pid, SIGKILL);
	}
	_exit(0);
}

static void child_setup(void) {   /* die with the app */
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != shell_main_pid) _exit(0);
	signal(SIGTERM, SIG_DFL), signal(SIGINT, SIG_DFL), signal(SIGHUP, SIG_DFL);
}

/* (Apps mode) still asleep as far as is known: powerd's state is anything other than "active", or unreadable. While
 * powerd enters suspend/hibernation it stops answering lipc-get-prop; treat unreadable as still asleep up to
 * UNKNOWN_MAX consecutive checks (~2 min) so the app does not close itself while sleeping, then treat as awake. */
#define UNKNOWN_MAX 24
#define NO_WAKE_MAX 12
static int asleep_still(const char **st_out) {
	static char st[32];
	static int unknown;
	if (!startup_on()) return 0;
	if (shell_power_state(st, sizeof(st)) != 0) {
		snprintf(st, sizeof(st), "not read");
		*st_out = st;
		return ++unknown <= UNKNOWN_MAX;
	}
	unknown = 0, *st_out = st;
	return strcmp(st, "active") != 0;
}

static void input_main(void) {
	child_setup();
	XConn c;
	int out = open(shell_fifo, O_WRONLY);
	uint32_t mask = XM_BUTTON_PRESS | XM_BUTTON_RELEASE | XM_POINTER_MOTION | (x_direct ? XM_EXPOSURE : 0) | XM_VISIBILITY;
	if (out < 0 || x_open(&c) < 0 || x_select_input(&c, xwin, mask) < 0) _exit(1);
	int down = 0, reshown = 0, reshown_wake = 0, r, vis = -1, stayed = 0;   /* (stayed: 1 asleep, 2 awake and timing COVERED_WAKE_MS) */
	double t_shown = now_ms(), covered_at = 0, stay_at = 0;   /* (stay_at: when the sleep's staying began, seconds) */
	int no_wake = 0;
	uint8_t ev[32];
	/* Full coverage by another window (e.g. Amazon's reader launched over us) for COVERED_MS: drawing directly to
	 * /dev/fb0 would paint over Amazon's UI, so emit `cover 1` to save and exit (dialogs and Quick Settings only
	 * partially cover the window).
	 * During sleep in Apps mode, the sleep screen covers us completely: stay alive, polling powerd every
	 * COVERED_WAKE_MS until awake (and `power 0` is heard). Once awake, if X still hasn't uncovered our window after
	 * COVERED_WAKE_MS, emit `cover 1` so we never keep drawing invisibly underneath Amazon's UI. Also forward every
	 * visibility change (`vis N`: 0 visible, 1 partial, 2 full) so the lock screen neither draws nor sleeps while
	 * fully covered. */
	while ((r = x_next_event(&c, ev, covered_at > 0 ? 250 : -1)) >= 0) {
		if (covered_at > 0 && now_ms() - covered_at >= (stayed ? COVERED_WAKE_MS : COVERED_MS)) {
			char s[64];
			int n = snprintf(s, sizeof(s), "%ld cover 1 0 0 0\n", boot_cs());
			const char *st = "";
			if (asleep_still(&st)) {
				if (stayed != 1) logm("covered while %s: staying (Start up: Apps)", st), stay_at = now_ms() / 1000, no_wake = 0;
				stayed = 1, covered_at = now_ms();   /* (looked at again in COVERED_WAKE_MS) */
				continue;
			}
			if (stayed == 1) {   /* (awake now: X has COVERED_WAKE_MS from here to give our window back) */
				/* ... once the wake was heard too (`power 0` since the sleep: WOKE_MARK), not on powerd's word alone;
				 * NO_WAKE_MAX looks (~1 min) "active" with none: taken as awake */
				char wb[32] = "";
				if ((read_file(WOKE_MARK, wb, sizeof(wb)) <= 0 || atof(wb) < stay_at - 1) && ++no_wake <= NO_WAKE_MAX) {
					if (no_wake == 1) logm("covered, powerd %s but no wake heard: staying", st);
					covered_at = now_ms();
					continue;
				}
				stayed = 2, covered_at = now_ms();
				continue;
			}
			if (stayed) logm("still covered %d ms after the wake: closing (X didn't give our window back)", COVERED_WAKE_MS);
			else logm("covered by another window for %d ms: closing", COVERED_MS);
			if (write(out, s, (size_t)n) < 0) _exit(1);
			covered_at = 0, stayed = 0;
		}
		if (r == 0) continue;   /* (the timeout: covered_at's check) */
		int code = ev[0] & 0x7f;
		if (code == XE_VISIBILITY) {
			/* (from a Library item) covered entirely just after showing: show it again */
			if (shell_from_library && ev[8] == 2 && reshown < 2 && now_ms() - t_shown < 4000) {
				reshown++;
				logm("covered %.0f ms after showing: shown again", now_ms() - t_shown);
				x_unmap(&c, xwin), x_map(&c, xwin), x_sync(&c);
				continue;
			}
			if (ev[8] == 2 && covered_at <= 0) {
				covered_at = now_ms();
				/* Check sleep state immediately on full coverage rather than waiting COVERED_MS: a sleep and
				 * quick wake within 2 s would otherwise look "active" at COVERED_MS and close the app. */
				char wb[32] = "";
				const char *st = "";
				if (asleep_still(&st)) {
					logm("covered while %s: staying (Start up: Apps)", st);
					stayed = 1, stay_at = now_ms() / 1000, no_wake = 0;
				} else if (startup_on() && read_file(WOKE_MARK, wb, sizeof(wb)) > 0 && now_ms() / 1000 - atof(wb) < LATE_SS_S
					   && reshown_wake < 2) {
					/* Amazon's sleep screen window can arrive late over ours right after a quick wake;
					 * re-map ours instead of closing. */
					reshown_wake++;
					logm("covered %.1f s after a wake: Amazon's sleep screen, late: ours shown again", now_ms() / 1000 - atof(wb));
					x_unmap(&c, xwin), x_map(&c, xwin), x_sync(&c);
					stayed = 2;   /* (X has COVERED_WAKE_MS to give it back) */
				}
			}
			else if (ev[8] != 2) covered_at = 0, stayed = 0, reshown_wake = 0;
			if (ev[8] != vis) {   /* (to the app: the lock) */
				vis = ev[8];
				char s[48];
				int n = snprintf(s, sizeof(s), "%ld vis %d 0 0 0\n", boot_cs(), vis);
				if (write(out, s, (size_t)n) < 0) _exit(1);
			}
			continue;
		}
		if (code == XE_ERROR) {   /* (BadAccess here = another client owns the button presses) */
			char s[64];
			int n = snprintf(s, sizeof(s), "%ld xerror %u %u 0 0\n", boot_cs(), ev[1], ev[10]);
			if (write(out, s, (size_t)n) < 0) _exit(1);
			continue;
		}
		if (code == XE_EXPOSE) {   /* X never draws our window: redraw what it uncovered (once per burst) */
			if (x_g16(ev + 16)) continue;
			char s[40];
			int n = snprintf(s, sizeof(s), "%ld wake\n", boot_cs());
			if (write(out, s, (size_t)n) < 0) _exit(1);
			continue;
		}
		if (code != XE_BUTTON_PRESS && code != XE_BUTTON_RELEASE && code != XE_MOTION) continue;
		if (code != XE_MOTION && ev[1] != 1) continue;   /* X's gesture buttons (3–6 = swipes) */
		if (code == XE_MOTION && !down) continue;
		const char *what = code == XE_BUTTON_PRESS ? "down" : code == XE_BUTTON_RELEASE ? "up" : "move";
		if (code == XE_BUTTON_PRESS) down = 1;
		if (code == XE_BUTTON_RELEASE) {
			if (!down) continue;
			down = 0;
		}
		int x = (int16_t)x_g16(ev + 24), y = (int16_t)x_g16(ev + 26);
		char s[96];   /* (the last field, X's own time of the event in ms, is for the touch recorder: ui.c doesn't parse it) */
		int n = snprintf(s, sizeof(s), "%ld %s %d %d %d %d %u\n", boot_cs(), what, x, y, x, y, x_g32(ev + 4));
		if (write(out, s, (size_t)n) < 0) _exit(1);
	}
	_exit(0);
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
static void power_main_sock(int sfd) {
	signal(SIGCHLD, SIG_IGN);
	char buf[1024];
	size_t len = 0;
	for (;;) {
		if (getppid() != shell_main_pid) break;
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
			int stay = startup_on();
			if (!strcmp(start, "event powerkey")) {
				fifo_tell("%ld powerkey 1 0 0 0\n", boot_cs());
			} else if (!strncmp(start, "event resumed ", 14)) {
				if (stay && prog_resumed) fifo_tell("%ld resumed %d 0 0 0\n", boot_cs(), atoi(start + 14));
			} else if (!strncmp(start, "event readyToSuspend", 20)) {
				if (stay) fifo_tell("%ld power 2 0 0 0\n", boot_cs());
			} else if (!strncmp(start, "event sleep", 11)) {
				fifo_tell("%ld power 1 0 0 0\n", boot_cs());
				if (stay) {
					if (shell_live && fork() == 0) hang_watch();
				} else {
					sleep(3);
					if (kill(shell_main_pid, 0) == 0) kill(shell_main_pid, SIGTERM);
					sleep(2);
					if (kill(shell_main_pid, 0) == 0) kill(shell_main_pid, SIGKILL);
					close(sfd);
					_exit(0);
				}
			} else if (!strncmp(start, "event wake", 10)) {
				if (stay) {
					int src = strstr(start, "cover") ? 6 : 1;
					if (prog_resumed) fifo_tell("%ld wakesrc %d 0 0 0\n", boot_cs(), src);
					fifo_tell("%ld power 0 0 0 0\n", boot_cs());
					fifo_tell("%ld wake\n", boot_cs());   /* (X11-free redraw on wake) */
				}
			}
			start = nl + 1;
		}
		size_t rem = strlen(start);
		if (rem >= sizeof(buf) - 1) rem = 0;
		if (rem > 0) memmove(buf, start, rem);
		len = rem;
	}
	close(sfd);
	_exit(0);
}
static void power_main(void) {
	child_setup();
	if (powerd_active()) {   /* (cyberslate-powerd's socket is there: its events or none, never Amazon's) */
		int sfd = powerd_subscribe_fd();
		if (sfd >= 0) power_main_sock(sfd);
		sleep(1);   /* (it is being started again: the loop starts this watcher again and it asks once more) */
		_exit(0);
	}
	int p[2];
	if (pipe(p) < 0) _exit(1);
	pid_t me = getpid(), w = fork();
	if (w == 0) {
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		if (getppid() != me) _exit(0);
		dup2(p[1], 1);
		close(p[0]), close(p[1]);
		/* (subscribe to wakeupFromSuspend only when the program defines prog_resumed) */
		execlp("lipc-wait-event", "lipc-wait-event", "-m", "com.lab126.powerd",
		       prog_resumed ? "goingToScreenSaver,outOfScreenSaver,readyToSuspend,wakeupFromSuspend"
				    : "goingToScreenSaver,outOfScreenSaver,readyToSuspend", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	signal(SIGCHLD, SIG_IGN);   /* (hang_watch's children: no zombies; after the fork above, so lipc-wait-event doesn't inherit it) */
	FILE *in = fdopen(p[0], "r");
	char line[256];
	while (in && fgets(line, sizeof(line), in)) {
		/* Start up › Apps (startup.c; the file, not startup_stay: this child's copy wouldn't see a change): told, not
		 * closed, the wake too (`power 0`: Wi-Fi and Bluetooth as they were), and the suspend's countdown (`power 2`) */
		int stay = startup_on(), going = strstr(line, "goingToScreenSaver") != NULL, ready = strstr(line, "readyToSuspend") != NULL;
		/* Log wake reason (Apps mode only; nothing acts on `resumed`): `resumed N` from wakeupFromSuspend N (seconds
		 * suspended, for both button wakes and alarm wakes under the sleep screen), and `wakesrc N` before `power 0`
		 * from outOfScreenSaver (on Basic: 1 = power button, 6 = cover opened). */
		int arg = -1, resumed = !strncmp(line, "wakeupFromSuspend", 17), woke = !strncmp(line, "outOfScreenSaver", 16);
		if (stay && prog_resumed && (resumed || woke) && sscanf(line, "%*s %d", &arg) == 1 && arg >= 0) {
			int o = open(shell_fifo, O_WRONLY | O_NONBLOCK);
			if (o >= 0) {
				char s[64];
				int n = snprintf(s, sizeof(s), "%ld %s %d 0 0 0\n", boot_cs(), resumed ? "resumed" : "wakesrc", arg);
				if (write(o, s, (size_t)n) < 0) {}
				close(o);
			}
		}
		if (!going && !(stay && (ready || strstr(line, "outOfScreenSaver")))) continue;
		if (ready) going = 2;   /* (`power 2`: the suspend's countdown, Apps mode only: the radios' deferred off) */
		int out = open(shell_fifo, O_WRONLY | O_NONBLOCK);
		if (out >= 0) {
			char s[64];
			int n = snprintf(s, sizeof(s), "%ld power %d 0 0 0\n", boot_cs(), going);
			if (write(out, s, (size_t)n) < 0) logm("power watcher: `power %d` not written (%s)", going, strerror(errno));
			close(out);
		} else logm("power watcher: `power %d` not passed on: the shell_fifo didn't open (%s)", going, strerror(errno));
		if (stay) {
			if (going == 1 && shell_live && fork() == 0) hang_watch();   /* (staying: unless its loop is stuck) */
			continue;
		}
		sleep(3);
		if (kill(shell_main_pid, 0) == 0) kill(shell_main_pid, SIGTERM);
		sleep(2);
		if (kill(shell_main_pid, 0) == 0) kill(shell_main_pid, SIGKILL);
		break;
	}
	if (w > 0) kill(w, SIGTERM);
	_exit(0);
}

/* Radio change notifications: three lipc-wait-event children blocked on events (no polling CPU; lipc-get-prop costs
 * ~60 ms each) multiplexed into one pipe — cmd's wirelessEnableChanged N, wifid's cmStateChange "WORD" and
 * signalStrength "N/5", and btfd's BTstateChanged N — forwarded as `radio K`: K = 100 + on, 200 + signal,
 * 300 + wifi_cm_code, 400 + BTstate. */
static int radio_code(const char *l) {
	const char *q = strchr(l, '"');
	if (!strncmp(l, "wirelessEnableChanged ", 22)) return 100 + (atoi(l + 22) ? 1 : 0);
	if (!strncmp(l, "signalStrength", 14) && q) return 200 + atoi(q + 1) % 100;
	if (!strncmp(l, "cmStateChange", 13) && q) return 300 + wifi_cm_code(q + 1);
	if (!strncmp(l, "BTstateChanged ", 15)) return 400 + atoi(l + 15) % 100;
	return -1;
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
	if (prog_watch_main) {
		if (!strncmp(l, "event slot ", 11) || !strncmp(l, "event headset ", 14) ||
		    !strncmp(l, "event state ", 12) || !strncmp(l, "event sco ", 10))
			fifo_tell("%ld headset 1 0 0 0\n", boot_cs());
		else if (!strncmp(l, "event button ", 13) && strstr(l, " voice"))
			fifo_tell("%ld headset 2 0 0 0\n", boot_cs());
	}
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
static void radio_main_daemons(int nfd, int bfd) {
	int bt_fd = -1;
	pid_t bt_w = -1;
#ifdef __linux__
	if (bfd < 0 && !btd_active()) {
		int p[2];
		if (pipe(p) == 0) {
			pid_t me = getpid();
			bt_w = fork();
			if (bt_w == 0) {
				prctl(PR_SET_PDEATHSIG, SIGTERM);
				if (getppid() != me) _exit(0);
				dup2(p[1], 1);
				close(p[0]), close(p[1]);
				execlp("lipc-wait-event", "lipc-wait-event", "-m", "com.lab126.btfd", "BTstateChanged", (char *)NULL);
				_exit(127);
			}
			close(p[1]);
			if (bt_w > 0) bt_fd = p[0];
			else close(p[0]);
		}
	}
#endif
	char nbuf[1024], bbuf[512], bdbuf[1024];
	size_t nlen = 0, blen = 0, bdlen = 0;
	for (;;) {
		if (getppid() != shell_main_pid) break;
		if (nfd < 0 && netd_active()) nfd = netd_subscribe_fd();
		if (bfd < 0 && btd_active()) bfd = btd_subscribe_fd();
		fd_set rfds;
		FD_ZERO(&rfds);
		int maxfd = -1;
		if (nfd >= 0) { FD_SET(nfd, &rfds); if (nfd > maxfd) maxfd = nfd; }
		if (bfd >= 0) { FD_SET(bfd, &rfds); if (bfd > maxfd) maxfd = bfd; }
		if (bt_fd >= 0) { FD_SET(bt_fd, &rfds); if (bt_fd > maxfd) maxfd = bt_fd; }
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
		if (bt_fd >= 0 && FD_ISSET(bt_fd, &rfds)) {
			ssize_t n = read(bt_fd, bbuf + blen, sizeof(bbuf) - 1 - blen);
			if (n <= 0) { close(bt_fd); bt_fd = -1; }
			else {
				blen += (size_t)n;
				bbuf[blen] = 0;
				char *s = bbuf, *nl;
				while ((nl = strchr(s, '\n')) != NULL) {
					*nl = 0;
					radio_tell(radio_code(s));
					s = nl + 1;
				}
				size_t rem = strlen(s);
				if (rem >= sizeof(bbuf) - 1) rem = 0;
				if (rem > 0) memmove(bbuf, s, rem);
				blen = rem;
			}
		}
	}
	if (nfd >= 0) close(nfd);
	if (bfd >= 0) close(bfd);
	if (bt_fd >= 0) close(bt_fd);
	if (bt_w > 0) kill(bt_w, SIGTERM);
	_exit(0);
}
static void radio_main(void) {
	static const char *const W[3][2] = {{"com.lab126.cmd", "wirelessEnableChanged"},
					    {"com.lab126.wifid", "cmStateChange,signalStrength"},
					    {"com.lab126.btfd", "BTstateChanged"}};
	child_setup();
	while (netd_active() || btd_active()) {   /* (our daemons: theirs is the one subscription; asked again until one answers) */
		int nfd = netd_active() ? netd_subscribe_fd() : -1;
		int bfd = btd_active() ? btd_subscribe_fd() : -1;
		if (nfd >= 0 || bfd >= 0) radio_main_daemons(nfd, bfd);
		if (getppid() != shell_main_pid) _exit(0);
		sleep(1);
	}
	int p[2];
	if (pipe(p) < 0) _exit(1);
	pid_t me = getpid(), w[3];
	for (int i = 0; i < 3; i++) {
		w[i] = fork();
		if (w[i] == 0) {
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			if (getppid() != me) _exit(0);
			dup2(p[1], 1);
			close(p[0]), close(p[1]);
			execlp("lipc-wait-event", "lipc-wait-event", "-m", W[i][0], W[i][1], (char *)NULL);
			_exit(127);
		}
	}
	close(p[1]);
	FILE *in = fdopen(p[0], "r");
	char line[256];
	while (in && fgets(line, sizeof(line), in)) {
		int k = radio_code(line);
		if (k < 0) continue;
		int out = open(shell_fifo, O_WRONLY | O_NONBLOCK);
		if (out >= 0) {
			char s[64];
			int n = snprintf(s, sizeof(s), "%ld radio %d 0 0 0\n", boot_cs(), k);
			if (write(out, s, (size_t)n) < 0) {}
			close(out);
		}
	}
	for (int i = 0; i < 3; i++) if (w[i] > 0) kill(w[i], SIGTERM);
	_exit(0);
}

/* the program's own watcher (prog_watch_main; the CyberSlate's: the headset's battery, volume and voice button, told by
 * our Bluetooth stack's log): its body says `WHAT VALUE`, which reaches the loop as the others' lines do */
static void extra_tell(const char *what, int value) {
	int out = open(shell_fifo, O_WRONLY | O_NONBLOCK);
	if (out < 0) return;
	char s[64];
	int n = snprintf(s, sizeof(s), "%ld %s %d 0 0 0\n", boot_cs(), what, value);
	if (write(out, s, (size_t)n) < 0) {}
	close(out);
}
static void extra_main(void) {
	child_setup();
	prog_watch_main(extra_tell);
	_exit(0);
}

/* Power-button capture (powerkey_take): powerd ignores the button while preventScreenSaver is 1, while the HAL's
 * powerButtonPressed still arrives. This helper writes `CS powerkey 1` for a tap. A hold triggers Amazon's restart
 * menu (~4 s late), distinguished via the key input device. PK_MARK (our pid) tells sshd.sh's button watcher to
 * leave taps to us and its stop to leave the hold. Started on first take; if we exit holding it, it releases the hold. */
#define PK_MARK "/var/run/cyberslate/powerkey"
#define PK_TAP_MS 1500
/* Power-button debouncing and HAL stall recovery:
 * - The HAL can emit repeated powerButtonPressed events (~0.15 s apart) for a single physical press, so each tap
 *   requires a fresh key-down event from the input device.
 * - A third or subsequent tap within PK_RUN_MS of the previous one is ignored until the button is quiet for PK_RUN_MS
 *   (two taps are allowed for the sleep double-tap; prevents pocket mashing).
 * - After Amazon's hold menu, the HAL can stop reporting powerButtonPressed for minutes while preventScreenSaver stays
 *   held. If a key press occurs within PK_CEDE_WINDOW_MS of a hold and the HAL stays silent for PK_CEDE_MS, cede the
 *   button back to powerd until the next wake (`CS powerkey 2`, powerkey_cede). */
#define PK_RUN_MS 1000
#define PK_CEDE_MS 6000            /* (a hold's own event comes ~4 s after the press) */
#define PK_CEDE_WINDOW_MS 600000
/* Headphone AVRCP buttons: loops `receive-broadcast com.lab126.btfd.media:BTavrcpCommand` (blocks up to 10 min with no
 * CPU) and forwards each event as `CS hpbutton N` to prog_headphones. Started only when prog_headphones is set. */
static void hp_main(void) {
	child_setup();
	for (;;) {
		int p[2];
		if (pipe(p) < 0) _exit(1);
		pid_t w = fork();
		if (w == 0) {
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			dup2(p[1], 1);
			int dn = open("/dev/null", O_WRONLY);
			if (dn >= 0) dup2(dn, 2);
			close(p[0]), close(p[1]);
			execlp("receive-broadcast", "receive-broadcast", "com.lab126.btfd.media:BTavrcpCommand", "600000", (char *)NULL);
			_exit(127);
		}
		close(p[1]);
		if (w < 0) { close(p[0]); _exit(1); }
		char b[256];
		ssize_t n, k = 0;
		while (k < (ssize_t)sizeof(b) - 1 && (n = read(p[0], b + k, sizeof(b) - 1 - (size_t)k)) > 0) k += n;
		b[k] = 0;
		close(p[0]);
		int st = 0;
		if (waitpid(w, &st, 0) == w && WIFEXITED(st) && WEXITSTATUS(st) == 127) _exit(0);   /* (no receive-broadcast here) */
		char *nl = strchr(b, '\n');   /* "EVENT\nPAYLOAD\n" */
		if (nl && nl[1] >= '0' && nl[1] <= '9') {
			int out = open(shell_fifo, O_WRONLY | O_NONBLOCK);
			if (out >= 0) {
				char s[64];
				int m = snprintf(s, sizeof(s), "%ld hpbutton %d 0 0 0\n", boot_cs(), atoi(nl + 1));
				if (write(out, s, (size_t)m) < 0) {}
				close(out);
			}
		} else if (!k) sleep(1);
	}
}
static pid_t pk_pid;
static int pk_ceded;
int powerkey_clear_cede(void) { int w = pk_ceded; pk_ceded = 0; return w; }
static int pk_held;
static double pk_kept_at, pk_quiet_till;   /* (powerkey_keep, powerkey_quiet: below) */
static volatile sig_atomic_t pk_stop;
static void pk_on_term(int s) { (void)s, pk_stop = 1; }
static void pk_orphaned(void) {   /* (the helper, its app gone) the mark was ours: the hold goes too, unless SSH's */
	char b[24] = "";
	if (read_file(PK_MARK, b, sizeof(b)) <= 0 || atoi(b) != (int)shell_main_pid) return;
	unlink(PK_MARK);
	if (powerd_active()) { powerd_cmd("unhold powerkey", NULL, 0); return; }
	if (!ssh_is_running() && system("lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null")) {}
}
#ifndef __linux__
static void powerkey_main(void) { _exit(0); }   /* (the Mac build: no key device) */
#else
static int pk_press(int key, struct input_event *ev, size_t evn) {   /* the key device read: 1 if it went down */
	ssize_t n = read(key, ev, evn);
	int down = 0;
	for (int i = 0; i < (int)(n / (ssize_t)sizeof(ev[0])); i++)
		if (ev[i].type == EV_KEY && ev[i].code == KEY_POWER && ev[i].value == 1) down = 1;   /* (1: down; 2 would be a repeat) */
	return down;
}
static void powerkey_main(void) {
	child_setup();
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = pk_on_term;   /* (no SA_RESTART: the poll returns, and the mark is looked at) */
	sigaction(SIGTERM, &sa, NULL);
	int p[2];
	if (pipe(p) < 0) _exit(1);
	pid_t me = getpid(), w = fork();
	if (w == 0) {
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		if (getppid() != me) _exit(0);
		dup2(p[1], 1);
		close(p[0]), close(p[1]);
		execlp("lipc-wait-event", "lipc-wait-event", "-m", "com.lab126.hal", "powerButtonPressed", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	/* the key that reports presses: the Basic's bd71828-pwrkey, the PW4's bd71827-power (its snvs-powerkey stays silent),
	 * the Oasis 3's max77796-key (its snvs-powerkey too) */
	int key = open(dev_input("PWRKEY_DEV", "bd71828-pwrkey bd71827-power max77796-key onkey pwrkey", "/dev/input/event0"),
		       O_RDONLY | O_NONBLOCK);   /* (read, never grabbed) */
	struct input_event ev[16];
	double pressed = -1e9;
	char line[256];
	int len = 0;
	double sent = 0;   /* a tap passed on: its time, till the loop has turned (the hang watch below) */
	unsigned beat0 = 0;
	double tap_down = -1;            /* the press (its `pressed`) the last tap passed on came with */
	double run_at = -1e9;            /* the last tap of a run (passed on or not) */
	int run_n = 0, same_said = 0;    /* taps in the run so far; "the same press" logged for this press */
	double held_at = -1e9, hal_at = -1e9;   /* the last hold (Amazon's), the last HAL event */
	int cede_said = 0;
	while (!pk_stop && getppid() == shell_main_pid) {
		/* Hang check for taps while the power button is held (goingToScreenSaver never fires to trigger hang_watch):
		 * terminate if the event loop fails to advance within HANG_MS, and pk_orphaned restores the button to powerd. */
		if (sent > 0 && shell_live && shell_live->beat != beat0) sent = 0;
		if (sent > 0 && shell_live && now_ms() - sent > HANG_MS) {
			logm("power button: the app's loop hasn't turned for %d ms since a tap: stuck. Closing it", HANG_MS);
			shell_live->hung = 1, sent = 0;
			kill(shell_main_pid, SIGTERM);
		}
		/* a press after Amazon's hold menu that the HAL never reported: cede the button to powerd */
		if (!cede_said && key >= 0 && now_ms() - held_at < PK_CEDE_WINDOW_MS && pressed > held_at && pressed > hal_at + 500 &&
		    now_ms() - pressed > PK_CEDE_MS) {
			cede_said = 1;
			logm("power button: pressed %.0f s ago and no word of it from the HAL (Amazon's hold menu %.0f s before): the button is powerd's till the next wake",
			     (now_ms() - pressed) / 1000, (pressed - held_at) / 1000);
			int out = open(shell_fifo, O_WRONLY | O_NONBLOCK);
			if (out >= 0) {
				char s[64];
				int k = snprintf(s, sizeof(s), "%ld powerkey 2 0 0 0\n", boot_cs());
				if (write(out, s, (size_t)k) < 0) {}
				close(out);
			}
		}
		struct pollfd q[2] = {{p[0], POLLIN, 0}, {key, POLLIN, 0}};
		if (poll(q, key >= 0 ? 2 : 1, 1000) <= 0) continue;
		if (key >= 0 && q[1].revents && pk_press(key, ev, sizeof(ev))) pressed = now_ms(), same_said = 0;
		if (!q[0].revents) continue;
		ssize_t n = read(p[0], line + len, sizeof(line) - 1 - (size_t)len);
		if (n <= 0) break;   /* (lipc-wait-event gone: the tick starts this again) */
		len += (int)n, line[len] = 0;
		if (!strchr(line, '\n')) continue;
		len = 0;
		double gap = now_ms() - pressed, until = now_ms() + 300;
		while (key >= 0 && gap >= PK_TAP_MS && now_ms() < until) {   /* (the key's press may come just after the event) */
			struct pollfd k = {key, POLLIN, 0};
			if (poll(&k, 1, (int)(until - now_ms()) + 1) <= 0) break;
			if (pk_press(key, ev, sizeof(ev))) pressed = now_ms(), gap = 0, same_said = 0;
		}
		hal_at = now_ms();
		/* (no press seen at all: the key device opened after it, as the helper starts: a tap, not a hold) */
		if (key >= 0 && pressed > 0 && gap >= PK_TAP_MS) {
			logm("power button held (%.1f s): Amazon's", gap / 1000);
			held_at = now_ms(), cede_said = 0;
			continue;
		}
		if (key >= 0 && pressed > 0 && pressed == tap_down) {   /* (the HAL again, the key not down again) */
			if (!same_said++) logm("power button: the HAL again with no new press: not a tap");
			continue;
		}
		run_n = now_ms() - run_at < PK_RUN_MS ? run_n + 1 : 1, run_at = now_ms();
		if (run_n >= 3) {
			if (run_n == 3) logm("power button: a third press within %d ms of the last: not taps till it's quiet that long", PK_RUN_MS);
			continue;
		}
		tap_down = pressed;
		int out = open(shell_fifo, O_WRONLY | O_NONBLOCK);
		if (out >= 0) {
			char s[64];
			int k = snprintf(s, sizeof(s), "%ld powerkey 1 0 0 0\n", boot_cs());
			if (write(out, s, (size_t)k) < 0) {}
			close(out);
		}
		if (shell_live && sent <= 0) sent = now_ms(), beat0 = shell_live->beat;
	}
	if (getppid() != shell_main_pid) pk_orphaned();
	if (w > 0) kill(w, SIGTERM);
	_exit(0);
}
#endif
static pid_t start(void (*fn)(void));
/* Take or release the power button: write the mark first, then the hold (in this order so a quick take/release
 * cannot invert and leave powerd ignoring the button) */
void powerkey_take(int on) {   /* (shell.h) */
	if (on && pk_ceded) return;
	if (on == pk_held) return;
	pk_held = on;
	if (powerd_active()) {
		powerd_cmd(on ? "hold powerkey" : "unhold powerkey", NULL, 0);
		logm("power button: %s (cyberslate-powerd)", on ? "ours (prog_powerkey has its taps)" : "powerd's again");
		return;
	}
	if (on) {
		char b[24];
		pk_kept_at = now_ms();
		snprintf(b, sizeof(b), "%d\n", (int)shell_main_pid);
		write_file(PK_MARK, b);
		run("lipc-set-prop com.lab126.powerd preventScreenSaver 1", NULL, 0);
#ifdef __linux__   /* (the Mac build has no key device: no helper) */
		if (pk_pid <= 0 || kill(pk_pid, 0) != 0) pk_pid = start(powerkey_main);
#endif
	} else {
		unlink(PK_MARK);
		if (!ssh_is_running()) run("lipc-set-prop com.lab126.powerd preventScreenSaver 0", NULL, 0);
	}
	logm("power button: %s", on ? "ours (powerd ignores it: prog_powerkey has its taps)" : "powerd's again");
}
/* Other upstart jobs (acsbtfd, asr) clear powerd's preventScreenSaver on stop, which silently releases our hold
 * whenever the Bluetooth stack restarts. While held, re-check every PK_KEEP_MS and re-acquire if cleared (logged).
 * Suppressed during powerkey_quiet (set by player_sleep_kindle) so we don't re-acquire between releasing the hold and
 * requesting sleep. */
#define PK_KEEP_MS 5000
static void pk_kept(int status, const char *out, void *ctx) {
	(void)status, (void)ctx;
	if (out && strstr(out, "taken")) logm("power button: powerd's hold was gone (something else let it go): taken again");
}
void powerkey_quiet(void) { pk_quiet_till = now_ms() + 15000; }   /* (shell.h) */
void powerkey_keep(void) {   /* (shell.h) once a tick while awake */
	if (powerd_active()) return;
	double t = now_ms();
	if (!pk_held || pk_ceded || t < pk_quiet_till || t - pk_kept_at < PK_KEEP_MS) return;
	pk_kept_at = t;
	spawn("[ \"$(lipc-get-prop com.lab126.powerd preventScreenSaver 2>/dev/null)\" != 0 ] || "
	      "{ lipc-set-prop com.lab126.powerd preventScreenSaver 1 && echo taken; }", pk_kept, NULL);
}
/* (on_power, `powerkey 2`) the HAL tells of no press since Amazon's hold menu: the button powerd's, the helper (and
 * its state) stopped; the wake gives it back (on_power's power 0), and the next take starts a helper again */
void powerkey_cede(void) {
	if (!pk_held) return;
	powerkey_take(0);
	pk_ceded = 1;
	if (pk_pid > 0) kill(pk_pid, SIGTERM), pk_pid = 0;
}
/* (shell.h) the hold again after a sleep: the sleep let it go (player_sleep_kindle), the mark stayed */
void powerkey_rehold(void) {
	if (!pk_held) return;
	if (powerd_active()) { powerd_cmd("hold powerkey", NULL, 0); return; }
	char b[24];
	snprintf(b, sizeof(b), "%d\n", (int)shell_main_pid);
	write_file(PK_MARK, b);
	run("lipc-set-prop com.lab126.powerd preventScreenSaver 1", NULL, 0);
#ifdef __linux__
	if (pk_pid <= 0 || kill(pk_pid, 0) != 0) pk_pid = start(powerkey_main);
#endif
}


static void kbd_main(void) {   /* (hwkbd.c: a Bluetooth keyboard's keys) */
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


void watchers_start_all(int children, int evdev_child, int btd_unified) {
	if (children || (evdev_child && powerd_active())) power_pid = start(power_main);
	if (children || (evdev_child && (netd_active() || btd_unified)))
		radio_pid = start(radio_main), wifi_events = 1, bt_events = children || btd_unified;   /* (the radios' changes, told: no polling) */
	uhid_allow();
	hw_keyboard = hwkbd_present();   /* (the first screen laid out without the on-screen keyboard; its `kbd 1` agrees) */
	if (children) kbd_pid = start(kbd_main);
	/* When cyberslate-btd is active, radio_main multiplexes radio, headset, and AVRCP media events over one socket. */
	if (children && !btd_unified && prog_headphones) hp_pid = start(hp_main), hp_t0 = now_ms();
	if (children && !btd_unified && prog_watch_main) extra_pid = start(extra_main);
}

void watchers_start_input(int children, int evdev_child) {
	if (evdev_child) input_pid = start(evdev_child_main);
	else if (children) input_pid = start(input_main);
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
		powerkey_rehold();   /* (its end is cyberslate-powerd's: one started again holds nothing for us) */
	}
	if (radio_pid > 0 && kill(radio_pid, 0) != 0) {
		logm("radio watcher gone: restarting it");
		radio_pid = start(radio_main);
		wifi_ask_now(), bt_changed(-1);   /* (what changed meanwhile) */
	}
	static double hp_gone;
	static int hp_said;   /* (one that ends at once, as where there's no receive-broadcast (the Oasis 3), is logged once) */
	if (hp_pid > 0 && kill(hp_pid, 0) != 0) {
		hp_pid = -1, hp_gone = now_ms();
		if (hp_gone - hp_t0 > 5000 || !hp_said++) logm("headphones' button watcher gone: again in a minute");
	}
	if (hp_pid < 0 && now_ms() - hp_gone > 60000) hp_pid = start(hp_main), hp_t0 = now_ms();   /* (no receive-broadcast: it ends at once, each minute) */
	if (extra_pid > 0 && kill(extra_pid, 0) != 0) {
		logm("the program's watcher gone: restarting it");
		extra_pid = start(extra_main);
	}
	if (kbd_pid > 0 && kill(kbd_pid, 0) != 0) {
		logm("keyboard reader gone: restarting it");
		kbd_pid = start(kbd_main);
	}
	if (pk_held && pk_pid > 0 && kill(pk_pid, 0) != 0) {
		logm("power button helper gone: restarting it");
		pk_pid = start(powerkey_main);
	}
}

void watchers_kill_all(void) {
	if (input_pid > 0) kill(input_pid, SIGTERM);
	if (power_pid > 0) kill(power_pid, SIGTERM);
	if (kbd_pid > 0) kill(kbd_pid, SIGTERM);
	if (pk_pid > 0) kill(pk_pid, SIGTERM);
	if (radio_pid > 0) kill(radio_pid, SIGTERM);
	if (hp_pid > 0) kill(hp_pid, SIGTERM);
	if (extra_pid > 0) kill(extra_pid, SIGTERM);
}
