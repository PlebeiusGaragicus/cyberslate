/*
 * pwrkey.c — a tap or a hold? The power button on the Kindle Basic 2024, for sshd.sh's power-button watcher (the
 * user, 2026-10-30: holding power for Amazon's restart menu put the Kindle to sleep while SSH was on, because the
 * watcher acted on every com.lab126.hal powerButtonPressed).
 *
 * Measured (2026-10-30): the key device (/dev/input/event0, bd71828-pwrkey) reports a press and a release together
 * as soon as the button goes down, whatever happens after (so its state can't say "still held"). The HAL's
 * powerButtonPressed comes with it for a tap, but ~4 s later for a hold (when Amazon shows its restart menu). So a
 * powerButtonPressed within TAP_MS of the key's last press is a tap; later, it is a hold, Amazon's.
 *
 *   pwrkey watch SECONDS   wait (≤ SECONDS) for a tap: exit 0; 255 after SECONDS without one; holds are logged
 *                          to stdout and waited past. Runs `lipc-wait-event -m com.lab126.hal powerButtonPressed`.
 *   pwrkey log SECONDS     print each press and release of the key with the time (tests)
 *
 * The key device is only read, never grabbed (powerd keeps it). Without it, every event counts as a tap.
 * Build: zig cc -target arm-linux-musleabihf -mcpu=cortex_a9 -static -Os -s -Wall -Wextra -o sshd/pwrkey sshd/pwrkey.c
 */
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

#define TAP_MS 1500

static double now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

int main(int argc, char **argv) {
	const char *dev = getenv("PWRKEY_DEV") ? getenv("PWRKEY_DEV") : "/dev/input/event0";
	int secs = argc > 2 ? atoi(argv[2]) : 60;
	int fd = open(dev, O_RDONLY | O_NONBLOCK);
	struct input_event ev[16];
	if (argc > 1 && !strcmp(argv[1], "log")) {
		if (fd < 0) { perror(dev); return 2; }
		double t0 = now();
		while (now() - t0 < secs * 1000.0) {
			struct pollfd p = {fd, POLLIN, 0};
			if (poll(&p, 1, 500) <= 0) continue;
			ssize_t n = read(fd, ev, sizeof(ev));
			for (int i = 0; i < (int)(n / (ssize_t)sizeof(ev[0])); i++)
				if (ev[i].type == EV_KEY && ev[i].code == KEY_POWER)
					printf("%8.0f ms  %s\n", now() - t0, ev[i].value ? "press" : "release"), fflush(stdout);
		}
		return 0;
	}
	if (argc < 2 || strcmp(argv[1], "watch")) {
		fprintf(stderr, "usage: pwrkey watch SECONDS | log SECONDS\n");
		return 2;
	}
	int p[2];
	if (pipe(p) != 0) return 2;
	pid_t me = getpid(), w = fork();
	if (w == 0) {   /* the HAL's events, a line each (-m prints their names) */
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		if (getppid() != me) _exit(0);
		dup2(p[1], 1);
		close(p[0]), close(p[1]);
		execlp("lipc-wait-event", "lipc-wait-event", "-m", "com.lab126.hal", "powerButtonPressed", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	double end = now() + secs * 1000.0, pressed = -1e9;
	char line[256];
	int len = 0, rc = 255;
	while (now() < end) {
		struct pollfd q[2] = {{p[0], POLLIN, 0}, {fd, POLLIN, 0}};
		if (poll(q, fd >= 0 ? 2 : 1, (int)(end - now()) + 1) <= 0) continue;
		if (fd >= 0 && q[1].revents) {
			ssize_t n = read(fd, ev, sizeof(ev));
			for (int i = 0; i < (int)(n / (ssize_t)sizeof(ev[0])); i++)
				if (ev[i].type == EV_KEY && ev[i].code == KEY_POWER && ev[i].value) pressed = now();
		}
		if (!q[0].revents) continue;
		ssize_t n = read(p[0], line + len, sizeof(line) - 1 - len);
		if (n <= 0) { rc = 2; break; }   /* (lipc-wait-event is gone) */
		len += (int)n, line[len] = 0;
		if (!strchr(line, '\n')) continue;
		len = 0;
		double gap = now() - pressed;
		if (gap >= TAP_MS && fd >= 0) {   /* (the key's press may come a moment after the HAL's event) */
			double until = now() + 300;
			struct pollfd k = {fd, POLLIN, 0};
			while (gap >= TAP_MS && now() < until && poll(&k, 1, (int)(until - now()) + 1) > 0) {
				ssize_t m = read(fd, ev, sizeof(ev));
				for (int i = 0; i < (int)(m / (ssize_t)sizeof(ev[0])); i++)
					if (ev[i].type == EV_KEY && ev[i].code == KEY_POWER && ev[i].value) pressed = now(), gap = 0;
			}
		}
		if (fd < 0 || gap < TAP_MS) { rc = 0; break; }
		char ts[32];
		time_t t = time(NULL);
		strftime(ts, sizeof(ts), "%F %T", localtime(&t));
		printf("%s power button held (%.1f s): Amazon's (its restart menu); SSH stays on\n", ts, gap / 1000), fflush(stdout);
	}
	kill(w, SIGTERM);
	return rc;
}
