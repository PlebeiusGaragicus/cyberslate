/*
 * btd_cli.c — Lightweight UNIX socket client for standalone cyberslate-btd.
 *
 * When /var/run/cyberslate/btd.sock (or CYBERSLATE_BTD_SOCK) is present, CyberSlate talks
 * directly to cyberslate-btd in <1 ms with zero Amazon btfd/btmanagerd/lipc overhead.
 * When the socket is absent, btd_active() returns 0 in a single stat() check and all
 * callers fall back to the legacy stack unchanged.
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
	return env_or("CYBERSLATE_BTD_SOCK", "/var/run/cyberslate/btd.sock");
}

int btd_active(void) {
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

int btd_cmd(const char *cmd, char *reply, size_t n) {
	int fd = connect_sock(3000);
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

static void parse_kv(const char *src, const char *key, char *out, size_t n) {
	if (!out || n == 0) return;
	out[0] = 0;
	const char *p = strstr(src, key);
	if (!p) return;
	p += strlen(key);
	size_t i = 0;
	while (p[i] && p[i] != ' ' && p[i] != '\n' && p[i] != '\r' && i + 1 < n)
		out[i] = p[i], i++;
	out[i] = 0;
	if (!strcmp(out, "-")) out[0] = 0;
}

int btd_status(int *radio, int *btstate, int *nconn, char *route, size_t rn, int *sco_slot) {
	char b[512];
	if (btd_cmd("status", b, sizeof(b)) != 0) return -1;
	char v[32];
	if (radio) {
		parse_kv(b, "radio=", v, sizeof(v));
		*radio = v[0] ? atoi(v) : -1;
	}
	if (btstate) {
		parse_kv(b, "state=", v, sizeof(v));
		*btstate = !strcmp(v, "CONNECTED") ? 2 : !strcmp(v, "ON") ? 1 : !strcmp(v, "STARTING") ? 3
			 : !strcmp(v, "STOPPING") ? 4 : !strcmp(v, "OFF") ? 0 : -1;
	}
	if (nconn) {
		parse_kv(b, "nconn=", v, sizeof(v));
		*nconn = v[0] ? atoi(v) : 0;
	}
	if (route && rn) parse_kv(b, "route=", route, rn);
	if (sco_slot) {
		parse_kv(b, "sco=", v, sizeof(v));
		*sco_slot = v[0] ? atoi(v) : 0;
	}
	return 0;
}

int btd_dump(char *out, size_t n) {
	if (!out || n == 0) return -1;
	out[0] = 0;
	int fd = connect_sock(2000);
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

int btd_read_slots(BtdSlot out[2], int *route_out, int *sco_out) {
	char d[4096];
	if (btd_dump(d, sizeof(d)) != 0) return -1;
	if (out) {
		memset(out, 0, sizeof(BtdSlot) * 2);
		out[0].vol = out[0].batt = -1;
		out[1].vol = out[1].batt = -1;
	}
	if (route_out) *route_out = 3;
	if (sco_out) *sco_out = 0;
	for (char *sv, *l = strtok_r(d, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		if (l[0] == 'D' && l[1] == ' ' && route_out) {
			*route_out = !strcmp(l + 2, "1") ? 1 : !strcmp(l + 2, "2") ? 2 : 3;
		} else if (l[0] == 'M' && l[1] == ' ' && sco_out) {
			*sco_out = atoi(l + 2);
		} else if (l[0] == 'L' && l[1] == ' ' && out) {
			int sid = 0, conn = 0, a2dp = 0, hfp = 0, vol = -1, batt = -1, chg = 0, off = 0;
			char addr[24] = "", pin[24] = "";
			if (sscanf(l + 2, "%d %23s %d %d %d %d %d %d %23s %n",
				   &sid, addr, &conn, &a2dp, &hfp, &vol, &batt, &chg, pin, &off) >= 9 &&
			    (sid == 1 || sid == 2)) {
				BtdSlot *s = &out[sid - 1];
				s->connected = conn > 0;
				s->a2dp = a2dp > 0;
				s->hfp = hfp > 0;
				s->vol = vol;
				s->batt = batt;
				s->chg = chg > 0;
				if (strcmp(addr, "-") != 0) snprintf(s->addr, sizeof(s->addr), "%s", addr);
				if (strcmp(pin, "-") != 0) snprintf(s->pin, sizeof(s->pin), "%s", pin);
				if (off > 0 && strcmp(l + 2 + off, "-") != 0)
					snprintf(s->name, sizeof(s->name), "%s", l + 2 + off);
			}
		}
	}
	return 0;
}

int btd_subscribe_fd(void) {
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
