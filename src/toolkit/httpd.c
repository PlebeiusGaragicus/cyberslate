/* httpd.c — see httpd.h. */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <grp.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include "httpd.h"
#include "json.h"

volatile sig_atomic_t httpd_done;
static void on_term(int sig) { (void)sig, httpd_done = 1; }

void httpd_firewall(int port, int open) {   /* (no iptables, as on the Mac: nothing) */
	char c[300];
	snprintf(c, sizeof(c), "while iptables -D INPUT -p tcp --dport %d -j ACCEPT 2>/dev/null; do :; done", port);
	if (open) {
		size_t l = strlen(c);
		snprintf(c + l, sizeof(c) - l, "; iptables -I INPUT -p tcp --dport %d -j ACCEPT 2>/dev/null", port);
	}
	if (system(c) != 0) {}
}

int httpd_listen(int port, char *err, size_t n) {
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_term;   /* (no SA_RESTART: accept and read return) */
	sigaction(SIGTERM, &sa, NULL), sigaction(SIGINT, &sa, NULL);
#ifdef __linux__
	prctl(PR_SET_PDEATHSIG, SIGTERM);   /* the app gone, however: so are we, and the port */
	if (getppid() == 1) { snprintf(err, n, "no parent"); return -1; }
#endif
	int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
	if (s < 0) { snprintf(err, n, "socket: %s", strerror(errno)); return -1; }
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET, a.sin_port = htons((uint16_t)port), a.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(s, 4) < 0) {
		snprintf(err, n, "port %d: %s", port, strerror(errno));
		close(s);
		return -1;
	}
	httpd_firewall(port, 1);
	return s;
}

static void loop_only(int s, void (*serve)(int fd), int idle_s) {
	while (!httpd_done) {
		int c = accept(s, NULL, NULL);
		if (c < 0) {
			if (errno == EINTR) continue;
			break;
		}
		struct timeval tv = {idle_s, 0};
		setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		serve(c);
		close(c);
	}
	close(s);
}
void httpd_loop(int s, void (*serve)(int fd), int port, int idle_s) {
	loop_only(s, serve, idle_s);
	httpd_firewall(port, 0);
}

/* ---- privilege-separated HTTP loop: requests parsed by an unprivileged nobody child ------------------------------
 * Its only channel back to root is a length-prefixed request on a socketpair to PRIV in this (root) process, which
 * validates every request itself (the child is untrusted) and answers. */
