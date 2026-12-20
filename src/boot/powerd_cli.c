/*
 * powerd_cli.c — Lightweight UNIX socket client for standalone cyberslate-powerd (Phase 2.2).
 *
 * When /var/run/cyberslate/powerd.sock (or CYBERSLATE_POWERD_SOCK) is present, CyberSlate talks
 * directly to cyberslate-powerd in <0.5 ms with zero lipc/fork overhead. When the socket is absent
 * (stock mode and Phase 1), powerd_active() returns 0 in a single access() check and all callers
 * fall back to Amazon's lipc powerd unchanged.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "cyberslate.h"

static const char *sock_path(void) {
	return env_or("CYBERSLATE_POWERD_SOCK", "/var/run/cyberslate/powerd.sock");
}

int powerd_active(void) {
	const char *p = sock_path();
	struct stat st;
	return stat(p, &st) == 0 && S_ISSOCK(st.st_mode);
}

static int connect_sock(int timeout_ms) {
	const char *p = sock_path();
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	if (timeout_ms > 0) {
		struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	}
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", p);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int write_line(int fd, const char *cmd) {
	char b[256];
	int n = snprintf(b, sizeof(b), "%s\n", cmd);
	if (n <= 0 || n >= (int)sizeof(b)) return -1;
	ssize_t w = write(fd, b, (size_t)n);
	return w == n ? 0 : -1;
}

static int read_line(int fd, char *out, size_t n) {
	size_t len = 0;
	while (len + 1 < n) {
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

int powerd_cmd(const char *cmd, char *reply, size_t n) {
	int fd = connect_sock(300);
	if (fd < 0) return -1;
	char tmp[256];
	char *dst = reply && n > 0 ? reply : tmp;
	size_t cap = reply && n > 0 ? n : sizeof(tmp);
	dst[0] = 0;
	int rc = -1;
	if (write_line(fd, cmd) == 0 && read_line(fd, dst, cap) == 0 && !strncmp(dst, "ok", 2))
		rc = 0;
	close(fd);
	return rc;
}

int powerd_state(char *out, size_t n) {
	char b[256];
	if (powerd_cmd("status", b, sizeof(b)) != 0) return -1;
	const char *p = strstr(b, "state=");
	if (!p) return -1;
	p += 6;
	size_t i = 0;
	while (p[i] && p[i] != ' ' && i + 1 < n) out[i] = p[i], i++;
	out[i] = 0;
	return i > 0 ? 0 : -1;
}

static int subscribe_cmd(const char *cmd) {
	int fd = connect_sock(500);
	if (fd < 0) return -1;
	char b[64];
	if (write_line(fd, cmd) != 0 || read_line(fd, b, sizeof(b)) != 0 || strncmp(b, "ok", 2) != 0) {
		close(fd);
		return -1;
	}
	/* Clear recv timeout so subscriber loop blocks/polls cleanly until events arrive */
	struct timeval zero = {0, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &zero, sizeof(zero));
	return fd;
}

int powerd_subscribe_fd(void) { return subscribe_cmd("subscribe"); }
int powerd_subscribe_shell_fd(void) {
	int fd = subscribe_cmd("subscribe shell");
	return fd >= 0 ? fd : subscribe_cmd("subscribe");
}
