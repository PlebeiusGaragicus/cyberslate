/*
 * daemon_cli.c — the clients of our daemons' UNIX sockets: cyberslate-powerd, cyberslate-netd, cyberslate-btd.
 *
 * Each daemon takes a line and answers a line ("ok …" or an error); "dump" (and the Wi-Fi daemon's "heard") answers
 * lines up to "END"; "subscribe" keeps the connection for its events. A daemon is there when its socket is (X_active:
 * one stat); without it every call returns -1 and its callers do without.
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

#include "btd_ctl.h"
#include "cyberslate.h"

typedef struct {
	const char *env, *path;   /* the socket: $ENV, else PATH */
	int cmd_ms, dump_ms;      /* how long a command's answer, and a dump, may take */
} Daemon;
static const Daemon POWERD = {"CYBERSLATE_POWERD_SOCK", "/var/run/cyberslate/powerd.sock", 300, 0};
static const Daemon NETD = {"CYBERSLATE_NETD_SOCK", "/var/run/cyberslate/netd.sock", 5000, 3000};
static const Daemon BTD = {"CYBERSLATE_BTD_SOCK", "/var/run/cyberslate/btd.sock", 3000, 2000};

static int active(const Daemon *d) {
	struct stat st;
	return stat(env_or(d->env, d->path), &st) == 0 && S_ISSOCK(st.st_mode);
}