#define PRIV_MAX_REQ (512 * 1024)
#define PRIV_MAX_OUT 16384
static int priv_fd = -1;
static int full_io(int fd, void *b, size_t n, int wr) {   /* 0: all of it */
	char *p = b;
	while (n) {
		ssize_t k = wr ? write(fd, p, n) : read(fd, p, n);
		if (k < 0 && errno == EINTR && !httpd_done) continue;
		if (k <= 0) return -1;
		p += k, n -= (size_t)k;
	}
	return 0;
}
size_t httpd_priv_call(const char *req, size_t n, char *out, size_t on) {
	uint32_t l = (uint32_t)n;
	if (priv_fd < 0 || n > PRIV_MAX_REQ || on < 1) return 0;
	if (full_io(priv_fd, &l, 4, 1) || full_io(priv_fd, (void *)req, n, 1) || full_io(priv_fd, &l, 4, 0) || l > PRIV_MAX_OUT)
		return 0;
	char b[PRIV_MAX_OUT];
	if (full_io(priv_fd, b, l, 0)) return 0;
	size_t k = l < on - 1 ? l : on - 1;
	memcpy(out, b, k);
	out[k] = 0;
	return k;
}
int priv_drop(void) {   /* (httpd.h) 0: nobody now, for good (or never root: the Mac) */
	if (getuid() != 0 && geteuid() != 0) return 0;
	uid_t u = 65534;
	gid_t g = 65534;
	struct passwd *pw = getpwnam("nobody");
	if (pw) u = pw->pw_uid, g = pw->pw_gid;
	if (u == 0) return -1;
#ifdef __linux__
	gid_t inet = 3003;   /* Android AID_INET: lets network helpers open AF_INET sockets on CONFIG_ANDROID_PARANOID_NETWORK kernels */
	if (setgroups(1, &inet) && setgroups(0, NULL)) return -1;
#else
	if (setgroups(0, NULL)) return -1;
#endif
	if (setgid(g) || setuid(u)) return -1;
	if (setuid(0) == 0 || geteuid() == 0) return -1;   /* (no way back) */
#ifdef __linux__
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);   /* (nothing it runs can gain any) */
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
	return 0;
}
void httpd_loop_privsep(int s, void (*serve)(int fd), int port, int idle_s,
			size_t (*priv)(char *req, size_t n, char *out, size_t on)) {
	int sp[2];
	pid_t c = socketpair(AF_UNIX, SOCK_STREAM, 0, sp) == 0 ? fork() : -1;
	if (c == 0) {   /* the child: the network's side */
		close(sp[0]);
#ifdef __linux__
		prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
		for (int fd = 3; fd < 1024; fd++)   /* (nothing of the app's: only the listening socket and the way back) */
			if (fd != s && fd != sp[1]) close(fd);
		if (priv_drop() != 0) {
			printf("refused couldn't stop being root\n");
			fflush(stdout);
			_exit(3);
		}
		priv_fd = sp[1];
		loop_only(s, serve, idle_s);
		_exit(0);
	}
	close(s);
	if (c > 0) {   /* this side: root, the PRIV requests only */
		close(sp[1]);
		char *req = malloc(PRIV_MAX_REQ + 1), out[PRIV_MAX_OUT];
		uint32_t l;
		while (req && !full_io(sp[0], &l, 4, 0) && l <= PRIV_MAX_REQ && !full_io(sp[0], req, l, 0)) {
			req[l] = 0;
			size_t k = priv(req, l, out, sizeof(out));
			uint32_t kl = (uint32_t)(k < sizeof(out) ? k : sizeof(out));
			if (full_io(sp[0], &kl, 4, 1) || full_io(sp[0], out, kl, 1)) break;
		}
		free(req);
		close(sp[0]);
		kill(c, SIGTERM);
		while (waitpid(c, NULL, 0) < 0 && errno == EINTR) {}
	}
	httpd_firewall(port, 0);
}

static int read_req(int fd, HttpReq *q, size_t max_body, int head_only);
int httpd_read(int fd, HttpReq *q, size_t max_body) { return read_req(fd, q, max_body, 0); }
int httpd_read_head(int fd, HttpReq *q) { return read_req(fd, q, 0, 1); }
static int read_req(int fd, HttpReq *q, size_t max_body, int head_only) {
	static char h[16384];
	static char *big;
	memset(q, 0, sizeof(*q));
	q->length = -1;
	size_t n = 0;
	char *end = NULL;
	while (n < sizeof(h) - 1 && !end) {
		ssize_t r = read(fd, h + n, sizeof(h) - 1 - n);
		if (r <= 0) return -1;
		n += (size_t)r;
		h[n] = 0;
		end = strstr(h, "\r\n\r\n");
	}
	if (!end) return -1;
	*end = 0;
	char target[2048] = "";
	if (sscanf(h, "%7s %2047s", q->method, target) != 2) return -1;
	for (char *l = strstr(h, "\r\n"); l; l = strstr(l + 2, "\r\n")) {
		if (!strncasecmp(l + 2, "Content-Length:", 15)) q->length = strtoll(l + 17, NULL, 10);   /* (strtoll skips spaces) */
		else if (!strncasecmp(l + 2, "Host:", 5)) {
			const char *v = l + 7;
			while (*v == ' ') v++;
			snprintf(q->host, sizeof(q->host), "%.*s", (int)strcspn(v, "\r\n"), v);
		}
	}
	char *qs = strchr(target, '?');
	if (qs) *qs++ = 0, snprintf(q->query, sizeof(q->query), "%s", qs);
	snprintf(q->path, sizeof(q->path), "%s", target);
	q->head = h;
	char *body = end + 4;
	size_t have = n - (size_t)(body - h);
	if (head_only || strcmp(q->method, "POST") != 0 || q->length < 0) {   /* (PUT's body is read by its handler: big uploads) */
		q->body = body, q->nbody = have;
		return 0;
	}
	if ((size_t)q->length > max_body) return -1;
	free(big);
	big = malloc((size_t)q->length + 1);
	if (!big) return -1;
	memcpy(big, body, have < (size_t)q->length ? have : (size_t)q->length);
	size_t got = have < (size_t)q->length ? have : (size_t)q->length;
	while (got < (size_t)q->length) {
		ssize_t r = read(fd, big + got, (size_t)q->length - got);
		if (r <= 0) return -1;
		got += (size_t)r;
	}
	big[got] = 0;
	q->body = big, q->nbody = got;
	return 0;
}

