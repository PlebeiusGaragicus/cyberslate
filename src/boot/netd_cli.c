/*
 * netd_cli.c — Lightweight UNIX socket client for standalone cyberslate-netd.
 *
 * When /var/run/cyberslate/netd.sock (or CYBERSLATE_NETD_SOCK) is present, CyberSlate talks
 * directly to cyberslate-netd in <1 ms with zero Amazon wifid/cmd/lipc overhead. When the
 * socket is absent, netd_active() returns 0 in a single stat() check and all callers
 * fall back to Amazon's wifid/cmd unchanged.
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
	return env_or("CYBERSLATE_NETD_SOCK", "/var/run/cyberslate/netd.sock");
}

int netd_active(void) {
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
	char b[320];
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

int netd_cmd(const char *cmd, char *reply, size_t n) {
	int fd = connect_sock(5000);
	if (fd < 0) return -1;
	char tmp[320];
	char *dst = reply && n > 0 ? reply : tmp;
	size_t cap = reply && n > 0 ? n : sizeof(tmp);
	dst[0] = 0;
	int rc = -1;
	if (write_line(fd, cmd) == 0 && read_line(fd, dst, cap) == 0 && !strncmp(dst, "ok", 2))
		rc = 0;
	close(fd);
	return rc;
}

static void parse_kv(const char *src, const char *key, char *out, size_t n, int rest_of_line) {
	if (!out || n == 0) return;
	out[0] = 0;
	const char *p = strstr(src, key);
	if (!p) return;
	p += strlen(key);
	size_t i = 0;
	while (p[i] && (rest_of_line || p[i] != ' ') && p[i] != '\n' && p[i] != '\r' && i + 1 < n)
		out[i] = p[i], i++;
	out[i] = 0;
	if (!strcmp(out, "-")) out[0] = 0;
}

int netd_status(int *radio, char *state, size_t sn, int *sig, char *ssid, size_t ssidn, char *ip, size_t ipn) {
	char b[512];
	if (netd_cmd("status", b, sizeof(b)) != 0) return -1;
	char v[32];
	if (radio) {
		parse_kv(b, "radio=", v, sizeof(v), 0);
		*radio = v[0] ? atoi(v) : -1;
	}
	if (state && sn) parse_kv(b, "state=", state, sn, 0);
	if (sig) {
		parse_kv(b, "sig=", v, sizeof(v), 0);
		*sig = v[0] ? atoi(v) : 0;
	}
	if (ip && ipn) parse_kv(b, "ip=", ip, ipn, 0);
	if (ssid && ssidn) parse_kv(b, "ssid=", ssid, ssidn, 1);
	return 0;
}

int netd_dump(char *out, size_t n) {
	if (!out || n == 0) return -1;
	out[0] = 0;
	int fd = connect_sock(3000);
	if (fd < 0) return -1;
	if (write_line(fd, "dump") != 0) {
		close(fd);
		return -1;
	}
	FILE *in = fdopen(fd, "r");
	if (!in) {
		close(fd);
		return -1;
	}
	char line[256];
	size_t off = 0;
	int ok = 0;
	while (fgets(line, sizeof(line), in)) {
		if (!strcmp(line, "END\n") || !strcmp(line, "END\r\n")) { ok = 1; break; }
		size_t l = strlen(line);
		if (off + l + 1 < n) memcpy(out + off, line, l), off += l, out[off] = 0;
	}
	fclose(in);
	return ok ? 0 : -1;
}

int netd_subscribe_fd(void) {
	int fd = connect_sock(500);
	if (fd < 0) return -1;
	char b[64];
	if (write_line(fd, "subscribe") != 0 || read_line(fd, b, sizeof(b)) != 0 || strncmp(b, "ok", 2) != 0) {
		close(fd);
		return -1;
	}
	struct timeval zero = {0, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &zero, sizeof(zero));
	return fd;
}