static int connect_sock(const Daemon *d, int timeout_ms) {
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
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", env_or(d->env, d->path));
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int write_line(int fd, const char *cmd) {
	char b[640];   /* (the longest: "heard" and two dozen BSSIDs) */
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

/* CMD's answer in REPLY (if given); 0 when it starts "ok" */
static int cmd(const Daemon *d, const char *c, char *reply, size_t n) {
	int fd = connect_sock(d, d->cmd_ms);
	if (fd < 0) return -1;
	char tmp[320];
	char *dst = reply && n > 0 ? reply : tmp;
	size_t cap = reply && n > 0 ? n : sizeof(tmp);
	dst[0] = 0;
	int rc = write_line(fd, c) == 0 && read_line(fd, dst, cap) == 0 && !strncmp(dst, "ok", 2) ? 0 : -1;
	close(fd);
	return rc;
}

/* C's lines up to END into OUT (what fits): "dump", "heard …"; -1 without END (an "err …" in answer: C is refused) */
static int lines(const Daemon *d, const char *c, char *out, size_t n) {
	if (!out || n == 0) return -1;
	out[0] = 0;
	int fd = connect_sock(d, d->dump_ms);
	if (fd < 0) return -1;
	if (write_line(fd, c) != 0) {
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
		if (!strncmp(line, "err", 3)) break;
		size_t l = strlen(line);
		if (off + l + 1 < n) memcpy(out + off, line, l), off += l, out[off] = 0;
	}
	fclose(in);
	return ok ? 0 : -1;
}

/* a connection that said "ok" to CMD, left blocking for the events that follow; -1: none */
static int subscribe(const Daemon *d, const char *c) {
	int fd = connect_sock(d, 500);
	if (fd < 0) return -1;
	char b[64];
	if (write_line(fd, c) != 0 || read_line(fd, b, sizeof(b)) != 0 || strncmp(b, "ok", 2) != 0) {
		close(fd);
		return -1;
	}
	struct timeval zero = {0, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &zero, sizeof(zero));
	return fd;
}

/* KEY's value in a "k=v k=v" line: to the next space (REST: to the line's end); "-" is empty */
static void kv(const char *src, const char *key, char *out, size_t n, int rest) {
	if (!out || n == 0) return;
	out[0] = 0;
	const char *p = strstr(src, key);
	if (!p) return;
	p += strlen(key);
	size_t i = 0;
	while (p[i] && (rest || p[i] != ' ') && p[i] != '\n' && p[i] != '\r' && i + 1 < n)
		out[i] = p[i], i++;
	out[i] = 0;
	if (!strcmp(out, "-")) out[0] = 0;
}

/* ---- cyberslate-powerd ------------------------------------------------------------------------------------------- */
int powerd_active(void) { return active(&POWERD); }
int powerd_cmd(const char *c, char *reply, size_t n) { return cmd(&POWERD, c, reply, n); }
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
int powerd_charger(void) {
	char b[256], v[8];
	if (powerd_cmd("status", b, sizeof(b)) != 0) return -1;
	kv(b, "chg=", v, sizeof(v), 0);
	return v[0] ? atoi(v) != 0 : -1;
}
int powerd_battery(int *cap, int *charging) {
	char b[256], bv[16], cv[8], sv[32];
	if (powerd_cmd("status", b, sizeof(b)) != 0) return -1;
	kv(b, "bat=", bv, sizeof(bv), 0);
	kv(b, "chg=", cv, sizeof(cv), 0);
	if (!bv[0] || !cv[0]) return -1;
	if (cap) *cap = atoi(bv);
	if (charging) {
		kv(b, "status=", sv, sizeof(sv), 0);
		*charging = atoi(cv) ? (!strncmp(sv, "Full", 4) ? 2 : 1) : 0;
	}
	return 0;
}
int powerd_led_get(void) {
	char b[64];
	if (powerd_cmd("led get", b, sizeof(b)) != 0) return -1;
	if (!strncmp(b, "ok blink", 8)) return 2;
	if (!strncmp(b, "ok on", 5)) return 1;
	if (!strncmp(b, "ok off", 6)) return 0;
	return -1;
}
int powerd_accel(double *gx, double *gy, double *gz) {
	char b[128];
	double x = 0, y = 0, z = 0;
	if (powerd_cmd("accel", b, sizeof(b)) != 0 || sscanf(b, "ok %lf %lf %lf", &x, &y, &z) != 3) return -1;
	if (gx) *gx = x;
	if (gy) *gy = y;
	if (gz) *gz = z;
	return 0;
}
int powerd_battdiag(long *full, long *design, long *cyc, long *temp) {
	char b[128];
	long f = 0, d = 0, c = 0, t = 0;
	if (powerd_cmd("battdiag", b, sizeof(b)) != 0 || sscanf(b, "ok %ld %ld %ld %ld", &f, &d, &c, &t) != 4) return -1;
	if (full) *full = f;
	if (design) *design = d;
	if (cyc) *cyc = c;
	if (temp) *temp = t;
	return 0;
}
int powerd_subscribe_shell_fd(void) {
	int fd = subscribe(&POWERD, "subscribe shell");
	return fd >= 0 ? fd : subscribe(&POWERD, "subscribe");
}

/* ---- cyberslate-netd --------------------------------------------------------------------------------------------- */
int netd_active(void) { return active(&NETD); }
int netd_cmd(const char *c, char *reply, size_t n) { return cmd(&NETD, c, reply, n); }
int netd_dump(char *out, size_t n) { return lines(&NETD, "dump", out, n); }
int netd_heard(const char *bssids, char *out, size_t n) {
	char c[600];
	snprintf(c, sizeof(c), "heard%s%s", bssids && *bssids ? " " : "", bssids ? bssids : "");
	return lines(&NETD, c, out, n);
}
int netd_subscribe_fd(void) { return subscribe(&NETD, "subscribe"); }
int netd_status(int *radio, char *state, size_t sn, int *sig, char *ssid, size_t ssidn, char *ip, size_t ipn) {
	char b[512];
	if (netd_cmd("status", b, sizeof(b)) != 0) return -1;
	char v[32];
	if (radio) {
		kv(b, "radio=", v, sizeof(v), 0);
		*radio = v[0] ? atoi(v) : -1;
	}
	if (state && sn) kv(b, "state=", state, sn, 0);
	if (sig) {
		kv(b, "sig=", v, sizeof(v), 0);
		*sig = v[0] ? atoi(v) : 0;
	}
	if (ip && ipn) kv(b, "ip=", ip, ipn, 0);
	if (ssid && ssidn) kv(b, "ssid=", ssid, ssidn, 1);
	return 0;
}

/* ---- cyberslate-btd (shared btd_ctl.h socket client) ------------------------------------------------------------- */
int btd_active(void) { struct stat st; return stat(btd_ctl_path(), &st) == 0 && S_ISSOCK(st.st_mode); }
int btd_cmd(const char *c, char *reply, size_t n) { return btd_ctl_rpc(c, reply, n, BTD.cmd_ms); }
int btd_dump(char *out, size_t n) { return lines(&BTD, "dump", out, n); }
int btd_subscribe_fd(void) { return subscribe(&BTD, "subscribe"); }
int btd_status(int *radio, int *btstate, int *nconn, char *route, size_t rn, int *sco_slot) {
	char b[512];
	if (btd_cmd("status", b, sizeof(b)) != 0) return -1;
	char v[32];
	if (radio) {
		kv(b, "radio=", v, sizeof(v), 0);
		*radio = v[0] ? atoi(v) : -1;
	}
	if (btstate) {
		kv(b, "state=", v, sizeof(v), 0);
		*btstate = !strcmp(v, "CONNECTED") ? 2 : !strcmp(v, "ON") ? 1 : !strcmp(v, "STARTING") ? 3
			 : !strcmp(v, "STOPPING") ? 4 : !strcmp(v, "OFF") ? 0 : -1;
	}
	if (nconn) {
		kv(b, "nconn=", v, sizeof(v), 0);
		*nconn = v[0] ? atoi(v) : 0;
	}
	if (route && rn) kv(b, "route=", route, rn, 0);
	if (sco_slot) {
		kv(b, "sco=", v, sizeof(v), 0);
		*sco_slot = v[0] ? atoi(v) : 0;
	}
	return 0;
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