static const char *status_text(int code) {
	switch (code) {
	case 200: return "OK";
	case 204: return "No Content";
	case 303: return "See Other";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 409: return "Conflict";
	case 413: return "Payload Too Large";
	case 422: return "Unprocessable Entity";
	case 429: return "Too Many Requests";
	case 500: return "Internal Server Error";
	case 507: return "Insufficient Storage";
	default: return "Error";
	}
}
void httpd_reply(int fd, int code, const char *type, const char *body, size_t n) {
	char h[400];
	int k = snprintf(h, sizeof(h),
			 "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
			 code, status_text(code), type, n);
	if (write(fd, h, (size_t)k) < 0 || (n && write(fd, body, n) < 0)) {}
}
void httpd_reply_cors(int fd, int code, const char *type, const char *body, size_t n) {
	char h[600];
	int k = snprintf(h, sizeof(h),
			 "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
			 "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: POST, GET, OPTIONS\r\n"
			 "Access-Control-Allow-Headers: Content-Type\r\nAccess-Control-Allow-Private-Network: true\r\n"
			 "Access-Control-Max-Age: 600\r\nConnection: close\r\n\r\n",
			 code, status_text(code), type, n);
	if (write(fd, h, (size_t)k) < 0 || (n && write(fd, body, n) < 0)) {}
}
void httpd_text(int fd, int code, const char *s) { httpd_reply(fd, code, "text/plain; charset=utf-8", s, strlen(s)); }
void httpd_redirect(int fd, const char *to) {
	char h[2600];
	int k = snprintf(h, sizeof(h), "HTTP/1.1 303 See Other\r\nLocation: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", to);
	if (k > 0 && write(fd, h, (size_t)k) < 0) {}
}

static int unhex(int c) { return isdigit(c) ? c - '0' : tolower(c) >= 'a' && tolower(c) <= 'f' ? tolower(c) - 'a' + 10 : -1; }
static int decode(char *s, int form) {
	char *o = s;
	for (; *s; s++) {
		if (*s == '%') {
			int a = unhex((unsigned char)s[1]), b = a < 0 ? -1 : unhex((unsigned char)s[2]);
			if (b < 0) return 0;
			*o++ = (char)(a * 16 + b), s += 2;
		} else *o++ = form && *s == '+' ? ' ' : *s;
	}
	*o = 0;
	return 1;
}
int httpd_url_decode(char *s) { return decode(s, 0); }
int httpd_form(char *body, const char *key, char *out, size_t n) {
	size_t kl = strlen(key);
	if (n) out[0] = 0;
	for (char *p = body; p && *p;) {
		char *amp = strchr(p, '&');
		size_t len = amp ? (size_t)(amp - p) : strlen(p);
		if (len > kl && !strncmp(p, key, kl) && p[kl] == '=') {
			size_t vl = len - kl - 1;
			char *v = malloc(vl + 1);
			if (!v) return 0;
			memcpy(v, p + kl + 1, vl), v[vl] = 0;
			int ok = decode(v, 1);
			if (ok && n) snprintf(out, n, "%s", v);
			free(v);
			return ok;
		}
		p = amp ? amp + 1 : NULL;
	}
	return 0;
}

void httpd_html_put(char **o, size_t *ol, size_t *oc, const char *s) {
	for (; s && *s; s++) {
		const char *e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : *s == '\'' ? "&#39;" : NULL;
		json_put(o, ol, oc, e ? e : s, e ? strlen(e) : 1);
	}
}
