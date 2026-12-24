/*
 * power_hear.h — how a radio's daemon (cyberslate-netd, cyberslate-btd) hears the power daemon, and switches its own
 * radio across a sleep: awake and in standby it is as it was put, asleep it is off (docs/device-contract.md, Radios).
 *
 * The daemon subscribes to cyberslate-powerd's socket, as anyone may (`subscribe`; only the shell is `subscribe shell`).
 *   - `readyToSuspend`, the suspend's countdown: the radio goes off, and whether it was on is remembered. Not at
 *     `sleep`, 10 s before it: a slate woken again in those seconds (a press too many) has kept its links, where a
 *     radio switched off takes many seconds to join again. The countdown leaves the radio 4 s to go off in.
 *   - `wake`: on again if the sleep found it on. One that was off (the owner's switch, a radio mode, nothing found to
 *     join) is left off, and the daemon's own way on refuses under a mode set since.
 *   - Between the two the sleep face's fetch may ask for Wi-Fi (`cyberslate sleep-sync`, at the daemon's `rtc_wake`): the
 *     countdown that follows it switches the radio off again. What is remembered is what the sleep found: a sleep has
 *     as many countdowns as it has such wakes, and the first alone is asked.
 * The power daemon gone in the middle of a sleep: nothing suspends the slate then and nobody will say the wake, so the
 * radio is put back at once (Wi-Fi is a developer's only way in). Started again, it is heard again, and the state it
 * says then counts as its events do. With none to hear, nothing here happens, and the log says so once.
 */
#ifndef CYBERSLATE_POWER_HEAR_H
#define CYBERSLATE_POWER_HEAR_H
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define POWER_RETRY_MS 1000

typedef struct {
	int  (*is_on)(void);                      /* the radio is on, or coming on */
	void (*put)(int on, const char *why);     /* … switched, as when asked for: a mode refuses it */
	void (*say)(const char *fmt, ...);
	int fd;        /* -1: not connected */
	int heard;     /* it answered on this connection */
	int absent;    /* its absence is said */
	int asleep;    /* a countdown came and no wake yet: the radio is off for the sleep */
	int was_on;    /* … and this is what the sleep found */
	char buf[512];
	size_t len;
} PowerHear;

static void power_hear_asleep(PowerHear *p) {
	if (!p->asleep) {
		p->asleep = 1;
		p->was_on = p->is_on();
		if (!p->was_on) p->say("asleep: the radio was off, and stays off at the wake");
	}
	if (p->is_on()) p->put(0, "asleep");
}

static void power_hear_awake(PowerHear *p, const char *why) {
	if (!p->asleep) return;
	p->asleep = 0;
	if (p->was_on) p->put(1, why);
}

static void power_hear_line(PowerHear *p, const char *l) {
	if (!strcmp(l, "ok subscribed")) p->heard = 1, p->absent = 0, p->say("hearing the power daemon");
	else if (!strcmp(l, "event readyToSuspend") || !strcmp(l, "ok readyToSuspend") || !strcmp(l, "ok suspended")) power_hear_asleep(p);
	else if (!strcmp(l, "event wake") || !strncmp(l, "event wake ", 11)) power_hear_awake(p, "the wake");
	else if (!strcmp(l, "ok active") || !strcmp(l, "ok standby")) power_hear_awake(p, "the power daemon is awake");
}

/* Connect and subscribe; its state is asked behind it, for a daemon that started, or lost it, in the middle of a sleep.
 * 0: connected, the caller watches p->fd. Asked again every POWER_RETRY_MS while it is -1. */
static int power_hear_open(PowerHear *p) {
	const char *path = getenv("CYBERSLATE_POWERD_SOCK"), ask[] = "subscribe\nstate\n";
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path && *path ? path : "/var/run/cyberslate/powerd.sock");
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd >= 0) {
		fcntl(fd, F_SETFD, FD_CLOEXEC);
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
		if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0 && write(fd, ask, sizeof(ask) - 1) == (ssize_t)sizeof(ask) - 1) {
			p->fd = fd, p->len = 0, p->heard = 0;
			return 0;
		}
		close(fd);
	}
	if (!p->absent) p->absent = 1, p->say("no power daemon to hear (%s): a sleep switches nothing here", sa.sun_path);
	return -1;
}

/* What came on p->fd, line by line. -1: the power daemon is gone; the caller stops watching p->fd and closes it by
 * power_hear_lost. */
static int power_hear_read(PowerHear *p) {
	ssize_t n = read(p->fd, p->buf + p->len, sizeof(p->buf) - 1 - p->len);
	if (n < 0 && (errno == EINTR || errno == EAGAIN)) return 0;
	if (n <= 0) return -1;
	p->len += (size_t)n;
	p->buf[p->len] = 0;
	char *s = p->buf, *nl;
	for (; (nl = strchr(s, '\n')); s = nl + 1) *nl = 0, power_hear_line(p, s);
	p->len = strlen(s);
	if (p->len >= sizeof(p->buf) - 1) p->len = 0;
	memmove(p->buf, s, p->len);
	return 0;
}

static void power_hear_lost(PowerHear *p) {
	close(p->fd);
	p->fd = -1;
	if (p->heard) p->absent = 1, p->say("the power daemon is gone: heard again when it is back");
	p->heard = 0;
	power_hear_awake(p, "the power daemon is gone");
}

#endif
