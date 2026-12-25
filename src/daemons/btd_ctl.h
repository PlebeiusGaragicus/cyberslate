/*
 * btd_ctl.h — shared UNIX socket control client for cyberslate-btd (/var/run/cyberslate/btd.sock).
 *
 * Used by the shell (daemon_cli.c), the audio helpers (audio_shared.h, sco_session.c), and the Bitchat BLE sidecar
 * (cyberslate_bitchat.c). Zero stdio data symbols (no stdout/stderr/stdin).
 */
#ifndef BTD_CTL_H
#define BTD_CTL_H

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define BTD_CTL_SOCK "/var/run/cyberslate/btd.sock"

static inline const char *btd_ctl_path(void) {
	const char *p = getenv("CYBERSLATE_BTD_SOCK");
	return (p && p[0]) ? p : BTD_CTL_SOCK;
}

static inline int btd_ctl_dial(int timeout_ms) {
#ifdef SOCK_CLOEXEC
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
	if (fd < 0) return -1;
	if (timeout_ms > 0) {
		struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	}
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", btd_ctl_path());
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static inline int btd_ctl_write_line(int fd, const char *cmd) {
	char b[1400];
	int n = snprintf(b, sizeof(b), "%s\n", cmd);
	if (n <= 0 || n >= (int)sizeof(b)) return -1;
	int off = 0;
	while (off < n) {
		ssize_t w = write(fd, b + off, (size_t)(n - off));
		if (w > 0) off += (int)w;
		else if (w < 0 && errno == EINTR) continue;
		else return -1;
	}
	return 0;
}

static inline int btd_ctl_read_line(int fd, char *out, size_t n, int timeout_ms) {
	if (!out || n == 0) return -1;
	size_t len = 0;
	while (len + 1 < n) {
		if (timeout_ms > 0) {
			struct pollfd p = {.fd = fd, .events = POLLIN};
			int pr = poll(&p, 1, timeout_ms);
			if (pr < 0 && errno == EINTR) continue;
			if (pr <= 0) break;
		}
		char c;
		ssize_t r = read(fd, &c, 1);
		if (r <= 0) {
			if (r < 0 && errno == EINTR) continue;
			break;
		}
		if (c == '\n') break;
		if (c != '\r') out[len++] = c;
	}
	out[len] = 0;
	return len > 0 ? 0 : -1;
}

static inline int btd_ctl_rpc(const char *cmd, char *rep, size_t rn, int timeout_ms) {
	int fd = btd_ctl_dial(timeout_ms);
	if (fd < 0) return -1;
	char tmp[320];
	char *dst = rep && rn > 0 ? rep : tmp;
	size_t cap = rep && rn > 0 ? rn : sizeof(tmp);
	dst[0] = 0;
	int rc = btd_ctl_write_line(fd, cmd) == 0 && btd_ctl_read_line(fd, dst, cap, timeout_ms) == 0 && !strncmp(dst, "ok", 2) ? 0 : -1;
	close(fd);
	return rc;
}

#endif /* BTD_CTL_H */
